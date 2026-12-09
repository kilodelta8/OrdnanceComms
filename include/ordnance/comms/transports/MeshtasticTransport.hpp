#pragma once

#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ordnance/comms/ipc/OrdnancedClient.hpp"
#include "ordnance/comms/transports/ITransport.hpp"

namespace ordnance::comms {

// LoRa Meshtastic transport supporting:
// 1) OrdnanceMesh ZeroMQ IPC bridge (ordnance.mesh.tx / ordnance.mesh.rx)
// 2) Direct POSIX serial streaming framing (0x94 0xC3 <MSB> <LSB> <payload>)
class MeshtasticTransport final : public ITransport {
public:
    explicit MeshtasticTransport(std::shared_ptr<OrdnancedClient> ipc = nullptr);
    ~MeshtasticTransport() override;

    [[nodiscard]] TransportType type() const override { return TransportType::MESHTASTIC; }
    [[nodiscard]] std::string name() const override { return "MESHTASTIC"; }

    bool init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) override;
    void shutdown() override;

    SendResult send(const CommsMessage& msg) override;
    std::vector<CommsMessage> poll() override;
    [[nodiscard]] LinkMetrics metrics() const override;

    // Called by PaceRouter when OrdnanceMesh delivers an ordnance.mesh.rx frame
    void injectInbound(const CommsMessage& msg);

private:
    bool openSerial(const std::string& device, int baud_rate);
    void closeSerial();
    bool sendSerialFrame(const std::vector<uint8_t>& payload);
    void readSerialFrames(std::vector<CommsMessage>& out);

    std::shared_ptr<OrdnancedClient> ipc_;
    std::shared_ptr<EmconGuard> emcon_;
    MeshtasticConfig cfg_;

    mutable std::mutex mutex_;
    int serial_fd_{-1};
    std::vector<uint8_t> rx_buffer_;
    std::deque<CommsMessage> inbound_queue_;
    LinkMetrics metrics_;
};

}  // namespace ordnance::comms
