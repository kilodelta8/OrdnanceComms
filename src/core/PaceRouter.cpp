/**
 * @file        src/core/PaceRouter.cpp
 * @brief       Implementation of PACE automatic failover, BrevityCodec routing, and IPC sync.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Enforces EmconGuard TX lockouts, OPSEC coordinate redaction, SQLite deduplication,
 * multi-transport failover across IP MANET -> Meshtastic -> MeshCore -> KiloCW HF,
 * and structured BrevityReport encoding with binary/CW transport adaptation.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/core/PaceRouter.hpp"

#include <algorithm>
#include <iostream>

#include "ordnance/comms/transports/IpManetTransport.hpp"
#include "ordnance/comms/transports/KiloCwTransport.hpp"
#include "ordnance/comms/transports/MeshCoreTransport.hpp"
#include "ordnance/comms/transports/MeshtasticTransport.hpp"

namespace ordnance::comms {

PaceRouter::PaceRouter(
    Config cfg,
    std::shared_ptr<EmconGuard> emcon,
    std::shared_ptr<Storage> storage,
    std::shared_ptr<OrdnancedClient> ipc)
    : cfg_(std::move(cfg)),
      emcon_(std::move(emcon)),
      storage_(std::move(storage)),
      ipc_(std::move(ipc)) {}

void PaceRouter::registerTransport(std::shared_ptr<ITransport> transport) {
    if (!transport) return;
    std::lock_guard<std::mutex> lock(mutex_);
    transports_[transport->type()] = std::move(transport);
}

std::shared_ptr<ITransport> PaceRouter::getTransport(TransportType type) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = transports_.find(type);
    return (it != transports_.end()) ? it->second : nullptr;
}

void PaceRouter::initializeTransports() {
    std::vector<std::shared_ptr<ITransport>> list;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [type, tr] : transports_) {
            list.push_back(tr);
        }
    }

    for (auto& tr : list) {
        tr->init(cfg_, emcon_);
    }

    if (ipc_) {
        ipc_->setEmconHandler([this](const std::string& raw) {
            if (emcon_) {
                emcon_->updateFromRawPayload(raw, "zmq:ordnance.sys.emcon");
            }
        });

        ipc_->setGpsFixHandler([this](const GeoPoint& fix) {
            updateGpsFix(fix);
        });

        ipc_->setRfDecodedHandler([this](const RfDecodedEvent& ev) {
            auto cw = std::dynamic_pointer_cast<KiloCwTransport>(getTransport(TransportType::HF_CW));
            if (cw) {
                cw->ingestDecodedEvent(ev);
                pollAll();
            } else {
                CommsMessage msg;
                msg.msg_id = ev.msg_id.empty() ? generateMsgId(ev.callsign) : ev.msg_id;
                msg.sender_callsign = ev.callsign;
                msg.recipient = "ALL";
                msg.channel = "KILOCW-HF";
                msg.preferred_transport = TransportType::HF_CW;
                msg.actual_transport = TransportType::HF_CW;
                msg.state = DeliveryState::RX_RECEIVED;
                msg.timestamp_utc = ev.timestamp_utc > 0 ? ev.timestamp_utc : nowUtcSeconds();
                msg.payload = ev.text;
                msg.rx_snr_db = ev.snr_db;
                msg.is_inbound = true;
                ingestInbound(std::move(msg));
            }
        });

        ipc_->setMeshRxHandler([this](const CommsMessage& msg) {
            auto mesh = std::dynamic_pointer_cast<MeshtasticTransport>(getTransport(TransportType::MESHTASTIC));
            if (mesh) {
                mesh->injectInbound(msg);
                pollAll();
            } else {
                ingestInbound(msg);
            }
        });
    }
}

void PaceRouter::shutdownTransports() {
    std::vector<std::shared_ptr<ITransport>> list;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [type, tr] : transports_) {
            list.push_back(tr);
        }
    }
    for (auto& tr : list) {
        tr->shutdown();
    }
}

SendResult PaceRouter::transmitViaTransport(ITransport& transport, const CommsMessage& msg) {
    if (transport.type() == TransportType::HF_CW) {
        const auto bursts = formatForCw(
            msg.payload,
            cfg_.hf_cw.max_burst_chars,
            cfg_.hf_cw.prosign_framing);
        if (bursts.empty()) {
            return {false, DeliveryState::FAILED, "Empty CW payload after sanitization"};
        }
        for (const auto& burst : bursts) {
            CommsMessage burst_msg = msg;
            burst_msg.payload = burst;
            burst_msg.actual_transport = TransportType::HF_CW;
            const SendResult r = transport.send(burst_msg);
            if (!r.ok) {
                return r;
            }
        }
        return {true, DeliveryState::TX_SENT, ""};
    }
    return transport.send(msg);
}

CommsMessage PaceRouter::sendBrevityReport(
    BrevityReport report,
    const std::string& channel,
    TransportType preferred_transport) {
    if (report.callsign.empty() || report.callsign == "NOCALL") {
        report.callsign = cfg_.op.callsign;
    }
    if (report.grid_square.empty()) {
        report.grid_square = cfg_.op.grid_square;
    }
    if (report.timestamp_utc == 0) {
        report.timestamp_utc = static_cast<uint32_t>(nowUtcSeconds());
    }
    const bool redact = opsecRedactGps() || report.opsec_redacted;
    if (!redact && !report.position.has_value()) {
        report.position = currentGpsFix();
    }

    // Validate binary wire frame fits <= 180B LoRa MTU and build canonical CW string
    const auto binary_frame = BrevityCodec::encodeBinary(report, redact);
    const std::string cw_line = BrevityCodec::encodeCwBrevity(report, redact, cfg_.hf_cw.max_burst_chars);

    CommsMessage msg;
    msg.sender_callsign = report.callsign;
    msg.recipient = "ALL";
    msg.channel = channel.empty() ? cfg_.default_channel : channel;
    msg.preferred_transport = preferred_transport;
    msg.priority = report.priority;
    msg.timestamp_utc = static_cast<int64_t>(report.timestamp_utc);
    msg.payload = cw_line;
    if (!redact && report.position.has_value()) {
        msg.position = report.position;
    }
    (void)binary_frame;
    return sendMessage(std::move(msg));
}

CommsMessage PaceRouter::sendMessage(CommsMessage msg) {
    if (msg.sender_callsign.empty() || msg.sender_callsign == "NOCALL") {
        msg.sender_callsign = cfg_.op.callsign;
    }
    if (msg.msg_id.empty()) {
        msg.msg_id = generateMsgId(msg.sender_callsign);
    }
    if (msg.timestamp_utc == 0) {
        msg.timestamp_utc = nowUtcSeconds();
    }
    if (msg.channel.empty()) {
        msg.channel = cfg_.default_channel;
    }
    msg.is_inbound = false;

    bool redact = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        redact = cfg_.op.opsec_redact_gps;
    }
    if (redact) {
        msg.position.reset();
    }

    if (storage_ && storage_->hasMessage(msg.msg_id)) {
        if (auto existing = storage_->getMessage(msg.msg_id)) {
            return *existing;
        }
    }

    msg.state = DeliveryState::QUEUED;
    if (storage_) {
        storage_->ensureChannel(msg.channel);
        storage_->saveMessage(msg);
    }

    if (emcon_ && !emcon_->isTxAllowed()) {
        msg.state = DeliveryState::BLOCKED_EMCON;
        if (storage_) {
            storage_->updateMessageState(msg.msg_id, DeliveryState::BLOCKED_EMCON);
        }
        notifyMessage(msg);
        return msg;
    }

    if (msg.preferred_transport == TransportType::LOCAL_BUS) {
        msg.actual_transport = TransportType::LOCAL_BUS;
        msg.state = DeliveryState::TX_SENT;
        if (storage_) {
            storage_->updateMessageState(msg.msg_id, DeliveryState::TX_SENT, TransportType::LOCAL_BUS);
        }
        publishTxStatus(msg);
        notifyMessage(msg);
        return msg;
    }

    std::vector<TransportType> candidates;
    if (msg.preferred_transport != TransportType::AUTO_PACE) {
        candidates.push_back(msg.preferred_transport);
    } else {
        candidates = cfg_.pace.order;
    }

    std::string last_error = "No available transport in PACE plan";
    bool blocked_by_emcon = false;

    for (TransportType candidate_type : candidates) {
        auto tr = getTransport(candidate_type);
        if (!tr) continue;
        if (msg.preferred_transport == TransportType::AUTO_PACE && !tr->isAvailable()) {
            continue;
        }

        const SendResult res = transmitViaTransport(*tr, msg);
        if (res.resulting_state == DeliveryState::BLOCKED_EMCON) {
            blocked_by_emcon = true;
            last_error = res.error;
            break;
        }
        if (res.ok) {
            msg.actual_transport = candidate_type;
            msg.state = res.resulting_state;
            if (storage_) {
                storage_->updateMessageState(msg.msg_id, msg.state, msg.actual_transport);
                storage_->dequeueOutbox(msg.msg_id);
            }
            publishTxStatus(msg);
            notifyMessage(msg);
            return msg;
        }
        last_error = res.error;
        if (!cfg_.pace.failover_enabled) {
            break;
        }
    }

    msg.state = blocked_by_emcon ? DeliveryState::BLOCKED_EMCON : DeliveryState::FAILED;
    if (storage_) {
        storage_->updateMessageState(msg.msg_id, msg.state);
        if (!blocked_by_emcon) {
            storage_->enqueueOutbox(msg.msg_id, last_error);
        }
    }
    notifyMessage(msg);
    return msg;
}

bool PaceRouter::ingestInbound(CommsMessage msg) {
    if (msg.msg_id.empty()) {
        msg.msg_id = generateMsgId(msg.sender_callsign);
    }
    if (msg.timestamp_utc == 0) {
        msg.timestamp_utc = nowUtcSeconds();
    }
    if (msg.channel.empty()) {
        msg.channel = cfg_.default_channel;
    }
    msg.is_inbound = true;
    msg.state = DeliveryState::RX_RECEIVED;

    if (storage_) {
        if (storage_->hasMessage(msg.msg_id)) {
            return false;
        }
        storage_->ensureChannel(msg.channel);
        if (!storage_->saveMessage(msg)) {
            return false;
        }
        storage_->incrementChannelUnread(msg.channel, msg.timestamp_utc);

        PeerInfo peer;
        peer.peer_id = msg.sender_callsign + "@" + toString(msg.actual_transport);
        peer.callsign = msg.sender_callsign;
        peer.transport = msg.actual_transport;
        peer.snr_db = msg.rx_snr_db.value_or(0.0f);
        peer.rssi_dbm = msg.rx_rssi_dbm.value_or(-85);
        peer.hop_count = msg.hop_count;
        peer.position = msg.position;
        peer.last_seen_utc = msg.timestamp_utc;
        peer.status = "ACTIVE";
        storage_->upsertPeer(peer);
    }

    notifyMessage(msg);
    return true;
}

std::vector<CommsMessage> PaceRouter::pollAll() {
    std::vector<std::shared_ptr<ITransport>> list;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [type, tr] : transports_) {
            list.push_back(tr);
        }
    }

    std::vector<CommsMessage> received;
    for (auto& tr : list) {
        auto packets = tr->poll();
        for (auto& pkt : packets) {
            if (ingestInbound(pkt)) {
                received.push_back(std::move(pkt));
            }
        }
        // Sync transport-discovered peers (NodeInfo, MeshCore contacts, MANET beacons) into SQLite
        if (storage_) {
            if (auto m = std::dynamic_pointer_cast<MeshtasticTransport>(tr)) {
                for (const auto& p : m->discoveredPeers()) storage_->upsertPeer(p);
            } else if (auto mc = std::dynamic_pointer_cast<MeshCoreTransport>(tr)) {
                for (const auto& p : mc->discoveredPeers()) storage_->upsertPeer(p);
            } else if (auto ip = std::dynamic_pointer_cast<IpManetTransport>(tr)) {
                for (const auto& p : ip->discoveredPeers()) storage_->upsertPeer(p);
            }
        }
    }
    return received;
}

std::size_t PaceRouter::processOutbox() {
    if (!storage_ || (emcon_ && !emcon_->isTxAllowed())) {
        return 0;
    }
    const int64_t now = nowUtcSeconds();
    const auto entries = storage_->getPendingOutbox(now);
    std::size_t sent_count = 0;

    for (const auto& entry : entries) {
        if (entry.attempts >= cfg_.pace.max_retries) {
            storage_->dequeueOutbox(entry.msg_id);
            continue;
        }
        auto msg_opt = storage_->getMessage(entry.msg_id);
        if (!msg_opt.has_value()) {
            storage_->dequeueOutbox(entry.msg_id);
            continue;
        }
        CommsMessage msg = *msg_opt;
        std::vector<TransportType> candidates =
            (msg.preferred_transport == TransportType::AUTO_PACE)
                ? cfg_.pace.order
                : std::vector<TransportType>{msg.preferred_transport};

        bool sent = false;
        std::string err = "Retry failed";
        for (TransportType t : candidates) {
            auto tr = getTransport(t);
            if (!tr || !tr->isAvailable()) continue;
            const SendResult r = transmitViaTransport(*tr, msg);
            if (r.ok) {
                storage_->updateMessageState(msg.msg_id, r.resulting_state, t);
                storage_->dequeueOutbox(msg.msg_id);
                ++sent_count;
                sent = true;
                break;
            }
            err = r.error;
        }
        if (!sent) {
            storage_->recordOutboxAttempt(msg.msg_id, now + cfg_.pace.ack_timeout_sec, err);
        }
    }
    return sent_count;
}

void PaceRouter::updateGpsFix(const GeoPoint& fix) {
    std::lock_guard<std::mutex> lock(mutex_);
    latest_gps_ = fix;
}

std::optional<GeoPoint> PaceRouter::currentGpsFix() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return latest_gps_;
}

void PaceRouter::setOpsecRedactGps(bool redact) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.op.opsec_redact_gps = redact;
}

bool PaceRouter::opsecRedactGps() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.op.opsec_redact_gps;
}

std::map<TransportType, LinkMetrics> PaceRouter::allTransportMetrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::map<TransportType, LinkMetrics> out;
    for (const auto& [type, tr] : transports_) {
        out[type] = tr->metrics();
    }
    return out;
}

nlohmann::json PaceRouter::statusJson() const {
    nlohmann::json pace_arr = nlohmann::json::array();
    for (TransportType t : cfg_.pace.order) {
        pace_arr.push_back(toString(t));
    }

    nlohmann::json transports_obj = nlohmann::json::object();
    const auto metrics_map = allTransportMetrics();
    for (const auto& [type, m] : metrics_map) {
        transports_obj[toString(type)] = m.toJson();
    }

    const bool tx_allowed = emcon_ ? emcon_->isTxAllowed() : true;
    const std::string emcon_lvl = emcon_ ? emcon_->levelString() : "EMCON_NORMAL";

    nlohmann::json j = {
        {"app", "OrdnanceComms"},
        {"version", ORDNANCE_COMMS_VERSION},
        {"timestamp_utc", nowUtcSeconds()},
        {"operator", {
            {"callsign", cfg_.op.callsign},
            {"grid_square", cfg_.op.grid_square},
            {"tactical_unit", cfg_.op.tactical_unit},
            {"opsec_redact_gps", opsecRedactGps()}
        }},
        {"emcon", {
            {"level", emcon_lvl},
            {"tx_allowed", tx_allowed},
            {"source", emcon_ ? emcon_->lastSource() : "none"},
            {"state_file", emcon_ ? emcon_->stateFilePath() : ""}
        }},
        {"pace_order", pace_arr},
        {"transports", transports_obj},
        {"storage", {
            {"open", storage_ ? storage_->isOpen() : false},
            {"db_path", storage_ ? storage_->dbPath() : ""},
            {"message_count", storage_ ? storage_->messageCount() : 0},
            {"outbox_depth", storage_ ? storage_->outboxDepth() : 0},
            {"peer_count", storage_ ? storage_->peerCount() : 0}
        }},
        {"ipc", {
            {"enabled", cfg_.ipc.enabled},
            {"running", ipc_ ? ipc_->isRunning() : false},
            {"connected", ipc_ ? ipc_->isConnected() : false},
            {"sub_endpoint", ipc_ ? ipc_->activeSubEndpoint() : cfg_.ipc.sub_endpoint},
            {"pub_endpoint", ipc_ ? ipc_->activePubEndpoint() : cfg_.ipc.pub_endpoint}
        }}
    };
    if (auto gps = currentGpsFix()) {
        j["gps_fix"] = gps->toJson();
    }
    return j;
}

void PaceRouter::setOnMessageCallback(MessageCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    on_message_ = std::move(cb);
}

void PaceRouter::notifyMessage(const CommsMessage& msg) {
    MessageCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = on_message_;
    }
    if (cb) {
        cb(msg);
    }
}

void PaceRouter::publishTxStatus(const CommsMessage& msg) {
    if (ipc_ && ipc_->isRunning()) {
        ipc_->publishJson("ordnance.comms.tx", msg.toJson());
    }
}

}  // namespace ordnance::comms
