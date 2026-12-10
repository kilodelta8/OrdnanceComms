/**
 * @file        include/ordnance/comms/protocol/BrevityCodec.hpp
 * @brief       Tactical SITREP and PACE Brevity dual-mode wire codec (Binary <=180B & HF CW <=120c).
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Compiles structured tactical reports (SITREP, SALUTE, MEDEVAC9, WXOBS, COMMSCHK, BEACON)
 * into two deterministic representations from a single C++ struct:
 *   1) Compact binary frame ("OC" magic, v1, CRC-16-CCITT, <= 180 bytes) for LoRa/MANET.
 *   2) Uppercase Morse/prosign HF CW string (<= 120 chars, "AR K" framed) for KiloCW.
 * Enforces OPSEC position redaction bit 0 by zeroing lat/lon coordinates prior to serialization.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ordnance/comms/core/Message.hpp"

namespace ordnance::comms {

enum class BrevityType : uint8_t {
    SITREP = 0x01,
    SALUTE = 0x02,
    MEDEVAC9 = 0x03,
    WXOBS = 0x04,
    COMMSCHK = 0x05,
    BEACON = 0x06
};

enum class TacticalStatus : uint8_t {
    GREEN = 0x00,
    AMBER = 0x01,
    RED = 0x02,
    BLACK = 0x03
};

constexpr uint8_t kBrevityMagic0 = 0x4F;  // 'O'
constexpr uint8_t kBrevityMagic1 = 0x43;  // 'C'
constexpr uint8_t kBrevityVersion = 0x01;
constexpr uint8_t kFlagOpsecRedacted = 0x01;  // bit 0: lat/lon redacted (zeroed)
constexpr uint8_t kFlagHasPosition = 0x02;    // bit 1: fixed-point lat/lon valid
constexpr std::size_t kBrevityMaxBinaryBytes = 180;
constexpr std::size_t kBrevityMaxCwChars = 120;

struct BrevityReport {
    BrevityType type{BrevityType::SITREP};
    Priority priority{Priority::ROUTINE};
    uint32_t timestamp_utc{0};
    bool opsec_redacted{false};

    std::string callsign{"NOCALL"};
    std::string grid_square{"EM79PR"};
    std::optional<GeoPoint> position;

    // SITREP / BEACON fields
    TacticalStatus status{TacticalStatus::GREEN};
    uint16_t personnel_count{1};
    uint8_t fuel_pct{100};
    uint8_t water_pct{100};
    uint8_t battery_pct{100};
    std::string comms_status{"P-OK A-OK"};

    // SALUTE fields
    std::string salute_size{"1"};
    std::string salute_activity{"OBS"};
    std::string salute_unit{"UNK"};
    std::string salute_equip{"NONE"};

    // MEDEVAC-9 fields
    std::string medevac_urgency{"URGENT"};
    std::string medevac_equip{"NONE"};
    std::string medevac_patients{"1L"};

    // WXOBS fields
    int16_t wx_temp_c{18};
    uint16_t wx_baro_hpa{1013};
    uint16_t wx_wind_deg{270};
    uint8_t wx_wind_kt{10};
    std::string wx_sky{"CLR"};

    // Freeform short notes / message tail
    std::string notes;
};

class BrevityCodec {
public:
    // Encodes a BrevityReport into a compact <= 180-byte binary frame with CRC-16-CCITT.
    // When force_opsec_redact is true (or report.opsec_redacted), lat/lon are zeroed on wire.
    [[nodiscard]] static std::vector<uint8_t> encodeBinary(
        const BrevityReport& report,
        bool force_opsec_redact = false);

    // Validates magic, version, bounds, and CRC-16-CCITT, decoding back to BrevityReport.
    [[nodiscard]] static std::optional<BrevityReport> decodeBinary(const std::vector<uint8_t>& frame);

    // Returns true if raw bytes begin with valid "OC" v1 header and pass CRC-16-CCITT.
    [[nodiscard]] static bool isValidBinaryFrame(const std::vector<uint8_t>& frame);

    // Encodes a BrevityReport into an uppercase Morse/prosign HF CW burst (<= 120 chars).
    [[nodiscard]] static std::string encodeCwBrevity(
        const BrevityReport& report,
        bool force_opsec_redact = false,
        std::size_t max_chars = kBrevityMaxCwChars);

    // Computes CRC-16-CCITT (poly 0x1021, init 0xFFFF).
    [[nodiscard]] static uint16_t crc16Ccitt(const uint8_t* data, std::size_t len);

    // Computes CRC-32 (IEEE 802.3 poly 0xEDB88320) for IP MANET frames & beacons.
    [[nodiscard]] static uint32_t crc32(const uint8_t* data, std::size_t len);

    [[nodiscard]] static std::string toString(BrevityType type);
    [[nodiscard]] static BrevityType brevityTypeFromString(std::string_view s);
    [[nodiscard]] static std::string toString(TacticalStatus status);
    [[nodiscard]] static TacticalStatus tacticalStatusFromString(std::string_view s);
};

}  // namespace ordnance::comms
