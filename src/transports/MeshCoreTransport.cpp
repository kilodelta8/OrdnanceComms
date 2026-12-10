/**
 * @file        src/transports/MeshCoreTransport.cpp
 * @brief       MeshCore companion serial protocol implementation over PosixSerialPort.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Implements MeshCore 0x3C/0x3E companion framing, CMD_APP_START handshake, direct and channel
 * text transmission, contact/hop roster decoding, and strict EMCON TX lockout enforcement.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/transports/MeshCoreTransport.hpp"

#include <algorithm>
#include <cstring>

namespace ordnance::comms {

namespace {

constexpr uint8_t kMeshCoreTxMarker = 0x3C;  // '<' App -> Radio
constexpr uint8_t kMeshCoreRxMarker = 0x3E;  // '>' Radio -> App
constexpr std::size_t kMeshCoreMtu = 180;
constexpr std::size_t kMeshCoreMaxFrame = 1024;

}  // namespace

MeshCoreTransport::~MeshCoreTransport() {
    shutdown();
}

std::vector<uint8_t> MeshCoreTransport::buildCommandFrame(
    MeshCoreCommand cmd,
    const std::vector<uint8_t>& payload) {
    const uint16_t len = static_cast<uint16_t>(std::min<std::size_t>(1 + payload.size(), kMeshCoreMaxFrame));
    std::vector<uint8_t> frame;
    frame.reserve(3 + len);
    frame.push_back(kMeshCoreTxMarker);
    frame.push_back(static_cast<uint8_t>(len & 0xFF));
    frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
    frame.push_back(static_cast<uint8_t>(cmd));
    const std::size_t copy_len = (len > 0) ? (len - 1) : 0;
    frame.insert(frame.end(), payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(copy_len));
    return frame;
}

std::vector<uint8_t> MeshCoreTransport::buildResponseFrame(
    MeshCoreResponse resp,
    const std::vector<uint8_t>& payload) {
    const uint16_t len = static_cast<uint16_t>(std::min<std::size_t>(1 + payload.size(), kMeshCoreMaxFrame));
    std::vector<uint8_t> frame;
    frame.reserve(3 + len);
    frame.push_back(kMeshCoreRxMarker);
    frame.push_back(static_cast<uint8_t>(len & 0xFF));
    frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
    frame.push_back(static_cast<uint8_t>(resp));
    const std::size_t copy_len = (len > 0) ? (len - 1) : 0;
    frame.insert(frame.end(), payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(copy_len));
    return frame;
}

bool MeshCoreTransport::writeCommandUnlocked(MeshCoreCommand cmd, const std::vector<uint8_t>& payload) {
    if (!serial_.isOpen()) return false;
    const auto frame = buildCommandFrame(cmd, payload);
    return serial_.writeAll(frame.data(), frame.size(), 250) == static_cast<ssize_t>(frame.size());
}

bool MeshCoreTransport::init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) {
    std::lock_guard<std::mutex> lock(mutex_);
    emcon_ = std::move(emcon);
    cfg_ = cfg.meshcore;

    metrics_ = LinkMetrics{};
    metrics_.is_enabled = cfg_.enabled;
    metrics_.mtu_bytes = kMeshCoreMtu;

    if (!cfg_.enabled) {
        metrics_.is_connected = false;
        metrics_.status_detail = "DISABLED";
        return false;
    }

    std::string target_dev = cfg_.serial_device;
    if (target_dev == "auto") {
        const auto ports = SerialEnumerator::scanPorts();
        if (!ports.empty()) {
            target_dev = ports.front().device_path;
        }
    }

    if (!target_dev.empty() && target_dev != "auto" && serial_.open(target_dev, cfg_.baud_rate)) {
        metrics_.is_connected = true;
        metrics_.snr_db = 7.0f;
        metrics_.rssi_dbm = -82;
        metrics_.last_heartbeat_sec = nowUtcSeconds();
        metrics_.status_detail = "COMPANION:" + target_dev;

        // Send companion app handshake (local serial only, does not emit RF)
        if (cfg_.companion_mode) {
            const std::string app = "OrdnanceComms";
            std::vector<uint8_t> init_payload{0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
            init_payload.insert(init_payload.end(), app.begin(), app.end());
            writeCommandUnlocked(MeshCoreCommand::CMD_APP_START, init_payload);
        }
        return true;
    }

    metrics_.is_connected = false;
    metrics_.status_detail = "NO_RADIO(" + cfg_.serial_device + ")";
    return false;
}

void MeshCoreTransport::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    serial_.close();
    metrics_.is_connected = false;
    metrics_.status_detail = "SHUTDOWN";
}

bool MeshCoreTransport::sendAppStart(const std::string& app_name) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<uint8_t> payload{0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    payload.insert(payload.end(), app_name.begin(), app_name.end());
    return writeCommandUnlocked(MeshCoreCommand::CMD_APP_START, payload);
}

bool MeshCoreTransport::requestContacts() {
    std::lock_guard<std::mutex> lock(mutex_);
    return writeCommandUnlocked(MeshCoreCommand::CMD_GET_CONTACTS, {});
}

bool MeshCoreTransport::requestSyncNextMessage() {
    std::lock_guard<std::mutex> lock(mutex_);
    return writeCommandUnlocked(MeshCoreCommand::CMD_SYNC_NEXT_MESSAGE, {});
}

SendResult MeshCoreTransport::send(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);

    // Hard EMCON lockout at transport driver boundary
    if (emcon_ && !emcon_->isTxAllowed()) {
        ++metrics_.emcon_blocked_count;
        return {false, DeliveryState::BLOCKED_EMCON, "MeshCore TX hard-blocked by EMCON"};
    }

    if (!cfg_.enabled || !metrics_.is_connected || !serial_.isOpen()) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "MeshCore companion serial offline"};
    }

    const std::string bounded = msg.payload.substr(0, kMeshCoreMtu);
    const uint32_t ts = static_cast<uint32_t>(msg.timestamp_utc > 0 ? msg.timestamp_utc : nowUtcSeconds());

    const bool is_channel = (msg.recipient.empty() || msg.recipient == "ALL");
    const MeshCoreCommand cmd = is_channel
                                    ? MeshCoreCommand::CMD_SEND_CHANNEL_TXT_MSG
                                    : MeshCoreCommand::CMD_SEND_TXT_MSG;

    std::vector<uint8_t> payload;
    payload.push_back(0x00);  // txt_type = plain text
    if (is_channel) {
        payload.push_back(0x00);  // channel_idx = 0 (PRIMARY)
    } else {
        payload.push_back(0x00);  // attempt = 0
    }
    // 4-byte LE timestamp
    payload.push_back(static_cast<uint8_t>(ts & 0xFF));
    payload.push_back(static_cast<uint8_t>((ts >> 8) & 0xFF));
    payload.push_back(static_cast<uint8_t>((ts >> 16) & 0xFF));
    payload.push_back(static_cast<uint8_t>((ts >> 24) & 0xFF));

    if (!is_channel) {
        // 6-byte recipient prefix
        for (std::size_t i = 0; i < 6; ++i) {
            payload.push_back(i < msg.recipient.size() ? static_cast<uint8_t>(msg.recipient[i]) : 0x00);
        }
    }
    payload.insert(payload.end(), bounded.begin(), bounded.end());

    if (!writeCommandUnlocked(cmd, payload)) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "MeshCore serial write failed: " + serial_.lastError()};
    }

    ++metrics_.tx_count;
    metrics_.last_heartbeat_sec = nowUtcSeconds();
    return {true, DeliveryState::TX_SENT, ""};
}

void MeshCoreTransport::handleResponseFrame(
    uint8_t resp_code,
    const std::vector<uint8_t>& body,
    std::vector<CommsMessage>& out) {
    const auto resp = static_cast<MeshCoreResponse>(resp_code);
    metrics_.last_heartbeat_sec = nowUtcSeconds();

    if (resp == MeshCoreResponse::RESP_CONTACT && body.size() >= 3) {
        // Companion compact contact format: [hop_count(1B)][snr_q4(int8)][callsign UTF-8...]
        PeerInfo peer;
        peer.hop_count = static_cast<int>(body[0]);
        const int8_t snr_q4 = static_cast<int8_t>(body[1]);
        peer.snr_db = static_cast<float>(snr_q4) / 4.0f;
        peer.rssi_dbm = -84;
        peer.callsign = std::string(reinterpret_cast<const char*>(body.data() + 2), body.size() - 2);
        peer.peer_id = peer.callsign + "@MESHCORE";
        peer.transport = TransportType::MESHCORE;
        peer.last_seen_utc = nowUtcSeconds();
        peer.status = "CONTACT";

        auto it = std::find_if(peers_.begin(), peers_.end(), [&](const PeerInfo& p) {
            return p.peer_id == peer.peer_id;
        });
        if (it != peers_.end()) *it = peer;
        else peers_.push_back(peer);
        return;
    }

    if ((resp == MeshCoreResponse::RESP_CHANNEL_MSG_RX || resp == MeshCoreResponse::RESP_CONTACT_MSG_RX) &&
        body.size() >= 3) {
        // [hop_count(1B)][snr_q4(int8)][sender_len(1B)][sender][payload]
        const int hops = static_cast<int>(body[0]);
        const float snr = static_cast<float>(static_cast<int8_t>(body[1])) / 4.0f;
        const std::size_t slen = body[2];
        if (3 + slen <= body.size()) {
            CommsMessage msg;
            msg.sender_callsign = (slen > 0)
                                      ? std::string(reinterpret_cast<const char*>(body.data() + 3), slen)
                                      : "MESHCORE-NODE";
            msg.msg_id = generateMsgId(msg.sender_callsign);
            msg.recipient = "ALL";
            msg.channel = "PRIMARY";
            msg.preferred_transport = TransportType::MESHCORE;
            msg.actual_transport = TransportType::MESHCORE;
            msg.state = DeliveryState::RX_RECEIVED;
            msg.timestamp_utc = nowUtcSeconds();
            msg.payload = std::string(
                reinterpret_cast<const char*>(body.data() + 3 + slen),
                body.size() - 3 - slen);
            msg.rx_snr_db = snr;
            msg.rx_rssi_dbm = -82;
            msg.hop_count = hops;
            msg.is_inbound = true;

            metrics_.snr_db = snr;
            ++metrics_.rx_count;
            out.push_back(std::move(msg));
        }
    }
}

void MeshCoreTransport::readSerialFrames(std::vector<CommsMessage>& out) {
    if (!serial_.isOpen()) {
        if (!cfg_.serial_device.empty() && cfg_.serial_device != "auto") {
            if (serial_.attemptReconnect()) {
                metrics_.is_connected = true;
                metrics_.status_detail = "COMPANION:" + serial_.devicePath();
            }
        }
        return;
    }

    uint8_t buf[512];
    const ssize_t n = serial_.readAvailable(buf, sizeof(buf), 0);
    if (n < 0) {
        metrics_.is_connected = false;
        metrics_.status_detail = "DISCONNECTED(RECONNECTING)";
        return;
    }
    if (n > 0) {
        rx_buffer_.insert(rx_buffer_.end(), buf, buf + n);
    }

    // Parse 0x3E <LSB> <MSB> <resp_code> <body...>
    while (rx_buffer_.size() >= 3) {
        if (rx_buffer_[0] != kMeshCoreRxMarker) {
            rx_buffer_.erase(rx_buffer_.begin());
            continue;
        }
        const std::size_t len = static_cast<std::size_t>(rx_buffer_[1]) |
                                (static_cast<std::size_t>(rx_buffer_[2]) << 8);
        if (len == 0 || len > kMeshCoreMaxFrame) {
            rx_buffer_.erase(rx_buffer_.begin());
            continue;
        }
        if (rx_buffer_.size() < 3 + len) {
            break;
        }

        const uint8_t resp_code = rx_buffer_[3];
        std::vector<uint8_t> body(
            rx_buffer_.begin() + 4,
            rx_buffer_.begin() + 3 + static_cast<std::ptrdiff_t>(len));
        rx_buffer_.erase(rx_buffer_.begin(), rx_buffer_.begin() + 3 + static_cast<std::ptrdiff_t>(len));

        handleResponseFrame(resp_code, body, out);
    }
}

std::vector<CommsMessage> MeshCoreTransport::poll() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CommsMessage> out;
    readSerialFrames(out);

    while (!inbound_queue_.empty()) {
        out.push_back(std::move(inbound_queue_.front()));
        inbound_queue_.pop_front();
    }
    return out;
}

std::vector<PeerInfo> MeshCoreTransport::discoveredPeers() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return peers_;
}

void MeshCoreTransport::injectInbound(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    inbound_queue_.push_back(msg);
    ++metrics_.rx_count;
    metrics_.last_heartbeat_sec = nowUtcSeconds();
}

LinkMetrics MeshCoreTransport::metrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return metrics_;
}

}  // namespace ordnance::comms
