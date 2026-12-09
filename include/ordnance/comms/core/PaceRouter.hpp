#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "ordnance/comms/core/Config.hpp"
#include "ordnance/comms/core/EmconGuard.hpp"
#include "ordnance/comms/core/Message.hpp"
#include "ordnance/comms/core/Storage.hpp"
#include "ordnance/comms/ipc/OrdnancedClient.hpp"
#include "ordnance/comms/transports/ITransport.hpp"

namespace ordnance::comms {

class PaceRouter {
public:
    using MessageCallback = std::function<void(const CommsMessage&)>;

    PaceRouter(
        Config cfg,
        std::shared_ptr<EmconGuard> emcon,
        std::shared_ptr<Storage> storage,
        std::shared_ptr<OrdnancedClient> ipc = nullptr);

    // Registers a transport driver under its TransportType.
    void registerTransport(std::shared_ptr<ITransport> transport);
    [[nodiscard]] std::shared_ptr<ITransport> getTransport(TransportType type) const;

    // Initializes all registered transports and wires IPC callbacks.
    void initializeTransports();
    void shutdownTransports();

    // Routes an outbound message with strict EMCON enforcement, OPSEC redaction,
    // deduplication, PACE automatic failover, and CW burst chunking.
    CommsMessage sendMessage(CommsMessage msg);

    // Polls all registered transports for inbound packets, deduplicates, stores, and notifies.
    std::vector<CommsMessage> pollAll();

    // Processes an inbound message injected from IPC or a transport.
    bool ingestInbound(CommsMessage msg);

    // Retries pending outbox messages when TX is allowed and transports are available.
    std::size_t processOutbox();

    // Updates latest node GPS coordinates (from ordnance.gps.fix).
    void updateGpsFix(const GeoPoint& fix);
    [[nodiscard]] std::optional<GeoPoint> currentGpsFix() const;

    // Runtime configuration / OPSEC toggle
    void setOpsecRedactGps(bool redact);
    [[nodiscard]] bool opsecRedactGps() const;
    [[nodiscard]] const Config& config() const { return cfg_; }
    [[nodiscard]] std::shared_ptr<EmconGuard> emconGuard() const { return emcon_; }
    [[nodiscard]] std::shared_ptr<Storage> storage() const { return storage_; }
    [[nodiscard]] std::shared_ptr<OrdnancedClient> ipcClient() const { return ipc_; }

    // Metrics & JSON health report (--status --json & OrdnanceControlCenter)
    [[nodiscard]] std::map<TransportType, LinkMetrics> allTransportMetrics() const;
    [[nodiscard]] nlohmann::json statusJson() const;

    // UI live event subscriptions
    void setOnMessageCallback(MessageCallback cb);

private:
    SendResult transmitViaTransport(ITransport& transport, const CommsMessage& msg);
    void notifyMessage(const CommsMessage& msg);
    void publishTxStatus(const CommsMessage& msg);

    Config cfg_;
    std::shared_ptr<EmconGuard> emcon_;
    std::shared_ptr<Storage> storage_;
    std::shared_ptr<OrdnancedClient> ipc_;

    mutable std::mutex mutex_;
    std::map<TransportType, std::shared_ptr<ITransport>> transports_;
    std::optional<GeoPoint> latest_gps_;
    MessageCallback on_message_;
};

}  // namespace ordnance::comms
