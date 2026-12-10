/**
 * @file        src/protocol/BrevityCodec.cpp
 * @brief       Compact binary (<=180B) and HF CW (<=120c) tactical brevity codec implementation.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Serializes and deserializes OrdnanceComms binary wire frames ("OC" v1 + CRC-16-CCITT)
 * with fixed-point int32_t coordinates (deg * 1e7), OPSEC redaction enforcement, and
 * prosign-framed uppercase Morse CW brevity generation for KiloCW HF transmissions.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/protocol/BrevityCodec.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace ordnance::comms {

namespace {

void pushU16BE(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

void pushU32BE(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

void pushI32BE(std::vector<uint8_t>& buf, int32_t v) {
    pushU32BE(buf, static_cast<uint32_t>(v));
}

bool readU16BE(const std::vector<uint8_t>& buf, std::size_t& off, uint16_t& out) {
    if (off + 2 > buf.size()) return false;
    out = static_cast<uint16_t>((static_cast<uint16_t>(buf[off]) << 8) | buf[off + 1]);
    off += 2;
    return true;
}

bool readU32BE(const std::vector<uint8_t>& buf, std::size_t& off, uint32_t& out) {
    if (off + 4 > buf.size()) return false;
    out = (static_cast<uint32_t>(buf[off]) << 24) |
          (static_cast<uint32_t>(buf[off + 1]) << 16) |
          (static_cast<uint32_t>(buf[off + 2]) << 8) |
          static_cast<uint32_t>(buf[off + 3]);
    off += 4;
    return true;
}

bool readI32BE(const std::vector<uint8_t>& buf, std::size_t& off, int32_t& out) {
    uint32_t raw = 0;
    if (!readU32BE(buf, off, raw)) return false;
    out = static_cast<int32_t>(raw);
    return true;
}

void pushBoundedString(std::vector<uint8_t>& buf, const std::string& s, std::size_t max_len, std::size_t payload_cap) {
    const std::size_t avail = (payload_cap > buf.size() + 1) ? (payload_cap - buf.size() - 1) : 0;
    const std::size_t n = std::min({s.size(), max_len, avail, std::size_t{255}});
    buf.push_back(static_cast<uint8_t>(n));
    buf.insert(buf.end(), s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n));
}

bool readBoundedString(const std::vector<uint8_t>& buf, std::size_t& off, std::size_t limit, std::string& out) {
    if (off >= limit) return false;
    const std::size_t n = buf[off++];
    if (off + n > limit) return false;
    out.assign(reinterpret_cast<const char*>(buf.data() + off), n);
    off += n;
    return true;
}

std::string sanitizeCwToken(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    bool last_space = true;
    for (unsigned char c : in) {
        if (c >= 0x80) continue;
        unsigned char u = static_cast<unsigned char>(std::toupper(c));
        if (std::isalnum(u) || u == '-' || u == '/') {
            out.push_back(static_cast<char>(u));
            last_space = false;
        } else if (std::isspace(u)) {
            if (!last_space) {
                out.push_back(' ');
                last_space = true;
            }
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string formatHhmmZ(uint32_t epoch_sec) {
    const std::time_t t = static_cast<std::time_t>(epoch_sec > 0 ? epoch_sec : nowUtcSeconds());
    std::tm tm_utc{};
#if defined(_WIN32)
    gmtime_s(&tm_utc, &t);
#else
    gmtime_r(&t, &tm_utc);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_utc, "%H%MZ");
    return oss.str();
}

}  // namespace

uint16_t BrevityCodec::crc16Ccitt(const uint8_t* data, std::size_t len) {
    uint16_t crc = 0xFFFF;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int b = 0; b < 8; ++b) {
            if (crc & 0x8000) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021);
            } else {
                crc = static_cast<uint16_t>(crc << 1);
            }
        }
    }
    return crc;
}

uint32_t BrevityCodec::crc32(const uint8_t* data, std::size_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = -(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

std::vector<uint8_t> BrevityCodec::encodeBinary(const BrevityReport& report, bool force_opsec_redact) {
    const bool redact = force_opsec_redact || report.opsec_redacted;
    const bool has_pos = !redact && report.position.has_value();

    uint8_t flags = 0;
    if (redact) flags |= kFlagOpsecRedacted;
    if (has_pos) flags |= kFlagHasPosition;

    const uint32_t ts = (report.timestamp_utc > 0)
                            ? report.timestamp_utc
                            : static_cast<uint32_t>(nowUtcSeconds());

    // Reserve 2 bytes at end for CRC-16-CCITT so total frame <= 180 bytes.
    const std::size_t payload_cap = kBrevityMaxBinaryBytes - 2;

    std::vector<uint8_t> frame;
    frame.reserve(kBrevityMaxBinaryBytes);

    // 10-byte fixed header: Magic(2) + Version(1) + MsgType(1) + Priority(1) + Flags(1) + Timestamp(4)
    frame.push_back(kBrevityMagic0);
    frame.push_back(kBrevityMagic1);
    frame.push_back(kBrevityVersion);
    frame.push_back(static_cast<uint8_t>(report.type));
    frame.push_back(static_cast<uint8_t>(report.priority));
    frame.push_back(flags);
    pushU32BE(frame, ts);

    // Common packed body: fixed-point lat/lon (8B, zeroed when redacted), callsign, grid
    const int32_t lat_e7 = has_pos ? static_cast<int32_t>(std::llround(report.position->lat * 1e7)) : 0;
    const int32_t lon_e7 = has_pos ? static_cast<int32_t>(std::llround(report.position->lon * 1e7)) : 0;
    pushI32BE(frame, lat_e7);
    pushI32BE(frame, lon_e7);

    pushBoundedString(frame, report.callsign, 16, payload_cap);
    pushBoundedString(frame, redact ? "REDACTED" : report.grid_square, 10, payload_cap);

    // Type-specific compact fields
    switch (report.type) {
        case BrevityType::SITREP:
            frame.push_back(static_cast<uint8_t>(report.status));
            pushU16BE(frame, report.personnel_count);
            frame.push_back(std::min<uint8_t>(100, report.fuel_pct));
            frame.push_back(std::min<uint8_t>(100, report.water_pct));
            frame.push_back(std::min<uint8_t>(100, report.battery_pct));
            pushBoundedString(frame, report.comms_status, 24, payload_cap);
            pushBoundedString(frame, report.notes, 80, payload_cap);
            break;

        case BrevityType::SALUTE:
            pushBoundedString(frame, report.salute_size, 16, payload_cap);
            pushBoundedString(frame, report.salute_activity, 24, payload_cap);
            pushBoundedString(frame, report.salute_unit, 20, payload_cap);
            pushBoundedString(frame, report.salute_equip, 24, payload_cap);
            pushBoundedString(frame, report.notes, 48, payload_cap);
            break;

        case BrevityType::MEDEVAC9:
            pushBoundedString(frame, report.medevac_urgency, 16, payload_cap);
            pushBoundedString(frame, report.medevac_equip, 20, payload_cap);
            pushBoundedString(frame, report.medevac_patients, 20, payload_cap);
            pushBoundedString(frame, report.notes, 64, payload_cap);
            break;

        case BrevityType::WXOBS:
            pushU16BE(frame, static_cast<uint16_t>(report.wx_temp_c));
            pushU16BE(frame, report.wx_baro_hpa);
            pushU16BE(frame, report.wx_wind_deg);
            frame.push_back(report.wx_wind_kt);
            pushBoundedString(frame, report.wx_sky, 12, payload_cap);
            pushBoundedString(frame, report.notes, 64, payload_cap);
            break;

        case BrevityType::COMMSCHK:
            frame.push_back(static_cast<uint8_t>(report.status));
            pushBoundedString(frame, report.comms_status, 24, payload_cap);
            pushBoundedString(frame, report.notes, 80, payload_cap);
            break;

        case BrevityType::BEACON:
            frame.push_back(static_cast<uint8_t>(report.status));
            frame.push_back(std::min<uint8_t>(100, report.battery_pct));
            pushBoundedString(frame, report.notes, 64, payload_cap);
            break;
    }

    const uint16_t crc = crc16Ccitt(frame.data(), frame.size());
    pushU16BE(frame, crc);
    return frame;
}

bool BrevityCodec::isValidBinaryFrame(const std::vector<uint8_t>& frame) {
    if (frame.size() < 20 || frame.size() > kBrevityMaxBinaryBytes) {
        return false;
    }
    if (frame[0] != kBrevityMagic0 || frame[1] != kBrevityMagic1 || frame[2] != kBrevityVersion) {
        return false;
    }
    const std::size_t body_len = frame.size() - 2;
    const uint16_t expected = static_cast<uint16_t>((static_cast<uint16_t>(frame[body_len]) << 8) | frame[body_len + 1]);
    return crc16Ccitt(frame.data(), body_len) == expected;
}

std::optional<BrevityReport> BrevityCodec::decodeBinary(const std::vector<uint8_t>& frame) {
    if (!isValidBinaryFrame(frame)) {
        return std::nullopt;
    }

    const std::size_t limit = frame.size() - 2;
    BrevityReport r;
    const uint8_t raw_type = frame[3];
    if (raw_type < 0x01 || raw_type > 0x06) {
        return std::nullopt;
    }
    r.type = static_cast<BrevityType>(raw_type);
    const uint8_t raw_pri = frame[4];
    r.priority = (raw_pri <= 3) ? static_cast<Priority>(raw_pri) : Priority::ROUTINE;

    const uint8_t flags = frame[5];
    r.opsec_redacted = (flags & kFlagOpsecRedacted) != 0;
    const bool has_pos = (flags & kFlagHasPosition) != 0;

    std::size_t off = 6;
    if (!readU32BE(frame, off, r.timestamp_utc)) return std::nullopt;

    int32_t lat_e7 = 0;
    int32_t lon_e7 = 0;
    if (!readI32BE(frame, off, lat_e7) || !readI32BE(frame, off, lon_e7)) return std::nullopt;
    if (has_pos && !r.opsec_redacted) {
        r.position = GeoPoint{static_cast<double>(lat_e7) / 1e7, static_cast<double>(lon_e7) / 1e7, 0.0};
    }

    if (!readBoundedString(frame, off, limit, r.callsign)) return std::nullopt;
    if (!readBoundedString(frame, off, limit, r.grid_square)) return std::nullopt;

    switch (r.type) {
        case BrevityType::SITREP: {
            if (off + 6 > limit) return std::nullopt;
            r.status = static_cast<TacticalStatus>(frame[off++]);
            if (!readU16BE(frame, off, r.personnel_count)) return std::nullopt;
            r.fuel_pct = frame[off++];
            r.water_pct = frame[off++];
            r.battery_pct = frame[off++];
            if (!readBoundedString(frame, off, limit, r.comms_status)) return std::nullopt;
            if (!readBoundedString(frame, off, limit, r.notes)) return std::nullopt;
            break;
        }
        case BrevityType::SALUTE: {
            if (!readBoundedString(frame, off, limit, r.salute_size)) return std::nullopt;
            if (!readBoundedString(frame, off, limit, r.salute_activity)) return std::nullopt;
            if (!readBoundedString(frame, off, limit, r.salute_unit)) return std::nullopt;
            if (!readBoundedString(frame, off, limit, r.salute_equip)) return std::nullopt;
            if (!readBoundedString(frame, off, limit, r.notes)) return std::nullopt;
            break;
        }
        case BrevityType::MEDEVAC9: {
            if (!readBoundedString(frame, off, limit, r.medevac_urgency)) return std::nullopt;
            if (!readBoundedString(frame, off, limit, r.medevac_equip)) return std::nullopt;
            if (!readBoundedString(frame, off, limit, r.medevac_patients)) return std::nullopt;
            if (!readBoundedString(frame, off, limit, r.notes)) return std::nullopt;
            break;
        }
        case BrevityType::WXOBS: {
            uint16_t raw_temp = 0;
            if (!readU16BE(frame, off, raw_temp)) return std::nullopt;
            r.wx_temp_c = static_cast<int16_t>(raw_temp);
            if (!readU16BE(frame, off, r.wx_baro_hpa)) return std::nullopt;
            if (!readU16BE(frame, off, r.wx_wind_deg)) return std::nullopt;
            if (off >= limit) return std::nullopt;
            r.wx_wind_kt = frame[off++];
            if (!readBoundedString(frame, off, limit, r.wx_sky)) return std::nullopt;
            if (!readBoundedString(frame, off, limit, r.notes)) return std::nullopt;
            break;
        }
        case BrevityType::COMMSCHK: {
            if (off >= limit) return std::nullopt;
            r.status = static_cast<TacticalStatus>(frame[off++]);
            if (!readBoundedString(frame, off, limit, r.comms_status)) return std::nullopt;
            if (!readBoundedString(frame, off, limit, r.notes)) return std::nullopt;
            break;
        }
        case BrevityType::BEACON: {
            if (off + 2 > limit) return std::nullopt;
            r.status = static_cast<TacticalStatus>(frame[off++]);
            r.battery_pct = frame[off++];
            if (!readBoundedString(frame, off, limit, r.notes)) return std::nullopt;
            break;
        }
    }

    return r;
}

std::string BrevityCodec::encodeCwBrevity(
    const BrevityReport& report,
    bool force_opsec_redact,
    std::size_t max_chars) {
    const bool redact = force_opsec_redact || report.opsec_redacted;
    const std::string cs = sanitizeCwToken(report.callsign.empty() ? "NOCALL" : report.callsign);
    const std::string grid = redact ? "REDACT" : sanitizeCwToken(report.grid_square);
    const std::string notes = sanitizeCwToken(report.notes);
    const int pri_num = static_cast<int>(report.priority) + 1;

    std::ostringstream oss;
    oss << "DE " << cs << " ";

    switch (report.type) {
        case BrevityType::SITREP:
            oss << "SITREP P" << pri_num
                << " GRD " << grid
                << " PERS " << std::setw(2) << std::setfill('0') << report.personnel_count
                << " STAT " << toString(report.status)
                << " FUEL " << static_cast<int>(report.fuel_pct)
                << " H2O " << static_cast<int>(report.water_pct)
                << " COMMS " << sanitizeCwToken(report.comms_status);
            if (!notes.empty()) {
                oss << " MSG " << notes;
            }
            break;

        case BrevityType::SALUTE:
            oss << "SALUTE"
                << " S-" << sanitizeCwToken(report.salute_size)
                << " A-" << sanitizeCwToken(report.salute_activity)
                << " L-" << grid
                << " U-" << sanitizeCwToken(report.salute_unit)
                << " T-" << formatHhmmZ(report.timestamp_utc)
                << " E-" << sanitizeCwToken(report.salute_equip);
            if (!notes.empty()) {
                oss << " " << notes;
            }
            break;

        case BrevityType::MEDEVAC9:
            oss << "MEDEVAC9"
                << " L1 " << grid
                << " L2 " << cs
                << " L3 " << sanitizeCwToken(report.medevac_urgency)
                << " L4 " << sanitizeCwToken(report.medevac_equip)
                << " L5 " << sanitizeCwToken(report.medevac_patients);
            if (!notes.empty()) {
                oss << " " << notes;
            }
            break;

        case BrevityType::WXOBS:
            oss << "WXOBS GRD " << grid
                << " TEMP " << report.wx_temp_c << "C"
                << " BARO " << report.wx_baro_hpa << "MB"
                << " WIND " << std::setw(3) << std::setfill('0') << report.wx_wind_deg
                << "/" << std::setw(2) << std::setfill('0') << static_cast<int>(report.wx_wind_kt) << "KT"
                << " SKY " << sanitizeCwToken(report.wx_sky);
            break;

        case BrevityType::COMMSCHK:
            oss << "COMMSCHK GRD " << grid
                << " STAT " << toString(report.status)
                << " " << sanitizeCwToken(report.comms_status);
            if (!notes.empty()) {
                oss << " " << notes;
            }
            break;

        case BrevityType::BEACON:
            oss << "BEACON GRD " << grid
                << " STAT " << toString(report.status)
                << " BAT " << static_cast<int>(report.battery_pct);
            break;
    }

    constexpr std::string_view kSuffix = " AR K";
    std::string body = oss.str();
    if (max_chars > kSuffix.size() && body.size() + kSuffix.size() > max_chars) {
        body.resize(max_chars - kSuffix.size());
        while (!body.empty() && body.back() == ' ') {
            body.pop_back();
        }
    }
    return body + std::string(kSuffix);
}

std::string BrevityCodec::toString(BrevityType type) {
    switch (type) {
        case BrevityType::SITREP: return "SITREP";
        case BrevityType::SALUTE: return "SALUTE";
        case BrevityType::MEDEVAC9: return "MEDEVAC9";
        case BrevityType::WXOBS: return "WXOBS";
        case BrevityType::COMMSCHK: return "COMMSCHK";
        case BrevityType::BEACON: return "BEACON";
    }
    return "SITREP";
}

BrevityType BrevityCodec::brevityTypeFromString(std::string_view s) {
    const std::string u = sanitizeCwToken(s);
    if (u == "SALUTE") return BrevityType::SALUTE;
    if (u == "MEDEVAC9" || u == "MEDEVAC-9" || u == "MEDEVAC-9LINE" || u == "MEDEVAC") return BrevityType::MEDEVAC9;
    if (u == "WXOBS" || u == "WX-OBS" || u == "WX") return BrevityType::WXOBS;
    if (u == "COMMSCHK" || u == "COMMS-CHECK" || u == "RADIO-CHECK") return BrevityType::COMMSCHK;
    if (u == "BEACON") return BrevityType::BEACON;
    return BrevityType::SITREP;
}

std::string BrevityCodec::toString(TacticalStatus status) {
    switch (status) {
        case TacticalStatus::GREEN: return "GREEN";
        case TacticalStatus::AMBER: return "AMBER";
        case TacticalStatus::RED: return "RED";
        case TacticalStatus::BLACK: return "BLACK";
    }
    return "GREEN";
}

TacticalStatus BrevityCodec::tacticalStatusFromString(std::string_view s) {
    const std::string u = sanitizeCwToken(s);
    if (u == "AMBER" || u == "YELLOW") return TacticalStatus::AMBER;
    if (u == "RED") return TacticalStatus::RED;
    if (u == "BLACK") return TacticalStatus::BLACK;
    return TacticalStatus::GREEN;
}

}  // namespace ordnance::comms
