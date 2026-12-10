/**
 * @file        src/transports/IpManetTransport.cpp
 * @brief       IP MANET UDP multicast discovery, CRC32 validation, and selective ACK implementation.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Implements non-blocking POSIX UDP sockets with multicast membership (239.255.77.88:57788),
 * IEEE CRC32 envelope integrity verification, selective ACK with up to 3 retries and backoff,
 * periodic 10-second node discovery beacons (strictly gated by EmconGuard), and optional
 * Doodle Labs/Microhard management telemetry stubbing.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/transports/IpManetTransport.hpp"

#include "ordnance/comms/protocol/BrevityCodec.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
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

uint32_t computeJsonCrc(const nlohmann::json& payload_obj) {
    const std::string serialized = payload_obj.dump();
    return BrevityCodec::crc32(reinterpret_cast<const uint8_t*>(serialized.data()), serialized.size());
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
    bound_port_ = 0;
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

    const int flags = ::fcntl(sock_fd_, F_GETFL, 0);
    if (flags >= 0) {
        ::fcntl(sock_fd_, F_SETFL, flags | O_NONBLOCK);
    }

    sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(cfg_.port);
    if (cfg_.bind_address.empty() || cfg_.bind_address == "0.0.0.0") {
        bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (::inet_pton(AF_INET, cfg_.bind_address.c_str(), &bind_addr.sin_addr) != 1) {
        bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    }

    if (::bind(sock_fd_, reinterpret_cast<sockaddr*>(&bind_addr), sizeof(bind_addr)) < 0) {
        bind_addr.sin_port = htons(0);
        if (::bind(sock_fd_, reinterpret_cast<sockaddr*>(&bind_addr), sizeof(bind_addr)) < 0) {
            closeSocket();
            metrics_.is_connected = false;
            metrics_.status_detail = "BIND_ERR";
            return false;
        }
    }

    sockaddr_in actual{};
    socklen_t alen = sizeof(actual);
    if (::getsockname(sock_fd_, reinterpret_cast<sockaddr*>(&actual), &alen) == 0) {
        bound_port_ = ntohs(actual.sin_port);
    }

    const unsigned char loop = cfg_.enable_loopback ? 1 : 0;
    ::setsockopt(sock_fd_, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
    const unsigned char ttl = 4;
    ::setsockopt(sock_fd_, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));

    ip_mreq mreq{};
    if (!cfg_.multicast_group.empty() &&
        ::inet_pton(AF_INET, cfg_.multicast_group.c_str(), &mreq.imr_multiaddr) == 1) {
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
                             cfg_.multicast_group + ":" + std::to_string(bound_port_);
    return true;
}

void IpManetTransport::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    closeSocket();
    metrics_.is_connected = false;
    metrics_.status_detail = "SHUTDOWN";
}

bool IpManetTransport::sendDatagramTo(const std::string& host, uint16_t port, const std::string& data) {
    if (sock_fd_ < 0 || port == 0) return false;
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

void IpManetTransport::sendAckUnlocked(
    uint32_t seq,
    const std::string& msg_id,
    const std::string& dst_ip,
    uint16_t dst_port) {
    if (emcon_ && !emcon_->isTxAllowed()) {
        ++metrics_.emcon_blocked_count;
        return;
    }
    const nlohmann::json ack = {
        {"type", "ACK"},
        {"seq", seq},
        {"msg_id", msg_id},
        {"callsign", op_cfg_.callsign},
        {"timestamp_utc", nowUtcSeconds()}
    };
    sendDatagramTo(dst_ip, dst_port, ack.dump());
}

bool IpManetTransport::waitForAckUnlocked(uint32_t seq, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    std::vector<CommsMessage> scratch;
    while (std::chrono::steady_clock::now() < deadline) {
        if (acked_seqs_.count(seq) > 0) {
            return true;
        }
        const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        struct pollfd pfd {};
        pfd.fd = sock_fd_;
        pfd.events = POLLIN;
        const int rc = ::poll(&pfd, 1, static_cast<int>(std::max<int64_t>(1, rem)));
        if (rc > 0 && (pfd.revents & POLLIN)) {
            drainSocketUnlocked(scratch);
            if (acked_seqs_.count(seq) > 0) {
                return true;
            }
        }
    }
    return acked_seqs_.count(seq) > 0;
}

SendResult IpManetTransport::send(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);

    // Hard EMCON lockout at transport driver boundary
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
    const uint32_t seq = tx_seq_.fetch_add(1, std::memory_order_relaxed);
    const nlohmann::json data_obj = tx_msg.toJson();
    const uint32_t crc = computeJsonCrc(data_obj);

    const nlohmann::json envelope = {
        {"type", "MSG"},
        {"seq", seq},
        {"crc32", crc},
        {"ack_req", cfg_.require_ack},
        {"data", data_obj}
    };
    const std::string wire = envelope.dump();

    const int attempts = cfg_.require_ack ? std::max(1, cfg_.max_retries) : 1;
    bool sent_once = false;
    bool acked = false;

    for (int attempt = 0; attempt < attempts; ++attempt) {
        bool attempt_ok = false;

        if (!cfg_.multicast_group.empty() && cfg_.port > 0) {
            if (sendDatagramTo(cfg_.multicast_group, cfg_.port, wire)) {
                attempt_ok = true;
            }
        }
        for (const auto& peer_spec : cfg_.peers) {
            std::string host;
            uint16_t port = cfg_.port;
            if (splitHostPort(peer_spec, host, port, cfg_.port)) {
                if (sendDatagramTo(host, port, wire)) {
                    attempt_ok = true;
                }
            }
        }
        if (!attempt_ok && cfg_.enable_loopback && bound_port_ > 0) {
            attempt_ok = sendDatagramTo("127.0.0.1", bound_port_, wire);
        }

        if (!attempt_ok) {
            continue;
        }
        sent_once = true;

        if (!cfg_.require_ack) {
            break;
        }

        const int wait_ms = cfg_.ack_timeout_ms * (1 << attempt);
        if (waitForAckUnlocked(seq, wait_ms)) {
            acked = true;
            acked_seqs_.erase(seq);
            break;
        }
    }

    if (!sent_once) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "IP MANET UDP sendto failed"};
    }

    if (cfg_.require_ack && !acked) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "IP MANET selective ACK timeout after retries"};
    }

    ++metrics_.tx_count;
    metrics_.last_heartbeat_sec = nowUtcSeconds();
    return {true, acked ? DeliveryState::ACKED : DeliveryState::TX_SENT, ""};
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

    const nlohmann::json body = {
        {"callsign", op_cfg_.callsign},
        {"node_id", op_cfg_.tactical_unit},
        {"role", "OPERATOR"},
        {"ip", cfg_.bind_address},
        {"link_snr", metrics_.snr_db},
        {"emcon_level", emcon_ ? emcon_->levelString() : "EMCON_NORMAL"},
        {"timestamp_utc", nowUtcSeconds()}
    };
    const nlohmann::json beacon = {
        {"type", "BEACON"},
        {"crc32", computeJsonCrc(body)},
        {"data", body}
    };
    const std::string wire = beacon.dump();
    last_beacon_utc_ = nowUtcSeconds();

    bool ok = false;
    if (!cfg_.multicast_group.empty() && cfg_.port > 0) {
        ok = sendDatagramTo(cfg_.multicast_group, cfg_.port, wire) || ok;
    }
    for (const auto& peer_spec : cfg_.peers) {
        std::string host;
        uint16_t port = cfg_.port;
        if (splitHostPort(peer_spec, host, port, cfg_.port)) {
            ok = sendDatagramTo(host, port, wire) || ok;
        }
    }
    return ok;
}

void IpManetTransport::drainSocketUnlocked(std::vector<CommsMessage>& out) {
    if (sock_fd_ < 0) return;

    char buf[4096];
    for (int i = 0; i < 64; ++i) {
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

        char src_ip_buf[INET_ADDRSTRLEN] = {};
        ::inet_ntop(AF_INET, &src.sin_addr, src_ip_buf, sizeof(src_ip_buf));
        const std::string src_ip(src_ip_buf);
        const uint16_t src_port = ntohs(src.sin_port);

        try {
            const auto j = nlohmann::json::parse(buf, buf + n);
            const std::string kind = j.value("type", "MSG");

            if (kind == "ACK") {
                if (j.contains("seq") && j["seq"].is_number_unsigned()) {
                    acked_seqs_.insert(j["seq"].get<uint32_t>());
                }
                metrics_.last_heartbeat_sec = nowUtcSeconds();
                continue;
            }

            if (kind == "BEACON") {
                const auto& data = j.contains("data") ? j["data"] : j;
                if (j.contains("crc32") && j.contains("data")) {
                    if (computeJsonCrc(data) != j["crc32"].get<uint32_t>()) {
                        continue;  // Corrupted beacon
                    }
                }
                PeerInfo peer;
                peer.callsign = data.value("callsign", "MANET-NODE");
                peer.peer_id = peer.callsign + "@IP_MANET";
                peer.transport = TransportType::IP_MANET;
                peer.snr_db = data.value("link_snr", 15.0f);
                peer.rssi_dbm = -58;
                peer.hop_count = 0;
                peer.last_seen_utc = nowUtcSeconds();
                peer.status = data.value("emcon_level", "ONLINE");

                auto it = std::find_if(peers_.begin(), peers_.end(), [&](const PeerInfo& p) {
                    return p.peer_id == peer.peer_id;
                });
                if (it != peers_.end()) *it = peer;
                else peers_.push_back(peer);
                metrics_.last_heartbeat_sec = peer.last_seen_utc;
                continue;
            }

            const auto& data = j.contains("data") ? j["data"] : j;
            if (j.contains("crc32") && j.contains("data")) {
                if (computeJsonCrc(data) != j["crc32"].get<uint32_t>()) {
                    ++metrics_.tx_errors;
                    continue;  // CRC32 mismatch — drop corrupted datagram
                }
            }

            CommsMessage msg = CommsMessage::fromJson(data);
            msg.actual_transport = TransportType::IP_MANET;
            msg.is_inbound = true;
            msg.state = DeliveryState::RX_RECEIVED;
            if (msg.timestamp_utc == 0) msg.timestamp_utc = nowUtcSeconds();
            if (!msg.rx_snr_db.has_value()) msg.rx_snr_db = 14.5f;
            if (!msg.rx_rssi_dbm.has_value()) msg.rx_rssi_dbm = -60;

            if (j.value("ack_req", false) && j.contains("seq")) {
                sendAckUnlocked(j["seq"].get<uint32_t>(), msg.msg_id, src_ip, src_port);
            }

            ++metrics_.rx_count;
            metrics_.last_heartbeat_sec = nowUtcSeconds();
            out.push_back(std::move(msg));
        } catch (...) {
            // Ignore malformed UDP datagrams
        }
    }
}

std::vector<CommsMessage> IpManetTransport::poll() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CommsMessage> out;
    drainSocketUnlocked(out);

    // Emit periodic 10s discovery beacon when TX is allowed
    const int64_t now = nowUtcSeconds();
    if (cfg_.beacon_interval_sec > 0 &&
        metrics_.is_connected &&
        (now - last_beacon_utc_) >= cfg_.beacon_interval_sec &&
        (!emcon_ || emcon_->isTxAllowed())) {
        // Send beacon inline without re-locking mutex
        const nlohmann::json body = {
            {"callsign", op_cfg_.callsign},
            {"node_id", op_cfg_.tactical_unit},
            {"role", "OPERATOR"},
            {"ip", cfg_.bind_address},
            {"link_snr", metrics_.snr_db},
            {"emcon_level", emcon_ ? emcon_->levelString() : "EMCON_NORMAL"},
            {"timestamp_utc", now}
        };
        const nlohmann::json beacon = {
            {"type", "BEACON"},
            {"crc32", computeJsonCrc(body)},
            {"data", body}
        };
        if (!cfg_.multicast_group.empty() && cfg_.port > 0) {
            sendDatagramTo(cfg_.multicast_group, cfg_.port, beacon.dump());
        }
        last_beacon_utc_ = now;
    }

    return out;
}

ManetRadioTelemetry IpManetTransport::pollManagementTelemetry() const {
    std::lock_guard<std::mutex> lock(mutex_);
    ManetRadioTelemetry t;
    t.mgmt_ip = cfg_.mgmt_ip;
    t.rssi_dbm = metrics_.rssi_dbm;
    t.noise_floor_dbm = -95;
    t.snr_db = metrics_.snr_db;
    t.reachable = !cfg_.mgmt_ip.empty() && metrics_.is_connected;
    return t;
}

std::vector<PeerInfo> IpManetTransport::discoveredPeers() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return peers_;
}

uint16_t IpManetTransport::boundPort() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bound_port_;
}

LinkMetrics IpManetTransport::metrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return metrics_;
}

}  // namespace ordnance::comms
