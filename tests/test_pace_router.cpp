/**
 * @file        tests/test_pace_router.cpp
 * @brief       Unit tests for PaceRouter failover, deduplication, OPSEC redaction, and CW chunking.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Verifies automatic Primary -> Alternate -> Contingency -> Emergency failover, msg_id
 * deduplication, OPSEC GPS stripping, and HF CW prosign burst formatting.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "ordnance/comms/core/Config.hpp"
#include "ordnance/comms/core/EmconGuard.hpp"
#include "ordnance/comms/core/Message.hpp"
#include "ordnance/comms/core/PaceRouter.hpp"
#include "ordnance/comms/core/Storage.hpp"
#include "ordnance/comms/transports/ITransport.hpp"

#define REQUIRE(cond)                                                              \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

using namespace ordnance::comms;

namespace {

class MockTransport final : public ITransport {
public:
    MockTransport(TransportType t, bool online, bool fail_send = false)
        : type_(t), online_(online), fail_send_(fail_send) {}

    TransportType type() const override { return type_; }
    std::string name() const override { return toString(type_); }

    bool init(const Config&, std::shared_ptr<EmconGuard> emcon) override {
        emcon_ = std::move(emcon);
        metrics_.is_enabled = true;
        metrics_.is_connected = online_;
        metrics_.snr_db = 10.0f;
        metrics_.rssi_dbm = -70;
        metrics_.status_detail = online_ ? "MOCK_ONLINE" : "MOCK_OFFLINE";
        return online_;
    }

    void shutdown() override { metrics_.is_connected = false; }

    void setOnline(bool online) {
        online_ = online;
        metrics_.is_connected = online;
    }

    void setFailSend(bool fail) { fail_send_ = fail; }

    SendResult send(const CommsMessage& msg) override {
        if (emcon_ && !emcon_->isTxAllowed()) {
            ++metrics_.emcon_blocked_count;
            return {false, DeliveryState::BLOCKED_EMCON, "Mock blocked by EMCON"};
        }
        if (!online_ || fail_send_) {
            ++metrics_.tx_errors;
            return {false, DeliveryState::FAILED, "Mock TX failure"};
        }
        sent_messages.push_back(msg);
        ++metrics_.tx_count;
        return {true, DeliveryState::TX_SENT, ""};
    }

    std::vector<CommsMessage> poll() override { return {}; }

    LinkMetrics metrics() const override { return metrics_; }

    std::vector<CommsMessage> sent_messages;

private:
    TransportType type_;
    bool online_;
    bool fail_send_;
    std::shared_ptr<EmconGuard> emcon_;
    LinkMetrics metrics_;
};

void testPaceFailover() {
    Config cfg;
    cfg.op.callsign = "KD8TEST";
    cfg.pace.order = {
        TransportType::IP_MANET,
        TransportType::MESHTASTIC,
        TransportType::MESHCORE,
        TransportType::HF_CW
    };

    auto emcon = std::make_shared<EmconGuard>("");
    auto storage = std::make_shared<Storage>();
    REQUIRE(storage->open(":memory:"));

    PaceRouter router(cfg, emcon, storage);
    auto manet = std::make_shared<MockTransport>(TransportType::IP_MANET, false);
    auto mesh = std::make_shared<MockTransport>(TransportType::MESHTASTIC, true);
    auto mc = std::make_shared<MockTransport>(TransportType::MESHCORE, false);
    auto cw = std::make_shared<MockTransport>(TransportType::HF_CW, true);

    router.registerTransport(manet);
    router.registerTransport(mesh);
    router.registerTransport(mc);
    router.registerTransport(cw);
    router.initializeTransports();

    // 1. Primary (IP_MANET) offline -> fails over to Alternate (MESHTASTIC)
    CommsMessage m1;
    m1.payload = "BASECAMP ESTABLISHED GRID EM79";
    m1.preferred_transport = TransportType::AUTO_PACE;
    const CommsMessage r1 = router.sendMessage(m1);
    REQUIRE(r1.state == DeliveryState::TX_SENT);
    REQUIRE(r1.actual_transport == TransportType::MESHTASTIC);
    REQUIRE(mesh->sent_messages.size() == 1);
    REQUIRE(cw->sent_messages.empty());

    // 2. Now MESHTASTIC fails TX -> fails over to Emergency (HF_CW)
    mesh->setFailSend(true);
    CommsMessage m2;
    m2.payload = "Fallback test over HF CW!";
    m2.preferred_transport = TransportType::AUTO_PACE;
    const CommsMessage r2 = router.sendMessage(m2);
    REQUIRE(r2.state == DeliveryState::TX_SENT);
    REQUIRE(r2.actual_transport == TransportType::HF_CW);
    REQUIRE(cw->sent_messages.size() == 1);
    REQUIRE(cw->sent_messages[0].payload == "FALLBACK TEST OVER HF CW AR K");

    // 3. Deduplication: sending same msg_id again does not re-transmit
    const std::size_t prev_cw_count = cw->sent_messages.size();
    CommsMessage dup = r2;
    const CommsMessage r2_dup = router.sendMessage(dup);
    REQUIRE(r2_dup.msg_id == r2.msg_id);
    REQUIRE(cw->sent_messages.size() == prev_cw_count);

    // 4. OPSEC GPS redaction toggle strips position before TX
    router.setOpsecRedactGps(true);
    CommsMessage m3;
    m3.payload = "Sensitive movement";
    m3.position = GeoPoint{39.1234, -84.5678, 250.0};
    const CommsMessage r3 = router.sendMessage(m3);
    REQUIRE(r3.state == DeliveryState::TX_SENT);
    REQUIRE(!r3.position.has_value());
    REQUIRE(!cw->sent_messages.back().position.has_value());

    std::cout << "[PASS] testPaceFailover\n";
}

void testCwChunkingAndSanitization() {
    const std::string long_msg =
        "Alpha bravo charlie delta echo foxtrot golf hotel india juliet kilo lima "
        "mike november oscar papa quebec romeo sierra tango uniform victor whiskey "
        "x-ray yankee zulu \xF0\x9F\x93\xA1 grid EM79!";

    const auto bursts = formatForCw(long_msg, 60, true);
    REQUIRE(bursts.size() >= 3);
    for (std::size_t i = 0; i < bursts.size(); ++i) {
        REQUIRE(bursts[i].size() <= 60);
        // Verify uppercase & ASCII only
        for (unsigned char c : bursts[i]) {
            REQUIRE(c < 0x80);
            REQUIRE(!(c >= 'a' && c <= 'z'));
        }
        if (i + 1 < bursts.size()) {
            REQUIRE(bursts[i].ends_with(" AR"));
        } else {
            REQUIRE(bursts[i].ends_with(" AR K"));
        }
    }

    // Verify PaceRouter sends every CW burst sequentially
    Config cfg;
    cfg.op.callsign = "KD8CW";
    cfg.hf_cw.max_burst_chars = 60;
    cfg.hf_cw.prosign_framing = true;

    auto emcon = std::make_shared<EmconGuard>("");
    auto storage = std::make_shared<Storage>();
    REQUIRE(storage->open(":memory:"));

    PaceRouter router(cfg, emcon, storage);
    auto cw = std::make_shared<MockTransport>(TransportType::HF_CW, true);
    router.registerTransport(cw);
    router.initializeTransports();

    CommsMessage msg;
    msg.preferred_transport = TransportType::HF_CW;
    msg.payload = long_msg;
    const CommsMessage res = router.sendMessage(msg);
    REQUIRE(res.state == DeliveryState::TX_SENT);
    REQUIRE(res.actual_transport == TransportType::HF_CW);
    REQUIRE(cw->sent_messages.size() == bursts.size());

    std::cout << "[PASS] testCwChunkingAndSanitization (" << bursts.size() << " bursts)\n";
}

}  // namespace

int main() {
    testPaceFailover();
    testCwChunkingAndSanitization();
    return 0;
}
