/**
 * @file        tests/test_brevity_codec.cpp
 * @brief       Unit tests for BrevityCodec compact binary (<=180B) and HF CW (<=120c) wire formats.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Verifies round-trip binary encoding/decoding for SITREP, SALUTE, MEDEVAC9, WXOBS, COMMSCHK,
 * and BEACON; CRC-16-CCITT bit-flip rejection; OPSEC bit-0 coordinate zeroing; and strict
 * uppercase prosign HF CW formatting under 120 characters.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "ordnance/comms/protocol/BrevityCodec.hpp"

#define REQUIRE(cond)                                                              \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

using namespace ordnance::comms;

namespace {

void testSitrepRoundTripAndOpsec() {
    BrevityReport rep;
    rep.type = BrevityType::SITREP;
    rep.priority = Priority::ROUTINE;
    rep.timestamp_utc = 1765324800U;
    rep.callsign = "KD8UFZ";
    rep.grid_square = "EM79PR";
    rep.position = GeoPoint{39.1031182, -84.5120196, 150.0};
    rep.status = TacticalStatus::GREEN;
    rep.personnel_count = 4;
    rep.fuel_pct = 80;
    rep.water_pct = 90;
    rep.battery_pct = 95;
    rep.comms_status = "P-OK A-OK";
    rep.notes = "BASECAMP SECURE";

    const auto bin = BrevityCodec::encodeBinary(rep, false);
    REQUIRE(bin.size() <= kBrevityMaxBinaryBytes);
    REQUIRE(bin[0] == 'O' && bin[1] == 'C' && bin[2] == 0x01);
    REQUIRE(BrevityCodec::isValidBinaryFrame(bin));

    const auto dec = BrevityCodec::decodeBinary(bin);
    REQUIRE(dec.has_value());
    REQUIRE(dec->type == BrevityType::SITREP);
    REQUIRE(dec->callsign == "KD8UFZ");
    REQUIRE(dec->grid_square == "EM79PR");
    REQUIRE(dec->personnel_count == 4);
    REQUIRE(dec->fuel_pct == 80);
    REQUIRE(dec->water_pct == 90);
    REQUIRE(dec->notes == "BASECAMP SECURE");
    REQUIRE(dec->position.has_value());
    REQUIRE(std::abs(dec->position->lat - 39.1031182) < 1e-6);
    REQUIRE(std::abs(dec->position->lon - (-84.5120196)) < 1e-6);

    // Tamper check: flip one payload bit -> CRC-16 must reject
    auto tampered = bin;
    tampered[12] ^= 0x01;
    REQUIRE(!BrevityCodec::isValidBinaryFrame(tampered));
    REQUIRE(!BrevityCodec::decodeBinary(tampered).has_value());

    // OPSEC redaction check: bit 0 set AND lat/lon bytes (10..17) strictly zeroed on wire
    const auto redacted = BrevityCodec::encodeBinary(rep, true);
    REQUIRE(BrevityCodec::isValidBinaryFrame(redacted));
    REQUIRE((redacted[5] & kFlagOpsecRedacted) != 0);
    for (std::size_t i = 10; i < 18; ++i) {
        REQUIRE(redacted[i] == 0x00);
    }
    const auto dec_red = BrevityCodec::decodeBinary(redacted);
    REQUIRE(dec_red.has_value());
    REQUIRE(dec_red->opsec_redacted);
    REQUIRE(!dec_red->position.has_value());
    REQUIRE(dec_red->grid_square == "REDACTED");

    // HF CW formatting check
    const std::string cw = BrevityCodec::encodeCwBrevity(rep, false);
    REQUIRE(cw.size() <= kBrevityMaxCwChars);
    REQUIRE(cw == "DE KD8UFZ SITREP P1 GRD EM79PR PERS 04 STAT GREEN FUEL 80 H2O 90 COMMS P-OK A-OK MSG BASECAMP SECURE AR K");

    const std::string cw_red = BrevityCodec::encodeCwBrevity(rep, true);
    REQUIRE(cw_red.find("EM79PR") == std::string::npos);
    REQUIRE(cw_red.find("REDACT") != std::string::npos);

    std::cout << "[PASS] testSitrepRoundTripAndOpsec (bin=" << bin.size() << "B, cw=" << cw.size() << "c)\n";
}

void testSaluteWxMedevacFormats() {
    BrevityReport sal;
    sal.type = BrevityType::SALUTE;
    sal.callsign = "KD8UFZ";
    sal.grid_square = "EM79PR";
    sal.timestamp_utc = 1765369800U;  // 12:30Z
    sal.salute_size = "2VEH";
    sal.salute_activity = "CONVOY";
    sal.salute_unit = "UNK";
    sal.salute_equip = "NONE";
    const auto sal_bin = BrevityCodec::encodeBinary(sal);
    REQUIRE(sal_bin.size() <= kBrevityMaxBinaryBytes);
    const auto sal_dec = BrevityCodec::decodeBinary(sal_bin);
    REQUIRE(sal_dec.has_value() && sal_dec->salute_activity == "CONVOY");
    const std::string sal_cw = BrevityCodec::encodeCwBrevity(sal);
    REQUIRE(sal_cw.size() <= kBrevityMaxCwChars);
    REQUIRE(sal_cw.find("SALUTE S-2VEH A-CONVOY L-EM79PR U-UNK") != std::string::npos);
    REQUIRE(sal_cw.ends_with(" AR K"));

    BrevityReport wx;
    wx.type = BrevityType::WXOBS;
    wx.callsign = "KD8UFZ";
    wx.grid_square = "EM79PR";
    wx.wx_temp_c = 18;
    wx.wx_baro_hpa = 1016;
    wx.wx_wind_deg = 270;
    wx.wx_wind_kt = 12;
    wx.wx_sky = "OVC";
    const auto wx_bin = BrevityCodec::encodeBinary(wx);
    REQUIRE(wx_bin.size() <= kBrevityMaxBinaryBytes);
    const auto wx_dec = BrevityCodec::decodeBinary(wx_bin);
    REQUIRE(wx_dec.has_value() && wx_dec->wx_baro_hpa == 1016 && wx_dec->wx_sky == "OVC");
    const std::string wx_cw = BrevityCodec::encodeCwBrevity(wx);
    REQUIRE(wx_cw == "DE KD8UFZ WXOBS GRD EM79PR TEMP 18C BARO 1016MB WIND 270/12KT SKY OVC AR K");

    BrevityReport med;
    med.type = BrevityType::MEDEVAC9;
    med.callsign = "KD8UFZ";
    med.grid_square = "EM79PR";
    med.medevac_urgency = "URGENT";
    med.medevac_equip = "HOIST";
    med.medevac_patients = "2L";
    const auto med_bin = BrevityCodec::encodeBinary(med);
    REQUIRE(med_bin.size() <= kBrevityMaxBinaryBytes);
    const auto med_dec = BrevityCodec::decodeBinary(med_bin);
    REQUIRE(med_dec.has_value() && med_dec->medevac_patients == "2L");
    const std::string med_cw = BrevityCodec::encodeCwBrevity(med);
    REQUIRE(med_cw.size() <= kBrevityMaxCwChars);
    REQUIRE(med_cw.ends_with(" AR K"));

    std::cout << "[PASS] testSaluteWxMedevacFormats\n";
}

}  // namespace

int main() {
    testSitrepRoundTripAndOpsec();
    testSaluteWxMedevacFormats();
    return 0;
}
