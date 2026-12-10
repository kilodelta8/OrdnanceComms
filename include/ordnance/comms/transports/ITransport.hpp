/**
 * @file        include/ordnance/comms/transports/ITransport.hpp
 * @brief       Abstract tactical transport interface, LinkMetrics, and SendResult definitions.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Defines the polymorphic contract implemented by IpManetTransport, MeshtasticTransport,
 * MeshCoreTransport, and KiloCwTransport. All implementations MUST enforce EmconGuard
 * inside send() before emitting any RF or network traffic.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "ordnance/comms/core/Config.hpp"
#include "ordnance/comms/core/EmconGuard.hpp"
#include "ordnance/comms/core/Message.hpp"

namespace ordnance::comms {

struct LinkMetrics {
    bool is_connected{false};
    bool is_enabled{true};
    float snr_db{0.0f};
    int rssi_dbm{-120};
    int64_t last_heartbeat_sec{0};
    std::size_t mtu_bytes{256};
    uint64_t tx_count{0};
    uint64_t rx_count{0};
    uint64_t tx_errors{0};
    uint64_t emcon_blocked_count{0};
    std::string status_detail{"UNINITIALIZED"};

    [[nodiscard]] int linkQualityPercent() const {
        if (!is_enabled || !is_connected) {
            return 0;
        }
        // Map RSSI (-120..-50 dBm) and SNR (-10..+15 dB) to 0..100
        int rssi_score = std::clamp((rssi_dbm + 120) * 100 / 70, 0, 100);
        int snr_score = std::clamp(static_cast<int>((snr_db + 10.0f) * 4.0f), 0, 100);
        int combined = (rssi_score + snr_score) / 2;
        if (combined == 0 && is_connected) {
            return 50;  // Connected IPC/loopback link without RF telemetry
        }
        return combined;
    }

    [[nodiscard]] nlohmann::json toJson() const {
        return nlohmann::json{
            {"connected", is_connected},
            {"enabled", is_enabled},
            {"link_quality_pct", linkQualityPercent()},
            {"snr_db", snr_db},
            {"rssi_dbm", rssi_dbm},
            {"last_heartbeat_sec", last_heartbeat_sec},
            {"mtu_bytes", mtu_bytes},
            {"tx_count", tx_count},
            {"rx_count", rx_count},
            {"tx_errors", tx_errors},
            {"emcon_blocked_count", emcon_blocked_count},
            {"status", status_detail}
        };
    }
};

struct SendResult {
    bool ok{false};
    DeliveryState resulting_state{DeliveryState::FAILED};
    std::string error;
};

class ITransport {
public:
    virtual ~ITransport() = default;

    [[nodiscard]] virtual TransportType type() const = 0;
    [[nodiscard]] virtual std::string name() const = 0;

    virtual bool init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) = 0;
    virtual void shutdown() = 0;

    // Implementations MUST check emcon->isTxAllowed() before emitting any RF/network TX.
    virtual SendResult send(const CommsMessage& msg) = 0;
    virtual std::vector<CommsMessage> poll() = 0;

    [[nodiscard]] virtual LinkMetrics metrics() const = 0;
    [[nodiscard]] virtual int linkQuality() const { return metrics().linkQualityPercent(); }
    [[nodiscard]] virtual bool isAvailable() const {
        const auto m = metrics();
        return m.is_enabled && m.is_connected;
    }
};

}  // namespace ordnance::comms
