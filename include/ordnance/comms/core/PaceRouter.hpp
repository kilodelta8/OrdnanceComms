/**
 * @file        include/ordnance/comms/core/PaceRouter.hpp
 * @brief       PACE (Primary, Alternate, Contingency, Emergency) intelligent packet & brevity router.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Orchestrates automatic PACE failover, manual transport locking, strict EMCON verification,
 * OPSEC GPS redaction, deduplication via SQLite3, structured BrevityCodec dual-mode routing
 * (<=180B binary + <=120c HF CW), and real-time ordnanced ZeroMQ bus synchronization.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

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
#include "ordnance/comms/protocol/BrevityCodec.hpp"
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

    void registerTransport(std::shared_ptr<ITransport> transport);
    [[nodiscard]] std::shared_ptr<ITransport> getTransport(TransportType type) const;

    void initializeTransports();
    void shutdownTransports();

    // Routes an outbound freeform message with EMCON check, OPSEC redaction, and PACE failover.
    CommsMessage sendMessage(CommsMessage msg);

    // Compiles and transmits a structured tactical BrevityReport (SITREP/SALUTE/MEDEVAC9/WXOBS/etc.).
    // Automatically adapts between compact binary (LoRa/MANET) and uppercase prosign burst (HF CW).
    CommsMessage sendBrevityReport(
        BrevityReport report,
        const std::string& channel = "PRIMARY",
        TransportType preferred_transport = TransportType::AUTO_PACE);

    std::vector<CommsMessage> pollAll();
    bool ingestInbound(CommsMessage msg);
    std::size_t processOutbox();

    void updateGpsFix(const GeoPoint& fix);
    [[nodiscard]] std::optional<GeoPoint> currentGpsFix() const;

    void setOpsecRedactGps(bool redact);
    [[nodiscard]] bool opsecRedactGps() const;
    [[nodiscard]] const Config& config() const { return cfg_; }
    [[nodiscard]] std::shared_ptr<EmconGuard> emconGuard() const { return emcon_; }
    [[nodiscard]] std::shared_ptr<Storage> storage() const { return storage_; }
    [[nodiscard]] std::shared_ptr<OrdnancedClient> ipcClient() const { return ipc_; }

    [[nodiscard]] std::map<TransportType, LinkMetrics> allTransportMetrics() const;
    [[nodiscard]] nlohmann::json statusJson() const;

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
