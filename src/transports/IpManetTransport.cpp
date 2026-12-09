#include "ordnance/comms/transports/IpManetTransport.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace ordnance::comms {

namespace {

constexpr std::size_t kIpManetMtu = 1400;

bool splitHostPort(const std::string& spec, std::string& host, uint16_t& port, uint16_t default_port) {
    const auto colon = spec.rfind(':');
    if (colon == std::string::npos) {
        host = spec;
        port = default_port;
        return !host.empty();
    }
    host = spec.substr(0, colon);
    try {
        const int p = std::stoi(spec.substr(colon + 1));
        if (p <= 0 || p > 65535) return false;
        port = static_cast<uint16_t>(p);
    } catch (...) {
        return false;
    }
    return !host.empty();
}

}  // namespace

IpManetTransport::~IpManetTransport() {
    shutdown();
}

void IpManetTransport::closeSocket() {
    if (sock_fd_ >= 0) {
        ::close(sock_fd_);
        sock_fd_ = -1;
    }
    multicast_joined_ = false;
}

bool IpManetTransport::init(const Config& cfg, std::shared_ptr<EmconGuard> emcon) {
    std::lock_guard<std::mutex> lock(mutex_);
    emcon_ = std::move(emcon);
    cfg_ = cfg.ip_manet;
    op_cfg_ = cfg.op;

    metrics_ = LinkMetrics{};
    metrics_.is_enabled = cfg_.enabled;
    metrics_.mtu_bytes = kIpManetMtu;

    if (!cfg_.enabled) {
        metrics_.is_connected = false;
        metrics_.status_detail = "DISABLED";
        return false;
    }

    closeSocket();

    sock_fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (sock_fd_ < 0) {
        metrics_.is_connected = false;
        metrics_.status_detail = "SOCKET_ERR";
        return false;
    }

    const int reuse = 1;
    ::setsockopt(sock_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#ifdef SO_REUSEPORT
    ::setsockopt(sock_fd_, SOL_SOCKET, SO_REUSEPORT, &reuse, sizeof(reuse));
#endif

    // Non-blocking mode for clean polling
    const int flags = ::fcntl(sock_fd_, F_GETFL, 0);
    if (flags >= 0) {
        ::fcntl(sock_fd_, F_SETFL, flags | O_NONBLOCK);
    }

    sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(cfg_.port);
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (::bind(sock_fd_, reinterpret_cast<sockaddr*>(&bind_addr), sizeof(bind_addr)) < 0) {
        // If port is busy (e.g. second CLI invocation alongside daemon), bind ephemeral port for TX
        bind_addr.sin_port = htons(0);
        if (::bind(sock_fd_, reinterpret_cast<sockaddr*>(&bind_addr), sizeof(bind_addr)) < 0) {
            closeSocket();
            metrics_.is_connected = false;
            metrics_.status_detail = "BIND_ERR";
            return false;
        }
    }

    // Configure multicast loop & join multicast group if valid
    const unsigned char loop = cfg_.enable_loopback ? 1 : 0;
    ::setsockopt(sock_fd_, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
    const unsigned char ttl = 4;
    ::setsockopt(sock_fd_, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));

    ip_mreq mreq{};
    if (::inet_pton(AF_INET, cfg_.multicast_group.c_str(), &mreq.imr_multiaddr) == 1) {
        mreq.imr_interface.s_addr = htonl(INADDR_ANY);
        if (::setsockopt(sock_fd_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) == 0) {
            multicast_joined_ = true;
        }
    }

    metrics_.is_connected = true;
    metrics_.snr_db = 15.0f;
    metrics_.rssi_dbm = -58;
    metrics_.last_heartbeat_sec = nowUtcSeconds();
    metrics_.status_detail = (multicast_joined_ ? "MCAST:" : "UDP:") +
                             cfg_.multicast_group + ":" + std::to_string(cfg_.port);
    return true;
}

void IpManetTransport::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    closeSocket();
    metrics_.is_connected = false;
    metrics_.status_detail = "SHUTDOWN";
}

bool IpManetTransport::sendDatagramTo(const std::string& host, uint16_t port, const std::string& data) {
    if (sock_fd_ < 0) return false;
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(port);
    if (::inet_pton(AF_INET, host.c_str(), &dst.sin_addr) != 1) {
        return false;
    }
    const ssize_t sent = ::sendto(
        sock_fd_,
        data.data(),
        data.size(),
        0,
        reinterpret_cast<const sockaddr*>(&dst),
        sizeof(dst));
    return sent == static_cast<ssize_t>(data.size());
}

