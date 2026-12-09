#include "ordnance/comms/transports/MeshCoreTransport.hpp"

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#include <filesystem>

namespace ordnance::comms {

namespace {

constexpr uint8_t kMeshCoreTxMarker = 0x3C;  // '<' App -> Radio companion frame
constexpr uint8_t kMeshCoreRxMarker = 0x3E;  // '>' Radio -> App companion frame
constexpr std::size_t kMeshCoreMtu = 180;

speed_t toBaud(int baud) {
    switch (baud) {
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
        case 57600: return B57600;
        case 115200: return B115200;
        default: return B115200;
    }
}

}  // namespace

MeshCoreTransport::~MeshCoreTransport() {
    shutdown();
}

bool MeshCoreTransport::openSerial(const std::string& device, int baud_rate) {
    if (device.empty()) return false;
    std::error_code ec;
    if (!std::filesystem::exists(device, ec) || ec) return false;

    const int fd = ::open(device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) return false;

    struct termios tty {};
    if (tcgetattr(fd, &tty) != 0) {
        ::close(fd);
        return false;
    }

    const speed_t spd = toBaud(baud_rate);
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

void MeshCoreTransport::closeSerial() {
    if (serial_fd_ >= 0) {
        ::close(serial_fd_);
        serial_fd_ = -1;
    }
}

bool MeshCoreTransport::init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) {
    std::lock_guard<std::mutex> lock(mutex_);
    emcon_ = std::move(emcon);
    cfg_ = cfg.meshcore;

    metrics_ = LinkMetrics{};
    metrics_.is_enabled = cfg_.enabled;
    metrics_.mtu_bytes = kMeshCoreMtu;

    if (!cfg_.enabled) {
        metrics_.is_connected = false;
        metrics_.status_detail = "DISABLED";
        return false;
    }

    if (openSerial(cfg_.serial_device, cfg_.baud_rate)) {
        metrics_.is_connected = true;
        metrics_.snr_db = 7.0f;
        metrics_.rssi_dbm = -82;
        metrics_.last_heartbeat_sec = nowUtcSeconds();
        metrics_.status_detail = "COMPANION:" + cfg_.serial_device;
        return true;
    }

    metrics_.is_connected = false;
    metrics_.status_detail = "NO_RADIO(" + cfg_.serial_device + ")";
    return false;
}

void MeshCoreTransport::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    closeSerial();
    metrics_.is_connected = false;
    metrics_.status_detail = "SHUTDOWN";
}

SendResult MeshCoreTransport::send(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);

    // Hard EMCON lockout at transport driver level
    if (emcon_ && !emcon_->isTxAllowed()) {
        ++metrics_.emcon_blocked_count;
        return {false, DeliveryState::BLOCKED_EMCON, "MeshCore TX hard-blocked by EMCON"};
    }

    if (!cfg_.enabled || !metrics_.is_connected || serial_fd_ < 0) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "MeshCore companion serial offline"};
    }

    CommsMessage tx_msg = msg;
    tx_msg.actual_transport = TransportType::MESHCORE;
    if (tx_msg.payload.size() > kMeshCoreMtu) {
        tx_msg.payload = tx_msg.payload.substr(0, kMeshCoreMtu);
    }

    const std::string wire = tx_msg.toJson().dump();
    const uint16_t len = static_cast<uint16_t>(std::min<std::size_t>(wire.size(), 1024));

    std::vector<uint8_t> frame;
    frame.reserve(3 + len);
    frame.push_back(kMeshCoreTxMarker);
    frame.push_back(static_cast<uint8_t>(len & 0xFF));
    frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
    frame.insert(frame.end(), wire.begin(), wire.begin() + static_cast<std::ptrdiff_t>(len));

    const ssize_t written = ::write(serial_fd_, frame.data(), frame.size());
    if (written != static_cast<ssize_t>(frame.size())) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "MeshCore serial write failed"};
    }

    ++metrics_.tx_count;
    metrics_.last_heartbeat_sec = nowUtcSeconds();
    return {true, DeliveryState::TX_SENT, ""};
}

void MeshCoreTransport::readSerialFrames(std::vector<CommsMessage>& out) {
    if (serial_fd_ < 0) return;

    uint8_t buf[512];
    const ssize_t n = ::read(serial_fd_, buf, sizeof(buf));
    if (n > 0) {
        rx_buffer_.insert(rx_buffer_.end(), buf, buf + n);
    }

    // Parse 0x3E <LSB> <MSB> <payload>
    while (rx_buffer_.size() >= 3) {
        if (rx_buffer_[0] != kMeshCoreRxMarker) {
            rx_buffer_.erase(rx_buffer_.begin());
            continue;
        }
        const std::size_t len = static_cast<std::size_t>(rx_buffer_[1]) |
                                (static_cast<std::size_t>(rx_buffer_[2]) << 8);
        if (len > 1024) {
            rx_buffer_.erase(rx_buffer_.begin());
            continue;
        }
        if (rx_buffer_.size() < 3 + len) {
            break;
        }
        const std::string body(
            reinterpret_cast<const char*>(rx_buffer_.data() + 3),
            len);
        rx_buffer_.erase(rx_buffer_.begin(), rx_buffer_.begin() + 3 + static_cast<std::ptrdiff_t>(len));

        try {
            CommsMessage msg = CommsMessage::fromJson(nlohmann::json::parse(body));
            msg.actual_transport = TransportType::MESHCORE;
            msg.is_inbound = true;
            msg.state = DeliveryState::RX_RECEIVED;
            if (msg.timestamp_utc == 0) msg.timestamp_utc = nowUtcSeconds();
            ++metrics_.rx_count;
            metrics_.last_heartbeat_sec = nowUtcSeconds();
            out.push_back(std::move(msg));
        } catch (...) {
            metrics_.last_heartbeat_sec = nowUtcSeconds();
        }
    }
}

std::vector<CommsMessage> MeshCoreTransport::poll() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CommsMessage> out;
    readSerialFrames(out);

    while (!inbound_queue_.empty()) {
        out.push_back(std::move(inbound_queue_.front()));
        inbound_queue_.pop_front();
    }
    return out;
}

void MeshCoreTransport::injectInbound(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    inbound_queue_.push_back(msg);
    ++metrics_.rx_count;
    metrics_.last_heartbeat_sec = nowUtcSeconds();
}

LinkMetrics MeshCoreTransport::metrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return metrics_;
}

}  // namespace ordnance::comms
