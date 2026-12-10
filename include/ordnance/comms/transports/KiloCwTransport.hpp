/**
 * @file        include/ordnance/comms/transports/KiloCwTransport.hpp
 * @brief       Zero-configuration HF QRP CW transport bridging KiloCW over ordnanced ZeroMQ topics.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Bridges inbound ordnance.rf.decoded frames into #KILOCW-HF and dispatches sanitized,
 * prosign-framed uppercase bursts onto ordnance.rf.tx while enforcing EmconGuard TX lockouts.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ordnance/comms/ipc/OrdnancedClient.hpp"
#include "ordnance/comms/transports/ITransport.hpp"

namespace ordnance::comms {

// Zero-configuration IPC bridge to KiloCW over ordnanced ZeroMQ topics:
//   RX <- ordnance.rf.decoded
//   TX -> ordnance.rf.tx
class KiloCwTransport final : public ITransport {
public:
    explicit KiloCwTransport(std::shared_ptr<OrdnancedClient> ipc = nullptr);
    ~KiloCwTransport() override = default;

    [[nodiscard]] TransportType type() const override { return TransportType::HF_CW; }
    [[nodiscard]] std::string name() const override { return "HF_CW"; }

    bool init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) override;
    void shutdown() override;

    SendResult send(const CommsMessage& msg) override;
    std::vector<CommsMessage> poll() override;
    [[nodiscard]] LinkMetrics metrics() const override;

    // Called when OrdnancedClient receives an ordnance.rf.decoded event from KiloCW
    void ingestDecodedEvent(const RfDecodedEvent& ev);

private:
    std::shared_ptr<OrdnancedClient> ipc_;
    std::shared_ptr<EmconGuard> emcon_;
    HfCwConfig cfg_;
    OperatorConfig op_cfg_;

    mutable std::mutex mutex_;
    std::deque<CommsMessage> inbound_queue_;
    LinkMetrics metrics_;
};

}  // namespace ordnance::comms
