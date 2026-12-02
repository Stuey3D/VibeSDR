// vibe_ism_meters.h — V12 ISM decoder: METERS AND MONITORS — oil-tank gauges, electricity monitors, utility meters.
//
// ★★★ SOURCES (2026-11-11, Stuart: "we dont want to copy but if we can take inspiration"). Frame FACTS — layout, timing,
//     line code, sync word, check polynomial, scaling — were learned from public protocol descriptions; where the only
//     description is the header comment of a GPL decoder (rtl_433, src/devices/*.c), that comment was read for the facts
//     and nothing else: no code, table, comment or identifier is copied, every decoder here is written in our own style
//     on our own slicers. Each family cites where its facts come from. Real-signal checked on the rtl_433_tests
//     recordings (test INPUT only — scripts/ism-corpus.mjs; never in the repository).
// ★ Meters may show their serial (Stuart, 2026-10-25); an encrypted payload stays encrypted.
#pragma once
#include "vibe_ism_kit.h"

namespace vibeism {

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  OIL-TANK GAUGES (ultrasonic, on the tank lid: the distance down to the oil) — Kingspan / Sensor Systems Watchman
//  Sonic, Apollo Ultrasonic (Smart / Standard), Tekelek TEK377, Beckett Rocket. FSK (the TEK377A on 915 MHz: OOK).
//  Facts: the protocol notes in rtl_433's oil_watchman.c (D. Woodhouse), oil_smart.c and oil_standard.c (C. Zuckschwerdt,
//  device analysis by StarMonkey1 / havochome) and oil_watchman_advanced.c — read for the frame facts only.
//   • WATCHMAN SONIC: NRZ chips of 1 ms; a 111000 start, then 64 Manchester bits (01 = 1): ID 32 · flags 8 (bit 0 =
//     rebinding, bit 3 = leak/theft alarm) · a 6-bit temperature code (T = (145 − 5·code) / 3 °C) + depth 10 bits (cm;
//     0 = no reading) — while rebinding the depth byte is a countdown · CRC-8 0x31 reflected, init 0, over bytes 0–6;
//     after the data the last chip repeats twice (the frame's end).
//   • APOLLO SMART: 500 µs chips; preamble ending 0x5558, 64 Manchester bits: ID 32 · status 8 (0x40 rapid, 0x04
//     battery OK) · counter 4 · 3 unknown · depth 9 bits (cm) · CRC-8 0x31 reflected over all 8 bytes = 0.
//   • APOLLO STANDARD / TEK377: 500 µs chips; preamble 0x555D or 0x5562 whose last two chips are the first Manchester
//     pair; 32 Manchester bits (the TEK377E adds 8 zero bits): ID 16 · flags 8 (bit 0 rebinding, bit 1 depth's 9th bit,
//     bit 3 alarm) · depth 8 (cm, ≤ 305). NO CHECK: the 32 clean Manchester pairs, the violation that ends them, a
//     plausible depth — and heard twice alike before it is shown (Reading::confirm).
//   • WATCHMAN SONIC ADVANCED / TEK608: 500 µs chips, AA… 2D D4, length 0x0E, model 0401 / 0106 / 0101, serial 24 (the
//     label's), status, temperature (byte − 0x48) / 2 °C, depth 12 bits (cm), version 4 bytes, CRC-16 0x8005 init 0 over
//     the 15 bytes from the length (some units send one stray bit before the CRC).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace oiltank {

/** ★ 2026-11-12: each row with the idle 0 that came before its first mark put back — a row starts AT the first run,
 *  so a frame whose first chip is the preamble's first 1 (no blip before it) lost the 0 its 0x555D / 0x5558 sync
 *  begins with (oil_watchman/08: 5 recordings once the bench's pad stopped adding a blip). */
inline std::vector<Bits> withIdle(std::vector<Bits> rows) { for (auto& r : rows) r.insert(r.begin(), 0); return rows; }

inline void depthWords(Reading& r, int cm, bool binding) {
    if (binding) r.extra = "pairing";
    else if (cm == 0) r.extra = "no echo";
    else r.extra = std::to_string(cm) + " cm to the oil";
}

inline bool sonic(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& row : kit::nrzRowsAny(b, 1000, 12, 80)) {
        for (size_t s : kit::findAll(row, 0x38, 6)) {
            size_t end = 0;
            const Bits d = kit::manchesterAt(row, s + 6, 64, true, &end);
            if (d.size() != 64 || end + 2 > row.size()) continue;
            const auto by = bytesAt(d, 0, 8);
            if (row[end] != (by[7] & 1) || row[end + 1] != (by[7] & 1)) continue;   // the end: the last chip twice more
            if (kit::crc8r(by.data(), 7, 0x31, 0) != by[7]) continue;
            const uint32_t id = uint32_t(by[0]) << 24 | uint32_t(by[1]) << 16 | uint32_t(by[2]) << 8 | by[3];
            const int code = by[5] >> 2;
            const bool bind = by[4] & 1;
            const int depth = bind ? 0 : ((by[5] & 3) << 8 | by[6]);
            Reading r;
            r.kind = "sensor"; r.make = "Oil tank gauge"; r.model = "Watchman Sonic";
            char ib[12]; std::snprintf(ib, sizeof ib, "%08X", id); r.pubId = ib;
            r.tempC = (145.0 - 5.0 * code) / 3.0;
            depthWords(r, depth, bind);
            if (by[4] & 0x08) r.extra += r.extra.empty() ? "leak / theft alarm" : " \xc2\xb7 leak / theft alarm";
            r.fact("id", (long long)id); r.fact("depth_cm", (long long)depth); r.fact("flags", (long long)by[4]);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

inline bool smart(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& row : withIdle(kit::nrzRowsAny(b, 500, 12, 140))) {
        for (size_t s : kit::findAll(row, 0x5558, 16)) {
            const Bits d = kit::manchesterAt(row, s + 16, 64);
            if (d.size() != 64) continue;
            const auto by = bytesAt(d, 0, 8);
            if (kit::crc8r(by.data(), 8, 0x31, 0) != 0) continue;
            if ((by[0] | by[1] | by[2] | by[3]) == 0) continue;
            const uint32_t id = uint32_t(by[0]) << 24 | uint32_t(by[1]) << 16 | uint32_t(by[2]) << 8 | by[3];
            const int depth = (by[5] & 1) << 8 | by[6];
            Reading r;
            r.kind = "sensor"; r.make = "Oil tank gauge"; r.model = "Apollo Ultrasonic Smart";
            char ib[12]; std::snprintf(ib, sizeof ib, "%08X", id); r.pubId = ib;
            depthWords(r, depth, false);
            r.battOk = (by[4] & 0x04) ? 1 : 0;
            r.fact("id", (long long)id); r.fact("depth_cm", (long long)depth);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

inline bool standardRows(const std::vector<Bits>& rows, std::vector<Reading>& out) {
    for (const Bits& row : rows) {
        for (uint32_t pre : {0x555Du, 0x5562u}) {
            for (size_t s : kit::findAll(row, pre, 16)) {
                // ★ a clipped Apollo SMART frame carries a STANDARD-looking sync inside its 555558 preamble: not ours
                if (s >= 8 && bitsAt(row, s - 8, 24) == 0x555558) continue;
                size_t end = 0;
                const Bits d = kit::manchesterAt(row, s + 14, 41, true, &end);
                if (d.size() < 32 || d.size() > 40 || bitsAt(d, 32, int(d.size()) - 32) != 0) continue;
                if (d.size() == 41 || end + 1 >= row.size()) continue;   // ★ it must END in a violation, not run on
                const auto by = bytesAt(d, 0, 4);
                const bool bind = by[2] & 1;
                const int depth = bind ? 0 : ((by[2] & 0x02) << 7 | by[3]);
                if (depth > 305) continue;
                if (by[0] == 0 && by[1] == 0) continue;
                Reading r;
                r.kind = "sensor"; r.make = "Oil tank gauge"; r.model = "Apollo Ultrasonic / Tekelek TEK377";
                char ib[8]; std::snprintf(ib, sizeof ib, "%04X", by[0] << 8 | by[1]); r.pubId = ib;
                depthWords(r, depth, bind);
                if (by[2] & 0x08) r.extra += " \xc2\xb7 alarm";
                r.confirm = true;   // ★ no checksum in the frame
                r.fact("id", (long long)(by[0] << 8 | by[1])); r.fact("depth_cm", (long long)depth);
                out.push_back(r);
                return true;
            }
        }
    }
    return false;
}
/** ★ 2026-11-12 (second home pass): a run list with its slivers folded away — a run under `minUs` joins the run before
 *  it. The 915 MHz TEK377A (oil_watchman/08, /09) arrives clipped, its marks broken by 16–90 µs envelope dips; one dip
 *  ends an NRZ row (it rounds to 0 chips) and the frame was lost (40 of its recordings). */
inline Runs foldSlivers(const Runs& in, int minUs) {
    Runs o;
    for (int d : in) {
        if (std::abs(d) < minUs && !o.empty()) { o.back() += o.back() > 0 ? std::abs(d) : -std::abs(d); continue; }
        if (!o.empty() && (o.back() > 0) == (d > 0)) o.back() += d; else o.push_back(d);
    }
    return o;
}
inline bool standard(const Burst& b, std::vector<Reading>& out) {
    if (standardRows(withIdle(kit::nrzRowsAny(b, 500, 12, 78)), out)) return true;
    return standardRows(withIdle(kit::nrzRows(foldSlivers(b.ook, 200), 500, 12, true, 78)), out);
}

inline bool advanced(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& row : kit::nrzRowsAny(b, 500, 24, 150)) {
        for (size_t s : kit::findAll(row, 0x2DD40E, 24)) {
            if (s + 16 + 8 * 17 > row.size() + 1) continue;
            const auto by = bytesAt(row, s + 16, 17);   // length … CRC (+ the stray bit's byte)
            const uint16_t c = crc16(by.data(), 15, 0x8005, 0);
            const uint16_t m1 = uint16_t(by[15] << 8 | by[16]);
            const uint16_t m2 = uint16_t(bitsAt(row, s + 16 + 15 * 8 + 1, 16));
            if (c != m1 && c != m2) continue;
            const int model = by[1] << 8 | by[2];
            if (model != 0x0401 && model != 0x0106 && model != 0x0101) continue;
            const uint32_t serial = uint32_t(by[3]) << 16 | uint32_t(by[4]) << 8 | by[5];
            const int depth = (by[9] & 0x0F) << 8 | by[10];
            Reading r;
            r.kind = "sensor"; r.make = "Oil tank gauge"; r.model = model == 0x0401 ? "Watchman Sonic Advanced" : "Tekelek";
            r.pubId = std::to_string(serial);
            r.tempC = (int(by[7]) - 0x48) / 2.0;
            depthWords(r, depth, false);
            r.fact("id", (long long)serial); r.fact("depth_cm", (long long)depth);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    return sonic(b, out) || smart(b, out) || advanced(b, out) || standard(b, out);
}

} // namespace oiltank

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  OPENENERGYMONITOR emonTx (and any JeeLib RF12 node) — FSK NRZ at ~49.2 kbit/s (RFM12B 49.23 k, RFM69 49.26 k)
//  Source: Jean-Claude Wippler, "RF12 packet format and design", jeelabs.org, 2011-06-09 (the packet: preamble AA AA AA,
//  SYN 2D, group byte, header (C, D, A flags + 5-bit node), length, data, CRC-16 over group..data — the standard
//  CRC-16/IBM reflected, poly 0xA001, init 0xFFFF, sent low byte first); the emonTx v3 payload from openenergymonitor.org
//  (13 little-endian words: CT1–CT4 watts · Vrms × 100 · 6 temperatures × 10 (300.0 = none) · a 32-bit pulse count).
//  The facts were also checked against rtl_433's emontx.c notes. Group 0xD2 (210) is the emonTx default.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace emontx {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    if (b.fsk.empty()) return false;
    for (const Bits& row : kit::nrzRows(b.fsk, 2e6 / (49230 + 49261), 160, true, 200)) {   // ★ 160: the zero words run long
        for (size_t s : kit::findAll(row, 0x2DD2, 16)) {
            if (s + 8 + 8 * 31 > row.size()) break;
            const auto by = bytesAt(row, s + 8, 31);   // group, header, length, 26 data, CRC lo, CRC hi
            if ((by[1] & 0xE0) != 0 || by[2] != 26) continue;
            const uint16_t crc = kit::crc16r(by.data(), 29, 0xA001, 0xFFFF);
            if (crc != uint16_t(by[29] | by[30] << 8)) continue;
            auto w = [&](int i) { return int(int16_t(uint16_t(by[size_t(3 + 2 * i)] | by[size_t(4 + 2 * i)] << 8))); };
            const int node = by[1] & 0x1F;
            Reading r;
            r.kind = "energy"; r.make = "OpenEnergyMonitor"; r.model = "emonTx";
            r.pubId = std::to_string(node);
            const int ct[4] = {w(0), w(1), w(2), w(3)};
            r.watts = ct[0];
            const double vrms = (w(4) & 0xFFFF) / 100.0;
            std::string ex;
            for (int i = 1; i < 4; ++i) if (ct[i]) ex += (ex.empty() ? "" : " \xc2\xb7 ") + std::string("CT") + char('1' + i) + " " + std::to_string(ct[i]) + " W";
            if (vrms > 0) ex += (ex.empty() ? "" : " \xc2\xb7 ") + kit::fmt1v(vrms) + " V";
            r.extra = ex;
            for (int i = 0; i < 6; ++i) if (w(5 + i) != 3000) { r.tempC = w(5 + i) / 10.0; break; }
            const uint32_t pulse = uint32_t(w(11) & 0xFFFF) | uint32_t(w(12) & 0xFFFF) << 16;
            r.fact("node", (long long)node);
            r.fact("ct1", (long long)ct[0]); r.fact("ct2", (long long)ct[1]); r.fact("ct3", (long long)ct[2]); r.fact("ct4", (long long)ct[3]);
            r.fact("batt_Vrms", vrms); r.fact("pulse", (long long)pulse);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace emontx

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  EFERGY e2 classic / e2CT clamp and EFERGY optical (meter-LED) transmitters — ~433.55 MHz FSK, PWM on the mark:
//  a ~500 µs sync mark, then marks of ~64 µs = 1 and ~136 µs = 0, ~200 µs a bit (the line can arrive inverted: the
//  frame always opens with 0000, so 1111 means invert it).
//  Facts: the protocol notes in rtl_433's efergy_e2_classic.c (R. Högberg; the power arithmetic credited there to
//  N. Elijah's EfergyRPI) and efergy_optical.c — read for the frame facts only.
//   • e2 classic: 8 bytes — start 00 · ID 16 (low byte first) · flags (bit 7 learn, bit 6 battery OK, bits 5–4 =
//     interval (n + 1) × 6 s) · current mantissa 16 · exponent byte e (amps = mantissa / 2^(15 − (int8)e)) · sum of
//     bytes 0–6 (mod 256).
//   • optical: 12 bytes — ID 24 · byte 3 bits 5–4 = interval (n + 1) × 30 s · byte 8 = LED pulses counted · CRC-16
//     (CCITT poly 0x1021, init 0) over bytes 0–9. kWh per pulse depends on the meter (the transmitter does not say).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace efergy {

/** The PWM bits after each sync mark (≥ 350 µs), from both FSK polarities and the envelope. */
inline std::vector<Bits> rows(const Burst& b) {
    std::vector<Bits> out;
    auto scan = [&](const Runs& r, bool flip) {
        for (size_t i = 0; i < r.size(); ++i) {
            const int m = flip ? -r[i] : r[i];
            if (m < 350 || m > 900) continue;
            Bits row;
            for (size_t k = i + 1; k + 1 < r.size(); k += 2) {
                const int sp = flip ? r[k] : -r[k], mk = flip ? -r[k + 1] : r[k + 1];
                if (sp <= 0 || sp > 300 || mk <= 0) break;
                if (mk >= 30 && mk < 100) row.push_back(1); else if (mk >= 100 && mk < 220) row.push_back(0); else break;
            }
            if (row.size() >= 60) out.push_back(row);
        }
    };
    for (int f = 0; f < 2; ++f) scan(b.fsk, f);
    scan(b.ook, false);
    return out;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    for (Bits row : rows(b)) {
        if (bitsAt(row, 0, 4) == 0xF) row = invert(row);
        if (bitsAt(row, 0, 4) != 0) continue;
        if (row.size() >= 96 && row.size() <= 100) {          // optical
            const auto by = bytesAt(row, 0, 12);
            if ((by[8] | by[9] | by[10] | by[11]) == 0) continue;
            if (crc16(by.data(), 10, 0x1021, 0) != uint16_t(by[10] << 8 | by[11])) continue;
            const uint32_t id = uint32_t(by[0]) << 16 | uint32_t(by[1]) << 8 | by[2];
            const int secs = (((by[3] & 0x30) >> 4) + 1) * 30;
            Reading r;
            r.kind = "energy"; r.make = "Efergy"; r.model = "optical sensor";
            r.pubId = std::to_string(id);
            r.extra = std::to_string(by[8]) + " meter pulses in " + std::to_string(secs) + " s";
            r.fact("id", (long long)id); r.fact("pulsecount", (long long)by[8]);
            out.push_back(r);
            return true;
        }
        if (row.size() >= 64 && row.size() <= 65) {           // e2 classic
            const auto by = bytesAt(row, 0, 8);
            int zeros = 0; for (uint8_t v : by) zeros += v == 0;
            if (zeros > 5) continue;
            const unsigned sum = kit::sumBytes(by.data(), 7);
            if (sum == 0 || (sum & 0xFF) != by[7]) continue;
            const int fact = 15 - int(int8_t(by[6]));
            if (fact < 7 || fact > 23) continue;
            const double amps = double(by[4] << 8 | by[5]) / double(1 << fact);
            const int id = by[2] << 8 | by[1];
            Reading r;
            r.kind = "energy"; r.make = "Efergy"; r.model = "e2 classic";
            r.pubId = std::to_string(id);
            r.extra = kit::fmt1v(amps, 2) + " A";
            if (by[3] & 0x80) r.extra += " \xc2\xb7 pairing";
            r.battOk = (by[3] & 0x40) ? 1 : 0;
            r.fact("id", (long long)id); r.fact("current", amps); r.fact("interval", (long long)((((by[3] & 0x30) >> 4) + 1) * 6));
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace efergy

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  32 768-CHIP/S OOK — the chip slicer the Itron ERT and Neptune R900 decoders share (clean-room rewrite 2026-12-02,
//  docs/v12/CLEAN-ISM.md). At ~30.5 µs a chip our envelope widens every mark and narrows every space by a similar amount
//  (measured on the corpus: an isolated 1 reads 35–46 µs, an isolated 0 16–27 µs), enough to miscount runs. The widening
//  is estimated per run list from its single-chip marks and taken off before counting: a mark of d µs is
//  round((d − w) / T) chips, a space round((d + w) / T).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace chip32k {

constexpr double kChipUs = 1e6 / 32768.0;

/** The mark widening of a run list: the median single-chip mark minus a chip (0 when there are too few). */
inline double widening(const Runs& r) {
    std::vector<int> m;
    for (int d : r) if (d > 0 && d < 1.7 * kChipUs) m.push_back(d);
    if (m.size() < 8) return 0;
    std::nth_element(m.begin(), m.begin() + long(m.size() / 2), m.end());
    return std::clamp(m[m.size() / 2] - kChipUs, -0.3 * kChipUs, 0.55 * kChipUs);
}
/** Chip rows (1 = carrier), the widening `w` taken off; a run of more than `maxChips` ends a row (giving it one chip). */
inline std::vector<Bits> rows(const Runs& r, double w, int maxChips, size_t minLen) {
    std::vector<Bits> out(1);
    for (int d : r) {
        const double a = d > 0 ? d - w : -d + w;
        const long n = std::lround(a / kChipUs);
        if (n < 1 || n > maxChips) {
            // a long run still gives the row ONE chip of its level: the frame's last chip runs into the idle level
            if (n > maxChips && !out.back().empty()) out.back().push_back(uint8_t(d > 0));
            if (out.back().size() >= minLen) out.emplace_back(); else out.back().clear();
            continue;
        }
        for (long k = 0; k < n; ++k) out.back().push_back(uint8_t(d > 0));
    }
    if (out.back().size() < minLen) out.pop_back();
    return out;
}
/** Chip rows of a burst for each widening worth trying (the estimate, a little either side, none). */
inline std::vector<Bits> allRows(const Burst& b, int maxChips, size_t minLen) {
    std::vector<Bits> out;
    if (b.ook.empty()) return out;
    const double w = widening(b.ook);
    for (double ww : {w, w - 4, w + 4, 0.0})
        for (auto& row : rows(b.ook, ww, maxChips, minLen)) out.push_back(std::move(row));
    return out;
}

} // namespace chip32k

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  ITRON ERT UTILITY-METER RADIOS: SCM, SCM+, IDM / NetIDM — clean-room rewrite 2026-12-02 (docs/v12/CLEAN-ISM.md).
//  Sources: the rtlamr protocol wiki and "Compatible meters" page (github.com/bemasher/rtlamr/wiki), the Itron Centron
//  technical guide (96-bit SCM), patent WO2007030826, the reveng CRC catalogue, the corpus values, our own CRC checks.
//  902–928 MHz OOK, Manchester at 32 768 chips/s; a chip pair carrier-then-none = 1. Each message stands alone.
//   · SCM, 96 bits: sync 1 1111 0010 1010 0110 0000 (21) · ID bits 25–24 (2) · 0 · physical tamper 2 · ERT type 4 ·
//     encoder tamper 2 · consumption 24 · ID bits 23–0 (24) · check 16 = CRC-16 poly 0x6F63 (MSB first, init 0) of bytes
//     2–9 (a BCH code).
//   · SCM+, 16 bytes: 16 A3 · protocol 1E · endpoint type (low nibble = ERT type) · ID 32 · consumption 32 · tamper 16 ·
//     CRC-16/GENIBUS (poly 0x1021, init FFFF, final XOR FFFF) of bytes 2–13, high byte first.
//   · IDM / NetIDM, 92 bytes: 16 A3 1C · length 92 · … · endpoint type (byte 6) · ID 32 (7–10) · … · last consumption 32
//     (27–30) · … · CRC-16/GENIBUS of bytes 2–87 at 88–89. The two share everything on the air; we report what both
//     agree on: type, ID, the last consumption count.
//  ERT type → kind: 4, 5, 7, 8 electric; 0, 1, 2, 9, 12 gas; 3, 11, 13 water. The serial is shown (meters may show it).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace itron {

inline const char* kindOf(int t) {
    switch (t & 0xF) {
        case 4: case 5: case 7: case 8: return "Electric";
        case 0: case 1: case 2: case 9: case 12: return "Gas";
        case 3: case 11: case 13: return "Water";
        default: return "meter";
    }
}
inline uint16_t crcMsb(const uint8_t* d, size_t n, uint16_t poly, uint16_t init) {
    uint16_t c = init;
    for (size_t i = 0; i < n; ++i) { c ^= uint16_t(d[i] << 8); for (int k = 0; k < 8; ++k) c = uint16_t(c & 0x8000 ? (c << 1) ^ poly : c << 1); }
    return c;
}
inline uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

inline Reading meter(const char* msg, int type, uint32_t id, uint32_t count) {
    Reading r;
    r.kind = "energy"; r.make = "Itron ERT"; r.model = std::string(msg) + " " + kindOf(type);
    r.pubId = std::to_string(id);
    r.extra = "count " + std::to_string(count);
    r.fact("id", (long long)id); r.fact("reading", (long long)count); r.fact("type", (long long)(type & 0xF));
    return r;
}

/** Manchester bit rows of the chip rows (carrier-then-none = 1), both pair phases. */
inline std::vector<Bits> bitRows(const Burst& b) {
    std::vector<Bits> out;
    for (const Bits& c : chip32k::allRows(b, 4, 160))
        for (int ph = 0; ph < 2; ++ph) {
            Bits d;
            for (size_t i = size_t(ph); i + 1 < c.size(); i += 2) {
                if (c[i] == c[i + 1]) { if (d.size() >= 80) out.push_back(d); d.clear(); continue; }
                d.push_back(c[i]);
            }
            if (d.size() >= 80) out.push_back(d);
        }
    return out;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& d : bitRows(b)) {
        // SCM
        for (size_t s : kit::findAll(d, 0x1F2A60, 21)) {
            if (s + 96 > d.size()) break;
            const auto by = bytesAt(d, s, 12);
            if (crcMsb(by.data() + 2, 8, 0x6F63, 0) != uint16_t(by[10] << 8 | by[11])) continue;
            const uint32_t id = bitsAt(d, s + 21, 2) << 24 | bitsAt(d, s + 56, 24);
            const uint32_t count = bitsAt(d, s + 32, 24);
            if (id == 0 && count == 0) continue;
            Reading r = meter("SCM", int(bitsAt(d, s + 26, 4)), id, count);
            r.fact("tamper", (long long)(bitsAt(d, s + 24, 2) << 2 | bitsAt(d, s + 30, 2)));
            out.push_back(r);
            return true;
        }
        // SCM+ and IDM
        for (size_t s : kit::findAll(d, 0x16A3, 16)) {
            const int proto = int(bitsAt(d, s + 16, 8));
            if (proto == 0x1E && s + 128 <= d.size()) {
                const auto by = bytesAt(d, s, 16);
                if ((crcMsb(by.data() + 2, 12, 0x1021, 0xFFFF) ^ 0xFFFF) != uint16_t(by[14] << 8 | by[15])) continue;
                const uint32_t id = be32(by.data() + 4);
                if (id == 0) continue;
                Reading r = meter("SCM+", by[3], id, be32(by.data() + 8));
                r.fact("tamper", (long long)(by[12] << 8 | by[13]));
                out.push_back(r);
                return true;
            }
            if (proto == 0x1C && s + 90 * 8 <= d.size()) {   // bytes 0–89: the CRC is the last thing we need
                const auto by = bytesAt(d, s, 90);
                if (by[3] != 92) continue;
                if ((crcMsb(by.data() + 2, 86, 0x1021, 0xFFFF) ^ 0xFFFF) != uint16_t(by[88] << 8 | by[89])) continue;
                const uint32_t id = be32(by.data() + 7);
                if (id == 0) continue;
                out.push_back(meter("IDM", by[6], id, be32(by.data() + 27)));
                return true;
            }
        }
    }
    return false;
}

} // namespace itron

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  NEPTUNE R900 WATER-METER RADIO (E-CODER R900i, MACH 10 R900, T-10) — clean-room rewrite 2026-12-02 (docs/v12/
//  CLEAN-ISM.md). Sources: the rtlamr wiki ("R900 consumption message") and issue #29, the corpus write-ups (a fully
//  worked example), Neptune product literature (FCC ID P2SR900M), our own decoding. 902–928 MHz OOK, 32 768 chips/s, a 1
//  chip = carrier. Lead-in: alternating chips, then the 32-chip sync 1010 1001 0110 0110 0110 1001 0110 0101. Then 168
//  chips = 42 symbols of 4 chips, each a base-6 digit — 0011 0, 0101 1, 0110 2, 1100 3, 1010 4, 1001 5 (any other group
//  is invalid: the only integrity check, ~6 / 16 per symbol). Digits in pairs give 6·a + b (0–35), each written as 5 bits:
//  105 bits, the first 104 the message: ID 32 · ? 4 · meter type 4 · ? 3 · days without use 3 · backflow 2 ·
//  consumption 24 · its high bits on binary meters 3 · days with a leak 3 · leak now 2 · 24 more bits (meaning unknown).
//  Days scale: 0 none, 1 = 1–2, 2 = 3–7, 3 = 8–14, 4 = 15–21, 5 = 22–34, 6 = 35+. Leak now: 0 none, 1 intermittent, 2
//  continuous. The frame does not say whether the register is binary (E-CODER) or six BCD digits (T-10): the count is
//  shown as binary, and — our product choice, kept — also as BCD when every digit is 0–9.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace neptune {

inline int digit(uint32_t sym4) {
    switch (sym4) { case 0x3: return 0; case 0x5: return 1; case 0x6: return 2; case 0xC: return 3; case 0xA: return 4; case 0x9: return 5; default: return -1; }
}
inline const char* daysWord(int v) {
    static const char* const w[] = {"none", "1-2 days", "3-7 days", "8-14 days", "15-21 days", "22-34 days", "35+ days", "?"};
    return w[v & 7];
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& c : chip32k::allRows(b, 6, 200)) {
        for (size_t s : kit::findAll(c, 0xA9666965u, 32)) {
            const size_t at = s + 32;
            if (at + 168 > c.size()) break;
            Bits bits;
            bool ok = true;
            for (int k = 0; k < 21 && ok; ++k) {
                const int a = digit(bitsAt(c, at + size_t(8 * k), 4)), d2 = digit(bitsAt(c, at + size_t(8 * k + 4), 4));
                if (a < 0 || d2 < 0) { ok = false; break; }
                const int v = 6 * a + d2;
                for (int i = 4; i >= 0; --i) bits.push_back(uint8_t((v >> i) & 1));
            }
            if (!ok) continue;
            const uint32_t id = bitsAt(bits, 0, 32);
            if (id == 0 || id == 0xFFFFFFFFu) continue;
            const int type = int(bitsAt(bits, 36, 4)), noUse = int(bitsAt(bits, 43, 3)), back = int(bitsAt(bits, 46, 2));
            const uint32_t raw = bitsAt(bits, 48, 24), hi = bitsAt(bits, 72, 3);
            const int leakDays = int(bitsAt(bits, 75, 3)), leakNow = int(bitsAt(bits, 78, 2));
            const uint64_t binary = uint64_t(hi) << 24 | raw;
            bool bcd = true; uint32_t dec = 0;
            for (int k = 5; k >= 0; --k) { const uint32_t n = (raw >> (4 * k)) & 0xF; if (n > 9) bcd = false; dec = dec * 10 + n; }
            Reading r;
            r.kind = "sensor"; r.make = "Neptune"; r.model = "R900 water meter";
            r.pubId = std::to_string(id);
            std::string w = "count " + std::to_string(binary);
            if (bcd) w += " (BCD " + std::to_string(dec) + ")";
            if (noUse) w += std::string(" \xc2\xb7 no use ") + daysWord(noUse);
            if (back) w += back == 1 ? " \xc2\xb7 backflow low" : " \xc2\xb7 backflow high";
            if (leakNow) w += leakNow == 1 ? " \xc2\xb7 leak (intermittent)" : " \xc2\xb7 leak (continuous)";
            else if (leakDays) w += std::string(" \xc2\xb7 leak in the last ") + daysWord(leakDays);
            r.extra = w;
            r.fact("id", (long long)id); r.fact("reading", (long long)binary);
            if (bcd) r.fact("reading_bcd", (long long)dec);
            r.fact("meter_type", (long long)type); r.fact("no_use", (long long)noUse); r.fact("backflow_code", (long long)back);
            r.fact("leak_days", (long long)leakDays); r.fact("leak_now", (long long)leakNow);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace neptune

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  RADIOHEAD ASK PACKETS (RH_ASK) and the SENSIBLE LIVING plant-moisture sensor — clean-room rewrite 2026-12-02
//  (docs/v12/CLEAN-ISM.md). Sources: the RadioHead library documentation, class RH_ASK (airspayce.com), the reveng CRC
//  catalogue, our own decoding; the Sensible Living layout is a community observation. 315 / 433 MHz OOK NRZ at the
//  sender's rate (500, 1000 or 2000 µs a bit in the corpus). 36 bits of 0101… training, the start symbol 0xB38 sent LSB
//  first (0001 1100 1101 in time), then every byte as two 6-bit symbols, high nibble first, each symbol LSB first —
//  nibble 0–F = 0D 0E 13 15 16 19 1A 1C 23 25 26 29 2A 2C 32 34 (three 1s and three 0s; anything else is invalid).
//  Bytes: count (all of them, itself and the CRC included) · to · from · id · flags · data · CRC-16/X-25 (reflected
//  0x1021, init FFFF, final XOR FFFF) of everything before it, low byte first.
//  ★ A hobby link's data belong to its owner: we show the packet's length, never its bytes.
//  Sensible Living (1000 µs bits only), 13 bytes: house · module 16 · sensor type · sensor count · alarms · moisture 16
//  (raw) · battery 16 (× 10 mV).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace rhask {

inline int nibbleOf(uint32_t sym) {
    static const uint8_t t[16] = {0x0D, 0x0E, 0x13, 0x15, 0x16, 0x19, 0x1A, 0x1C, 0x23, 0x25, 0x26, 0x29, 0x2A, 0x2C, 0x32, 0x34};
    for (int i = 0; i < 16; ++i) if (t[i] == sym) return i;
    return -1;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    if (b.ook.empty()) return false;
    for (double bitUs : {500.0, 1000.0, 2000.0}) {
        for (Bits row : kit::nrzRows(b.ook, bitUs, 7, false, 60)) {
            row.insert(row.end(), 12, 0);   // a last symbol ending in 0s ran into the silence after it: the idle level
            for (size_t s : kit::findAll(row, 0x1CD, 12)) {
                size_t p = s + 12;
                std::vector<uint8_t> by;
                size_t want = 0;
                bool ok = true;
                while (ok && (want == 0 || by.size() < want)) {
                    if (p + 12 > row.size()) { ok = false; break; }
                    const int hi = nibbleOf(bitsAtLsb(row, p, 6)), lo = nibbleOf(bitsAtLsb(row, p + 6, 6));
                    if (hi < 0 || lo < 0) { ok = false; break; }
                    by.push_back(uint8_t(hi << 4 | lo));
                    p += 12;
                    if (by.size() == 1) { want = by[0]; if (want < 7 || want > 64) ok = false; }
                }
                if (!ok) continue;
                const size_t n = by.size();
                const uint16_t crc = kit::crc16r(by.data(), n - 2, 0x8408, 0xFFFF) ^ 0xFFFF;
                if ((crc & 0xFF) != by[n - 2] || (crc >> 8) != by[n - 1]) continue;
                Reading r;
                if (bitUs == 1000.0 && n == 13) {
                    r.kind = "sensor"; r.make = "Sensible Living"; r.model = "plant moisture sensor";
                    const int module = by[2] << 8 | by[3], moisture = by[7] << 8 | by[8], mv = (by[9] << 8 | by[10]) * 10;
                    r.pubId = std::to_string(module);
                    r.extra = "moisture " + std::to_string(moisture) + " \xc2\xb7 battery " + kit::fmt1v(mv / 1000.0, 2) + " V" +
                              (by[6] ? " \xc2\xb7 alarm" : "");
                    r.fact("house", (long long)by[1]); r.fact("module", (long long)module); r.fact("sensor_kind", (long long)by[4]);
                    r.fact("sensors", (long long)by[5]); r.fact("alarm_flags", (long long)by[6]); r.fact("moisture", (long long)moisture);
                    r.fact("battery_mv", (long long)mv);
                } else {
                    r.kind = "sensor"; r.make = "RadioHead"; r.model = "ASK packet";
                    r.extra = std::to_string(n - 7) + "-byte message";
                    r.fact("length", (long long)(n - 7)); r.fact("recipient", (long long)by[1]); r.fact("sender", (long long)by[2]);
                    r.pubId = std::to_string(by[2]);   // ★★ ROW KEY = THE PRE-REWRITE BUILD'S (12-02, b101-ism-evohome; black box over the corpus): trackers, nicknames and day logs stay continuous across the upgrade. The sender's address.
                }
                out.push_back(r);
                return true;
            }
        }
    }
    return false;
}

} // namespace rhask

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  VAILLANT VRT 340f (calorMatic 340f) heating thermostat — 868 MHz OOK, differential Manchester, 836 µs half-bits (a bit
//  of two half-length runs = 1, one full-length run = 0). Source: Reinhold Kainhofer, "Vaillant VRT 340f",
//  wiki.kainhofer.com/hardware/vaillantvrt340f — HDLC-style: a 1-bit-stuffed stream (a 0 after five 1s is dropped),
//  bytes LSB first: 00 00 7E · device ID 16 · 3 constant · repeat flag · hot water (bit 3 clear = on) · heating (bit 7
//  two-point, bits 6–0 the target flow temperature °C) · battery (non-zero = low) · a 16-bit checksum = −Σ bytes 3–11.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace vaillant {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    for (const Runs* rr : {&b.ook}) {
        Bits raw; bool half = false;
        auto close = [&](std::vector<Reading>& o) -> bool {
            Bits u; int ones = 0;
            for (uint8_t x : raw) { if (x) { u.push_back(1); ++ones; } else { if (ones != 5) u.push_back(0); ones = 0; } }
            raw.clear();
            if (u.size() < 128 || u.size() > 131) return false;
            std::vector<uint8_t> by(14);
            for (size_t k = 0; k < 14; ++k) by[k] = uint8_t(bitsAtLsb(u, k * 8, 8));
            if (by[0] || by[1] || by[2] != 0x7E) return false;
            const unsigned sum = kit::sumBytes(by.data() + 3, 9);
            if (((sum + (unsigned(by[12]) << 8 | by[13])) & 0xFFFF) != 0) return false;
            const int id = by[3] << 8 | by[4], target = by[10] & 0x7F;
            const bool twoPoint = by[10] >> 7, water = (by[9] & 8) == 0;
            Reading r;
            r.kind = "sensor"; r.make = "Vaillant"; r.model = "VRT 340f thermostat";
            char ib[8]; std::snprintf(ib, sizeof ib, "%04X", id); r.pubId = ib;
            r.extra = (!twoPoint && !target) ? "heating off" : twoPoint ? "heating on (2-point)" : "heating to " + std::to_string(target) + " \xc2\xb0" "C";
            r.extra += water ? " \xc2\xb7 hot water on" : " \xc2\xb7 hot water off";
            r.battOk = by[11] ? 0 : 1;
            r.fact("heating_temp", (long long)target); r.fact("water", water ? "ON" : "off");
            r.fact("heating", (!twoPoint && !target) ? "OFF" : twoPoint ? "ON (2-point)" : "ON (analogue)");
            o.push_back(r);
            return true;
        };
        for (int d : *rr) {
            const int a = std::abs(d);
            if (std::fabs(a - 836.0) <= 300) { if (half) { raw.push_back(1); half = false; } else half = true; }
            else if (std::fabs(a - 1648.0) <= 400) { if (half) { half = false; if (close(out)) return true; continue; } raw.push_back(0); }
            else { half = false; if (close(out)) return true; }
        }
        if (close(out)) return true;
    }
    return false;
}

} // namespace vaillant

/** The meter and monitor families, strongest checks first. */
inline bool decodeMeters(const Burst& b, std::vector<Reading>& out) {
    if (oiltank::decode(b, out)) return true;
    if (emontx::decode(b, out)) return true;
    if (efergy::decode(b, out)) return true;
    if (itron::decode(b, out)) return true;
    if (neptune::decode(b, out)) return true;
    if (rhask::decode(b, out)) return true;
    if (vaillant::decode(b, out)) return true;
    return false;
}

} // namespace vibeism
