// vibe_ism_security.h — V12 ISM decoder: ALARM SENSORS (door / window contacts, motion, smoke, glass break) and alarm
// remotes: Interlogix / GE / UTC, Honeywell 5800 and 2GIG, X10 Security, DSC, SimpliSafe, a generic 433 MHz motion
// kit, Paradox, Honeywell ActivLink.
//
// ★★★ SOURCES: each family cites its own above its decoder. The Interlogix, Honeywell 5800 / 2GIG and X10 Security
//     decoders were rewritten clean-room on 2026-12-02 from a facts-only specification (patents, a DEF CON talk, public
//     descriptions, our own measurements of the corpus) — docs/v12/CLEAN-ISM.md.
// ★★★ PRIVACY: an alarm sensor's serial is what an intruder would need to spoof or jam it — SECRET (Reading::secret,
//     hashed by the Tracker). Shown: "Alarm sensor #3 · Interlogix motion · inputs 1 open · battery OK".
#pragma once
#include "vibe_ism_kit.h"

namespace vibeism {

/** The common shape of an alarm reading: kind "security", secret, a family tag in the secret id's top bits. */
inline Reading alarmReading(const char* make, const std::string& model, uint64_t family, uint64_t id) {
    Reading r;
    r.kind = "security"; r.make = make; r.model = model;
    r.secret = true; r.secretId = (family << 40) | (id & 0xFFFFFFFFFFull);
    return r;
}
inline void addWord(std::string& s, const std::string& w) { if (!w.empty()) s += (s.empty() ? "" : " \xc2\xb7 ") + w; }

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  INTERLOGIX / GE / UTC (ITI) 319.5 MHz SENSORS — clean-room rewrite 2026-12-02 (docs/v12/CLEAN-ISM.md). Source: US
//  patent 5,761,206 (the packet, bit by bit, and its two parity bits), community notes on the device-type codes, our own
//  measurements. OOK, pulse-position: short marks (~125 µs; our envelope reads 132–156), the SPACE after a mark is the
//  bit, ~122 µs = 0, ~244 µs = 1 (we read 88–112 / 212–232). Patent bit numbering: 12 sync 0s (bits 3–14), a start 1
//  (bit 15), then — each field LSB first — sensor ID 20 (16–35) · device type 4 (36–39) · trigger count 3 (40–42) ·
//  battery low (43) · inputs F1–F4 as latch / level pairs (44–51) · F5 latch / level (52–53) · F5 negative latch (54) ·
//  parity 55 · parity 56 · programmable 57 · then stop bits. Anchor: seven sync 0s and the start 1 (00000001).
//  Check: the XOR of the odd bits 15…55 is 0 and the XOR of the even bits 16…56 is 1 — only 2 bits, so the device type
//  must also be a known code, the ID neither all 0s nor all 1s, and the status bits (40–55) not all one value; a frame
//  heard once is shown once heard twice (confirm). A level of 1 = open / active.
//  Key fobs (type 0xF) carry a button in bits 44–46 instead (community observation; no fob in the corpus — provisional).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace iti {

inline const char* typeWord(int t) {
    switch (t) {
        case 0x2: return "smoke";        case 0x3: return "panic button"; case 0x4: return "motion";
        case 0x6: return "heat";         case 0x9: case 0xD: return "glass break";
        case 0xA: return "contact";      case 0xE: return "freeze";       case 0xF: return "key fob";
        default: return nullptr;
    }
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    if (b.ook.empty()) return false;
    const auto rows = kit::ppmRows(b.ook, 122, 244, 420, 70, 260, 0.45);
    for (const Bits& row : rows) {
        for (size_t s : kit::findAll(row, 0x01, 8)) {
            const size_t p = s + 7;                                // the start bit (patent bit 15)
            if (p + 42 > row.size()) break;
            /* ★★ (12-02, the all-family sweep: 25 % of Schrader EG53MA4 tyre frames read as "smoke") the message is 57–64
             *  bits (spec 09) and then a gap: a row running on past bit 64 is some other sender's longer frame */
            if (row.size() > p + (64 - 15) + 1) continue;
            {   // …and it is preceded by its 12 sync 0s (bits 3–14; one may be lost to the slicer)
                size_t z = 0; while (z < p && !row[p - 1 - z]) ++z;
                if (z < 11) continue;
            }
            auto bit = [&](int n) { return int(row[p + size_t(n - 15)]); };
            int odd = 0, even = 0;
            for (int n = 15; n <= 55; n += 2) odd ^= bit(n);
            for (int n = 16; n <= 56; n += 2) even ^= bit(n);
            if (odd != 0 || even != 1) continue;
            uint32_t id = 0; for (int k = 0; k < 20; ++k) id |= uint32_t(bit(16 + k)) << k;
            int type = 0; for (int k = 0; k < 4; ++k) type |= bit(36 + k) << k;
            const char* tw = typeWord(type);
            if (!tw || id == 0 || id == 0xFFFFF) continue;
            int ones = 0; for (int n = 40; n <= 55; ++n) ones += bit(n);
            if (ones == 0 || ones == 16) continue;
            Reading r = alarmReading("Interlogix", tw, 0x101, uint64_t(type) << 20 | id);
            std::string inputs, w;
            if (type == 0xF) {
                const int k = bit(44) << 2 | bit(45) << 1 | bit(46);   // (44,45,46)
                const char* bt = k == 0b010 ? "1" : k == 0b100 ? "2" : k == 0b110 ? "3" : k == 0b001 ? "4" : k == 0b101 ? "5 (lock + unlock)" : nullptr;
                w = bt ? std::string("button ") + bt : "button press";
            } else {
                std::string open;
                for (int f = 0; f < 5; ++f) {
                    const int lv = bit(45 + 2 * f);
                    inputs += char('0' + lv);
                    if (lv) open += (open.empty() ? "" : "+") + std::to_string(f + 1);
                }
                w = open.empty() ? "inputs closed" : "input" + std::string(open.size() > 1 ? "s " : " ") + open + " open";
                r.battOk = bit(43) ? 0 : 1;
                r.fact("inputs", inputs.c_str());
            }
            r.extra = w;
            r.fact("device", tw);
            int copies = 0;
            for (const Bits& o : rows) if (o.size() >= row.size() && std::search(o.begin(), o.end(), row.begin() + long(p), row.begin() + long(p + 42)) != o.end()) ++copies;
            r.confirm = copies < 2;
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace iti

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  HONEYWELL / ADEMCO 5800 SERIES AND 2GIG / RESOLUTION PRODUCTS 345 MHz SENSORS — clean-room rewrite 2026-12-02
//  (docs/v12/CLEAN-ISM.md). Sources: Logan Lamb, "Home Insecurity", DEF CON 22 (2014); the corpus READMEs; our own
//  decoding. OOK Manchester, half-bits ~136 µs (2GIG) to ~150 µs (Honeywell 5811); chip pair 01 = 1, 10 = 0. The lead-in
//  is a long alternating run ending …0101 0110 (24 raw chips 0x555556 = Manchester 1111…10); then 48 bits (longer
//  frames keep the same first 6 bytes): channel / class 4 · serial 20 · event 8 · CRC-16 of bytes 0–3, MSB first, init 0,
//  no final XOR — polynomial 0x8005 on Honeywell 5800, 0x8050 on 2GIG; the one that holds names the family. An all-zero
//  frame passes either: refused. Event bits: 7 contact open · 6 case open (tamper) · 5 reed open · 4 alarm · 3 battery
//  low · 2 check-in (supervision). The chip alignment is tried around the anchor; the CRC picks the right one.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace ademco {

inline uint16_t crc16msb(const uint8_t* d, size_t n, uint16_t poly) {
    uint16_t c = 0;
    for (size_t i = 0; i < n; ++i) { c ^= uint16_t(d[i] << 8); for (int k = 0; k < 8; ++k) c = uint16_t(c & 0x8000 ? (c << 1) ^ poly : c << 1); }
    return c;
}

/** Half-bit chips of a run list with our envelope's mark widening taken off: the half-bit and the widening come from
 *  the burst's own single-width marks and spaces (a single mark reads ~176 µs and a single space ~96 µs at a 136 µs
 *  half-bit on the corpus's 5816 — rounding the raw widths read a 216 µs mark as two chips). */
inline std::vector<Bits> chipRows(const Runs& r) {
    std::vector<int> m, s;
    for (int d : r) { if (d > 0 && d < 260) m.push_back(d); else if (d < 0 && -d < 200) s.push_back(-d); }
    std::vector<Bits> out;
    if (m.size() < 12 || s.size() < 12) return out;
    std::nth_element(m.begin(), m.begin() + long(m.size() / 2), m.end());
    std::nth_element(s.begin(), s.begin() + long(s.size() / 2), s.end());
    const double m1 = m[m.size() / 2], s1 = s[s.size() / 2], half = 0.5 * (m1 + s1), w = 0.5 * (m1 - s1);
    if (half < 110 || half > 175) return out;
    out.emplace_back();
    for (int d : r) {
        const long n = std::lround((d > 0 ? d - w : -d + w) / half);
        if (n < 1 || n > 6) {
            if (n > 6 && !out.back().empty()) out.back().push_back(uint8_t(d > 0));
            if (out.back().size() >= 120) out.emplace_back(); else out.back().clear();
            continue;
        }
        for (long k = 0; k < n; ++k) out.back().push_back(uint8_t(d > 0));
    }
    if (out.back().size() < 120) out.pop_back();
    return out;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    if (b.ook.empty()) return false;
    std::vector<Bits> rows = chipRows(b.ook);
    for (double half : {143.0, 136.0, 150.0}) for (auto& c : kit::nrzRows(b.ook, half, 6, false, 120)) rows.push_back(std::move(c));
    {
        for (const Bits& chips : rows) {
            for (size_t s : kit::findAll(chips, 0x555556, 24)) {
                for (int off : {0, -2, 2}) {
                    const long at = long(s) + 24 + off;
                    if (at < 0 || size_t(at) + 94 > chips.size()) continue;
                    Bits d;
                    for (size_t i = size_t(at); i + 1 < chips.size() && d.size() < 48; i += 2) {
                        if (chips[i] == chips[i + 1]) break;
                        d.push_back(uint8_t(chips[i] == 0));                 // 01 = 1
                    }
                    if (d.size() < 48) continue;
                    const auto by = bytesAt(d, 0, 6);
                    const uint16_t got = uint16_t(by[4] << 8 | by[5]);
                    const bool hw = crc16msb(by.data(), 4, 0x8005) == got, gig = !hw && crc16msb(by.data(), 4, 0x8050) == got;
                    if (!hw && !gig) continue;
                    const uint32_t serial = uint32_t(by[0] & 0xF) << 16 | uint32_t(by[1]) << 8 | by[2];
                    if (serial == 0 && got == 0) continue;
                    const int ch = by[0] >> 4, ev = by[3];
                    Reading r = alarmReading(hw ? "Honeywell" : "2GIG", hw ? "5800 series" : "sensor", 0x102, serial);
                    // ★★ ROW KEY = THE PRE-REWRITE BUILD'S (12-02, b101-ism-evohome; black box over the corpus): trackers, nicknames and day logs stay continuous across the upgrade.
                    //   The 20-bit serial alone; the channel nibble is a fact (r.channel), not part of the key.
                    std::string w = (ev & 0x80) ? "open" : "closed";
                    if (ev & 0x20) addWord(w, "reed open");
                    if (ev & 0x10) addWord(w, "alarm");
                    if (ev & 0x40) addWord(w, "tamper");
                    if (ev & 0x04) addWord(w, "check-in");
                    r.extra = w;
                    r.battOk = (ev & 0x08) ? 0 : 1;
                    r.channel = ch;
                    r.fact("channel", (long long)ch); r.fact("status", (long long)ev);
                    r.fact("open", (long long)((ev >> 7) & 1)); r.fact("case_open", (long long)((ev >> 6) & 1));
                    r.fact("reed", (long long)((ev >> 5) & 1)); r.fact("alarm", (long long)((ev >> 4) & 1));
                    r.fact("check_in", (long long)((ev >> 2) & 1));
                    out.push_back(r);
                    return true;
                }
            }
        }
    }
    return false;
}

} // namespace ademco

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  DSC (Digital Security Controls) contacts, motion, smoke, water — 433.92 MHz OOK, return-to-zero: 500 µs bits, a 250 µs
//  pulse in the second half = 1, none = 0 (the WS4945 / EV-DW4927 double every time). Source: the FCC test report for
//  FCC ID F5300NB912 (the timing and the 48-bit packet: 4 sync 1s, then a 1 before every further 8 bits, status 8 · ESN
//  24 · CRC 8); the CRC — reflected, poly 0xF5, init 0x3D over the 5 bytes, 0 when right — and the status bits (0x02
//  closed, 0x40 heartbeat, 0x08 battery low, 0x10 / ¬0x01 tamper) from rtl_433's dsc.c notes.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace dsc {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    for (double per : {500.0, 1072.0}) {
        for (Bits row : kit::rzRows(b.ook, per, per * 0.25, per * 0.8, per * 9.5)) {
            if (row.size() < 40 || row.size() > 48) continue;
            row.resize(48, 0);                                  // a CRC ending in zeros sends nothing at its end
            if (bitsAt(row, 0, 4) != 0xF || !row[12] || !row[21] || !row[30] || !row[39]) continue;
            uint8_t by[5] = {uint8_t(bitsAt(row, 4, 8)), uint8_t(bitsAt(row, 13, 8)), uint8_t(bitsAt(row, 22, 8)),
                             uint8_t(bitsAt(row, 31, 8)), uint8_t(bitsAt(row, 40, 8))};
            if (by[0] == 0xFF && by[1] == 0xFF && by[2] == 0xFF && by[3] == 0xFF) continue;
            if (kit::crc8r(by, 5, 0xF5, 0x3D) != 0) continue;
            const int st = by[0];
            const uint32_t esn = uint32_t(by[1]) << 16 | uint32_t(by[2]) << 8 | by[3];
            Reading r = alarmReading("DSC", "sensor", 12, esn);
            std::string w = (st & 0x02) ? "closed" : "open";
            const bool tamper = !(st & 0x01) || (st & 0x10);
            if (tamper) addWord(w, "tamper");
            if (st & 0x40) addWord(w, "check-in");
            r.extra = w;
            r.battOk = (st & 0x08) ? 0 : 1;
            r.fact("closed", (long long)((st >> 1) & 1)); r.fact("event", (long long)!(st & 0x40));
            r.fact("tamper", (long long)tamper); r.fact("status", (long long)st);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace dsc

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  SIMPLISAFE (gen 1/2) sensors — 433.92 MHz OOK, every mark and gap a bit: ~500 µs = 0, ~1000 µs = 1; bytes LSB first.
//  Facts: the notes in rtl_433's simplisafe.c (A. Callis): a row arrives inverted, starting CC 5F; inverted, byte 2 =
//  0x88 for a sensor; bytes 3–7 a 5-character ID; byte 8 sequence; byte 9 state (1 contact open, 2 closed, 3 alarm
//  off); byte 10 = sequence + state. Two identical rows are required. (Keypad PIN frames are NEVER decoded here.)
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace simplisafe {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    const auto rows = kit::piwmRows(b.ook, 500, 1000, 0.3);
    for (const Bits& row : rows) {
        if (row.size() != 92 || !kit::twice(rows, row)) continue;
        // ★ 2026-11-12: our PIWM slice (short = 0) IS the notes' "inverted" row — inverting it again read nothing (0/10)
        const Bits& inv = row;
        if (bitsAt(inv, 0, 16) != 0x33A0 || bitsAt(inv, 16, 8) != 0x88) continue;
        const auto by = bytesAt(inv, 0, 11);
        const int seq = kit::rev8(by[8]), state = kit::rev8(by[9]), cs = kit::rev8(by[10]);
        if (((seq + state) & 0xFF) != cs) continue;
        uint64_t id = 0; for (int k = 3; k <= 7; ++k) id = id << 8 | kit::rev8(by[size_t(k)]);
        Reading r = alarmReading("SimpliSafe", "sensor", 13, id);
        r.extra = state == 1 ? "open" : state == 2 ? "closed" : state == 3 ? "alarm off" : "state " + std::to_string(state);
        r.fact("state", (long long)state); r.fact("seq", (long long)seq);
        out.push_back(r);
        return true;
    }
    return false;
}

} // namespace simplisafe

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  GENERIC 433.3 MHz MOTION SENSOR / ALARM (off-brand kits) — OOK PWM: ~888 µs pulse = 1, ~1332–1784 µs = 0, gaps
//  ≤ 1.2 ms, ~1.7 ms between the 8 copies of a 20-bit code, the packets alternating 888/1332 and 1332/1784 µs marks with
//  472 / 920 µs gaps (a constant period). Facts: the notes in rtl_433's generic_motion.c (example codes 80042 arm, 80002
//  disarm, 80008 ping, 800a2 / 800c2 / 800e2 motion). No check: three copies alike, every gap agreeing with its mark.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace genericmotion {

/** Rows of 20 (mark, gap-before) bits: a short mark (~888 µs in one packet, ~1332 in the next) = 1, a long one = 0 —
 *  AND the gap before each mark must say the same (~920 µs before a 1, ~472 before a 0): mark + gap is one bit period,
 *  so a packet whose marks and gaps disagree is not this sender. */
inline std::vector<Bits> rows(const Runs& r) {
    std::vector<Bits> out;
    Bits row; double per = 0;
    auto close = [&] { if (!row.empty()) out.push_back(row); row.clear(); per = 0; };
    for (size_t i = 0; i + 1 < r.size(); ++i) {
        if (r[i] <= 0) continue;
        const int m = r[i];
        const int gapBefore = i ? -r[i - 1] : 99999;
        if (gapBefore > 1500 || row.empty()) {           // a packet's first mark: after the repeat gap
            close();
            if (m >= 700 && m <= 1500) { row.push_back(1); per = m + 920; }   // every packet opens with a 1
            continue;
        }
        const bool one = gapBefore >= 650 && gapBefore <= 1250, zero = gapBefore >= 300 && gapBefore < 650;
        if (!one && !zero) { close(); continue; }
        if (std::fabs(m + gapBefore - per) > 0.15 * per) { close(); continue; }
        row.push_back(one ? 1 : 0);
    }
    close();
    return out;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    const auto rs = rows(b.ook);
    for (const Bits& row : rs) {
        if (row.size() != 20) continue;
        int same = 0; for (const Bits& o : rs) same += o == row;
        if (same < 3) continue;
        const uint32_t code = bitsAt(row, 0, 20);
        if ((code & 0xFFF) == 0 || code == 0xFFFFF || (code >> 8) == 0xFFF) continue;
        Reading r = alarmReading("Generic", "motion sensor", 14, code >> 8);
        const int ev = code & 0xFF;
        r.extra = ev == 0x42 ? "arm" : ev == 0x02 ? "disarm" : ev == 0x08 ? "check-in" : (ev & 0x0F) == 0x02 ? "motion" : "event";
        out.push_back(r);
        return true;
    }
    return false;
}

} // namespace genericmotion

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  X10 SECURITY (DS10 / DS18 door-window, MS10 / MS18 motion, KR10 / KR15 / KR18 key fobs, SH624 remote; "A" models
//  310 MHz, "E" 433.92) — clean-room rewrite 2026-12-02 (docs/v12/CLEAN-ISM.md). Facts: the X10 RF line's NEC-style
//  timing (public X10 RF descriptions), community observations of the codes, our own decoding of the corpus. OOK
//  pulse-position: a ~9 ms sync mark and ~4.5 ms space, then 41 bits, each a ~562 µs mark and a space of ~562 µs (0) or
//  ~1687 µs (1), then a closing mark; ~5 copies ~40 ms apart. Bytes MSB first: ID byte A · A XOR 0x0F · code · NOT code
//  · ID byte B, then an even-parity bit over all 41. Code byte, its bit 0 masked (battery low on sensors): 00/04/40/44
//  door or window open, 80/84/C0/C4 closed (bit 6 tamper, bit 2 set = "min" delay, clear = "max"); 0C/4C motion,
//  8C/CC motion sensor ready again; 06 arm, 86 disarm (fob), 82 disarm (SH624); 26 / 88 panic, 98 panic held;
//  42 / C2 lights A on / off, 46 / C6 lights B on / off.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace x10security {

/** The code byte in words, read by its structure: bit 0 battery (sensors), bit 7 the "off" side of a pair (closed,
 *  ready again, disarm, lights off), bit 6 tamper, bit 2 the delay switch on door sensors / light group B on fobs. */
inline bool isDoor(int c) { return (c & 0x3B) == 0x00; }       // 0 0 x x 0 x 0 0 with bits 6, 7, 2 free
inline bool isMotion(int c) { return (c & 0x3F) == 0x0C; }
inline std::string words(int code) {
    const int c = code & 0xFE;
    const bool off = c & 0x80, tamper = c & 0x40;
    std::string w;
    if (isDoor(c)) {
        w = off ? "closed" : "open";
        addWord(w, (c & 0x04) ? "min delay" : "max delay");
        if (tamper) addWord(w, "tamper");
    } else if (isMotion(c)) {
        w = off ? "motion sensor ready" : "motion";
        if (tamper) addWord(w, "tamper");
    } else if ((c & 0x7B) == 0x42) {
        w = std::string("lights ") + ((c & 0x04) ? "B" : "A") + (off ? " off" : " on");
    } else if ((c & 0x7F) == 0x06) w = off ? "disarm" : "arm";
    else if (c == 0x82) w = "disarm";                               // SH624 remote
    else if (c == 0x26 || c == 0x88) w = "panic";                   // KR18, KR15
    else if (c == 0x98) w = "panic (held)";                         // KR15, held 3 s
    else { char b[16]; std::snprintf(b, sizeof b, "code %02X", code); w = b; }
    return w;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    const Runs& r = b.ook;
    for (size_t i = 0; i + 2 < r.size(); ++i) {
        if (r[i] < 7000 || r[i] > 11000 || r[i + 1] > -3500 || r[i + 1] < -5600) continue;
        Bits bits;
        size_t k = i + 2;
        for (; k + 1 < r.size() && bits.size() < 41; k += 2) {
            if (r[k] < 380 || r[k] > 780 || r[k + 1] >= 0) break;
            const int g = -r[k + 1];
            if (g >= 350 && g <= 850) bits.push_back(0);
            else if (g >= 1350 && g <= 2100) bits.push_back(1);
            else break;
        }
        if (bits.size() != 41 || k >= r.size() || r[k] < 380 || r[k] > 780) continue;   // 41 bits and the closing mark
        const auto by = bytesAt(bits, 0, 5);
        int par = 0; for (uint8_t x : bits) par ^= x;
        if (by[1] != (by[0] ^ 0x0F) || uint8_t(by[2] ^ by[3]) != 0xFF || par != 0) continue;
        const int code = by[2];
        Reading rd = alarmReading("X10", "security sensor", 0x103, uint64_t(by[0]) << 8 | by[4]);
        rd.extra = words(code);
        if (isDoor(code & 0xFE) || isMotion(code & 0xFE)) rd.battOk = (code & 1) ? 0 : 1;
        char hx[4]; std::snprintf(hx, sizeof hx, "%02x", code);
        rd.fact("status", hx);
        out.push_back(rd);
        return true;
    }
    return false;
}

} // namespace x10security

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  PARADOX MAGELLAN (door contacts, PIR, smoke, remotes) — 433.92 OOK PWM: 200 µs = 1, 400 µs = 0, 600 µs a bit; an 800 µs
//  header, 12 × 1, then a 1200 µs start pulse and 32 bits (LSB first): serial 16 · event (type door 1 / motion 2 / smoke
//  3 / remote 4–7, state alarm · tamper bits, 8 reset, 9 battery low, A battery OK, B learn) · CRC-8 0x31 over the 3
//  bytes as sent. Facts: rtl_433's paradox_magellan.c notes (from the Flipper Zero firmware's protocol description, with
//  its worked example 37 AE 48 28 = serial 0x75EC, door, tamper — checked in test-ism).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace paradox {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    const Runs& r = b.ook;
    for (size_t i = 0; i + 64 < r.size(); ++i) {
        if (r[i] < 950 || r[i] > 1500) continue;                 // the start pulse
        // ≥ 10 short (1) pulses before it — the preamble
        int ones = 0; for (size_t k = i; k >= 2 && ones < 12; k -= 2) { if (r[k - 2] > 120 && r[k - 2] < 290) ++ones; else break; }
        if (ones < 10) continue;
        Bits w;
        for (size_t k = i + 2; k < r.size() && w.size() < 32; k += 2) {
            const int m = r[k];
            if (m > 120 && m < 290) w.push_back(1); else if (m >= 290 && m < 520) w.push_back(0); else break;
        }
        if (w.size() != 32) continue;
        const auto by = bytesAt(w, 0, 4);
        if (!by[0] && !by[1] && !by[2]) continue;
        if (crc8(by.data(), 3, 0x31, 0) != by[3]) continue;
        const int ev = kit::rev8(by[2]), type = ev >> 4, st = ev & 0xF;
        const uint32_t id = uint32_t(kit::rev8(by[1])) << 8 | kit::rev8(by[0]);
        const bool sensor = type >= 1 && type <= 3;
        const char* sub = type == 1 ? "door" : type == 2 ? "motion" : type == 3 ? "smoke" : (type >= 4 && type <= 7) ? "remote" : "sensor";
        Reading rd = alarmReading("Paradox", std::string("Magellan ") + sub, 16, id);
        if (!sensor) rd.kind = "keyfob";
        std::string w2;
        if (sensor && st <= 3) { w2 = (st & 1) ? (type == 1 ? "open" : "alarm") : (type == 1 ? "closed" : "clear"); if (st & 2) addWord(w2, "tamper"); }
        else if (st == 8) w2 = "reset"; else if (st == 0xB) w2 = "learn";
        if (st == 9) rd.battOk = 0; else if (st == 0xA) rd.battOk = 1;
        rd.extra = w2;
        char evs[4]; std::snprintf(evs, sizeof evs, "%02x", ev);
        rd.fact("event", (long long)ev);
        if (sensor && st <= 3) { rd.fact("alarm", (long long)(st & 1)); rd.fact("tamper", (long long)((st >> 1) & 1)); }
        out.push_back(rd);
        return true;
    }
    return false;
}

} // namespace paradox

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  HONEYWELL ACTIVLINK door chimes, PIR and door/window contacts (RCWL300A/330A, Series 3/5/9, Decor) — 916.8 MHz (US)
//  OOK / 868 MHz (EU) FSK, PWM ~160–175 µs = 1, ~320–340 µs = 0, 48 bits. Source: K. Lohner, "honeywell-wireless-doorbell"
//  (github.com/klohner/honeywell-wireless-doorbell): ID 20 bits · device type (1 PIR, 2 doorbell, 5 contact) · alert
//  2 bits · door open / closed · secret knock (tamper on a contact) · relay · battery low · an even parity over all 48.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace activlink {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    // ★ which FSK tone is the pulse matters: the other way round reads the complement — still even parity (48 bits),
    //   and a doorbell (type 010) becomes a contact (101). Lohner's map has 15 bits that are always 0 (byte 2's low
    //   nibble, byte 3's bit 7 and low nibble, byte 4's top six, byte 5's bit 7): the complement fails them. And twice
    //   alike: one parity bit is all the check there is.
    for (const Runs& rr : kit::keyedRuns(b)) {
        const auto rows = slicePwm(rr, 170, 330, 450, true, 0.3);
        for (const Bits& w : rows) {
            if (w.size() != 48 || !kit::twice(rows, w)) continue;
            const auto by = bytesAt(w, 0, 6);
            int ones = 0; for (uint8_t x : w) ones += x;
            if (ones & 1) continue;
            if ((by[0] | by[1] | by[2] | by[3] | by[4] | by[5]) == 0) continue;
            if (by[0] == 0xFF && by[2] == 0xFF && by[4] == 0xFF && by[5] == 0xFF) continue;
            if ((by[2] & 0x0F) || (by[3] & 0x8F) || (by[4] & 0xFC) || (by[5] & 0x80)) continue;
            const int type = (by[3] & 0x70) >> 4;
            const char* sub = type == 1 ? "PIR-Motion" : type == 2 ? "Doorbell" : type == 5 ? "Contact" : nullptr;
            if (!sub) continue;
            const uint32_t id = uint32_t(by[0]) << 12 | uint32_t(by[1]) << 4 | (by[2] >> 4);
            const int alertBits = by[4] & 3;
            const bool knockOrTamper = by[5] & 0x10, relay = by[5] & 0x08, low = by[5] & 0x02;
            const bool opened = by[5] & 0x20, closed = by[5] & 0x40;
            Reading r = type == 2 ? Reading() : alarmReading("Honeywell", "ActivLink", 17, id);
            if (type == 2) { r.kind = "doorbell"; r.make = "Honeywell"; r.model = "ActivLink doorbell"; r.secret = true; r.secretId = (uint64_t(17) << 40) | id; }
            else r.model = type == 1 ? "ActivLink PIR" : "ActivLink contact";
            std::string w2 = type == 5 ? (opened && !closed ? "open" : !opened && closed ? "closed" : "") : type == 1 ? "motion" : "";
            if (alertBits == 3) addWord(w2, "full alarm");
            if (type == 5 && knockOrTamper) addWord(w2, "tamper");
            if (type == 2 && knockOrTamper) addWord(w2, "secret knock");
            r.extra = w2;
            r.battOk = low ? 0 : 1;
            r.fact("subtype", sub); r.fact("alert", alertBits == 0 ? "Normal" : alertBits == 3 ? "Full" : "High");
            r.fact("secret_knock", (long long)(type != 5 && knockOrTamper)); r.fact("tampered", (long long)(type == 5 && knockOrTamper));
            r.fact("relay", (long long)relay); r.fact("open", (long long)(opened && !closed ? 1 : !opened && closed ? 0 : -1));
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace activlink

/** The alarm-sensor families, strongest checks first. */
inline bool decodeSecurity(const Burst& b, std::vector<Reading>& out) {
    if (ademco::decode(b, out)) return true;
    if (iti::decode(b, out)) return true;
    if (dsc::decode(b, out)) return true;
    if (x10security::decode(b, out)) return true;
    if (simplisafe::decode(b, out)) return true;
    if (genericmotion::decode(b, out)) return true;
    if (paradox::decode(b, out)) return true;
    if (activlink::decode(b, out)) return true;
    return false;
}

} // namespace vibeism
