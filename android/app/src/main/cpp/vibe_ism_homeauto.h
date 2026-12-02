// vibe_ism_homeauto.h — V12 ISM decoder: HOME AUTOMATION (2026-11-12) — heating controls, thermostats, blinds, lighting
// and smart-home links.
//
// ★★★ SOURCES — the same rule as vibe_ism_meters.h (Stuart, 2026-11-11: "we dont want to copy but if we can take
//     inspiration"). Frame FACTS come from public write-ups first; where the only description is a GPL decoder's notes
//     (rtl_433, src/devices/*.c), those were read for the facts and nothing else: no code, table, comment or identifier
//     is copied. Every decoder here is our own, on our own slicers (vibe_ism_kit.h). Checked on the rtl_433_tests
//     recordings (test INPUT only — scripts/ism-corpus.mjs). Each family says where its facts came from.
#pragma once
#include "vibe_ism_kit.h"
#include <cctype>
#include "vibe_ism_wxkit.h"

namespace vibeism {

/** A run list with its slivers removed: a run shorter than `minUs` (a noise spike inside a longer run) is folded into
 *  the run before it, and runs of one sign that then meet are joined. For the fast FSK families, where one 20 µs spike
 *  otherwise ends an NRZ row (kit::nrzRows rounds it to 0 chips). */
inline Runs deglitch(const Runs& in, double minUs) {
    Runs o;
    for (int d : in) {
        if (std::abs(d) < minUs && !o.empty()) { o.back() += o.back() > 0 ? std::abs(d) : -std::abs(d); continue; }
        if (!o.empty() && (o.back() > 0) == (d > 0)) o.back() += d;
        else o.push_back(d);
    }
    return o;
}
/** NRZ rows of both slices at `bitUs`, with and without slivers (deglitch at 0.4 of a bit). */
inline std::vector<Bits> nrzRowsClean(const Burst& b, double bitUs, int maxBits, size_t minLen) {
    std::vector<Bits> out = kit::nrzRowsAny(b, bitUs, maxBits, minLen);
    for (const Runs* r : {&b.fsk, &b.ook}) {
        if (r->empty()) continue;
        for (auto& row : kit::nrzRows(deglitch(*r, 0.4 * bitUs), bitUs, maxBits, true, minLen)) out.push_back(std::move(row));
    }
    return out;
}

inline Reading homeRemote(const char* make, const char* model, uint64_t family, uint64_t id) {
    Reading r;
    r.kind = "doorbell"; r.make = make; r.model = model;
    r.secret = true; r.secretId = (family << 40) | (id & 0xFFFFFFFFFFull);
    return r;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  INSTEON RF (SmartLabs light switches, dimmers, plugs, sensors, remotes) — 915 MHz (US) / 869.85 MHz (EU) FSK,
//  Manchester at 9 124 chips/s (~109.6 µs a chip). Facts: Peter Shipley's Insteon RF Toolkit notes
//  (github.com/evilpete/insteonrf, Doc/) and the protocol notes in rtl_433's insteon.c (read for facts only). Every byte
//  is its own 28-chip block: "11", then a 5-bit block index and the 8-bit byte, both Manchester (01 = 1) and LSB first.
//  The first block's index is 31 and each next one is lower. Bytes: flags (bits 7–5 message type, 4 extended,
//  3–2 hops left, 1–0 max hops) · to address 3 · from address 3 · command 1, 2 · check — a standard message's check is
//  our own reading of the toolkit's rule: r ^= byte; r ^= ((r ^ (r << 1)) & 0x0F) << 4 over bytes 0–8; an extended
//  message (23 bytes) carries 14 more data bytes and the two's complement of the sum of bytes 7–21.
//  ★ PRIVACY: an Insteon address is all it takes to command that switch (the protocol has no security) — SECRET, as
//    every remote here: "Doorbell / remote #n · Insteon · on". The addresses are never shown.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace insteon {

inline uint8_t check(const uint8_t* d) {
    uint8_t r = 0;
    for (int i = 0; i < 9; ++i) { r ^= d[i]; r ^= uint8_t(((r ^ (r << 1)) & 0x0F) << 4); }
    return r;
}

inline const char* command(int c) {
    switch (c) {
        case 0x11: return "on"; case 0x12: return "fast on"; case 0x13: return "off"; case 0x14: return "fast off";
        case 0x15: return "brighter"; case 0x16: return "dimmer"; case 0x17: return "dimming"; case 0x18: return "dimming stopped";
        case 0x19: return "status request"; case 0x2E: return "settings"; case 0x01: case 0x02: return "linking";
        default: return nullptr;
    }
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    if (b.fsk.empty() && b.ook.size() < 100) return false;
    for (const Bits& row : kit::nrzRowsAny(b, 109.6, 12, 280)) {
        for (size_t p = 0; p + 28 * 10 <= row.size() + 2; ++p) {
            if (!row[p] || !row[p + 1]) continue;
            std::vector<uint8_t> by;
            int prevIdx = 32;
            size_t q = p;
            while (q + 28 <= row.size() + 2 && by.size() < 32) {
                if (!row[q] || !row[q + 1]) break;
                const Bits d = kit::manchesterAt(row, q + 2, 13);
                if (d.size() != 13) break;
                const int idx = int(bitsAtLsb(d, 0, 5));
                if (by.empty() ? idx != 31 : idx >= prevIdx) break;
                prevIdx = idx;
                by.push_back(uint8_t(bitsAtLsb(d, 5, 8)));
                q += 28;
            }
            if (by.size() < 10) continue;
            const bool ext = by[0] & 0x10;
            if (ext) {
                if (by.size() < 23) continue;
                unsigned s = 0; for (int i = 7; i < 22; ++i) s += by[size_t(i)];
                if (uint8_t(-int(s)) != by[22]) continue;
            } else if (check(by.data()) != by[9]) continue;
            const uint32_t from = uint32_t(by[6]) << 16 | uint32_t(by[5]) << 8 | by[4];
            Reading r = homeRemote("Insteon", "", 0x1A5, from);
            static const char* const type[8] = {"direct", "ack", "group clean-up", "group clean-up ack", "broadcast", "nak",
                                                "group broadcast", "group clean-up nak"};
            const int mt = by[0] >> 5;
            const char* cmd = command(by[7]);
            r.extra = std::string(cmd ? cmd : "command") + " (" + type[mt] + ")";
            r.fact("msg_type", (long long)mt); r.fact("extended", (long long)(ext ? 1 : 0));
            r.fact("hopsmax", (long long)(by[0] & 3)); r.fact("hopsleft", (long long)((by[0] >> 2) & 3));
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace insteon

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  EQUATION / SIEMENS ADLM FPRF (RDE100.1 FPRF) three-zone electric-heater programmer (Leroy Merlin, France) — 433.86
//  MHz OOK PWM. Facts: the rtl_433_tests ADLM README and rtl_433's conf/adlm_fprf.conf description (read for facts
//  only): a ~50 ms wake-up mark, a gap, then three frames, each a 3 ms start mark and 40 bits of 2 ms (a 500 µs mark
//  = 1, 1500 µs = 0, the rest of the 2 ms a gap before it), ~5 ms between frames. Counting the start mark as bit 0
//  (a 0), bits 8–23 = the programmer's ID, 28–31 the zone, 32–35 the mode (8 off, 9 eco, 10 comfort); bits 0–7 have
//  been 0x40 on every unit recorded.
//  NO CHECK: a frame is believed when the burst carries the wake-up mark and two identical frames, or three identical
//  frames; otherwise it is shown once heard twice (Reading::confirm). The ID is a remote's address: SECRET.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace adlm {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    const Runs& r = b.ook;
    bool wake = false;
    std::vector<Bits> frames;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i] >= 40000 && r[i] <= 70000) { wake = true; continue; }
        if (r[i] < 2500 || r[i] > 3600 || i == 0 || -r[i - 1] < 4000) continue;
        Bits f(1, 0);
        size_t k = i + 1;
        for (; k + 1 < r.size() && f.size() < 41; k += 2) {
            const int g = -r[k], m = r[k + 1];
            if (g < 300 || g > 2000 || m <= 0) break;
            if (m >= 300 && m <= 800 && g >= 1100) f.push_back(1);
            else if (m >= 1100 && m <= 2000 && g <= 800) f.push_back(0);
            else break;
        }
        if (f.size() == 41 && bitsAt(f, 0, 8) == 0x40) frames.push_back(f);
        i = k - 1;
    }
    for (const Bits& f : frames) {
        const int copies = int(std::count(frames.begin(), frames.end(), f));
        if (copies < 2) continue;
        const int mode = int(bitsAt(f, 32, 4)), zone = int(bitsAt(f, 28, 4));
        if (mode < 8 || mode > 10) continue;
        const uint32_t id = bitsAt(f, 8, 16);
        Reading rd = homeRemote("ADLM FPRF", "heater programmer", 0xAD1, id);
        static const char* const words[3] = {"OFF", "ECO", "COMFORT"};
        static const char* const lower[3] = {"off", "eco", "comfort"};
        rd.extra = "zone " + std::to_string(zone) + " " + lower[mode - 8];
        rd.confirm = !((wake && copies >= 2) || copies >= 3);
        rd.fact("zone", (long long)zone); rd.fact("mode", words[mode - 8]);
        out.push_back(rd);
        return true;
    }
    return false;
}

} // namespace adlm

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  DANFOSS CFR room thermostat (for the Danfoss RX1/RX2 boiler receivers) — 433.92 MHz FSK, NRZ 100 µs. Facts: Tommy
//  Vestermark's reverse engineering as noted in rtl_433's danfoss.c (read for facts only; no other description
//  exists). ~128 bits of AA, then 21 nibbles, each sent as a 6-bit code (three 1s, three 0s — the code for each nibble
//  below): E 0 2 (the prefix) · ID 4 nibbles · message counter · switch (2 day, 4 timer, 8 night) · temperature as two
//  bytes, fraction then whole °C · set point the same · CRC-16 poly 0x1021 init 0 over the nibbles from the 0 (as
//  bytes 02 … set point) = the last 4 nibbles.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace danfoss {

