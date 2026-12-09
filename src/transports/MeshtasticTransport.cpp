#include "ordnance/comms/transports/MeshtasticTransport.hpp"

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <filesystem>

namespace ordnance::comms {

namespace {

constexpr uint8_t kMeshtasticSync0 = 0x94;
constexpr uint8_t kMeshtasticSync1 = 0xC3;
constexpr std::size_t kMeshtasticMtu = 233;

speed_t toBaudConstant(int baud) {
    switch (baud) {
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
        case 57600: return B57600;
        case 115200: return B115200;
#ifdef B230400
        case 230400: return B230400;
#endif
        default: return B115200;
    }
}

}  // namespace

MeshtasticTransport::MeshtasticTransport(std::shared_ptr<OrdnancedClient> ipc)
    : ipc_(std::move(ipc)) {}

MeshtasticTransport::~MeshtasticTransport() {
    shutdown();
}

bool MeshtasticTransport::openSerial(const std::string& device, int baud_rate) {
    if (device.empty()) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(device, ec) || ec) {
        return false;
    }

    const int fd = ::open(device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        return false;
    }

    struct termios tty {};
    if (tcgetattr(fd, &tty) != 0) {
        ::close(fd);
        return false;
    }

    const speed_t spd = toBaudConstant(baud_rate);
    cfsetospeed(&tty, spd);
    cfsetispeed(&tty, spd);

    tty.c_cflag = (tty.c_cflag & ~CSIZE) | CS8;
    tty.c_cflag |= (CLOCAL | CREAD);
    tty.c_cflag &= ~(PARENB | PARODD | CSTOPB);
    tty.c_iflag &= ~(IXON | IXOFF | IXANY | IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL);
    tty.c_lflag = 0;
    tty.c_oflag = 0;
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 0;

    if (tcsetattr(fd, TCSANOW, &tty) != 0) {
        ::close(fd);
        return false;
    }

    serial_fd_ = fd;
    return true;
}

void MeshtasticTransport::closeSerial() {
    if (serial_fd_ >= 0) {
        ::close(serial_fd_);
        serial_fd_ = -1;
    }
}

bool MeshtasticTransport::init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) {
    std::lock_guard<std::mutex> lock(mutex_);
    emcon_ = std::move(emcon);
    cfg_ = cfg.meshtastic;

    metrics_ = LinkMetrics{};
    metrics_.is_enabled = cfg_.enabled;
    metrics_.mtu_bytes = kMeshtasticMtu;

    if (!cfg_.enabled) {
        metrics_.is_connected = false;
        metrics_.status_detail = "DISABLED";
        return false;
    }

    // Attempt direct USB serial first (/dev/ttyUSB*, /dev/ttyACM*)
    if (openSerial(cfg_.serial_device, cfg_.baud_rate)) {
        metrics_.is_connected = true;
        metrics_.snr_db = 8.5f;
        metrics_.rssi_dbm = -78;
        metrics_.last_heartbeat_sec = nowUtcSeconds();
        metrics_.status_detail = "SERIAL:" + cfg_.serial_device;
        return true;
    }

    // Fall back to OrdnanceMesh ZeroMQ IPC bridge when available
    if (cfg_.use_ordnance_mesh_bridge && ipc_ && ipc_->isRunning()) {
        metrics_.is_connected = true;
        metrics_.snr_db = 6.0f;
        metrics_.rssi_dbm = -85;
        metrics_.last_heartbeat_sec = nowUtcSeconds();
        metrics_.status_detail = "BRIDGE:OrdnanceMesh(ZMQ)";
        return true;
    }

    metrics_.is_connected = false;
    metrics_.status_detail = "NO_RADIO(" + cfg_.serial_device + ")";
    return false;
}

void MeshtasticTransport::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    closeSerial();
    metrics_.is_connected = false;
    metrics_.status_detail = "SHUTDOWN";
}

bool MeshtasticTransport::sendSerialFrame(const std::vector<uint8_t>& payload) {
    if (serial_fd_ < 0 || payload.size() > 512) {
        return false;
    }
    std::vector<uint8_t> frame;
    frame.reserve(4 + payload.size());
    frame.push_back(kMeshtasticSync0);
    frame.push_back(kMeshtasticSync1);
    frame.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFF));
    frame.push_back(static_cast<uint8_t>(payload.size() & 0xFF));
    frame.insert(frame.end(), payload.begin(), payload.end());

    const ssize_t written = ::write(serial_fd_, frame.data(), frame.size());
    return written == static_cast<ssize_t>(frame.size());
}

