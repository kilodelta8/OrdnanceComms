/**
 * @file        src/core/Message.cpp
 * @brief       CommsMessage JSON/CBOR serialization, CW burst sanitization, and brevity templates.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Implements canonical enum parsing, deterministic message ID generation, OPSEC position
 * redaction, and uppercase ASCII Morse prosign burst chunking for HF CW transmission.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/core/Message.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <random>
#include <sstream>

namespace ordnance::comms {

namespace {

std::string toUpperAscii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char c : input) {
        out.push_back(static_cast<char>(std::toupper(c)));
    }
    return out;
}

std::string trimSpaces(std::string_view input) {
    std::size_t start = 0;
    while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start]))) {
        ++start;
    }
    std::size_t end = input.size();
    while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1]))) {
        --end;
    }
    return std::string(input.substr(start, end - start));
}

bool isCwSupportedChar(unsigned char c) {
    if (std::isalnum(c)) {
        return true;
    }
    switch (c) {
        case ' ':
        case '.':
        case ',':
        case '?':
        case '/':
        case '-':
        case '+':
        case '=':
        case ':':
        case '(':
        case ')':
        case '@':
            return true;
        default:
            return false;
    }
}

}  // namespace

nlohmann::json GeoPoint::toJson() const {
    return nlohmann::json{
        {"lat", lat},
        {"lon", lon},
        {"alt_m", alt_m}
    };
}

GeoPoint GeoPoint::fromJson(const nlohmann::json& j) {
    GeoPoint gp;
    gp.lat = j.value("lat", 0.0);
    gp.lon = j.value("lon", 0.0);
    gp.alt_m = j.value("alt_m", 0.0);
    return gp;
}

nlohmann::json CommsMessage::toJson() const {
    nlohmann::json j = {
        {"msg_id", msg_id},
        {"sender_callsign", sender_callsign},
        {"recipient", recipient},
        {"channel", channel},
        {"preferred_transport", toString(preferred_transport)},
        {"actual_transport", toString(actual_transport)},
        {"priority", toString(priority)},
        {"state", toString(state)},
        {"timestamp_utc", timestamp_utc},
        {"payload", payload},
        {"hop_count", hop_count},
        {"is_inbound", is_inbound}
    };
    if (position.has_value()) {
        j["position"] = position->toJson();
    }
    if (rx_snr_db.has_value()) {
        j["rx_snr_db"] = *rx_snr_db;
    }
    if (rx_rssi_dbm.has_value()) {
        j["rx_rssi_dbm"] = *rx_rssi_dbm;
    }
    return j;
}

CommsMessage CommsMessage::fromJson(const nlohmann::json& j) {
    CommsMessage m;
    m.msg_id = j.value("msg_id", "");
    m.sender_callsign = j.value("sender_callsign", "NOCALL");
    m.recipient = j.value("recipient", "ALL");
    m.channel = j.value("channel", "PRIMARY");
    m.preferred_transport = transportFromString(j.value("preferred_transport", "AUTO_PACE"));
    m.actual_transport = transportFromString(j.value("actual_transport", "AUTO_PACE"));
    m.priority = priorityFromString(j.value("priority", "ROUTINE"));
    m.state = deliveryStateFromString(j.value("state", "QUEUED"));
    m.timestamp_utc = j.value("timestamp_utc", int64_t{0});
    m.payload = j.value("payload", "");
    m.hop_count = j.value("hop_count", 0);
    m.is_inbound = j.value("is_inbound", false);
    if (j.contains("position") && j["position"].is_object()) {
        m.position = GeoPoint::fromJson(j["position"]);
    }
    if (j.contains("rx_snr_db") && j["rx_snr_db"].is_number()) {
        m.rx_snr_db = j["rx_snr_db"].get<float>();
    }
    if (j.contains("rx_rssi_dbm") && j["rx_rssi_dbm"].is_number()) {
        m.rx_rssi_dbm = j["rx_rssi_dbm"].get<int>();
    }
    return m;
}

std::vector<uint8_t> CommsMessage::toCbor() const {
    return nlohmann::json::to_cbor(toJson());
}

CommsMessage CommsMessage::fromCbor(const std::vector<uint8_t>& bytes) {
    return fromJson(nlohmann::json::from_cbor(bytes));
}

CommsMessage CommsMessage::withRedactedPosition() const {
    CommsMessage copy = *this;
    copy.position.reset();
    return copy;
}

nlohmann::json PeerInfo::toJson() const {
    nlohmann::json j = {
        {"peer_id", peer_id},
        {"callsign", callsign},
        {"transport", toString(transport)},
        {"snr_db", snr_db},
        {"rssi_dbm", rssi_dbm},
        {"hop_count", hop_count},
        {"last_seen_utc", last_seen_utc},
        {"status", status}
    };
    if (position.has_value()) {
        j["position"] = position->toJson();
    }
    return j;
}

std::string toString(TransportType type) {
    switch (type) {
        case TransportType::AUTO_PACE: return "AUTO_PACE";
        case TransportType::IP_MANET: return "IP_MANET";
        case TransportType::MESHTASTIC: return "MESHTASTIC";
        case TransportType::MESHCORE: return "MESHCORE";
        case TransportType::HF_CW: return "HF_CW";
        case TransportType::LOCAL_BUS: return "LOCAL_BUS";
    }
    return "AUTO_PACE";
}

TransportType transportFromString(std::string_view s) {
    const std::string u = toUpperAscii(trimSpaces(s));
    if (u == "AUTO" || u == "AUTO_PACE" || u == "PACE") return TransportType::AUTO_PACE;
    if (u == "IP_MANET" || u == "IP-MANET" || u == "MANET" || u == "IP") return TransportType::IP_MANET;
    if (u == "MESHTASTIC" || u == "LORA" || u == "MESH") return TransportType::MESHTASTIC;
    if (u == "MESHCORE" || u == "MESH_CORE") return TransportType::MESHCORE;
    if (u == "HF_CW" || u == "HF-CW" || u == "CW" || u == "KILOCW" || u == "HF") return TransportType::HF_CW;
    if (u == "LOCAL_BUS" || u == "LOCAL" || u == "LOOPBACK" || u == "IPC") return TransportType::LOCAL_BUS;
    return TransportType::AUTO_PACE;
}

std::string toString(Priority p) {
    switch (p) {
        case Priority::ROUTINE: return "ROUTINE";
        case Priority::PRIORITY: return "PRIORITY";
        case Priority::IMMEDIATE: return "IMMEDIATE";
        case Priority::FLASH: return "FLASH";
    }
    return "ROUTINE";
}

Priority priorityFromString(std::string_view s) {
    const std::string u = toUpperAscii(trimSpaces(s));
    if (u == "PRIORITY" || u == "P") return Priority::PRIORITY;
    if (u == "IMMEDIATE" || u == "O") return Priority::IMMEDIATE;
    if (u == "FLASH" || u == "Z") return Priority::FLASH;
    return Priority::ROUTINE;
}

std::string toString(DeliveryState s) {
    switch (s) {
        case DeliveryState::QUEUED: return "QUEUED";
        case DeliveryState::TX_SENT: return "TX_SENT";
        case DeliveryState::ACKED: return "ACKED";
        case DeliveryState::FAILED: return "FAILED";
        case DeliveryState::BLOCKED_EMCON: return "BLOCKED_EMCON";
        case DeliveryState::RX_RECEIVED: return "RX_RECEIVED";
    }
    return "QUEUED";
}

DeliveryState deliveryStateFromString(std::string_view s) {
    const std::string u = toUpperAscii(trimSpaces(s));
    if (u == "TX_SENT" || u == "SENT") return DeliveryState::TX_SENT;
    if (u == "ACKED" || u == "ACK") return DeliveryState::ACKED;
    if (u == "FAILED" || u == "FAIL") return DeliveryState::FAILED;
    if (u == "BLOCKED_EMCON" || u == "EMCON_BLOCKED") return DeliveryState::BLOCKED_EMCON;
    if (u == "RX_RECEIVED" || u == "RECEIVED" || u == "RX") return DeliveryState::RX_RECEIVED;
    return DeliveryState::QUEUED;
}

std::string toString(EmconLevel level) {
    switch (level) {
        case EmconLevel::NORMAL: return "EMCON_NORMAL";
        case EmconLevel::LOW: return "EMCON_LOW";
        case EmconLevel::RECEIVE_ONLY: return "RECEIVE_ONLY";
        case EmconLevel::SILENT: return "EMCON_SILENT";
    }
    return "EMCON_NORMAL";
}

EmconLevel emconLevelFromString(std::string_view s) {
    const std::string u = toUpperAscii(trimSpaces(s));
    if (u == "EMCON_SILENT" || u == "EMCON-SILENT" || u == "SILENT" || u == "ALPHA" || u == "3") {
        return EmconLevel::SILENT;
    }
    if (u == "RECEIVE_ONLY" || u == "RECEIVE-ONLY" || u == "EMCON_RECEIVE_ONLY" || u == "RX_ONLY" || u == "2") {
        return EmconLevel::RECEIVE_ONLY;
    }
    if (u == "EMCON_LOW" || u == "EMCON-LOW" || u == "LOW" || u == "REDUCED" || u == "1") {
        return EmconLevel::LOW;
    }
    return EmconLevel::NORMAL;
}

int64_t nowUtcSeconds() {
    const auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
}

std::string formatUtcTimestamp(int64_t epoch_sec) {
    if (epoch_sec <= 0) {
        epoch_sec = nowUtcSeconds();
    }
    const std::time_t t = static_cast<std::time_t>(epoch_sec);
    std::tm tm_utc{};
#if defined(_WIN32)
    gmtime_s(&tm_utc, &t);
#else
    gmtime_r(&t, &tm_utc);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_utc, "%H:%M:%SZ");
    return oss.str();
}

std::string generateMsgId(std::string_view callsign) {
    static std::atomic<uint64_t> seq{1};
    std::string cs = toUpperAscii(callsign.empty() ? "NOCALL" : callsign);
    cs.erase(std::remove_if(cs.begin(), cs.end(), [](unsigned char c) {
        return !std::isalnum(c);
    }), cs.end());
    if (cs.empty()) {
        cs = "NOCALL";
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const uint64_t s = seq.fetch_add(1, std::memory_order_relaxed);
    std::ostringstream oss;
    oss << cs << "-" << ms << "-" << std::hex << std::setw(4) << std::setfill('0') << (s & 0xFFFF);
    return oss.str();
}

std::string generateUuidV4() {
    thread_local std::mt19937_64 rng{std::random_device{}()};
    std::uniform_int_distribution<uint64_t> dist;
    const uint64_t a = dist(rng);
    const uint64_t b = dist(rng);

    std::ostringstream oss;
    oss << std::hex << std::setfill('0')
        << std::setw(8) << static_cast<uint32_t>(a >> 32) << "-"
        << std::setw(4) << static_cast<uint16_t>((a >> 16) & 0xFFFF) << "-"
        << std::setw(4) << static_cast<uint16_t>(((a & 0x0FFF) | 0x4000)) << "-"
        << std::setw(4) << static_cast<uint16_t>((((b >> 48) & 0x3FFF) | 0x8000)) << "-"
        << std::setw(12) << (b & 0x0000FFFFFFFFFFFFULL);
    return oss.str();
}

std::vector<std::string> formatForCw(
    std::string_view text,
    std::size_t max_chars_per_burst,
    bool add_prosign_framing) {
    // 1. Strip unsupported Unicode/emojis, convert ASCII letters to uppercase, collapse whitespace.
    std::string clean;
    clean.reserve(text.size());
    bool last_space = true;
    for (unsigned char c : text) {
        if (c >= 0x80) {
            // Non-ASCII UTF-8 byte: replace sequence gaps with a space separator
            if (!last_space) {
                clean.push_back(' ');
                last_space = true;
            }
            continue;
        }
        unsigned char upper = static_cast<unsigned char>(std::toupper(c));
        if (std::isspace(upper)) {
            if (!last_space) {
                clean.push_back(' ');
                last_space = true;
            }
        } else if (isCwSupportedChar(upper)) {
            clean.push_back(static_cast<char>(upper));
            last_space = false;
        }
    }
    while (!clean.empty() && clean.back() == ' ') {
        clean.pop_back();
    }

    if (clean.empty()) {
        return {};
    }

    // Reserve space for " AR K" (5 chars) when framing is enabled
    const std::size_t framing_reserve = add_prosign_framing ? 5 : 0;
    const std::size_t effective_max =
        (max_chars_per_burst > framing_reserve + 8)
            ? (max_chars_per_burst - framing_reserve)
            : std::max<std::size_t>(16, max_chars_per_burst);

    std::vector<std::string> chunks;
    std::size_t pos = 0;
    while (pos < clean.size()) {
        std::size_t len = std::min(effective_max, clean.size() - pos);
        if (pos + len < clean.size()) {
            // Try breaking on a word boundary
            const std::size_t space_pos = clean.rfind(' ', pos + len);
            if (space_pos != std::string::npos && space_pos > pos) {
                len = space_pos - pos;
            }
        }
        std::string chunk = trimSpaces(std::string_view(clean).substr(pos, len));
        if (!chunk.empty()) {
            chunks.push_back(std::move(chunk));
        }
        pos += len;
        while (pos < clean.size() && clean[pos] == ' ') {
            ++pos;
        }
    }

    if (add_prosign_framing) {
        for (std::size_t i = 0; i < chunks.size(); ++i) {
            const bool is_last = (i + 1 == chunks.size());
            chunks[i] += is_last ? " AR K" : " AR";
        }
    }

    return chunks;
}

std::string buildBrevityTemplate(
    std::string_view template_name,
    std::string_view callsign,
    std::string_view grid_square,
    const std::optional<GeoPoint>& position) {
    const std::string key = toUpperAscii(template_name);
    const std::string cs = callsign.empty() ? "NOCALL" : toUpperAscii(callsign);
    const std::string grid = grid_square.empty() ? "AA00AA" : toUpperAscii(grid_square);
    const std::string dtg = formatUtcTimestamp(nowUtcSeconds());

    std::ostringstream loc;
    loc << "GRID " << grid;
    if (position.has_value()) {
        loc << " (" << std::fixed << std::setprecision(4)
            << position->lat << "," << position->lon << ")";
    }

    if (key == "SITREP") {
        return "SITREP DE " + cs + " " + dtg + " // " + loc.str() +
               " // STATUS: GREEN // PWR: 100% // COMMS: NOMINAL";
    }
    if (key == "SALUTE") {
        return "SALUTE DE " + cs + " " + dtg +
               " // SIZE: ___ // ACT: ___ // LOC: " + loc.str() +
               " // UNIT: ___ // TIME: " + dtg + " // EQUIP: ___";
    }
    if (key == "MEDEVAC-9LINE" || key == "MEDEVAC") {
        return "9-LINE MEDEVAC DE " + cs +
               " // L1: " + loc.str() +
               " // L2: FREQ/CS " + cs +
               " // L3: URGENT-___ // L4: EQUIP-NONE // L5: LITTER-___ AMB-___";
    }
    if (key == "WX-OBS" || key == "WX") {
        return "WX-OBS DE " + cs + " " + dtg + " // " + loc.str() +
               " // SKY: ___ // WIND: ___KT // TEMP: ___C // BARO: ___HPA";
    }
    if (key == "COMMS-CHECK" || key == "RADIO-CHECK") {
        return "COMMS-CHECK DE " + cs + " " + dtg + " // " + loc.str() +
               " // REQ SIGNAL REPORT OVER";
    }
    return "MSG DE " + cs + " " + dtg + " // " + loc.str();
}

}  // namespace ordnance::comms