inline int nibbleOf(uint32_t code) {
    static const uint8_t c[16] = {0x25, 0x29, 0x32, 0x0E, 0x13, 0x2A, 0x1A, 0x26, 0x34, 0x19, 0x15, 0x31, 0x2C, 0x0B, 0x0D, 0x16};
    for (int i = 0; i < 16; ++i) if (c[i] == code) return i;
    return -1;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    if (b.fsk.empty()) return false;
    for (const Bits& row : kit::nrzRows(b.fsk, 100.0, 6, true, 140)) {
        for (size_t s : kit::findAll(row, 0xD972, 18)) {     // the codes of E, 0, 2
            if (s + 18 + 6 * 18 > row.size()) break;
            uint8_t by[10]; by[0] = 0x02; bool ok = true;
            for (int k = 0; k < 18 && ok; ++k) {
                const int n = nibbleOf(bitsAt(row, s + 18 + 6 * size_t(k), 6));
                if (n < 0) { ok = false; break; }
                if (k % 2 == 0) by[1 + k / 2] = uint8_t(n << 4); else by[1 + k / 2] |= uint8_t(n);
            }
            if (!ok || crc16(by, 8, 0x1021, 0) != uint16_t(by[8] << 8 | by[9])) continue;
            const int id = by[1] << 8 | by[2], sw = by[3] & 0xF;
            const char* swName = sw == 2 ? "DAY" : sw == 4 ? "TIMER" : sw == 8 ? "NIGHT" : nullptr;
            if (!swName) continue;
            const double t = by[5] + by[4] / 256.0, set = by[7] + by[6] / 256.0;
            Reading r;
            r.kind = "sensor"; r.make = "Danfoss"; r.model = "CFR thermostat";
            r.pubId = std::to_string(id);
            r.tempC = t;
            r.extra = "set " + kit::fmt1v(set, 1) + " \xc2\xb0" "C \xc2\xb7 " + (sw == 2 ? "day" : sw == 4 ? "timer" : "night");
            r.fact("id", (long long)id); r.fact("setpoint_C", set); r.fact("switch", swName);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace danfoss

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  HONEYWELL EVOHOME / RAMSES II (CM921 / DTS92 thermostats, HR92 valves, BDR91 relays, R8810 OpenTherm bridge …) —
//  clean-room rewrite 2026-12-02 (docs/v12/CLEAN-ISM.md). Sources: the RAMSES II community wikis (github.com/zxdavb/
//  ramses_protocol and github.com/Evsdd/The-Evohome-Protocol: the packet, the device IDs, one page per command), the
//  domoticaforum.eu evohome thread (radio framing), our own decoding of the corpus.
//  868.3 MHz 2-FSK, 38.4 kbit/s NRZ (26 µs a bit); every byte on air is UART-framed (a 0 start bit, 8 bits LSB first, a
//  1 stop bit). On air: 55 … 55 FF 00 · 33 55 53 (not valid Manchester: the start mark) · the MESSAGE, each byte as two
//  on-air bytes read MSB first in pairs, 01 = 1, 10 = 0 · 35 · 55 …
//  Message: header · 1–3 device IDs of 3 bytes (6-bit type, 18-bit serial, written TT:NNNNNN) · command 2 (BE) ·
//  payload length L · payload · a checksum making the byte sum 0 mod 256. The ID count is the one for which the length
//  byte agrees with the message's own length (header values beyond the four seen are not guessed).
//  Readings: 0008 the controller's call for heat ("heat demand 18 %") and 3EF0 a relay's state ("relay 100 %"), raw 0–200 =
//  half-percent steps; 3150 a zone's heat demand ("zone 1 heat demand 18 %", same scale). ★★ 0008 IS "heat demand", NOT
//  "relay" (regression 12-02, b101-ism-evohome): the public 0008 page calls it the "Relay Heat Demand" — a call for heat
//  FROM the controller TO the boiler relay — and the Pi 500's controller sends it every TPI cycle (16–18 %, every 10 min).
//  The pre-rewrite build showed it as "heat demand" (black-box check, the same bytes into both), and a relay cannot be at
//  18 %. "relay" is kept for what a relay itself reports: 3EF0 (0 / 100 %). 2309 zone set points and 30C9 zone temperatures (signed /100 °C; 0x7EFF / 0x7FFF = none); 3B00 boiler
//  cycle sync; 1100 boiler relay settings; 3EF0 from an OpenTherm bridge (6 or 9 bytes) = boiler modulation in WHOLE
//  percent and the flame (the wiki's 1 % steps); 313F date/time; 0009 relay failsafe; 1FD4 OpenTherm ticker. Anything else
//  — 3EF1 included: the public pages describe its payload as unknown ("state %?") — is named by its 4-digit number.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace ramses {

inline std::string devId(const uint8_t* p) {
    const uint32_t v = uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2];
    char b[16]; std::snprintf(b, sizeof b, "%02u:%06u", unsigned(v >> 18), unsigned(v & 0x3FFFF));
    return b;
}
/** A half-percent byte (0–200) as words: "50 %", "7.5 %". */
inline std::string halfPct(int raw) { return raw % 2 ? kit::fmt1v(raw / 2.0, 1) + " %" : std::to_string(raw / 2) + " %"; }
inline std::string zoneWord(int z) {
    switch (z) {
        case 0xF9: return "heating";
        case 0xFA: return "hot water";
        case 0xFC: return "boiler";
        default: return "zone " + std::to_string(z);
    }
}
inline double centi(const uint8_t* p) { return int16_t(uint16_t(p[0] << 8 | p[1])) / 100.0; }

/** One message (header … checksum). True = a reading. */
inline bool message(const std::vector<uint8_t>& m, std::vector<Reading>& out) {
    if (m.size() < 9 || (kit::sumBytes(m.data(), m.size()) & 0xFF) != 0) return false;
    int n = 0;
    for (int k = 1; k <= 3 && !n; ++k) {
        const size_t lenAt = size_t(1 + 3 * k + 2);
        if (lenAt < m.size() && size_t(3 * k + 5 + m[lenAt]) == m.size()) n = k;
    }
    if (!n) return false;
    const size_t at = size_t(1 + 3 * n);
    const int cmd = m[at] << 8 | m[at + 1], L = m[at + 2];
    if (L < 1 || L > 48) return false;
    const uint8_t* p = m.data() + at + 3;
    Reading r;
    r.kind = "sensor"; r.make = "Honeywell"; r.model = "evohome";
    // ★★ ROW KEY = THE PRE-REWRITE BUILD'S (12-02, b101-ism-evohome; black box over the corpus): trackers, nicknames and day logs stay continuous across the upgrade.
    //   The sender's three ID bytes in hex ("3255C1"); the TT:NNNNNN form is a fact beside it.
    { char id6[8]; std::snprintf(id6, sizeof id6, "%02X%02X%02X", m[1], m[2], m[3]); r.pubId = id6; }
    r.fact("device", devId(m.data() + 1).c_str());
    std::string w;
    char hx[12];
    switch (cmd) {
        case 0x0008:   // the controller's call for heat to the relay — "heat demand", as before the rewrite (see the header)
            if (L >= 2 && p[1] <= 200) { w = "heat demand " + halfPct(p[1]); r.fact("zone", (long long)p[0]); r.fact("percent", p[1] / 2.0); }
            break;
        case 0x3150:
            if (L >= 2 && L % 2 == 0) {
                for (int e = 0; e < L; e += 2) {
                    if (p[e + 1] > 200) { w.clear(); break; }
                    w += std::string(w.empty() ? "" : " \xc2\xb7 ") + (L > 2 ? zoneWord(p[e]) + " " : "") + "heat demand " + halfPct(p[e + 1]);
                }
                // ★ one entry names its zone too, as before the rewrite ("zone 1 heat demand 18 %"; F9/FA/FC by name), so it
                //   never reads the same as the controller's 0008
                if (!w.empty() && L == 2) { w = zoneWord(p[0]) + " heat demand " + halfPct(p[1]); r.fact("zone", (long long)p[0]); r.fact("percent", p[1] / 2.0); }
            }
            break;
        case 0x3EF0:
            if (L == 3 && p[1] <= 200) { w = "relay " + halfPct(p[1]); r.fact("percent", p[1] / 2.0); }
            else if ((L == 6 || L == 9) && p[1] <= 100) {
                w = "boiler modulation " + std::to_string(p[1]) + " % \xc2\xb7 flame " + ((p[3] & 0x08) ? "on" : "off");
                if (p[3] & 0x04) w += " \xc2\xb7 hot water";
                if (L == 9 && p[6] != 0xFF) w += " \xc2\xb7 heating to " + std::to_string(p[6]) + " \xc2\xb0" "C";
                r.fact("percent", double(p[1]));
            }
            break;
        case 0x2309: case 0x30C9:
            if (L >= 3 && L % 3 == 0) {
                for (int e = 0; e < L; e += 3) {
                    const uint16_t raw = uint16_t(p[e + 1] << 8 | p[e + 2]);
                    const bool none = raw == 0x7FFF || (cmd == 0x2309 && raw == 0x7EFF);
                    const std::string v = none ? (cmd == 0x2309 ? "not set" : "no reading") : kit::fmt1v(centi(p + e + 1), 1) + " \xc2\xb0" "C";
                    w += std::string(w.empty() ? "" : " \xc2\xb7 ") + zoneWord(p[e]) + (cmd == 0x2309 ? " set " : " ") + v;
                }
            }
            break;
        case 0x3B00:
            if (L == 2 && p[1] <= 200) w = "boiler cycle " + halfPct(p[1]);
            break;
        case 0x1100:
            if (L == 5 || L == 8) {
                w = "boiler relay: " + kit::fmt1v(p[1] / 4.0, 0) + " cycles/h \xc2\xb7 min on " + kit::fmt1v(p[2] / 4.0, 1) +
                    " min \xc2\xb7 min off " + kit::fmt1v(p[3] / 4.0, 1) + " min";
                if (L == 8 && !(p[5] == 0x7F && p[6] == 0xFF)) w += " \xc2\xb7 band " + kit::fmt1v(centi(p + 5), 1) + " \xc2\xb0" "C";
            }
            break;
        case 0x313F:
            if (L == 9) {
                const int yr = p[7] << 8 | p[8];
                std::snprintf(hx, sizeof hx, "%02d:%02d", p[4] & 0x1F, p[3]);
                w = std::string("clock ") + hx + " " + std::to_string(p[5]) + "/" + std::to_string(p[6]) + "/" + std::to_string(yr);
            } else if (L == 1) w = "clock request";
            break;
        case 0x0009:
            if (L >= 2) w = std::string("relay failsafe ") + (p[1] ? "on" : "off");
            break;
        case 0x1FD4:
            if (L >= 3) w = "OpenTherm ticker " + std::to_string(p[1] << 8 | p[2]);
            break;
        default: break;
    }
    if (w.empty()) { std::snprintf(hx, sizeof hx, "%04X", cmd); w = std::string("command ") + hx; }
    std::snprintf(hx, sizeof hx, "%04X", cmd);
    r.fact("command", hx);
    r.extra = w;
    out.push_back(r);
    return true;
}

/** UART bytes from `pos` (a 0 start bit, 8 bits LSB first, a 1 stop bit) until the framing breaks. */
inline std::vector<uint8_t> uartBytes(const Bits& b, size_t pos, size_t maxBytes) {
    std::vector<uint8_t> o;
    while (pos + 10 <= b.size() && o.size() < maxBytes) {
        if (b[pos] != 0 || b[pos + 9] != 1) break;
        uint8_t v = 0; for (int i = 0; i < 8; ++i) v |= uint8_t(b[pos + 1 + size_t(i)] << i);
        o.push_back(v);
        pos += 10;
    }
    return o;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    // the UART form of 55 FF 00 — 0 10101010 1 · 0 11111111 1 · 0 00000000 1
    static const uint32_t anchor = 0x1557FC01;   // 30 bits: 0101010101 0111111111 0000000001
    for (const Bits& row : nrzRowsClean(b, 26.04, 12, 200)) {
        for (size_t s : kit::findAll(row, anchor, 30)) {
            const auto by = uartBytes(row, s + 30, 120);
            if (by.size() < 3 + 18 || by[0] != 0x33 || by[1] != 0x55 || by[2] != 0x53) continue;
            std::vector<uint8_t> m;
            bool ok = true;
            size_t k = 3;
            for (; k + 1 < by.size() && by[k] != 0x35; k += 2) {
                uint8_t v = 0;
                for (int h = 0; h < 2 && ok; ++h)
                    for (int bit = 7; bit >= 1; bit -= 2) {
                        const int a = (by[k + size_t(h)] >> bit) & 1, c = (by[k + size_t(h)] >> (bit - 1)) & 1;
                        if (a == c) { ok = false; break; }
                        v = uint8_t(v << 1 | (a == 0));           // 01 = 1
                    }
                if (!ok) break;
                m.push_back(v);
            }
            if (!ok || k >= by.size() || by[k] != 0x35) continue;   // the footer closes it
            if (message(m, out)) return true;
        }
    }
    return false;
}

} // namespace ramses

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  WATTS VISION (BT-D03-RF thermostats and the central unit; TI CC110L radio) — clean-room rewrite 2026-12-02
//  (docs/v12/CLEAN-ISM.md). Sources: the corpus write-up watts_vision_cc110l_analysis.md (a public protocol analysis:
//  physical layer, both CRCs, the record grammar) and README, the TI CC110L datasheet (its packet engine), the reveng
//  CRC catalogue, our own CRC checks. 868.3 MHz 2-FSK, 38.4 kbit/s NRZ, bytes MSB first; AA… then the sync word twice,
//  D3 91 D3 91. Packet: LEN (bytes from SRC to CRC A) · SRC 4 · C6 · DST 4 · records · CRC A (CRC-16/MODBUS over SRC …
//  records, low byte first) · CRC B (CRC-16/CMS, poly 0x8005 init 0xFFFF unreflected, over LEN … CRC A, high byte
//  first — the radio's own). Both CRCs are required. Records: a tag byte (0 ends), then (tag >> 6) + 1 value bytes.
//  Known tags: 03 pairing slot · DF packed state (4) · 3B status · 4B room temperature (tenths °F; 0x084C none) · 5E a
//  second (floor) temperature · 8A set point (tenths °F) + its bank (0 comfort, 1 off, 2 frost, 3 eco, 4 boost, 8 / 0B
//  scheduled comfort / eco, 10 manual — provisional) · 8D report flags · 8E set-point range (whole °C) + regulation
//  sensor · CC floor limits · 4C diagnostics. Short packets (LEN 0x14) are the central unit's commands to a thermostat;
//  long ones (0x22) a thermostat's status.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace wattsvis {

inline uint16_t crcCms(const uint8_t* d, size_t n) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < n; ++i) { c ^= uint16_t(d[i] << 8); for (int k = 0; k < 8; ++k) c = uint16_t(c & 0x8000 ? (c << 1) ^ 0x8005 : c << 1); }
    return c;
}
inline std::string hexOf(const uint8_t* p, size_t n) { std::string s; char b[4]; for (size_t i = 0; i < n; ++i) { std::snprintf(b, sizeof b, "%02x", p[i]); s += b; } return s; }
inline double fTenthsToC(int raw) { return (raw / 10.0 - 32.0) / 1.8; }

