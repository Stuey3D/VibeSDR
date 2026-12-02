// vibe_ism_weather10.h — V12 ISM decoder: weather families, tenth file — the Bresser 868 MHz FSK families (5-in-1,
// 6-in-1, 7-in-1 and the air-quality sensors that share them), the Maverick ET-732 / 733 BBQ and the "companion" pair
// below. Each family says where its facts came from. The Bresser decoder was rewritten clean-room on 2026-12-02 from a
// facts-only specification (docs/v12/CLEAN-ISM.md).
#pragma once
#include "vibe_ism_wxkit.h"

namespace vibeism {
namespace wx10 {

inline int bcd2(uint8_t v) { return (v >> 4) * 10 + (v & 0xF); }
inline bool bcdOk(uint8_t v) { return (v >> 4) <= 9 && (v & 0xF) <= 9; }

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  BRESSER 868 MHz FSK WEATHER AND AIR-QUALITY SENSORS — clean-room rewrite 2026-12-02 (docs/v12/CLEAN-ISM.md). Sources:
//  andreafabrizi/BresserWeatherCenter (the 5-in-1 layout), the community analyses in the rtl_433 issue tracker (#1492,
//  #2693, #2813, #2814, #2816, #3424 — read for field facts), the corpus, our own decoding. 868.3 MHz (one 915 MHz
//  variant) 2-FSK NRZ, 124 µs a bit, bytes MSB first, the upper tone = 1; AA … AA then the sync 2D D4; the frame
//  follows. Three families, each told by its own check (a frame passes only one):
//   · 6-in-1, 18 bytes (6-in-1 and new 5-in-1 stations, 3-in-1 Professional wind gauge, soil probe, 7-channel T/H,
//     pool thermometer, Froggit WH6000, Ventus C8488A, Sencor SWS 9898 …): bytes 0–1 = the keyed LFSR digest
//     (generator 0x8810, key 0x5412) of bytes 2–16, and bytes 2–17 sum to 0xFF. ID 32 · type (high nibble: 1 weather,
//     2 T/H, 3 pool, 4 soil) / start-up bit 3 / channel bits 2–0 · gust, average wind (bytes 7–9 inverted, BCD, 0.1 m/s)
//     · direction (BCD °) · a kind bit (byte 16 bit 0): 0 = temperature (BCD 0.1 °C, byte 13 bit 3 = minus, as value −
//     100; the wind gauge's own negatives read below −50 that way and are minus the raw value), battery bit (byte 13
//     bit 1, 1 = OK), humidity (BCD %, or on the soil probe a 1–16 moisture step); 1 = rain (bytes 12–14 inverted, six
//     BCD digits, 0.1 mm) · UV (inverted BCD 0.1, when byte 16's low nibble is 0).
//   · 7-in-1, 25 bytes, whitened with 0xAA (7-in-1, 3-in-1 Professional, 8-in-1, PM2.5 / PM10, CO2, HCHO / VOC): the
//     de-whitened bytes 0–1 XOR the digest (0x8810, key 0xBA95) of bytes 2–24 = 0x6DF1. The type, start-up bit and
//     channel are in byte 6 AS RECEIVED. BCD fields as listed in the decoder; air-quality sensors send all-F digits
//     until they are ready, and those are not reported.
//   · 5-in-1 (older compact), 26 bytes: bytes 0–12 the complement of 13–25, byte 13 the number of 1 bits in 14–25.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace bresserfsk {

/** BCD digits from nibble positions (nibble 2k = byte k's high one); −1 if any is not 0–9. */
inline long digits(const std::vector<uint8_t>& b, std::initializer_list<int> nibs) {
    long v = 0;
    for (int n : nibs) { const int d = (n & 1) ? b[size_t(n / 2)] & 0xF : b[size_t(n / 2)] >> 4; if (d > 9) return -1; v = v * 10 + d; }
    return v;
}
inline std::string hex8(uint32_t v) { char s[12]; std::snprintf(s, sizeof s, "%08X", v); return s; }

inline bool six(const std::vector<uint8_t>& f, std::vector<Reading>& out) {
    if (wx::lfsrDigest16(f.data() + 2, 15, 0x8810, 0x5412) != uint16_t(f[0] << 8 | f[1])) return false;
    if ((wx::addBytes(f.data() + 2, 16) & 0xFF) != 0xFF) return false;
    const uint32_t id = uint32_t(f[2]) << 24 | uint32_t(f[3]) << 16 | uint32_t(f[4]) << 8 | f[5];
    const int type = f[6] >> 4, ch = f[6] & 7;
    const bool rainMsg = f[16] & 1;
    std::vector<uint8_t> inv(f);
    for (auto& x : inv) x = uint8_t(~x);
    Reading r = wx::wxReading("Bresser", "6-in-1 / 5-in-1 (new)", hex8(id));
    r.channel = ch;
    r.fact("id", (long long)id);
    if (type != 2 && type != 4) {
        if (inv[7] <= 0x99 && inv[8] <= 0x99 && inv[9] <= 0x99) {
            const long g = digits(inv, {14, 15, 16}), a = digits(inv, {18, 19, 17});
            if (g >= 0 && a >= 0) { r.gustKmh = g / 10.0 * 3.6; r.windKmh = a / 10.0 * 3.6; }
            const long d = digits(f, {20, 21, 22});
            if (d >= 0 && d <= 360) r.windDir = double(d);
        }
        if ((f[16] & 0xF) == 0) { const long u = digits(inv, {30, 31, 32}); if (u >= 0) r.uv = u / 10.0; }
    }
    if (!rainMsg) {
        const long t = (f[12] <= 0x99 && (f[13] >> 4) <= 9) ? digits(f, {24, 25, 26}) : -1;
        if (t >= 0) {
            double c = t / 10.0;
            if (f[13] & 0x08) { c -= 100.0; if (c < -50) c = -t / 10.0; }
            if (wx::tempOk(c, -50, 80)) r.tempC = c;
        }
        if (type == 4) {
            // 16 equal steps over 0–100 %, the last one shown as 99 %
            const long s = digits(f, {28, 29});
            if (s >= 1 && s <= 16) r.extra = "soil moisture " + std::to_string(std::min(99L, std::lround((s - 1) * 100.0 / 15.0))) + " %";
        } else {
            const long h = digits(f, {28, 29});
            if (h >= 0 && h <= 100) r.hum = double(h);
        }
        r.battOk = (f[13] & 0x02) ? 1 : 0;
    } else {
        const long rain = digits(inv, {24, 25, 26, 27, 28, 29});
        if (rain >= 0) r.rainMm = rain / 10.0;
    }
    if (type == 3) r.model = "pool thermometer (6-in-1 family)";
    out.push_back(r);
    return true;
}

inline bool seven(const std::vector<uint8_t>& raw, std::vector<Reading>& out) {
    std::vector<uint8_t> w(raw);
    for (auto& x : w) x ^= 0xAA;
    if ((uint16_t(w[0] << 8 | w[1]) ^ wx::lfsrDigest16(w.data() + 2, 23, 0x8810, 0xBA95)) != 0x6DF1) return false;
    const int type = raw[6] >> 4, ch = raw[6] & 7;
    const uint32_t id = uint32_t(w[2]) << 8 | w[3];
    const char* model = type == 1 ? "7-in-1" : type == 12 ? "3-in-1 Professional" : type == 13 ? "8-in-1"
                      : type == 8 ? "PM2.5 / PM10 sensor" : type == 10 ? "CO2 sensor" : type == 11 ? "HCHO / VOC sensor" : nullptr;
    if (!model) return false;
    char ids[8]; std::snprintf(ids, sizeof ids, "%04X", unsigned(id));
    Reading r = wx::wxReading("Bresser", model, ids);
    r.channel = ch;
    r.fact("id", (long long)id);
    r.battOk = ((w[15] & 0x6) == 0x6) ? 0 : 1;
    std::string extra;
    auto add = [&](const std::string& s) { extra += (extra.empty() ? "" : " \xc2\xb7 ") + s; };
    if (type == 1 || type == 12 || type == 13) {
        if (type != 12) {
            const long d = digits(w, {8, 9, 10}), g = digits(w, {14, 15, 16}), a = digits(w, {17, 18, 19});
            if (d >= 0 && d <= 360) r.windDir = double(d);
            if (g >= 0) r.gustKmh = g / 10.0 * 3.6;
            if (a >= 0) r.windKmh = a / 10.0 * 3.6;
        }
        const long rain = digits(w, {20, 21, 22, 23, 24, 25});
        if (rain >= 0) r.rainMm = rain / 10.0;
        const long t = digits(w, {28, 29, 30});
        if (t >= 0) r.tempC = (t > 600 ? t - 1000 : t) / 10.0;
        const long h = digits(w, {32, 33});
        if (h >= 0 && h <= 100) r.hum = double(h);
        if (type != 12) {
            const long lux = digits(w, {34, 35, 36, 37, 38, 39}), uv = digits(w, {40, 41, 42});
            if (lux >= 0) add(std::to_string(lux) + " lux");
            if (uv >= 0) r.uv = uv / 10.0;
        }
        if (type == 13 && (w[23] >> 4) <= 9) {
            const long gt = digits(w, {44, 45, 46});
            if (gt >= 0) { char g[32]; std::snprintf(g, sizeof g, "globe %.1f \xc2\xb0" "C", gt / 10.0); add(g); }
        }
    } else if (type == 8) {
        if ((w[10] & 0xF) != 0xF) { const long v = digits(w, {21, 22, 23, 24}); if (v >= 0) add("PM2.5 " + std::to_string(v) + " \xc2\xb5g/m\xc2\xb3"); }
        if ((w[12] & 0xF) != 0xF) { const long v = digits(w, {25, 26, 27, 28}); if (v >= 0) add("PM10 " + std::to_string(v) + " \xc2\xb5g/m\xc2\xb3"); }
    } else if ((w[5] & 0xF) != 0xF) {
        const long v = digits(w, {8, 9, 10, 11});
        if (v >= 0) add(type == 10 ? "CO2 " + std::to_string(v) + " ppm" : "HCHO " + std::to_string(v) + " ppb");
        if (type == 11) { const int voc = w[22] & 0xF; if (voc >= 1 && voc <= 5) add("VOC level " + std::to_string(voc) + " of 5"); }
    }
    if (type == 8 || type == 10 || type == 11) { if (extra.empty()) return false; }   // all-F: not ready yet
    r.extra = extra;
    out.push_back(r);
    return true;
}

inline bool five(const std::vector<uint8_t>& f, std::vector<Reading>& out) {
    for (int i = 0; i < 13; ++i) if ((f[size_t(i)] ^ f[size_t(i + 13)]) != 0xFF) return false;
    int ones = 0; for (int i = 14; i < 26; ++i) ones += __builtin_popcount(f[size_t(i)]);
    if (ones != f[13]) return false;
    const int id = f[14], type = f[15] & 0x7F;
    char ids[4]; std::snprintf(ids, sizeof ids, "%02X", id);
    Reading r = wx::wxReading("Bresser", "5-in-1", ids);
    r.fact("id", (long long)id);
    r.gustKmh = (((f[17] & 0xF) << 8) | f[16]) / 10.0 * 3.6;
    r.windDir = (f[17] >> 4) * 22.5;
    const int a = (f[18] & 0xF) + 10 * (f[18] >> 4) + 100 * (f[19] & 0xF);
    r.windKmh = a / 10.0 * 3.6;
    if ((f[20] & 0xF) != 0xF) {
        const double t = ((f[20] & 0xF) + 10 * (f[20] >> 4) + 100 * (f[21] & 0xF)) / 10.0;
        r.tempC = (f[25] & 0xF) ? -t : t;
    }
    if ((f[22] & 0xF) != 0xF && bcdOk(f[22])) r.hum = bcd2(f[22]);
    double rain = ((f[23] & 0xF) + 10 * (f[23] >> 4) + 100 * (f[24] & 0xF) + 1000 * (f[24] >> 4)) / 10.0;
    if (type >= 0x39 && type <= 0x3B) { rain *= 2.5; r.model = "Professional Rain Gauge"; }
    r.rainMm = rain;
    r.battOk = (f[25] & 0x80) ? 0 : 1;
    out.push_back(r);
    return true;
}

/** ★ The bit period is tried at 124 µs and a little either side: a rain message holds ~31-bit runs of 1s (the inverted
 *  rain digits), and a sensor's clock 1–2 % off the nominal 8.06 kbit/s gains or loses a bit across such a run when it
 *  is rounded (corpus g004 / g007: identical bytes on every channel and smoothing, both checks failing). The checks pick. */
inline bool decode(const Burst& b, std::vector<Reading>& out) {
    for (double bitUs : {124.0, 122.0, 126.0, 120.5, 127.5})
    for (const Bits& row : wx::fskRows(b, bitUs, 40, 120)) {
        for (size_t s : wx::findAll(row, 0x2DD4, 16)) {
            const size_t at = s + 16;
            if (at + 18 * 8 > row.size()) continue;
            const auto f26 = bytesAt(row, at, 26);
            const std::vector<uint8_t> f18(f26.begin(), f26.begin() + 18), f25(f26.begin(), f26.begin() + 25);
            if (six(f18, out)) return true;
            if (at + 25 * 8 <= row.size() && seven(f25, out)) return true;
            if (at + 26 * 8 <= row.size() && five(f26, out)) return true;
        }
    }
    return false;
}

} // namespace bresserfsk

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
    if (bresserfsk::decode(b, out)) return true;
    if (maverick(b, out)) return true;
    if (companion(b, out)) return true;
    return false;
}

} // namespace wx10
} // namespace vibeism