SendResult MeshtasticTransport::send(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);

    // Hard EMCON lockout at transport driver level
    if (emcon_ && !emcon_->isTxAllowed()) {
        ++metrics_.emcon_blocked_count;
        return {false, DeliveryState::BLOCKED_EMCON, "Meshtastic TX hard-blocked by EMCON"};
    }

    if (!cfg_.enabled || !metrics_.is_connected) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "Meshtastic link offline"};
    }

    // Truncate/enforce LoRa payload MTU gracefully
    CommsMessage tx_msg = msg;
    tx_msg.actual_transport = TransportType::MESHTASTIC;
    if (tx_msg.payload.size() > kMeshtasticMtu) {
        tx_msg.payload = tx_msg.payload.substr(0, kMeshtasticMtu);
    }

    if (serial_fd_ >= 0) {
        const auto cbor = tx_msg.toCbor();
        if (!sendSerialFrame(cbor)) {
            ++metrics_.tx_errors;
            return {false, DeliveryState::FAILED, "Meshtastic serial write failed"};
        }
        ++metrics_.tx_count;
        metrics_.last_heartbeat_sec = nowUtcSeconds();
        return {true, DeliveryState::TX_SENT, ""};
    }

    if (cfg_.use_ordnance_mesh_bridge && ipc_ && ipc_->isRunning()) {
        nlohmann::json envelope = tx_msg.toJson();
        envelope["driver"] = "meshtastic";
        envelope["channel_index"] = cfg_.channel_index;
        if (!ipc_->publishJson("ordnance.mesh.tx", envelope)) {
            ++metrics_.tx_errors;
            return {false, DeliveryState::FAILED, "OrdnanceMesh ZMQ publish failed"};
        }
        ++metrics_.tx_count;
        metrics_.last_heartbeat_sec = nowUtcSeconds();
        return {true, DeliveryState::TX_SENT, ""};
    }

    ++metrics_.tx_errors;
    return {false, DeliveryState::FAILED, "No active Meshtastic serial or bridge"};
}

void MeshtasticTransport::readSerialFrames(std::vector<CommsMessage>& out) {
    if (serial_fd_ < 0) return;

    uint8_t buf[512];
    const ssize_t n = ::read(serial_fd_, buf, sizeof(buf));
    if (n > 0) {
        rx_buffer_.insert(rx_buffer_.end(), buf, buf + n);
    }

    // Parse 0x94 0xC3 <MSB> <LSB> <payload>
    while (rx_buffer_.size() >= 4) {
        if (rx_buffer_[0] != kMeshtasticSync0 || rx_buffer_[1] != kMeshtasticSync1) {
            rx_buffer_.erase(rx_buffer_.begin());
            continue;
        }
        const std::size_t len = (static_cast<std::size_t>(rx_buffer_[2]) << 8) | rx_buffer_[3];
        if (len > 512) {
            rx_buffer_.erase(rx_buffer_.begin(), rx_buffer_.begin() + 2);
            continue;
        }
        if (rx_buffer_.size() < 4 + len) {
            break;
        }
        std::vector<uint8_t> payload(rx_buffer_.begin() + 4, rx_buffer_.begin() + 4 + static_cast<std::ptrdiff_t>(len));
        rx_buffer_.erase(rx_buffer_.begin(), rx_buffer_.begin() + 4 + static_cast<std::ptrdiff_t>(len));

        try {
            CommsMessage msg = CommsMessage::fromCbor(payload);
            msg.actual_transport = TransportType::MESHTASTIC;
            msg.is_inbound = true;
            msg.state = DeliveryState::RX_RECEIVED;
            if (msg.timestamp_utc == 0) msg.timestamp_utc = nowUtcSeconds();
            ++metrics_.rx_count;
            metrics_.last_heartbeat_sec = nowUtcSeconds();
            out.push_back(std::move(msg));
        } catch (...) {
            // Non-CBOR protobuf telemetry frame; update link heartbeat
            metrics_.last_heartbeat_sec = nowUtcSeconds();
        }
    }
}

std::vector<CommsMessage> MeshtasticTransport::poll() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CommsMessage> out;
    readSerialFrames(out);

    while (!inbound_queue_.empty()) {
        out.push_back(std::move(inbound_queue_.front()));
        inbound_queue_.pop_front();
    }
    return out;
}

void MeshtasticTransport::injectInbound(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    inbound_queue_.push_back(msg);
    ++metrics_.rx_count;
    metrics_.last_heartbeat_sec = nowUtcSeconds();
    if (msg.rx_snr_db.has_value()) metrics_.snr_db = *msg.rx_snr_db;
    if (msg.rx_rssi_dbm.has_value()) metrics_.rssi_dbm = *msg.rx_rssi_dbm;
}

LinkMetrics MeshtasticTransport::metrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return metrics_;
}

}  // namespace ordnance::comms
