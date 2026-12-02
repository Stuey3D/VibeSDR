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
    if (evohome::decode(b, out)) return true;
    if (wattslcd::decode(b, out)) return true;
    if (wattsvision::decode(b, out)) return true;
    if (powersmart::decode(b, out)) return true;
    if (funkbus::decode(b, out)) return true;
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
