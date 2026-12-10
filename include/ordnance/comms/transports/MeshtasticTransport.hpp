/**
 * @file        include/ordnance/comms/transports/MeshtasticTransport.hpp
 * @brief       Meshtastic serial (0x94 0xC3 + Protobuf-lite) and OrdnanceMesh ZMQ bridge driver.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Implements direct POSIX serial framing using PosixSerialPort (0x94 0xC3 + 2-byte BE len +
 * Protobuf-lite ToRadio/FromRadio packets), automatic USB VID/PID discovery, NodeInfo peer
 * telemetry extraction (SNR, RSSI, battery %, hops), and OrdnanceMesh ZeroMQ daemon fallback.
 * Enforces EmconGuard TX lockout at the transport driver boundary.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "ordnance/comms/hal/PosixSerialPort.hpp"
#include "ordnance/comms/ipc/OrdnancedClient.hpp"
#include "ordnance/comms/transports/ITransport.hpp"

namespace ordnance::comms {

class MeshtasticTransport final : public ITransport {
public:
    explicit MeshtasticTransport(std::shared_ptr<OrdnancedClient> ipc = nullptr);
    ~MeshtasticTransport() override;

    [[nodiscard]] TransportType type() const override { return TransportType::MESHTASTIC; }
    [[nodiscard]] std::string name() const override { return "MESHTASTIC"; }

    bool init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) override;
    void shutdown() override;

    SendResult send(const CommsMessage& msg) override;
    std::vector<CommsMessage> poll() override;
    [[nodiscard]] LinkMetrics metrics() const override;

    // Discovered peers from FromRadio NodeInfo / MeshPacket telemetry
    [[nodiscard]] std::vector<PeerInfo> discoveredPeers() const;

    // Called by PaceRouter when OrdnanceMesh delivers an ordnance.mesh.rx frame
    void injectInbound(const CommsMessage& msg);

    // Wire-framing & Protobuf-lite helpers (public for unit testing)
    [[nodiscard]] static std::vector<uint8_t> wrapSerialFrame(const std::vector<uint8_t>& protobuf_payload);
    [[nodiscard]] static std::vector<uint8_t> encodeToRadioText(
        const CommsMessage& msg,
        uint32_t channel_index = 0);
    [[nodiscard]] static std::vector<uint8_t> encodeFromRadioPacket(
        const CommsMessage& msg,
        float snr_db = 8.0f,
        int rssi_dbm = -80,
        uint32_t hop_limit = 3);
    [[nodiscard]] static std::vector<uint8_t> encodeFromRadioNodeInfo(
        uint32_t node_num,
        const std::string& short_name,
        const std::string& long_name,
        float snr_db = 7.5f,
        int battery_pct = 90);

private:
    void parseFromRadioFrame(const std::vector<uint8_t>& payload, std::vector<CommsMessage>& out);
    void readSerialFrames(std::vector<CommsMessage>& out);

    std::shared_ptr<OrdnancedClient> ipc_;
    std::shared_ptr<EmconGuard> emcon_;
    MeshtasticConfig cfg_;

    mutable std::mutex mutex_;
    PosixSerialPort serial_;
    std::vector<uint8_t> rx_buffer_;
    std::deque<CommsMessage> inbound_queue_;
    std::vector<PeerInfo> peers_;
    LinkMetrics metrics_;
};

}  // namespace ordnance::comms
