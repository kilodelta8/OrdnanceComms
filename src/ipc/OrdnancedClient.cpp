/**
 * @file        src/ipc/OrdnancedClient.cpp
 * @brief       ZeroMQ PUB/SUB and REQ/REP ordnanced bus client implementation.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Handles non-blocking ZMQ socket lifecycle, automatic UDS-to-TCP fallback for macOS dev
 * parity, multipart and single-frame topic dispatch, and thread-safe event callbacks.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/ipc/OrdnancedClient.hpp"

#include <zmq.h>

#include <array>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <vector>

namespace ordnance::comms {

namespace {

constexpr std::array<const char*, 4> kSubscribedTopics = {
    "ordnance.sys.emcon",
    "ordnance.rf.decoded",
    "ordnance.mesh.rx",
    "ordnance.gps.fix"
};

bool isIpcEndpointAvailable(const std::string& endpoint) {
    constexpr std::string_view prefix = "ipc://";
    if (endpoint.rfind(prefix, 0) != 0) {
        return true;  // tcp:// or inproc://
    }
    const std::filesystem::path sock_path(endpoint.substr(prefix.size()));
    std::error_code ec;
    return std::filesystem::exists(sock_path.parent_path(), ec) && !ec;
}

}  // namespace

OrdnancedClient::OrdnancedClient(IpcConfig cfg) : cfg_(std::move(cfg)) {}

OrdnancedClient::~OrdnancedClient() {
    stop();
}

std::string OrdnancedClient::resolveEndpoint(const std::string& primary, const std::string& fallback) const {
    if (isIpcEndpointAvailable(primary)) {
        return primary;
    }
    return fallback.empty() ? primary : fallback;
}

bool OrdnancedClient::start() {
    if (!cfg_.enabled) {
        return false;
    }
    if (running_.exchange(true)) {
        return true;
    }

    zmq_ctx_ = zmq_ctx_new();
    if (!zmq_ctx_) {
        running_.store(false);
        return false;
    }

    sub_sock_ = zmq_socket(zmq_ctx_, ZMQ_SUB);
    pub_sock_ = zmq_socket(zmq_ctx_, ZMQ_PUB);
    if (!sub_sock_ || !pub_sock_) {
        stop();
        return false;
    }

    const int linger = 0;
    const int reconn = std::max(100, cfg_.reconnect_interval_ms);
    zmq_setsockopt(sub_sock_, ZMQ_LINGER, &linger, sizeof(linger));
    zmq_setsockopt(pub_sock_, ZMQ_LINGER, &linger, sizeof(linger));
    zmq_setsockopt(sub_sock_, ZMQ_RECONNECT_IVL, &reconn, sizeof(reconn));
    zmq_setsockopt(pub_sock_, ZMQ_RECONNECT_IVL, &reconn, sizeof(reconn));

    for (const char* topic : kSubscribedTopics) {
        zmq_setsockopt(sub_sock_, ZMQ_SUBSCRIBE, topic, std::strlen(topic));
    }

    active_sub_endpoint_ = resolveEndpoint(cfg_.sub_endpoint, cfg_.fallback_sub_endpoint);
    active_pub_endpoint_ = resolveEndpoint(cfg_.pub_endpoint, cfg_.fallback_pub_endpoint);

    const int rc_sub = zmq_connect(sub_sock_, active_sub_endpoint_.c_str());
    const int rc_pub = zmq_connect(pub_sock_, active_pub_endpoint_.c_str());

    if (rc_sub != 0 && !cfg_.fallback_sub_endpoint.empty() && active_sub_endpoint_ != cfg_.fallback_sub_endpoint) {
        active_sub_endpoint_ = cfg_.fallback_sub_endpoint;
        zmq_connect(sub_sock_, active_sub_endpoint_.c_str());
    }
    if (rc_pub != 0 && !cfg_.fallback_pub_endpoint.empty() && active_pub_endpoint_ != cfg_.fallback_pub_endpoint) {
        active_pub_endpoint_ = cfg_.fallback_pub_endpoint;
        zmq_connect(pub_sock_, active_pub_endpoint_.c_str());
    }

    connected_.store(rc_sub == 0 || rc_pub == 0);
    poll_thread_ = std::thread(&OrdnancedClient::pollLoop, this);
    return true;
}

void OrdnancedClient::stop() {
    running_.store(false);
    connected_.store(false);
    if (poll_thread_.joinable()) {
        poll_thread_.join();
    }

    std::lock_guard<std::mutex> lock(pub_mutex_);
    if (sub_sock_) {
        zmq_close(sub_sock_);
        sub_sock_ = nullptr;
    }
    if (pub_sock_) {
        zmq_close(pub_sock_);
        pub_sock_ = nullptr;
    }
    if (zmq_ctx_) {
        zmq_ctx_term(zmq_ctx_);
        zmq_ctx_ = nullptr;
    }
}

std::string OrdnancedClient::activeSubEndpoint() const {
    std::lock_guard<std::mutex> lock(pub_mutex_);
    return active_sub_endpoint_;
}

std::string OrdnancedClient::activePubEndpoint() const {
    std::lock_guard<std::mutex> lock(pub_mutex_);
    return active_pub_endpoint_;
}

bool OrdnancedClient::publish(const std::string& topic, const std::string& payload) {
    std::lock_guard<std::mutex> lock(pub_mutex_);
    if (!pub_sock_ || !running_.load()) {
        return false;
    }

    const int rc1 = zmq_send(pub_sock_, topic.data(), topic.size(), ZMQ_SNDMORE | ZMQ_DONTWAIT);
    if (rc1 < 0) {
        return false;
    }
    const int rc2 = zmq_send(pub_sock_, payload.data(), payload.size(), ZMQ_DONTWAIT);
    return rc2 >= 0;
}

bool OrdnancedClient::publishJson(const std::string& topic, const nlohmann::json& j) {
    return publish(topic, j.dump());
}

std::optional<std::string> OrdnancedClient::request(const std::string& payload, int timeout_ms) {
    if (!zmq_ctx_ || cfg_.req_endpoint.empty()) {
        return std::nullopt;
    }
    void* req = zmq_socket(zmq_ctx_, ZMQ_REQ);
    if (!req) {
        return std::nullopt;
    }
    const int linger = 0;
    zmq_setsockopt(req, ZMQ_LINGER, &linger, sizeof(linger));
    zmq_setsockopt(req, ZMQ_RCVTIMEO, &timeout_ms, sizeof(timeout_ms));
    zmq_setsockopt(req, ZMQ_SNDTIMEO, &timeout_ms, sizeof(timeout_ms));

    std::optional<std::string> reply;
    if (zmq_connect(req, cfg_.req_endpoint.c_str()) == 0) {
        if (zmq_send(req, payload.data(), payload.size(), 0) >= 0) {
            zmq_msg_t msg;
            zmq_msg_init(&msg);
            const int n = zmq_msg_recv(&msg, req, 0);
            if (n >= 0) {
                reply = std::string(static_cast<const char*>(zmq_msg_data(&msg)), static_cast<std::size_t>(n));
            }
            zmq_msg_close(&msg);
        }
    }
    zmq_close(req);
    return reply;
}

void OrdnancedClient::setEmconHandler(EmconHandler handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    on_emcon_ = std::move(handler);
}

void OrdnancedClient::setRfDecodedHandler(RfDecodedHandler handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    on_rf_decoded_ = std::move(handler);
}

void OrdnancedClient::setMeshRxHandler(MeshRxHandler handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    on_mesh_rx_ = std::move(handler);
}

void OrdnancedClient::setGpsFixHandler(GpsFixHandler handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    on_gps_fix_ = std::move(handler);
}

void OrdnancedClient::pollLoop() {
    while (running_.load()) {
        zmq_pollitem_t items[] = {
            {sub_sock_, 0, ZMQ_POLLIN, 0}
        };
        const int rc = zmq_poll(items, 1, 100);
        if (rc <= 0 || !(items[0].revents & ZMQ_POLLIN)) {
            continue;
        }

        std::vector<std::string> frames;
        while (true) {
            zmq_msg_t part;
            zmq_msg_init(&part);
            const int n = zmq_msg_recv(&part, sub_sock_, ZMQ_DONTWAIT);
            if (n < 0) {
                zmq_msg_close(&part);
                break;
            }
            frames.emplace_back(static_cast<const char*>(zmq_msg_data(&part)), static_cast<std::size_t>(n));
            const bool more = zmq_msg_more(&part) != 0;
            zmq_msg_close(&part);
            if (!more) {
                break;
            }
        }

        if (frames.empty()) {
            continue;
        }

        std::string topic;
        std::string payload;
        if (frames.size() >= 2) {
            topic = frames[0];
            payload = frames[1];
        } else {
            // Single-frame "topic payload" format
            const auto sp = frames[0].find(' ');
            if (sp != std::string::npos) {
                topic = frames[0].substr(0, sp);
                payload = frames[0].substr(sp + 1);
            } else {
                topic = frames[0];
            }
        }
        dispatchRawMessage(topic, payload);
    }
}

void OrdnancedClient::dispatchRawMessage(const std::string& topic, const std::string& payload) {
    EmconHandler emcon_cb;
    RfDecodedHandler rf_cb;
    MeshRxHandler mesh_cb;
    GpsFixHandler gps_cb;
    {
        std::lock_guard<std::mutex> lock(cb_mutex_);
        emcon_cb = on_emcon_;
        rf_cb = on_rf_decoded_;
        mesh_cb = on_mesh_rx_;
        gps_cb = on_gps_fix_;
    }

    if (topic == "ordnance.sys.emcon") {
        if (emcon_cb) {
            emcon_cb(payload);
        }
        return;
    }

    if (topic == "ordnance.rf.decoded") {
        if (!rf_cb) return;
        RfDecodedEvent ev;
        ev.timestamp_utc = nowUtcSeconds();
        try {
            const auto j = nlohmann::json::parse(payload);
            ev.callsign = j.value("callsign", j.value("sender", "KILOCW"));
            ev.text = j.value("text", j.value("payload", j.value("decoded", "")));
            ev.snr_db = j.value("snr_db", 0.0f);
            ev.wpm = j.value("wpm", 18);
            ev.msg_id = j.value("msg_id", "");
            ev.timestamp_utc = j.value("timestamp_utc", ev.timestamp_utc);
        } catch (...) {
            // Plain text CW decode
            ev.text = payload;
        }
        if (!ev.text.empty()) {
            rf_cb(ev);
        }
        return;
    }

    if (topic == "ordnance.mesh.rx") {
        if (!mesh_cb) return;
        try {
            const auto j = nlohmann::json::parse(payload);
            CommsMessage msg = CommsMessage::fromJson(j);
            msg.actual_transport = TransportType::MESHTASTIC;
            msg.is_inbound = true;
            msg.state = DeliveryState::RX_RECEIVED;
            if (msg.timestamp_utc == 0) {
                msg.timestamp_utc = nowUtcSeconds();
            }
            if (msg.msg_id.empty()) {
                msg.msg_id = generateMsgId(msg.sender_callsign);
            }
            mesh_cb(msg);
        } catch (...) {
            // Plain-text fallback from OrdnanceMesh
            if (!payload.empty()) {
                CommsMessage msg;
                msg.msg_id = generateMsgId("MESH");
                msg.sender_callsign = "MESH-NODE";
                msg.channel = "PRIMARY";
                msg.actual_transport = TransportType::MESHTASTIC;
                msg.preferred_transport = TransportType::MESHTASTIC;
                msg.state = DeliveryState::RX_RECEIVED;
                msg.timestamp_utc = nowUtcSeconds();
                msg.payload = payload;
                msg.is_inbound = true;
                mesh_cb(msg);
            }
        }
        return;
    }

    if (topic == "ordnance.gps.fix") {
        if (!gps_cb) return;
        try {
            const auto j = nlohmann::json::parse(payload);
            GeoPoint gp;
            gp.lat = j.value("lat", j.value("latitude", 0.0));
            gp.lon = j.value("lon", j.value("longitude", 0.0));
            gp.alt_m = j.value("alt_m", j.value("altitude", 0.0));
            gps_cb(gp);
        } catch (...) {
            // Ignore malformed GPS frame
        }
    }
}

}  // namespace ordnance::comms
