/**
 * @file        src/transports/KiloCwTransport.cpp
 * @brief       KiloCW HF QRP Morse ZeroMQ transport driver implementation.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Publishes formatted CW bursts on ordnance.rf.tx and ingests decoded Morse frames from
 * ordnance.rf.decoded into #KILOCW-HF, strictly enforcing EmconGuard TX lockouts.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/transports/KiloCwTransport.hpp"

namespace ordnance::comms {

KiloCwTransport::KiloCwTransport(std::shared_ptr<OrdnancedClient> ipc)
    : ipc_(std::move(ipc)) {}

bool KiloCwTransport::init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) {
    std::lock_guard<std::mutex> lock(mutex_);
    emcon_ = std::move(emcon);
    cfg_ = cfg.hf_cw;
    op_cfg_ = cfg.op;

    metrics_ = LinkMetrics{};
    metrics_.is_enabled = cfg_.enabled;
    metrics_.mtu_bytes = cfg_.max_burst_chars;

    if (!cfg_.enabled) {
        metrics_.is_connected = false;
        metrics_.status_detail = "DISABLED";
        return false;
    }

    if (ipc_ && ipc_->isRunning()) {
        metrics_.is_connected = true;
        metrics_.snr_db = 3.0f;
        metrics_.rssi_dbm = -95;
        metrics_.last_heartbeat_sec = nowUtcSeconds();
        metrics_.status_detail = "KiloCW(ZMQ:" + std::to_string(cfg_.wpm) + "WPM)";
        return true;
    }

    metrics_.is_connected = false;
    metrics_.status_detail = "IPC_DISCONNECTED";
    return false;
}

void KiloCwTransport::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    metrics_.is_connected = false;
    metrics_.status_detail = "SHUTDOWN";
}

SendResult KiloCwTransport::send(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);

    // Hard EMCON lockout at transport driver level
    if (emcon_ && !emcon_->isTxAllowed()) {
        ++metrics_.emcon_blocked_count;
        return {false, DeliveryState::BLOCKED_EMCON, "KiloCW HF TX hard-blocked by EMCON"};
    }

    if (!cfg_.enabled || !metrics_.is_connected || !ipc_ || !ipc_->isRunning()) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "KiloCW IPC bridge offline"};
    }

    std::string cw_text = msg.payload;
    if (cfg_.prefix_callsign && !msg.sender_callsign.empty()) {
        const std::string de_prefix = "DE " + msg.sender_callsign + " ";
        if (cw_text.find(de_prefix) == std::string::npos) {
            cw_text = de_prefix + cw_text;
        }
    }

    const nlohmann::json rf_tx = {
        {"mode", "CW"},
        {"wpm", cfg_.wpm},
        {"msg_id", msg.msg_id},
        {"callsign", msg.sender_callsign.empty() ? op_cfg_.callsign : msg.sender_callsign},
        {"recipient", msg.recipient},
        {"channel", msg.channel},
        {"priority", toString(msg.priority)},
        {"text", cw_text},
        {"timestamp_utc", msg.timestamp_utc > 0 ? msg.timestamp_utc : nowUtcSeconds()}
    };

    if (!ipc_->publishJson("ordnance.rf.tx", rf_tx)) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "Failed to publish ordnance.rf.tx to KiloCW"};
    }

    ++metrics_.tx_count;
    metrics_.last_heartbeat_sec = nowUtcSeconds();
    return {true, DeliveryState::TX_SENT, ""};
}

void KiloCwTransport::ingestDecodedEvent(const RfDecodedEvent& ev) {
    std::lock_guard<std::mutex> lock(mutex_);
    CommsMessage msg;
    msg.msg_id = ev.msg_id.empty() ? generateMsgId(ev.callsign) : ev.msg_id;
    msg.sender_callsign = ev.callsign.empty() ? "KILOCW" : ev.callsign;
    msg.recipient = "ALL";
    msg.channel = "KILOCW-HF";
    msg.preferred_transport = TransportType::HF_CW;
    msg.actual_transport = TransportType::HF_CW;
    msg.priority = Priority::ROUTINE;
    msg.state = DeliveryState::RX_RECEIVED;
    msg.timestamp_utc = ev.timestamp_utc > 0 ? ev.timestamp_utc : nowUtcSeconds();
    msg.payload = ev.text;
    msg.rx_snr_db = ev.snr_db;
    msg.is_inbound = true;

    inbound_queue_.push_back(std::move(msg));
    ++metrics_.rx_count;
    metrics_.snr_db = ev.snr_db;
    metrics_.last_heartbeat_sec = nowUtcSeconds();
    metrics_.is_connected = true;
}

std::vector<CommsMessage> KiloCwTransport::poll() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CommsMessage> out;
    while (!inbound_queue_.empty()) {
        out.push_back(std::move(inbound_queue_.front()));
        inbound_queue_.pop_front();
    }
    return out;
}

LinkMetrics KiloCwTransport::metrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return metrics_;
}

}  // namespace ordnance::comms
