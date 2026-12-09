#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ordnance/comms/transports/ITransport.hpp"

namespace ordnance::comms {

// Broadband IP MANET transport for Doodle Labs Smart Radio, Microhard pMDDL,
// AREDN, Batman-adv (bat0), and 802.11s over UDP multicast + unicast peers.
class IpManetTransport final : public ITransport {
public:
    IpManetTransport() = default;
    ~IpManetTransport() override;

    [[nodiscard]] TransportType type() const override { return TransportType::IP_MANET; }
    [[nodiscard]] std::string name() const override { return "IP_MANET"; }

    bool init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) override;
    void shutdown() override;

    SendResult send(const CommsMessage& msg) override;
    std::vector<CommsMessage> poll() override;
    [[nodiscard]] LinkMetrics metrics() const override;

    // Sends a lightweight discovery beacon when TX is permitted
    bool sendBeacon();

private:
    void closeSocket();
    bool sendDatagramTo(const std::string& host, uint16_t port, const std::string& data);

    std::shared_ptr<EmconGuard> emcon_;
    IpManetConfig cfg_;
    OperatorConfig op_cfg_;

    mutable std::mutex mutex_;
    int sock_fd_{-1};
    bool multicast_joined_{false};
    int64_t last_beacon_utc_{0};
    LinkMetrics metrics_;
};

}  // namespace ordnance::comms
