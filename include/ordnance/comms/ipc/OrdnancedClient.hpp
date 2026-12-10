/**
 * @file        include/ordnance/comms/ipc/OrdnancedClient.hpp
 * @brief       ZeroMQ PUB/SUB and REQ/REP client for the OrdnanceOS ordnanced system bus.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Connects to /run/ordnance/bus.{pub,sub}.sock (with TCP loopback fallback for macOS)
 * to subscribe to EMCON, KiloCW decoded RX, OrdnanceMesh RX, and GPS fixes while publishing
 * outbound comms telemetry, HF CW TX, and mesh TX frames.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "ordnance/comms/core/Config.hpp"
#include "ordnance/comms/core/Message.hpp"

namespace ordnance::comms {

struct RfDecodedEvent {
    std::string callsign{"KILOCW"};
    std::string text;
    float snr_db{0.0f};
    int wpm{18};
    std::string msg_id;
    int64_t timestamp_utc{0};
};

class OrdnancedClient {
public:
    using EmconHandler = std::function<void(const std::string& raw_payload)>;
    using RfDecodedHandler = std::function<void(const RfDecodedEvent& ev)>;
    using MeshRxHandler = std::function<void(const CommsMessage& msg)>;
    using GpsFixHandler = std::function<void(const GeoPoint& fix)>;

    explicit OrdnancedClient(IpcConfig cfg);
    ~OrdnancedClient();

    OrdnancedClient(const OrdnancedClient&) = delete;
    OrdnancedClient& operator=(const OrdnancedClient&) = delete;

    // Initializes ZMQ context and connects PUB/SUB sockets, starting the RX poller thread.
    bool start();
    void stop();

    [[nodiscard]] bool isRunning() const { return running_.load(); }
    [[nodiscard]] bool isConnected() const { return connected_.load(); }
    [[nodiscard]] std::string activeSubEndpoint() const;
    [[nodiscard]] std::string activePubEndpoint() const;

    // Publishes a topic + JSON/UTF-8 payload on the ZMQ PUB socket.
    bool publish(const std::string& topic, const std::string& payload);
    bool publishJson(const std::string& topic, const nlohmann::json& j);

    // Optional synchronous REQ/REP call to ordnanced control socket.
    std::optional<std::string> request(const std::string& payload, int timeout_ms = 500);

    // Event handlers
    void setEmconHandler(EmconHandler handler);
    void setRfDecodedHandler(RfDecodedHandler handler);
    void setMeshRxHandler(MeshRxHandler handler);
    void setGpsFixHandler(GpsFixHandler handler);

    // Exposed for unit testing / direct frame parsing verification
    void dispatchRawMessage(const std::string& topic, const std::string& payload);

private:
    void pollLoop();
    std::string resolveEndpoint(const std::string& primary, const std::string& fallback) const;

    IpcConfig cfg_;
    void* zmq_ctx_{nullptr};
    void* sub_sock_{nullptr};
    void* pub_sock_{nullptr};

    mutable std::mutex pub_mutex_;
    mutable std::mutex cb_mutex_;
    std::string active_sub_endpoint_;
    std::string active_pub_endpoint_;

    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::thread poll_thread_;

    EmconHandler on_emcon_;
    RfDecodedHandler on_rf_decoded_;
    MeshRxHandler on_mesh_rx_;
    GpsFixHandler on_gps_fix_;
};

}  // namespace ordnance::comms