SendResult IpManetTransport::send(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);

    // Hard EMCON lockout at transport driver level
    if (emcon_ && !emcon_->isTxAllowed()) {
        ++metrics_.emcon_blocked_count;
        return {false, DeliveryState::BLOCKED_EMCON, "IP MANET TX hard-blocked by EMCON"};
    }

    if (!cfg_.enabled || !metrics_.is_connected || sock_fd_ < 0) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "IP MANET socket offline"};
    }

    CommsMessage tx_msg = msg;
    tx_msg.actual_transport = TransportType::IP_MANET;
    nlohmann::json envelope = {
        {"type", "MSG"},
        {"data", tx_msg.toJson()}
    };
    const std::string wire = envelope.dump();

    bool any_ok = false;

    // 1. Send to multicast group
    if (!cfg_.multicast_group.empty()) {
        if (sendDatagramTo(cfg_.multicast_group, cfg_.port, wire)) {
            any_ok = true;
        }
    }

    // 2. Fan out to configured unicast MANET peers (Doodle Labs / Microhard / AREDN)
    for (const auto& peer_spec : cfg_.peers) {
        std::string host;
        uint16_t port = cfg_.port;
        if (splitHostPort(peer_spec, host, port, cfg_.port)) {
            if (sendDatagramTo(host, port, wire)) {
                any_ok = true;
            }
        }
    }

    // 3. Fallback loopback unicast if multicast failed on isolated/sandboxed host
    if (!any_ok && cfg_.enable_loopback) {
        any_ok = sendDatagramTo("127.0.0.1", cfg_.port, wire);
    }

    if (!any_ok) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "IP MANET UDP sendto failed"};
    }

    ++metrics_.tx_count;
    metrics_.last_heartbeat_sec = nowUtcSeconds();
    return {true, DeliveryState::TX_SENT, ""};
}

bool IpManetTransport::sendBeacon() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (emcon_ && !emcon_->isTxAllowed()) {
        ++metrics_.emcon_blocked_count;
        return false;
    }
    if (!cfg_.enabled || !metrics_.is_connected || sock_fd_ < 0) {
        return false;
    }

    const nlohmann::json beacon = {
        {"type", "BEACON"},
        {"callsign", op_cfg_.callsign},
        {"grid_square", op_cfg_.grid_square},
        {"timestamp_utc", nowUtcSeconds()}
    };
    const std::string wire = beacon.dump();
    last_beacon_utc_ = nowUtcSeconds();
    return sendDatagramTo(cfg_.multicast_group, cfg_.port, wire);
}

std::vector<CommsMessage> IpManetTransport::poll() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CommsMessage> out;
    if (sock_fd_ < 0) return out;

    char buf[4096];
    for (int i = 0; i < 32; ++i) {
        sockaddr_in src{};
        socklen_t src_len = sizeof(src);
        const ssize_t n = ::recvfrom(
            sock_fd_,
            buf,
            sizeof(buf),
            0,
            reinterpret_cast<sockaddr*>(&src),
            &src_len);
        if (n <= 0) {
            break;
        }
        try {
            const auto j = nlohmann::json::parse(buf, buf + n);
            const std::string kind = j.value("type", "MSG");
            if (kind == "BEACON") {
                metrics_.last_heartbeat_sec = nowUtcSeconds();
                continue;
            }
            const auto& data = j.contains("data") ? j["data"] : j;
            CommsMessage msg = CommsMessage::fromJson(data);
            msg.actual_transport = TransportType::IP_MANET;
            msg.is_inbound = true;
            msg.state = DeliveryState::RX_RECEIVED;
            if (msg.timestamp_utc == 0) msg.timestamp_utc = nowUtcSeconds();
            if (!msg.rx_snr_db.has_value()) msg.rx_snr_db = 14.5f;
            if (!msg.rx_rssi_dbm.has_value()) msg.rx_rssi_dbm = -60;
            ++metrics_.rx_count;
            metrics_.last_heartbeat_sec = nowUtcSeconds();
            out.push_back(std::move(msg));
        } catch (...) {
            // Ignore malformed UDP datagrams
        }
    }
    return out;
}

LinkMetrics IpManetTransport::metrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return metrics_;
}

}  // namespace ordnance::comms
