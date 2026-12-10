/**
 * @file        tests/test_emcon_guard.cpp
 * @brief       Unit tests for EmconGuard file/ZMQ monitoring and hard TX lockout enforcement.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Confirms that EMCON_SILENT and RECEIVE_ONLY hard-block outbound transmission at both
 * PaceRouter and transport driver layers while EMCON_NORMAL and EMCON_LOW allow TX.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

#include "ordnance/comms/core/Config.hpp"
#include "ordnance/comms/core/EmconGuard.hpp"
#include "ordnance/comms/core/PaceRouter.hpp"
#include "ordnance/comms/core/Storage.hpp"
#include "ordnance/comms/transports/IpManetTransport.hpp"

#define REQUIRE(cond)                                                              \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

using namespace ordnance::comms;

namespace {

void writeFile(const std::filesystem::path& p, const std::string& content) {
    std::ofstream ofs(p, std::ios::trunc);
    ofs << content;
    ofs.flush();
}

}  // namespace

int main() {
    const auto tmp_dir = std::filesystem::temp_directory_path();
    const auto emcon_file = tmp_dir / "ordnance_test_emcon.state";
    std::filesystem::remove(emcon_file);

    // 1. Default state when file absent -> EMCON_NORMAL (TX allowed)
    auto emcon = std::make_shared<EmconGuard>(emcon_file.string());
    REQUIRE(emcon->level() == EmconLevel::NORMAL);
    REQUIRE(emcon->isTxAllowed());

    int observer_hits = 0;
    emcon->addObserver([&](EmconLevel, const std::string&) {
        ++observer_hits;
    });

    // 2. Write EMCON_SILENT to file -> immediately blocks TX
    writeFile(emcon_file, "EMCON_SILENT\n");
    REQUIRE(!emcon->isTxAllowed());
    REQUIRE(emcon->level() == EmconLevel::SILENT);
    REQUIRE(observer_hits >= 1);

    // 3. Verify PaceRouter AND IpManetTransport hard-block TX under EMCON_SILENT
    Config cfg;
    cfg.op.callsign = "KD8EMCON";
    cfg.emcon_state_file = emcon_file.string();
    cfg.ip_manet.port = 0;

    auto storage = std::make_shared<Storage>();
    REQUIRE(storage->open(":memory:"));

    PaceRouter router(cfg, emcon, storage);
    auto manet = std::make_shared<IpManetTransport>();
    router.registerTransport(manet);
    router.initializeTransports();

    // Direct driver-level check
    CommsMessage direct_msg;
    direct_msg.msg_id = "DIRECT-1";
    direct_msg.payload = "SHOULD NOT TRANSMIT";
    const SendResult driver_res = manet->send(direct_msg);
    REQUIRE(!driver_res.ok);
    REQUIRE(driver_res.resulting_state == DeliveryState::BLOCKED_EMCON);
    REQUIRE(manet->metrics().emcon_blocked_count == 1);

    // Router-level check
    CommsMessage routed_msg;
    routed_msg.payload = "BLOCKED BY EMCON";
    const CommsMessage r = router.sendMessage(routed_msg);
    REQUIRE(r.state == DeliveryState::BLOCKED_EMCON);

    auto stored = storage->getMessage(r.msg_id);
    REQUIRE(stored.has_value());
    REQUIRE(stored->state == DeliveryState::BLOCKED_EMCON);

    // 4. RECEIVE_ONLY via JSON payload also hard-blocks TX
    writeFile(emcon_file, R"({"level":"RECEIVE_ONLY"})");
    REQUIRE(!emcon->isTxAllowed());
    REQUIRE(emcon->level() == EmconLevel::RECEIVE_ONLY);

    // 5. EMCON_LOW allows TX and sets isLowPower()
    writeFile(emcon_file, "EMCON_LOW\n");
    REQUIRE(emcon->isTxAllowed());
    REQUIRE(emcon->isLowPower());

    // 6. ZMQ IPC event override to EMCON_SILENT blocks TX immediately
    emcon->updateFromRawPayload(R"({"state":"EMCON_SILENT"})", "zmq:ordnance.sys.emcon");
    REQUIRE(!emcon->isTxAllowed());
    REQUIRE(emcon->level() == EmconLevel::SILENT);

    // Cleanup
    router.shutdownTransports();
    std::filesystem::remove(emcon_file);

    std::cout << "[PASS] test_emcon_guard\n";
    return 0;
}
