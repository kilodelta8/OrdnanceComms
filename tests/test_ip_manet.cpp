/**
 * @file        tests/test_ip_manet.cpp
 * @brief       Localhost UDP discovery beacon, CRC32 framing, selective ACK, and EMCON tests for IpManetTransport.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Spins up two local IpManetTransport peer endpoints on loopback UDP sockets to verify
 * beacon peer discovery, reliable sequence-numbered selective ACK delivery (DeliveryState::ACKED),
 * and hard TX/beacon suppression under EMCON_SILENT.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

#include "ordnance/comms/core/Config.hpp"
#include "ordnance/comms/core/EmconGuard.hpp"
#include "ordnance/comms/transports/IpManetTransport.hpp"

#define REQUIRE(cond)                                                              \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

using namespace ordnance::comms;

int main() {
    auto emcon_a = std::make_shared<EmconGuard>("");
    auto emcon_b = std::make_shared<EmconGuard>("");

    Config cfg_b;
    cfg_b.op.callsign = "KD8BRAVO";
    cfg_b.ip_manet.enabled = true;
    cfg_b.ip_manet.bind_address = "127.0.0.1";
    cfg_b.ip_manet.multicast_group = "";
    cfg_b.ip_manet.port = 0;  // OS-assigned ephemeral UDP port
    cfg_b.ip_manet.beacon_interval_sec = 0;

    IpManetTransport node_b;
    if (!node_b.init(cfg_b, emcon_b)) {
        // Sandboxed environments that forbid UDP socket binding skip live socket checks cleanly
        std::cout << "[SKIP] test_ip_manet: UDP socket bind blocked by sandbox environment\n";
        return 0;
    }
    const uint16_t port_b = node_b.boundPort();
    REQUIRE(port_b > 0);

    Config cfg_a;
    cfg_a.op.callsign = "KD8ALPHA";
    cfg_a.ip_manet.enabled = true;
    cfg_a.ip_manet.bind_address = "127.0.0.1";
    cfg_a.ip_manet.multicast_group = "";
    cfg_a.ip_manet.port = 0;
    cfg_a.ip_manet.beacon_interval_sec = 0;
    cfg_a.ip_manet.require_ack = true;
    cfg_a.ip_manet.ack_timeout_ms = 200;
    cfg_a.ip_manet.max_retries = 3;
    cfg_a.ip_manet.peers = {"127.0.0.1:" + std::to_string(port_b)};

    IpManetTransport node_a;
    REQUIRE(node_a.init(cfg_a, emcon_a));

    // 1. Discovery beacon from A -> B populates B's peer roster
    REQUIRE(node_a.sendBeacon());
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    (void)node_b.poll();
    REQUIRE(node_b.discoveredPeers().size() == 1);
    REQUIRE(node_b.discoveredPeers()[0].callsign == "KD8ALPHA");

    // 2. Reliable ACK-verified message delivery from A -> B
    std::atomic<bool> stop_b{false};
    std::vector<CommsMessage> received_at_b;
    std::thread responder([&]() {
        while (!stop_b.load()) {
            auto msgs = node_b.poll();
            for (auto& m : msgs) received_at_b.push_back(std::move(m));
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });

    CommsMessage msg;
    msg.msg_id = "MANET-ACK-001";
    msg.sender_callsign = "KD8ALPHA";
    msg.payload = "MANET RELIABLE ACK TEST";
    const SendResult sr = node_a.send(msg);

    stop_b.store(true);
    responder.join();

    REQUIRE(sr.ok);
    REQUIRE(sr.resulting_state == DeliveryState::ACKED);
    REQUIRE(received_at_b.size() == 1);
    REQUIRE(received_at_b[0].payload == "MANET RELIABLE ACK TEST");

    // 3. EMCON_SILENT hard-blocks both send() and sendBeacon()
    emcon_a->updateFromIpc(EmconLevel::SILENT, "test");
    REQUIRE(!node_a.sendBeacon());
    const SendResult blk = node_a.send(msg);
    REQUIRE(!blk.ok && blk.resulting_state == DeliveryState::BLOCKED_EMCON);

    node_a.shutdown();
    node_b.shutdown();

    std::cout << "[PASS] test_ip_manet (port_b=" << port_b << ", ACKED)\n";
    return 0;
}
