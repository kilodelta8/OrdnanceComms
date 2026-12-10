/**
 * @file        include/ordnance/comms/transports/MeshCoreTransport.hpp
 * @brief       MeshCore companion serial framing driver (0x3C outbound / 0x3E inbound).
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Implements the MeshCore companion serial framing protocol over PosixSerialPort:
 *   Outbound: 0x3C ('<') + 2-byte LE length + command byte + payload
 *   Inbound : 0x3E ('>') + 2-byte LE length + response byte + payload
 * Supports CMD_APP_START, CMD_SEND_TXT_MSG, CMD_SEND_CHANNEL_TXT_MSG, CMD_SYNC_NEXT_MESSAGE,
 * and CMD_GET_CONTACTS with contact/peer roster extraction and EMCON hard TX blocking.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ordnance/comms/hal/PosixSerialPort.hpp"
#include "ordnance/comms/transports/ITransport.hpp"

namespace ordnance::comms {

enum class MeshCoreCommand : uint8_t {
    CMD_APP_START = 0x01,
    CMD_SEND_TXT_MSG = 0x02,
    CMD_SEND_CHANNEL_TXT_MSG = 0x03,
    CMD_GET_CONTACTS = 0x04,
    CMD_SYNC_NEXT_MESSAGE = 0x0A
};

enum class MeshCoreResponse : uint8_t {
    RESP_OK = 0x00,
    RESP_ERR = 0x01,
    RESP_CONTACT = 0x03,
    RESP_SELF_INFO = 0x05,
    RESP_CONTACT_MSG_RX = 0x07,
    RESP_CHANNEL_MSG_RX = 0x08
};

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

    // Companion protocol control helpers (safe under EMCON: read-only local radio queries)
    bool sendAppStart(const std::string& app_name = "OrdnanceComms");
    bool requestContacts();
    bool requestSyncNextMessage();

    [[nodiscard]] std::vector<PeerInfo> discoveredPeers() const;
    void injectInbound(const CommsMessage& msg);

    // Wire-framing helpers (public for unit testing)
    [[nodiscard]] static std::vector<uint8_t> buildCommandFrame(
        MeshCoreCommand cmd,
        const std::vector<uint8_t>& payload = {});
    [[nodiscard]] static std::vector<uint8_t> buildResponseFrame(
        MeshCoreResponse resp,
        const std::vector<uint8_t>& payload = {});

private:
    bool writeCommandUnlocked(MeshCoreCommand cmd, const std::vector<uint8_t>& payload);
    void handleResponseFrame(uint8_t resp_code, const std::vector<uint8_t>& body, std::vector<CommsMessage>& out);
    void readSerialFrames(std::vector<CommsMessage>& out);

    std::shared_ptr<EmconGuard> emcon_;
    MeshCoreConfig cfg_;

    mutable std::mutex mutex_;
    PosixSerialPort serial_;
    std::vector<uint8_t> rx_buffer_;
    std::deque<CommsMessage> inbound_queue_;
    std::vector<PeerInfo> peers_;
    LinkMetrics metrics_;
};

}  // namespace ordnance::comms
