#pragma once

#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ordnance/comms/transports/ITransport.hpp"

namespace ordnance::comms {

// MeshCore serial/companion framing driver (0x3C outbound / 0x3E inbound + 2-byte LE len)
class MeshCoreTransport final : public ITransport {
public:
    MeshCoreTransport() = default;
    ~MeshCoreTransport() override;

    [[nodiscard]] TransportType type() const override { return TransportType::MESHCORE; }
    [[nodiscard]] std::string name() const override { return "MESHCORE"; }

    bool init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) override;
    void shutdown() override;

    SendResult send(const CommsMessage& msg) override;
    std::vector<CommsMessage> poll() override;
    [[nodiscard]] LinkMetrics metrics() const override;

    void injectInbound(const CommsMessage& msg);

private:
    bool openSerial(const std::string& device, int baud_rate);
    void closeSerial();
    void readSerialFrames(std::vector<CommsMessage>& out);

    std::shared_ptr<EmconGuard> emcon_;
    MeshCoreConfig cfg_;

    mutable std::mutex mutex_;
    int serial_fd_{-1};
    std::vector<uint8_t> rx_buffer_;
    std::deque<CommsMessage> inbound_queue_;
    LinkMetrics metrics_;
};

}  // namespace ordnance::comms
