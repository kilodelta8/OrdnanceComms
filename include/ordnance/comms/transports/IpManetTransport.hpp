/**
 * @file        include/ordnance/comms/transports/IpManetTransport.hpp
 * @brief       Broadband IP MANET UDP multicast discovery, CRC32 framing, and selective ACK driver.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Engineered for Doodle Labs Smart Radio (RM-915/RM-1700), Microhard pMDDL2450, AREDN,
 * and Batman-adv/802.11s interfaces (eth0, wlan0, bat0, usb0, 0.0.0.0). Supports UDP
 * multicast discovery beacons (239.255.77.88:57788 every 10s, suppressed under EMCON_SILENT),
 * sequence-numbered CRC32 packets with selective ACK + 3x retry backoff, and optional
 * management-IP RSSI/noise-floor status polling.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "ordnance/comms/transports/ITransport.hpp"

namespace ordnance::comms {

struct ManetRadioTelemetry {
    std::string mgmt_ip;
    int rssi_dbm{-60};
    int noise_floor_dbm{-95};
    float snr_db{35.0f};
    bool reachable{false};
};

class IpManetTransport final : public ITransport {
public:
    IpManetTransport() = default;
    ~IpManetTransport() override;

    [[nodiscard]] TransportType type() const override { return TransportType::IP_MANET; }
    [[nodiscard]] std::string name() const override { return "IP_MANET"; }

    bool init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) override;
    void shutdown() override;

    SendResult send(const CommsMessage& msg) override;
    std::vector<CommsMessage> poll() override;
    [[nodiscard]] LinkMetrics metrics() const override;

    // Sends a signed UDP multicast/peer discovery beacon (suppressed under EMCON_SILENT/RECEIVE_ONLY)
    bool sendBeacon();

    // Queries optional local Doodle Labs / Microhard management IP telemetry stub
    [[nodiscard]] ManetRadioTelemetry pollManagementTelemetry() const;

    [[nodiscard]] std::vector<PeerInfo> discoveredPeers() const;
    [[nodiscard]] uint16_t boundPort() const;

private:
    void closeSocket();
    bool sendDatagramTo(const std::string& host, uint16_t port, const std::string& data);
    void sendAckUnlocked(uint32_t seq, const std::string& msg_id, const std::string& dst_ip, uint16_t dst_port);
    void drainSocketUnlocked(std::vector<CommsMessage>& out);
    bool waitForAckUnlocked(uint32_t seq, int timeout_ms);

    std::shared_ptr<EmconGuard> emcon_;
    IpManetConfig cfg_;
    OperatorConfig op_cfg_;

    mutable std::mutex mutex_;
    int sock_fd_{-1};
    uint16_t bound_port_{0};
    bool multicast_joined_{false};
    int64_t last_beacon_utc_{0};
    std::atomic<uint32_t> tx_seq_{1};
    std::set<uint32_t> acked_seqs_;
    std::vector<PeerInfo> peers_;
    LinkMetrics metrics_;
};

}  // namespace ordnance::comms
