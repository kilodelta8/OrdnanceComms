/**
 * @file        src/transports/MeshtasticTransport.cpp
 * @brief       Meshtastic serial streaming protocol (0x94 0xC3) and Protobuf-lite driver implementation.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Encodes and decodes Meshtastic Protobuf-lite ToRadio/FromRadio frames over PosixSerialPort
 * without requiring libprotobuf. Supports direct USB radio operation, automatic USB bridge
 * discovery, NodeInfo telemetry extraction, and OrdnanceMesh ZMQ bridge mode.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/transports/MeshtasticTransport.hpp"

#include <algorithm>
#include <cstring>

namespace ordnance::comms {

namespace {

constexpr uint8_t kMeshtasticSync0 = 0x94;
constexpr uint8_t kMeshtasticSync1 = 0xC3;
constexpr std::size_t kMeshtasticMaxFrame = 512;
constexpr std::size_t kMeshtasticMtu = 233;

// Minimal Protobuf wire helpers (varint, fixed32/float, length-delimited)
void pbWriteVarint(std::vector<uint8_t>& out, uint64_t value) {
    while (value >= 0x80) {
        out.push_back(static_cast<uint8_t>((value & 0x7F) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<uint8_t>(value));
}

void pbWriteTag(std::vector<uint8_t>& out, uint32_t field_num, uint32_t wire_type) {
    pbWriteVarint(out, (static_cast<uint64_t>(field_num) << 3) | (wire_type & 0x07));
}

void pbWriteBytes(std::vector<uint8_t>& out, uint32_t field_num, const uint8_t* data, std::size_t len) {
    pbWriteTag(out, field_num, 2);
    pbWriteVarint(out, len);
    out.insert(out.end(), data, data + len);
}

void pbWriteString(std::vector<uint8_t>& out, uint32_t field_num, const std::string& s) {
    pbWriteBytes(out, field_num, reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

void pbWriteFixed32(std::vector<uint8_t>& out, uint32_t field_num, uint32_t v) {
    pbWriteTag(out, field_num, 5);
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

void pbWriteFloat(std::vector<uint8_t>& out, uint32_t field_num, float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    pbWriteFixed32(out, field_num, bits);
}

bool pbReadVarint(const uint8_t* data, std::size_t len, std::size_t& off, uint64_t& val) {
    val = 0;
    int shift = 0;
    while (off < len && shift < 64) {
        const uint8_t b = data[off++];
        val |= static_cast<uint64_t>(b & 0x7F) << shift;
        if ((b & 0x80) == 0) return true;
        shift += 7;
    }
    return false;
}

bool pbSkipField(const uint8_t* data, std::size_t len, std::size_t& off, uint32_t wire_type) {
    uint64_t v = 0;
    switch (wire_type) {
        case 0: return pbReadVarint(data, len, off, v);
        case 1: if (off + 8 > len) return false; off += 8; return true;
        case 2:
            if (!pbReadVarint(data, len, off, v) || off + v > len) return false;
            off += static_cast<std::size_t>(v);
            return true;
        case 5: if (off + 4 > len) return false; off += 4; return true;
        default: return false;
    }
}

uint32_t readFixed32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

MeshtasticTransport::MeshtasticTransport(std::shared_ptr<OrdnancedClient> ipc)
    : ipc_(std::move(ipc)) {}

MeshtasticTransport::~MeshtasticTransport() {
    shutdown();
}

std::vector<uint8_t> MeshtasticTransport::wrapSerialFrame(const std::vector<uint8_t>& protobuf_payload) {
    const std::size_t len = std::min(protobuf_payload.size(), kMeshtasticMaxFrame);
    std::vector<uint8_t> frame;
    frame.reserve(4 + len);
    frame.push_back(kMeshtasticSync0);
    frame.push_back(kMeshtasticSync1);
    frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
    frame.push_back(static_cast<uint8_t>(len & 0xFF));
    frame.insert(frame.end(), protobuf_payload.begin(), protobuf_payload.begin() + static_cast<std::ptrdiff_t>(len));
    return frame;
}

std::vector<uint8_t> MeshtasticTransport::encodeToRadioText(
    const CommsMessage& msg,
    uint32_t channel_index) {
    // Meshtastic Data message: field 1 = portnum (TEXT_MESSAGE_APP = 1), field 2 = payload
    std::vector<uint8_t> data_msg;
    pbWriteTag(data_msg, 1, 0);
    pbWriteVarint(data_msg, 1);  // TEXT_MESSAGE_APP
    pbWriteString(data_msg, 2, msg.payload.substr(0, kMeshtasticMtu));

    // MeshPacket: field 2 = to (broadcast 0xFFFFFFFF), field 3 = channel, field 4 = decoded Data
    std::vector<uint8_t> packet;
    pbWriteFixed32(packet, 2, 0xFFFFFFFFU);
    if (channel_index > 0) {
        pbWriteTag(packet, 3, 0);
        pbWriteVarint(packet, channel_index);
    }
    pbWriteBytes(packet, 4, data_msg.data(), data_msg.size());

    // ToRadio: field 1 = packet (MeshPacket)
    std::vector<uint8_t> to_radio;
    pbWriteBytes(to_radio, 1, packet.data(), packet.size());
    return to_radio;
}

std::vector<uint8_t> MeshtasticTransport::encodeFromRadioPacket(
    const CommsMessage& msg,
    float snr_db,
    int rssi_dbm,
    uint32_t hop_limit) {
    // Data: field 1 = portnum(1), field 2 = payload, field 9 = sender hint via JSON/text
    std::vector<uint8_t> data_msg;
    pbWriteTag(data_msg, 1, 0);
    pbWriteVarint(data_msg, 1);
    pbWriteString(data_msg, 2, msg.payload);

    // MeshPacket: field 1 = from(fixed32), field 2 = to(fixed32), field 4 = decoded(Data),
    //             field 8 = rx_snr(float), field 9 = hop_limit(varint), field 12 = rx_rssi(varint)
    std::vector<uint8_t> packet;
    pbWriteFixed32(packet, 1, 0xA1B2C3D4U);
    pbWriteFixed32(packet, 2, 0xFFFFFFFFU);
    pbWriteBytes(packet, 4, data_msg.data(), data_msg.size());
    pbWriteFloat(packet, 8, snr_db);
    pbWriteTag(packet, 9, 0);
    pbWriteVarint(packet, hop_limit);
    pbWriteTag(packet, 12, 0);
    pbWriteVarint(packet, static_cast<uint64_t>(static_cast<int64_t>(rssi_dbm)));

    // FromRadio: field 2 = packet (MeshPacket)
    std::vector<uint8_t> from_radio;
    pbWriteBytes(from_radio, 2, packet.data(), packet.size());
    return from_radio;
}

std::vector<uint8_t> MeshtasticTransport::encodeFromRadioNodeInfo(
    uint32_t node_num,
    const std::string& short_name,
    const std::string& long_name,
    float snr_db,
    int battery_pct) {
    // User: field 2 = long_name, field 3 = short_name
    std::vector<uint8_t> user;
    pbWriteString(user, 2, long_name);
    pbWriteString(user, 3, short_name);

    // DeviceMetrics: field 1 = battery_level
    std::vector<uint8_t> dev_metrics;
    pbWriteTag(dev_metrics, 1, 0);
    pbWriteVarint(dev_metrics, static_cast<uint64_t>(std::clamp(battery_pct, 0, 100)));

    // NodeInfo: field 1 = num, field 2 = user, field 4 = snr(float), field 7 = device_metrics
    std::vector<uint8_t> node_info;
    pbWriteTag(node_info, 1, 0);
    pbWriteVarint(node_info, node_num);
    pbWriteBytes(node_info, 2, user.data(), user.size());
    pbWriteFloat(node_info, 4, snr_db);
    pbWriteBytes(node_info, 7, dev_metrics.data(), dev_metrics.size());

    // FromRadio: field 4 = node_info
    std::vector<uint8_t> from_radio;
    pbWriteBytes(from_radio, 4, node_info.data(), node_info.size());
    return from_radio;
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

    std::string target_dev = cfg_.serial_device;
    if (target_dev == "auto") {
        const auto ports = SerialEnumerator::scanPorts();
        if (!ports.empty()) {
            target_dev = ports.front().device_path;
        }
    }

    // Direct serial mode (USB LoRa node or virtual PTY)
    if (!target_dev.empty() && target_dev != "auto" && serial_.open(target_dev, cfg_.baud_rate)) {
        metrics_.is_connected = true;
        metrics_.snr_db = 8.5f;
        metrics_.rssi_dbm = -78;
        metrics_.last_heartbeat_sec = nowUtcSeconds();
        metrics_.status_detail = "SERIAL:" + target_dev;
        return true;
    }

    // Daemon bridge mode via OrdnanceMesh ZeroMQ topics (prevents serial contention)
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
    serial_.close();
    metrics_.is_connected = false;
    metrics_.status_detail = "SHUTDOWN";
}

SendResult MeshtasticTransport::send(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);

    // Hard EMCON lockout at transport driver boundary
    if (emcon_ && !emcon_->isTxAllowed()) {
        ++metrics_.emcon_blocked_count;
        return {false, DeliveryState::BLOCKED_EMCON, "Meshtastic TX hard-blocked by EMCON"};
    }

    if (!cfg_.enabled || !metrics_.is_connected) {
        ++metrics_.tx_errors;
        return {false, DeliveryState::FAILED, "Meshtastic link offline"};
    }

    CommsMessage tx_msg = msg;
    tx_msg.actual_transport = TransportType::MESHTASTIC;
    if (tx_msg.payload.size() > kMeshtasticMtu) {
        tx_msg.payload = tx_msg.payload.substr(0, kMeshtasticMtu);
    }

    if (serial_.isOpen()) {
        const auto pb = encodeToRadioText(tx_msg, static_cast<uint32_t>(std::max(0, cfg_.channel_index)));
        const auto frame = wrapSerialFrame(pb);
        if (serial_.writeAll(frame.data(), frame.size(), 250) != static_cast<ssize_t>(frame.size())) {
            ++metrics_.tx_errors;
            return {false, DeliveryState::FAILED, "Meshtastic serial write failed: " + serial_.lastError()};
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

void MeshtasticTransport::parseFromRadioFrame(
    const std::vector<uint8_t>& payload,
    std::vector<CommsMessage>& out) {
    const uint8_t* data = payload.data();
    const std::size_t len = payload.size();
    std::size_t off = 0;

    while (off < len) {
        uint64_t tag = 0;
        if (!pbReadVarint(data, len, off, tag)) break;
        const uint32_t field_num = static_cast<uint32_t>(tag >> 3);
        const uint32_t wire_type = static_cast<uint32_t>(tag & 0x07);

        if (field_num == 2 && wire_type == 2) {
            // FromRadio.packet (MeshPacket)
            uint64_t pkt_len = 0;
            if (!pbReadVarint(data, len, off, pkt_len) || off + pkt_len > len) break;
            const uint8_t* pkt = data + off;
            const std::size_t plen = static_cast<std::size_t>(pkt_len);
            off += plen;

            std::size_t poff = 0;
            uint32_t from_node = 0;
            float rx_snr = 0.0f;
            int rx_rssi = -85;
            int hop_limit = 0;
            std::string text_payload;

            while (poff < plen) {
                uint64_t ptag = 0;
                if (!pbReadVarint(pkt, plen, poff, ptag)) break;
                const uint32_t pf = static_cast<uint32_t>(ptag >> 3);
                const uint32_t pw = static_cast<uint32_t>(ptag & 0x07);

                if (pf == 1 && pw == 5 && poff + 4 <= plen) {
                    from_node = readFixed32LE(pkt + poff);
                    poff += 4;
                } else if (pf == 8 && pw == 5 && poff + 4 <= plen) {
                    const uint32_t bits = readFixed32LE(pkt + poff);
                    std::memcpy(&rx_snr, &bits, sizeof(rx_snr));
                    poff += 4;
                } else if (pf == 9 && pw == 0) {
                    uint64_t v = 0;
                    if (!pbReadVarint(pkt, plen, poff, v)) break;
                    hop_limit = static_cast<int>(v);
                } else if (pf == 12 && pw == 0) {
                    uint64_t v = 0;
                    if (!pbReadVarint(pkt, plen, poff, v)) break;
                    rx_rssi = static_cast<int>(static_cast<int64_t>(v));
                } else if (pf == 4 && pw == 2) {
                    // MeshPacket.decoded (Data)
                    uint64_t dlen = 0;
                    if (!pbReadVarint(pkt, plen, poff, dlen) || poff + dlen > plen) break;
                    const uint8_t* dptr = pkt + poff;
                    std::size_t doff = 0;
                    poff += static_cast<std::size_t>(dlen);

                    while (doff < dlen) {
                        uint64_t dtag = 0;
                        if (!pbReadVarint(dptr, static_cast<std::size_t>(dlen), doff, dtag)) break;
                        const uint32_t df = static_cast<uint32_t>(dtag >> 3);
                        const uint32_t dw = static_cast<uint32_t>(dtag & 0x07);
                        if (df == 2 && dw == 2) {
                            uint64_t slen = 0;
                            if (!pbReadVarint(dptr, static_cast<std::size_t>(dlen), doff, slen) ||
                                doff + slen > dlen) break;
                            text_payload.assign(reinterpret_cast<const char*>(dptr + doff), static_cast<std::size_t>(slen));
                            doff += static_cast<std::size_t>(slen);
                        } else {
                            if (!pbSkipField(dptr, static_cast<std::size_t>(dlen), doff, dw)) break;
                        }
                    }
                } else {
                    if (!pbSkipField(pkt, plen, poff, pw)) break;
                }
            }

            if (!text_payload.empty()) {
                CommsMessage msg;
                char node_hex[16];
                std::snprintf(node_hex, sizeof(node_hex), "!%08x", from_node);
                msg.sender_callsign = (from_node != 0) ? std::string(node_hex) : "MESH-NODE";
                msg.msg_id = generateMsgId(msg.sender_callsign);
                msg.recipient = "ALL";
                msg.channel = "PRIMARY";
                msg.preferred_transport = TransportType::MESHTASTIC;
                msg.actual_transport = TransportType::MESHTASTIC;
                msg.state = DeliveryState::RX_RECEIVED;
                msg.timestamp_utc = nowUtcSeconds();
                msg.payload = std::move(text_payload);
                msg.rx_snr_db = rx_snr;
                msg.rx_rssi_dbm = rx_rssi;
                msg.hop_count = hop_limit;
                msg.is_inbound = true;

                metrics_.snr_db = rx_snr;
                metrics_.rssi_dbm = rx_rssi;
                metrics_.last_heartbeat_sec = msg.timestamp_utc;
                ++metrics_.rx_count;
                out.push_back(std::move(msg));
            }
        } else if (field_num == 4 && wire_type == 2) {
            // FromRadio.node_info (NodeInfo)
            uint64_t nlen = 0;
            if (!pbReadVarint(data, len, off, nlen) || off + nlen > len) break;
            const uint8_t* nptr = data + off;
            const std::size_t node_len = static_cast<std::size_t>(nlen);
            off += node_len;

            uint32_t node_num = 0;
            float snr = 0.0f;
            std::string short_name;
            std::string long_name;
            int batt = 100;

            std::size_t noff = 0;
            while (noff < node_len) {
                uint64_t ntag = 0;
                if (!pbReadVarint(nptr, node_len, noff, ntag)) break;
                const uint32_t nf = static_cast<uint32_t>(ntag >> 3);
                const uint32_t nw = static_cast<uint32_t>(ntag & 0x07);

                if (nf == 1 && nw == 0) {
                    uint64_t v = 0;
                    if (!pbReadVarint(nptr, node_len, noff, v)) break;
                    node_num = static_cast<uint32_t>(v);
                } else if (nf == 4 && nw == 5 && noff + 4 <= node_len) {
                    const uint32_t bits = readFixed32LE(nptr + noff);
                    std::memcpy(&snr, &bits, sizeof(snr));
                    noff += 4;
                } else if (nf == 2 && nw == 2) {
                    uint64_t ulen = 0;
                    if (!pbReadVarint(nptr, node_len, noff, ulen) || noff + ulen > node_len) break;
                    const uint8_t* uptr = nptr + noff;
                    std::size_t uoff = 0;
                    noff += static_cast<std::size_t>(ulen);
                    while (uoff < ulen) {
                        uint64_t utag = 0;
                        if (!pbReadVarint(uptr, static_cast<std::size_t>(ulen), uoff, utag)) break;
                        const uint32_t uf = static_cast<uint32_t>(utag >> 3);
                        const uint32_t uw = static_cast<uint32_t>(utag & 0x07);
                        if ((uf == 2 || uf == 3) && uw == 2) {
                            uint64_t sl = 0;
                            if (!pbReadVarint(uptr, static_cast<std::size_t>(ulen), uoff, sl) ||
                                uoff + sl > ulen) break;
                            std::string s(reinterpret_cast<const char*>(uptr + uoff), static_cast<std::size_t>(sl));
                            uoff += static_cast<std::size_t>(sl);
                            if (uf == 2) long_name = std::move(s);
                            else short_name = std::move(s);
                        } else {
                            if (!pbSkipField(uptr, static_cast<std::size_t>(ulen), uoff, uw)) break;
                        }
                    }
                } else if (nf == 7 && nw == 2) {
                    uint64_t mlen = 0;
                    if (!pbReadVarint(nptr, node_len, noff, mlen) || noff + mlen > node_len) break;
                    const uint8_t* mptr = nptr + noff;
                    std::size_t moff = 0;
                    noff += static_cast<std::size_t>(mlen);
                    while (moff < mlen) {
                        uint64_t mtag = 0;
                        if (!pbReadVarint(mptr, static_cast<std::size_t>(mlen), moff, mtag)) break;
                        const uint32_t mf = static_cast<uint32_t>(mtag >> 3);
                        const uint32_t mw = static_cast<uint32_t>(mtag & 0x07);
                        if (mf == 1 && mw == 0) {
                            uint64_t b = 0;
                            if (!pbReadVarint(mptr, static_cast<std::size_t>(mlen), moff, b)) break;
                            batt = static_cast<int>(b);
                        } else {
                            if (!pbSkipField(mptr, static_cast<std::size_t>(mlen), moff, mw)) break;
                        }
                    }
                } else {
                    if (!pbSkipField(nptr, node_len, noff, nw)) break;
                }
            }

            PeerInfo peer;
            char id_buf[24];
            std::snprintf(id_buf, sizeof(id_buf), "!%08x@MESHTASTIC", node_num);
            peer.peer_id = id_buf;
            peer.callsign = !short_name.empty() ? short_name : (!long_name.empty() ? long_name : id_buf);
            peer.transport = TransportType::MESHTASTIC;
            peer.snr_db = snr;
            peer.rssi_dbm = -80;
            peer.last_seen_utc = nowUtcSeconds();
            peer.status = "BAT:" + std::to_string(batt) + "%";

            auto it = std::find_if(peers_.begin(), peers_.end(), [&](const PeerInfo& p) {
                return p.peer_id == peer.peer_id;
            });
            if (it != peers_.end()) *it = peer;
            else peers_.push_back(peer);
            metrics_.last_heartbeat_sec = peer.last_seen_utc;
        } else {
            if (!pbSkipField(data, len, off, wire_type)) break;
        }
    }
}

void MeshtasticTransport::readSerialFrames(std::vector<CommsMessage>& out) {
    if (!serial_.isOpen()) {
        if (!cfg_.serial_device.empty() && cfg_.serial_device != "auto" && !cfg_.use_ordnance_mesh_bridge) {
            if (serial_.attemptReconnect()) {
                metrics_.is_connected = true;
                metrics_.status_detail = "SERIAL:" + serial_.devicePath();
            }
        }
        return;
    }

    uint8_t buf[512];
    const ssize_t n = serial_.readAvailable(buf, sizeof(buf), 0);
    if (n < 0) {
        metrics_.is_connected = false;
        metrics_.status_detail = "DISCONNECTED(RECONNECTING)";
        return;
    }
    if (n > 0) {
        rx_buffer_.insert(rx_buffer_.end(), buf, buf + n);
    }

    while (rx_buffer_.size() >= 4) {
        if (rx_buffer_[0] != kMeshtasticSync0 || rx_buffer_[1] != kMeshtasticSync1) {
            rx_buffer_.erase(rx_buffer_.begin());
            continue;
        }
        const std::size_t len = (static_cast<std::size_t>(rx_buffer_[2]) << 8) | rx_buffer_[3];
        if (len > kMeshtasticMaxFrame) {
            rx_buffer_.erase(rx_buffer_.begin(), rx_buffer_.begin() + 2);
            continue;
        }
        if (rx_buffer_.size() < 4 + len) {
            break;
        }
        std::vector<uint8_t> payload(
            rx_buffer_.begin() + 4,
            rx_buffer_.begin() + 4 + static_cast<std::ptrdiff_t>(len));
        rx_buffer_.erase(rx_buffer_.begin(), rx_buffer_.begin() + 4 + static_cast<std::ptrdiff_t>(len));

        parseFromRadioFrame(payload, out);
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

std::vector<PeerInfo> MeshtasticTransport::discoveredPeers() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return peers_;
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
