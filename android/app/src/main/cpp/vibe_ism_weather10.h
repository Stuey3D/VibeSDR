#pragma once
#include "vibe_ism_wxkit.h"

namespace vibeism {
namespace wx10 {

inline int bcd2(uint8_t v) { return (v >> 4) * 10 + (v & 0xF); }
inline bool bcdOk(uint8_t v) { return (v >> 4) <= 9 && (v & 0xF) <= 9; }

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  MAVERICK ET-732 / ET-733 BBQ — OOK Manchester ("first edge = 0"), 230 µs half-bit; 104 raw bits starting 55 66 6A,
//  then Manchester again (01 = 1): 0xFA8 · state 4 · probe 1 and 2, 10 bits each (°C + 532) · a 16-bit digest that
//  includes a hidden per-reset ID (so it cannot be checked: the raw pattern and repeats are the check).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
inline bool maverick(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& row : wx::mcZero(b.ook, 230, 4000)) {
        if (row.size() != 104 || bitsAt(row, 0, 24) != 0x55666A) continue;
        Bits d;
        for (size_t k = 0; k + 1 < 104; k += 2) { if (row[k] == row[k + 1]) break; d.push_back(row[k + 1]); }
        if (d.size() < 52 || bitsAt(d, 0, 12) != 0xFA8) continue;
        const int t1 = int(bitsAt(d, 16, 10)) - 532, t2 = int(bitsAt(d, 26, 10)) - 532;
        if (t1 < -50 || t1 > 400 || t2 < -50 || t2 > 400) continue;
        Reading r = wx::wxReading("Maverick", "ET-732 / ET-733 BBQ", "");
        r.kind = "sensor";
        r.tempC = t1;
        char e[32]; std::snprintf(e, sizeof e, "probe 2 %d °C", t2); r.extra = e;
        r.confirm = true;
        out.push_back(r);
        return true;
    }
    return false;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  COMPANION WTR001 — OOK PWM, 2928 µs period: 2196 µs mark = 1, 732 µs = 0 (after inversion), 1464 µs sync; 14 bits ×5:
//  tenths 5 bits (LSB first, + 10) · 0 · whole degrees 7 bits in a scrambled order (+ 41) · odd parity.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
inline bool companion(const Burst& b, std::vector<Reading>& out) {
    const auto rows = wx::pwm(b.ook, 732, 2196, 4000, 1, 1464);
    const int i = wx::repeatedRow(rows, 3, 14, 14);
    if (i < 0) return false;
    uint8_t by[2] = {uint8_t(~bitsAt(rows[size_t(i)], 0, 8)), uint8_t(~(bitsAt(rows[size_t(i)], 8, 6) << 2) & 0xFC)};
    if (by[0] & 0x04) return false;
    if (!(wx::parity8(by[0]) ^ wx::parity8(by[1]))) return false;
    int tenth = wx::rev8(by[0] & 0xF8);
    if (tenth < 10 || tenth > 19) return false;
    tenth -= 10;
    const int whole = wx::rev8(by[1] & 0xF0) | wx::rev8(by[0] & 0x03) >> 2 | (by[1] & 0x08) << 3;
    if (whole < 11 || whole > 111) return false;
    Reading r = wx::wxReading("Companion", "WTR001", "");
    r.tempC = whole + tenth / 10.0 - 41.0;
    r.confirm = true;
    out.push_back(r);
    return true;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    if (bresser(b, out)) return true;
    if (maverick(b, out)) return true;
    if (companion(b, out)) return true;
    return false;
}

} // namespace wx10
} // namespace vibeism
