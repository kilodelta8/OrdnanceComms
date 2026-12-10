/**
 * @file        tests/test_serial_framing.cpp
 * @brief       Virtual PTY (openpty) serial loopback framing tests for Meshtastic & MeshCore drivers.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Creates real POSIX pseudo-terminals (openpty) to verify PosixSerialPort raw I/O,
 * Meshtastic 0x94 0xC3 Protobuf-lite TX/RX & NodeInfo peer decoding, MeshCore 0x3C/0x3E
 * companion protocol framing & contact decoding, and EMCON_SILENT hard TX lockouts.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "ordnance/comms/core/Config.hpp"
#include "ordnance/comms/core/EmconGuard.hpp"
#include "ordnance/comms/hal/PosixSerialPort.hpp"
#include "ordnance/comms/transports/MeshCoreTransport.hpp"
#include "ordnance/comms/transports/MeshtasticTransport.hpp"

#define REQUIRE(cond)                                                              \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

using namespace ordnance::comms;

namespace {

struct PtyPair {
    int master_fd{-1};
    int slave_fd{-1};
    std::string slave_path;

    bool create() {
        char name_buf[256] = {};
        if (::openpty(&master_fd, &slave_fd, name_buf, nullptr, nullptr) != 0) {
            return false;
        }
        struct termios tty {};
        if (tcgetattr(master_fd, &tty) == 0) {
            cfmakeraw(&tty);
            tcsetattr(master_fd, TCSANOW, &tty);
        }
        const int flags = ::fcntl(master_fd, F_GETFL, 0);
        if (flags >= 0) ::fcntl(master_fd, F_SETFL, flags | O_NONBLOCK);
        slave_path = name_buf;
        return true;
    }

    ~PtyPair() {
        if (master_fd >= 0) ::close(master_fd);
        if (slave_fd >= 0) ::close(slave_fd);
    }
};

std::vector<uint8_t> readMasterBytes(int master_fd, int timeout_ms = 250) {
    std::vector<uint8_t> out;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    uint8_t buf[512];
    while (std::chrono::steady_clock::now() < deadline) {
        struct pollfd pfd {master_fd, POLLIN, 0};
        if (::poll(&pfd, 1, 20) > 0 && (pfd.revents & POLLIN)) {
            const ssize_t n = ::read(master_fd, buf, sizeof(buf));
            if (n > 0) out.insert(out.end(), buf, buf + n);
        } else if (!out.empty()) {
            break;
        }
    }
    return out;
}

void testSerialEnumeratorVidPid() {
    REQUIRE(SerialEnumerator::identifyChip("10C4", "EA60").find("CP210x") != std::string::npos);
    REQUIRE(SerialEnumerator::identifyChip("1a86", "7523").find("CH340") != std::string::npos);
    REQUIRE(SerialEnumerator::identifyChip("303A", "1001").find("Espressif") != std::string::npos);
    REQUIRE(SerialEnumerator::identifyChip("239A", "8029").find("RAK") != std::string::npos);
    std::cout << "[PASS] testSerialEnumeratorVidPid\n";
}

void testMeshtasticPtyLoopback() {
    PtyPair pty;
    REQUIRE(pty.create());

    Config cfg;
    cfg.meshtastic.enabled = true;
    cfg.meshtastic.serial_device = pty.slave_path;
    cfg.meshtastic.baud_rate = 115200;
    cfg.meshtastic.use_ordnance_mesh_bridge = false;

    auto emcon = std::make_shared<EmconGuard>("");
    MeshtasticTransport mesh;
    REQUIRE(mesh.init(cfg, emcon));
    REQUIRE(mesh.isAvailable());

    // 1. Outbound TX produces 0x94 0xC3 framed Protobuf-lite ToRadio on PTY master
    CommsMessage tx;
    tx.msg_id = "MESH-TX-1";
    tx.payload = "HELLO MESHTASTIC";
    const SendResult sr = mesh.send(tx);
    REQUIRE(sr.ok && sr.resulting_state == DeliveryState::TX_SENT);

    const auto wire = readMasterBytes(pty.master_fd);
    REQUIRE(wire.size() > 6);
    REQUIRE(wire[0] == 0x94 && wire[1] == 0xC3);
    const std::size_t declared_len = (static_cast<std::size_t>(wire[2]) << 8) | wire[3];
    REQUIRE(wire.size() == 4 + declared_len);

    // 2. Inject FromRadio NodeInfo + FromRadio MeshPacket from PTY master -> verify decode
    const auto node_pb = MeshtasticTransport::encodeFromRadioNodeInfo(0x11223344U, "W8LO", "W8LORA-BASE", 9.25f, 88);
    const auto node_frame = MeshtasticTransport::wrapSerialFrame(node_pb);
    REQUIRE(::write(pty.master_fd, node_frame.data(), node_frame.size()) == static_cast<ssize_t>(node_frame.size()));

    CommsMessage rx_src;
    rx_src.payload = "LORA RX CONFIRMED";
    const auto pkt_pb = MeshtasticTransport::encodeFromRadioPacket(rx_src, 10.5f, -72, 2);
    const auto pkt_frame = MeshtasticTransport::wrapSerialFrame(pkt_pb);
    REQUIRE(::write(pty.master_fd, pkt_frame.data(), pkt_frame.size()) == static_cast<ssize_t>(pkt_frame.size()));

    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    const auto rx_list = mesh.poll();
    REQUIRE(rx_list.size() == 1);
    REQUIRE(rx_list[0].payload == "LORA RX CONFIRMED");
    REQUIRE(rx_list[0].actual_transport == TransportType::MESHTASTIC);
    REQUIRE(rx_list[0].hop_count == 2);
    REQUIRE(mesh.discoveredPeers().size() == 1);
    REQUIRE(mesh.discoveredPeers()[0].callsign == "W8LO");

    // 3. EMCON_SILENT hard-blocks serial TX at driver level
    emcon->updateFromIpc(EmconLevel::SILENT, "test");
    const SendResult blk = mesh.send(tx);
    REQUIRE(!blk.ok && blk.resulting_state == DeliveryState::BLOCKED_EMCON);

    mesh.shutdown();
    std::cout << "[PASS] testMeshtasticPtyLoopback\n";
}

void testMeshCorePtyLoopback() {
    PtyPair pty;
    REQUIRE(pty.create());

    Config cfg;
    cfg.meshcore.enabled = true;
    cfg.meshcore.serial_device = pty.slave_path;
    cfg.meshcore.baud_rate = 115200;
    cfg.meshcore.companion_mode = true;

    auto emcon = std::make_shared<EmconGuard>("");
    MeshCoreTransport mc;
    REQUIRE(mc.init(cfg, emcon));

    // Verify CMD_APP_START (0x3C ... 0x01) emitted on init
    const auto start_frame = readMasterBytes(pty.master_fd);
    REQUIRE(start_frame.size() >= 4);
    REQUIRE(start_frame[0] == 0x3C);
    REQUIRE(start_frame[3] == static_cast<uint8_t>(MeshCoreCommand::CMD_APP_START));

    // Send channel text -> verify 0x3C + CMD_SEND_CHANNEL_TXT_MSG (0x03)
    CommsMessage tx;
    tx.msg_id = "MC-TX-1";
    tx.recipient = "ALL";
    tx.payload = "MESHCORE CHECK";
    const SendResult sr = mc.send(tx);
    REQUIRE(sr.ok && sr.resulting_state == DeliveryState::TX_SENT);

    const auto tx_wire = readMasterBytes(pty.master_fd);
    REQUIRE(tx_wire.size() > 6);
    REQUIRE(tx_wire[0] == 0x3C);
    REQUIRE(tx_wire[3] == static_cast<uint8_t>(MeshCoreCommand::CMD_SEND_CHANNEL_TXT_MSG));

    // Inject RESP_CONTACT (0x3E) and RESP_CHANNEL_MSG_RX (0x3E) from PTY master
    std::vector<uint8_t> contact_body{2, 24};  // 2 hops, SNR 6.0 dB
    const std::string cs = "K8CORE";
    contact_body.insert(contact_body.end(), cs.begin(), cs.end());
    const auto cf = MeshCoreTransport::buildResponseFrame(MeshCoreResponse::RESP_CONTACT, contact_body);
    REQUIRE(::write(pty.master_fd, cf.data(), cf.size()) == static_cast<ssize_t>(cf.size()));

    std::vector<uint8_t> msg_body{1, 32, static_cast<uint8_t>(cs.size())};
    msg_body.insert(msg_body.end(), cs.begin(), cs.end());
    const std::string txt = "ROGER COPY SOLID";
    msg_body.insert(msg_body.end(), txt.begin(), txt.end());
    const auto mf = MeshCoreTransport::buildResponseFrame(MeshCoreResponse::RESP_CHANNEL_MSG_RX, msg_body);
    REQUIRE(::write(pty.master_fd, mf.data(), mf.size()) == static_cast<ssize_t>(mf.size()));

    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    const auto rx_list = mc.poll();
    REQUIRE(rx_list.size() == 1);
    REQUIRE(rx_list[0].sender_callsign == "K8CORE");
    REQUIRE(rx_list[0].payload == "ROGER COPY SOLID");
    REQUIRE(mc.discoveredPeers().size() == 1);
    REQUIRE(mc.discoveredPeers()[0].hop_count == 2);

    // EMCON_SILENT hard-blocks TX
    emcon->updateFromIpc(EmconLevel::SILENT, "test");
    const SendResult blk = mc.send(tx);
    REQUIRE(!blk.ok && blk.resulting_state == DeliveryState::BLOCKED_EMCON);

    mc.shutdown();
    std::cout << "[PASS] testMeshCorePtyLoopback\n";
}

}  // namespace

int main() {
    testSerialEnumeratorVidPid();
    testMeshtasticPtyLoopback();
    testMeshCorePtyLoopback();
    return 0;
}