inline bool packet(const std::vector<uint8_t>& by, std::vector<Reading>& out) {
    const size_t len = by[0];
    if (len < 13 || by.size() < len + 3) return false;
    const uint8_t* src = by.data() + 1;
    if (by[5] != 0xC6) return false;
    const size_t recEnd = 1 + len - 2;                             // index of CRC A
    const uint16_t crcA = kit::crc16r(src, len - 2, 0xA001, 0xFFFF);
    if ((crcA & 0xFF) != by[recEnd] || (crcA >> 8) != by[recEnd + 1]) return false;
    const uint16_t crcB = crcCms(by.data(), len + 1);
    if ((crcB >> 8) != by[len + 1] || (crcB & 0xFF) != by[len + 2]) return false;
    const uint8_t* dst = by.data() + 6;
    const bool command = len == 0x14;
    Reading r;
    r.kind = "sensor"; r.make = "Watts"; r.model = command ? "Vision central unit" : "Vision thermostat";
    // ★★ ROW KEY = THE PRE-REWRITE BUILD'S (12-02, b101-ism-evohome; black box over the corpus): trackers, nicknames and day logs stay continuous across the upgrade.
    //   The SENDER, upper-case hex: a central unit's command keyed by its addressee read as a new device per thermostat.
    { std::string id = hexOf(src, 4); for (char& ch : id) ch = char(std::toupper((unsigned char)ch)); r.pubId = id; }
    r.fact("direction", command ? "command" : "status");
    r.fact("to", hexOf(dst, 4).c_str());
    std::string w;
    double setF = NAN; int bank = -1;
    for (size_t i = 10; i < recEnd;) {
        const int tag = by[i];
        if (tag == 0) break;
        const size_t n = size_t(tag >> 6) + 1;
        if (i + 1 + n > recEnd) return false;
        const uint8_t* v = by.data() + i + 1;
        switch (tag) {
            case 0x03: w += std::string(w.empty() ? "" : " \xc2\xb7 ") + "slot " + std::to_string(v[0]); r.fact("slot", (long long)v[0]); break;
            case 0xDF: r.fact("state", hexOf(v, 4).c_str()); break;
            case 0x4B: { const int t = v[0] << 8 | v[1]; if (t != 0x084C) r.tempC = fTenthsToC(t); break; }
            case 0x8A: setF = (v[0] << 8 | v[1]) / 10.0; bank = v[2]; break;
            default: break;
        }
        i += 1 + n;
    }
    if (setF == setF) {
        static const char* const banks[] = {"comfort", "off", "frost", "eco", "boost"};
        const std::string bw = bank >= 0 && bank <= 4 ? banks[bank] : bank == 8 ? "scheduled comfort" : bank == 0x0B ? "scheduled eco"
                             : bank == 0x10 ? "manual" : "bank " + std::to_string(bank);
        w += std::string(w.empty() ? "" : " \xc2\xb7 ") + "set " + kit::fmt1v((setF - 32) / 1.8, 1) + " \xc2\xb0" "C (" + bw + ")";
    }
    r.extra = w.empty() ? (command ? "command" : "status") : w;
    out.push_back(r);
    return true;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& row : nrzRowsClean(b, 26.04, 48, 120)) {   // no whitening: zero runs of 18+ bits happen (a 00 00 state)
        for (size_t s : kit::findAll(row, 0xD391D391u, 32)) {
            const size_t at = s + 32;
            if (at + 8 * 16 > row.size()) continue;
            const int len = int(bitsAt(row, at, 8));
            if (len < 13 || len > 60 || at + size_t(len + 3) * 8 > row.size()) continue;
            if (packet(bytesAt(row, at, len + 3), out)) return true;
        }
    }
    return false;
}

} // namespace wattsvis

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  FUNKBUS / INSTAFUNK WALL AND HAND REMOTES (Insta GmbH; sold by Berker, Gira, Jung …) — clean-room rewrite 2026-12-02
//  (docs/v12/CLEAN-ISM.md). Sources: the Insta "instafunk RX/TX-Modul" field list as published by the community (first
//  written up by Markus Sattler, 2021), the corpus, our own decoding; the check rule is the spec writer's own GF(2)
//  restatement, verified on every corpus frame. 433.42 MHz OOK: a ~4 ms start mark, then 48 bits biphase-mark coded —
//  the level changes at every bit boundary, and once more in the middle of a 1 (a 0 is one ~1 ms run, a 1 two ~500 µs
//  runs); polarity means nothing. Every field LSB first: type 4 (4 = remote) · subtype 4 (3) · serial 20 · ? 2 ·
//  battery low 1 · ? 2 · button 3 · group 2 (0–2 = A–C, 3 = scenes) · ? 1 · action 2 (stop, off, on, scene) · repeat 1 ·
//  long press 1 · parity 1 (even over bits 0–43) · check 4. Check: fold bits 0–42 by position mod 4 (x3 = XOR of
//  positions ≡ 0, x2 ≡ 1, x1 ≡ 2, x0 ≡ 3); bits 44–47 as received must be x3⊕x1, x3, x2⊕x0, x0. ~13 bits with the fixed
//  type: a frame heard once is shown once heard twice (confirm).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace instafunk {

