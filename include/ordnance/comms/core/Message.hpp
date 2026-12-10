/**
 * @file        include/ordnance/comms/core/Message.hpp
 * @brief       Canonical CommsMessage / OrdnancePacket schema, JSON/CBOR serialization, and CW formatter.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Defines normalized message, peer, channel, priority, transport, delivery-state, and
 * EMCON enums shared across all OrdnanceComms transports, SQLite persistence, IPC, and UIs.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace ordnance::comms {

enum class TransportType {
    AUTO_PACE,
    IP_MANET,
    MESHTASTIC,
    MESHCORE,
    HF_CW,
    LOCAL_BUS
};

enum class Priority {
    ROUTINE,
    PRIORITY,
    IMMEDIATE,
    FLASH
};

enum class DeliveryState {
    QUEUED,
    TX_SENT,
    ACKED,
    FAILED,
    BLOCKED_EMCON,
    RX_RECEIVED
};

enum class EmconLevel {
    NORMAL,
    LOW,
    RECEIVE_ONLY,
    SILENT
};

struct GeoPoint {
    double lat{0.0};
    double lon{0.0};
    double alt_m{0.0};

    [[nodiscard]] nlohmann::json toJson() const;
    static GeoPoint fromJson(const nlohmann::json& j);
};

struct CommsMessage {
    std::string msg_id;
    std::string sender_callsign{"NOCALL"};
    std::string recipient{"ALL"};
    std::string channel{"PRIMARY"};
    TransportType preferred_transport{TransportType::AUTO_PACE};
    TransportType actual_transport{TransportType::AUTO_PACE};
    Priority priority{Priority::ROUTINE};
    DeliveryState state{DeliveryState::QUEUED};
    int64_t timestamp_utc{0};
    std::string payload;
    std::optional<GeoPoint> position;

    // Optional RF / link telemetry attached on RX
    std::optional<float> rx_snr_db;
    std::optional<int> rx_rssi_dbm;
    int hop_count{0};
    bool is_inbound{false};

    [[nodiscard]] nlohmann::json toJson() const;
    static CommsMessage fromJson(const nlohmann::json& j);

    [[nodiscard]] std::vector<uint8_t> toCbor() const;
    static CommsMessage fromCbor(const std::vector<uint8_t>& bytes);

    [[nodiscard]] CommsMessage withRedactedPosition() const;
};

using OrdnancePacket = CommsMessage;

struct PeerInfo {
    std::string peer_id;
    std::string callsign{"UNKNOWN"};
    TransportType transport{TransportType::IP_MANET};
    float snr_db{0.0f};
    int rssi_dbm{-100};
    int hop_count{0};
    std::optional<GeoPoint> position;
    int64_t last_seen_utc{0};
    std::string status{"ONLINE"};

    [[nodiscard]] nlohmann::json toJson() const;
};

struct ChannelInfo {
    std::string name;
    std::string description;
    TransportType pinned_transport{TransportType::AUTO_PACE};
    int unread_count{0};
    int64_t last_activity_utc{0};
};

// Enum string conversions
[[nodiscard]] std::string toString(TransportType type);
[[nodiscard]] TransportType transportFromString(std::string_view s);

[[nodiscard]] std::string toString(Priority p);
[[nodiscard]] Priority priorityFromString(std::string_view s);

[[nodiscard]] std::string toString(DeliveryState s);
[[nodiscard]] DeliveryState deliveryStateFromString(std::string_view s);

[[nodiscard]] std::string toString(EmconLevel level);
[[nodiscard]] EmconLevel emconLevelFromString(std::string_view s);

// Utilities
[[nodiscard]] int64_t nowUtcSeconds();
[[nodiscard]] std::string formatUtcTimestamp(int64_t epoch_sec);
[[nodiscard]] std::string generateMsgId(std::string_view callsign);
[[nodiscard]] std::string generateUuidV4();

// Adapts UTF-8 message payload into uppercase Morse/prosign-compatible bursts
// enforcing max_chars_per_burst with AR / K framing.
[[nodiscard]] std::vector<std::string> formatForCw(
    std::string_view text,
    std::size_t max_chars_per_burst = 120,
    bool add_prosign_framing = true);

// Quick Brevity / SITREP templates
[[nodiscard]] std::string buildBrevityTemplate(
    std::string_view template_name,
    std::string_view callsign,
    std::string_view grid_square,
    const std::optional<GeoPoint>& position = std::nullopt);

}  // namespace ordnance::comms