/** The 48-bit frames of a run list: a ≥ 3 ms mark, then biphase-mark runs. */
inline std::vector<Bits> frames(const Runs& r) {
    std::vector<Bits> out;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i] < 3000 || r[i] > 6000) continue;
        Bits bits; bool half = false, ok = true;
        size_t k = i + 1;
        for (; k < r.size() && bits.size() < 48; ++k) {
            const int a = std::abs(r[k]);
            if (a >= 330 && a <= 740) { if (half) { bits.push_back(1); half = false; } else half = true; }
            else if (a > 740 && a <= 1450) { if (half) { ok = false; break; } bits.push_back(0); }
            else break;   // the gap (or noise) ends it
        }
        if (!ok) continue;
        if (bits.size() == 47) {
            // the last bit ran into the silence: a pending half = 1; otherwise try both (the check decides)
            if (half) { bits.push_back(1); out.push_back(bits); }
            else { Bits b0 = bits; b0.push_back(0); out.push_back(b0); bits.push_back(1); out.push_back(bits); }
        } else if (bits.size() == 48 && !half) out.push_back(bits);
        i = k - 1;
    }
    return out;
}

inline bool checks(const Bits& s) {
    int par = 0; for (int i = 0; i <= 43; ++i) par ^= s[size_t(i)];
    if (par) return false;
    int x[4] = {0, 0, 0, 0};                       // x[3] = positions ≡ 0, x[2] ≡ 1, x[1] ≡ 2, x[0] ≡ 3
    for (int i = 0; i <= 42; ++i) x[3 - (i & 3)] ^= s[size_t(i)];
    return s[44] == (x[3] ^ x[1]) && s[45] == x[3] && s[46] == (x[2] ^ x[0]) && s[47] == x[0];
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    if (b.ook.empty()) return false;
    const auto fs = frames(b.ook);
    for (const Bits& s : fs) {
        if (!checks(s) || bitsAtLsb(s, 0, 4) != 4 || bitsAtLsb(s, 4, 4) != 3) continue;
        const uint32_t serial = bitsAtLsb(s, 8, 20);
        if (serial == 0 || serial == 0xFFFFF) continue;
        const int button = int(bitsAtLsb(s, 33, 3)), group = int(bitsAtLsb(s, 36, 2)), action = int(bitsAtLsb(s, 39, 2));
        const int repeat = s[41], longPress = s[42];
        Reading r = homeRemote("Funkbus", "", 0x0FB, serial);
        static const char* const acts[] = {"stop", "off", "on", "scene"};
        r.button = std::to_string(button) + (group == 3 ? " (scenes)" : std::string(" group ") + char('A' + group));
        r.extra = std::string(acts[action]) + (longPress ? " \xc2\xb7 long press" : "");
        r.battOk = s[30] ? 0 : 1;
        r.fact("button", (long long)button); r.fact("group", (long long)group); r.fact("action", (long long)action);
        r.fact("repeat", (long long)repeat); r.fact("long", (long long)longPress);
        r.confirm = !kit::twice(fs, s);
        out.push_back(r);
        return true;
    }
    return false;
}

} // namespace instafunk

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  WATTS WFHT-RF room thermostat (an ADEV design, France; underfloor-heating controllers) — 433.92 MHz OOK PWM: a ~6 ms
//  sync mark, then 54 bits, a ~600 µs mark (then ~260 µs gap) = 1, a ~260 µs mark (then ~600 µs) = 0. Facts: the
//  rtl_433_tests watts_thermostat README (manual + pulse captures) and rtl_433's watts_thermostat.c notes (read for
//  facts only; protocol work by Ådne Hovda and Christian Zuckschwerdt). Fields, each LSB first: preamble 0x5A (as sent
//  MSB first: 1010 0101) · ID 16 · flags 4 (bit 0 pairing) · temperature 9 bits × 0.1 °C · set point 9 × 0.1 °C ·
//  check 8 = the sum of the ID's, flags', temperature's and set point's bytes (low and high). A weak check: believed
//  when the burst holds two identical frames, else shown once heard twice (confirm).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace wattsrf {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    const Runs& r = b.ook;
    std::vector<Bits> frames;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i] < 4000 || r[i] > 8000) continue;
        Bits f;
        size_t k = i + 1;
        for (; k + 1 < r.size() && f.size() < 54; k += 2) {
            const int g = -r[k], m = r[k + 1];
            if (g < 120 || g > 900 || m <= 0) break;
            if (m >= 150 && m < 450) f.push_back(0); else if (m >= 450 && m <= 900) f.push_back(1); else break;
        }
        if (f.size() == 54 && bitsAt(f, 0, 8) == 0xA5) frames.push_back(f);
        i = k - 1;
    }
    for (const Bits& f : frames) {
        const int id = int(bitsAtLsb(f, 8, 16)), flags = int(bitsAtLsb(f, 24, 4));
        const int t = int(bitsAtLsb(f, 28, 9)), sp = int(bitsAtLsb(f, 37, 9)), chk = int(bitsAtLsb(f, 46, 8));
        const int sum = (id & 0xFF) + (id >> 8) + flags + (t & 0xFF) + (t >> 8) + (sp & 0xFF) + (sp >> 8);
        if ((sum & 0xFF) != chk || (id == 0 && t == 0 && sp == 0)) continue;
        if (t > 500 || sp > 400) continue;
        Reading rd;
        rd.kind = "sensor"; rd.make = "Watts"; rd.model = "WFHT-RF thermostat";
        rd.pubId = std::to_string(id);
        rd.tempC = t / 10.0;
        rd.extra = "set " + kit::fmt1v(sp / 10.0, 1) + " \xc2\xb0" "C";
        if (flags & 1) rd.extra += " \xc2\xb7 pairing";
        rd.confirm = std::count(frames.begin(), frames.end(), f) < 2;
        rd.fact("id", (long long)id); rd.fact("setpoint_C", sp / 10.0); rd.fact("pairing", (long long)(flags & 1)); rd.fact("flags", (long long)flags);
        out.push_back(rd);
        return true;
    }
    return false;
}

} // namespace wattsrf

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  WATTS WFHT-LCD-RF underfloor-heating thermostat (the newer, CC1101-based generation) — 433.92 MHz (+~73 kHz) OOK
//  Manchester, ~2 170 chips/s (~461 µs). Facts: Steven Bontius, "WATTS_WFHT_RF_PROTOCOL.md"
//  (github.com/StevenBontius/watts-wfht-ha, docs/), cross-checked with rtl_433's watts_wfht_rf.c notes. Preamble
//  2A AA AA AA, sync D3 91 D3 91, then 16 bytes: length 0D · FF FF FE · mode (bit 0 pairing, bit 1 heat, the rest 0)
//  · device ID 3 · temperature 16 BE × 0.1 °C · set point 16 BE × 0.1 °C · call for heat (0 / 100) · CRC-8 (poly
//  0xE6, init 0, over length … set point, then XOR 0xBE and the call-for-heat byte) · CRC-16 (poly 0x8005, init 0xFFFF)
//  over length … CRC-8.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace wattslcd {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& d : kit::manchesterRows(b, 460.8, 150)) {
        for (size_t s : kit::findAll(d, 0xD391D391u, 32)) {
            if (s + 32 + 128 > d.size()) break;
            const auto by = bytesAt(d, s + 32, 16);
            if (by[0] != 0x0D || by[1] != 0xFF || by[2] != 0xFF || by[3] != 0xFE || (by[4] & 0xFC)) continue;
            if ((by[5] | by[6] | by[7]) == 0) continue;
            if (uint8_t(crc8(by.data(), 12, 0xE6, 0) ^ 0xBE ^ by[12]) != by[13]) continue;
            if (crc16(by.data(), 14, 0x8005, 0xFFFF) != uint16_t(by[14] << 8 | by[15])) continue;
            const double t = int16_t(by[8] << 8 | by[9]) / 10.0, sp = int16_t(by[10] << 8 | by[11]) / 10.0;
            Reading r;
            r.kind = "sensor"; r.make = "Watts"; r.model = "WFHT-LCD-RF thermostat";
            char ib[12]; std::snprintf(ib, sizeof ib, "%02X:%02X:%02X", by[5], by[6], by[7]); r.pubId = ib;
            r.tempC = t;
            r.extra = std::string(by[4] & 2 ? "heat" : "cool") + " to " + kit::fmt1v(sp, 1) + " \xc2\xb0" "C" +
                      (by[12] ? (by[4] & 2 ? " \xc2\xb7 calling for heat" : " \xc2\xb7 calling for cooling") : "") +
                      (by[4] & 1 ? " \xc2\xb7 pairing" : "");
            r.fact("setpoint_C", sp); r.fact("mode", by[4] & 2 ? "heat" : "cool"); r.fact("pairing", by[4] & 1 ? "true" : "false");
            r.fact("call_for_heat", (long long)by[12]);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace wattslcd

/** PWM words of an OOK burst: a mark of ~`oneUs` = 1, ~`zeroUs` = 0 (each ±`tol`), every gap under `gapMax`; a longer gap
 *  (or a mark out of range) ends the word. */
inline std::vector<Bits> pwmWords(const Runs& r, double oneUs, double zeroUs, double tol, double gapMax) {
    std::vector<Bits> rows(1);
    for (size_t i = 0; i < r.size(); ++i) {
        const int d = r[i];
        if (d > 0) {
            if (std::fabs(d - oneUs) <= tol) rows.back().push_back(1);
            else if (std::fabs(d - zeroUs) <= tol) rows.back().push_back(0);
            else if (!rows.back().empty()) rows.emplace_back();
        } else if (-d > gapMax && !rows.back().empty()) rows.emplace_back();
    }
    if (rows.back().empty()) rows.pop_back();
    return rows;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  FERON LED-light remotes — 433.92 MHz OOK PWM: a 750 µs mark + 350 µs gap = 1, 350 + 750 = 0; 32 bits, then a 500 µs
//  gap, a 500 µs mark and ~4.5 ms, repeated. ID 16 · command 8 (0x85 on, 0x84 off, 0x86 brighter, 0x87 dimmer, 0x82
//  mode) · the command inverted. Facts: the Flipper Zero firmware's protocol notes (lib/subghz/protocols/feron.c) as
//  given in rtl_433's feron.c notes (read for facts only). A weak check (the inverted byte): two identical words in the
//  burst before it is believed — as rtl_433 itself asks. SECRET (a remote).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace feron {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    std::vector<Bits> rows = pwmWords(b.ook, 750, 350, 150, 1000);
    for (auto& w : rows) if (w.size() == 33) w.pop_back();   // the 500 µs end mark can read as a 33rd bit
    for (const Bits& w : rows) {
        if (w.size() != 32 || !kit::twice(rows, w)) continue;
        const uint32_t v = bitsAt(w, 0, 32);
        const int cmd = int(v >> 8 & 0xFF);
        if (((v ^ (v >> 8)) & 0xFF) != 0xFF) continue;
        Reading r = homeRemote("Feron", "LED light remote", 0xFE0, v >> 16);
        const char* c = cmd == 0x85 ? "on" : cmd == 0x84 ? "off" : cmd == 0x86 ? "brighter" : cmd == 0x87 ? "dimmer" : cmd == 0x82 ? "mode" : nullptr;
        char hx[16]; std::snprintf(hx, sizeof hx, "command %02X", cmd);
        r.extra = c ? c : hx;
        r.fact("command", (long long)cmd);
        out.push_back(r);
        return true;
    }
    return false;
}

} // namespace feron

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  POWER SMART blind remotes — 433.92 MHz OOK Manchester, 225 µs half-bits (1 = mark then gap), 64 bits sent 8 times.
//  Facts: the Flipper Zero firmware's notes (lib/subghz/protocols/power_smart.c) as given in rtl_433's power_smart.c
//  (read for facts only). FD · K CCCCCC D / DDDDDDD K (K = the button's two bits, first and last: 1 down, 2 up, 3 stop;
//  C = 6-bit channel) · Y · AA · the two K…K bytes inverted · W, where Y = ~W − 1. 16 fixed bits, a 16-bit inverted copy
//  and the Y/W pair: shown at once. SECRET (the C D Y bits are the remote's address).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace powersmart {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& d : kit::manchesterRows(b, 225, 64)) {
        for (size_t s : kit::findAll(d, 0xFD, 8)) {
            if (s + 64 > d.size()) break;
            const auto by = bytesAt(d, s, 8);
            if (by[4] != 0xAA || (by[1] ^ by[5]) != 0xFF || (by[2] ^ by[6]) != 0xFF || by[3] != uint8_t(~by[7] - 1)) continue;
            const int button = ((by[1] >> 6) & 2) | (by[2] & 1), channel = (by[1] >> 1) & 0x3F;
            const uint32_t id = ((uint32_t(by[1] & 0x7F) << 7 | (by[2] >> 1)) << 8) | by[3];
            Reading r = homeRemote("Power Smart", "blind remote", 0x957, id);
            static const char* const ctl[4] = {"?", "down", "up", "stop"};
            r.button = std::to_string(channel);
            r.extra = ctl[button];
            r.fact("channel", (long long)channel); r.fact("button", (long long)button);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace powersmart

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  MARTEC MPLCD ceiling-fan / light remotes — 433.92 MHz OOK PWM (a ~300 µs mark = 1, ~650 µs = 0), 22 bits, repeated.
//  Facts: rtl_433 PR #3133 and its martec_mplcd.c notes (read for facts only). 1000 · channel 4 (bit-reversed,
//  inverted) · dimmer 7 (0 off, 1–41 on, 1 the brightest) · fan 2 (off, high, medium, low) · 1 unknown · check 4 = the
//  sum of the four nibbles from bit 1. A 4-bit check: two identical rows in the burst, and not all zero.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace martec {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    const std::vector<Bits> rows = pwmWords(b.ook, 320, 676, 150, 900);
    for (const Bits& w : rows) {
        if (w.size() != 22 || !kit::twice(rows, w) || bitsAt(w, 0, 4) != 0x8) continue;
        const auto by = kit::packBits(w, 1, 21);
        const int sum = ((by[0] >> 4) + (by[0] & 0xF) + (by[1] >> 4) + (by[1] & 0xF)) & 0xF;
        if (sum != ((by[2] >> 3) & 0xF) || (by[0] == 0 && by[1] == 0)) continue;
        int ch = (~by[0] >> 1) & 0xF; ch = ((ch & 1) << 3) | ((ch & 2) << 1) | ((ch & 4) >> 1) | ((ch & 8) >> 3);
        int dim = ((by[0] & 1) << 6) + ((by[1] >> 2) & 0x3F);
        if (dim > 41) continue;
        if (dim > 0) dim = 42 - dim;
        static const char* const fan[4] = {"off", "high", "medium", "low"};
        Reading r = homeRemote("Martec", "fan remote", 0x3A7, uint64_t(ch));
        r.button = std::to_string(ch);
        r.extra = (dim ? "light " + std::to_string(dim * 100 / 41) + " %" : std::string("light off")) + " \xc2\xb7 fan " + fan[by[1] & 3];
        r.fact("dimmer", (long long)dim); r.fact("speed", fan[by[1] & 3]);
        out.push_back(r);
        return true;
    }
    return false;
}

} // namespace martec

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  FSL CRICKET SCOREBOARD controller (a club's wireless scoreboard; the radio link to each field of digits) — 433.95
//  MHz FSK, 528 µs chips. Facts: David Woodhouse's analysis in rtl_433's fsl_scoreboard.c notes (read for facts only).
//  A 38-chip alternating preamble, then ten 72-chip blocks: 111 · 32 Manchester bits (01 = 1) · 1 more bit · 000 —
//  the bits as nibbles 3 F 2 H 1 T 0 U: field ID F, then hundreds, tens, units (F = blank), each after its position
//  marker. The markers are the check; two identical blocks are asked for.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace fsl {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& row : kit::nrzRowsAny(b, 528, 8, 140)) {
        std::vector<uint32_t> got;
        for (size_t s : kit::findAll(row, 0x7, 3)) {
            const Bits d = kit::manchesterAt(row, s + 3, 32);
            if (d.size() != 32) continue;
            const uint32_t v = bitsAt(d, 0, 32);
            if ((v & 0xF0F0F0F0u) != 0x30201000u) continue;
            got.push_back(v);
        }
        for (uint32_t v : got) {
            if (std::count(got.begin(), got.end(), v) < 2) continue;
            const int field = (v >> 24) & 0xF, h = (v >> 16) & 0xF, t = (v >> 8) & 0xF, u = v & 0xF;
            if ((h != 0xF && h > 9) || (t != 0xF && t > 9) || (u != 0xF && u > 9)) continue;
            const int value = (h == 0xF ? 0 : h * 100) + (t == 0xF ? 0 : t * 10) + (u == 0xF ? 0 : u);
            Reading r;
            r.kind = "sensor"; r.make = "FSL"; r.model = "cricket scoreboard";
            r.pubId = std::to_string(field);
            r.extra = "field " + std::to_string(field) + " shows " + std::to_string(value);
            r.fact("id", (long long)field); r.fact("value", (long long)value);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace fsl

/** The home-automation families, strongest checks first. */
inline bool decodeHomeauto(const Burst& b, std::vector<Reading>& out) {
    if (insteon::decode(b, out)) return true;
    if (danfoss::decode(b, out)) return true;
    if (ramses::decode(b, out)) return true;
    if (wattslcd::decode(b, out)) return true;
    if (wattsvis::decode(b, out)) return true;
    if (powersmart::decode(b, out)) return true;
    if (instafunk::decode(b, out)) return true;
    if (adlm::decode(b, out)) return true;
    if (wattsrf::decode(b, out)) return true;
    if (feron::decode(b, out)) return true;
    if (fsl::decode(b, out)) return true;
    if (martec::decode(b, out)) return true;
    return false;
}

/** ★ Where each home-automation family transmits (bandPlausible). `false` = refuse. */
inline bool homeautoBandOk(const Reading& r, double f) {
    if (r.make == "Honeywell" && r.model == "evohome") return f >= 863e6 && f <= 870e6;
    if (r.make == "Watts" && r.model == "WFHT-RF thermostat") return f >= 433.0e6 && f <= 435.0e6;
    if (r.make == "Funkbus") return f >= 433.0e6 && f <= 435.0e6;
    if (r.make == "FSL") return f >= 433.0e6 && f <= 435.0e6;
    if (r.make == "Feron" || r.make == "Power Smart" || r.make == "Martec") return f >= 433.0e6 && f <= 435.0e6;
    if (r.make == "ADLM FPRF") return f >= 433.0e6 && f <= 435.0e6;
    if (r.make == "Insteon") return (f >= 902e6 && f <= 928e6) || (f >= 863e6 && f <= 870e6);
    return true;
}

} // namespace vibeism
