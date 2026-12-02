// vibe_ism_remotes.h — V12 ISM decoder: REMOTES, SWITCHES, DOORBELLS, GARAGE / GATE REMOTES AND CAR KEY FOBS that have
// a known frame (the unknown fixed-code ones stay with fixedcode:: in vibe_ism_protocols.h; unknown car keys with
// FobWatch in vibe_ism_service.h).
//
// ★★★ SOURCES: as vibe_ism_meters.h — frame FACTS from public descriptions and, where that is all there is, the protocol
//     notes at the head of rtl_433's device files (GPL — read for facts only; nothing copied, our own code).
// ★★★ PRIVACY (Stuart, 2026-10-25): a remote's address IS the key of a light, a socket, a gate, a garage, a car — SECRET:
//     Reading::secret + secretId (hashed by the Tracker), never pubId. A rolling code is never decrypted or shown. Shown:
//     "Doorbell / remote #2 · LightwaveRF · button 3 · on" — the make, the button, the command; never an address.
#pragma once
#include "vibe_ism_kit.h"

namespace vibeism {

inline Reading remoteReading(const char* kind, const char* make, const char* model, uint64_t family, uint64_t id) {
    Reading r;
    r.kind = kind; r.make = make; r.model = model;
    r.secret = true; r.secretId = (family << 40) | (id & 0xFFFFFFFFFFull);
    return r;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  LIGHTWAVERF (JSJ / Siemens LightwaveRF switches, dimmers, sockets, mood switches) — 433.92 MHz OOK
//  Source: "LightwaveRF RF Protocol", So Make It wiki (wiki.somakeit.org.uk) — 250 µs pulses; a short (~250 µs) gap
//  between two is a 1, a long one (~1250 µs) is a 1 then a 0; the message = a start 1, then 10 bytes each led by a 1,
//  each byte one of 16 symbols (six 1s, no two 0s together) standing for a nibble: parameter (2 nibbles), sub-unit,
//  command, then the 24-bit transmitter ID (6 nibbles). The symbol table is the wiki's.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace lightwave {

inline int nibble(uint8_t sym) {
    static const uint8_t k[16] = {0xF6, 0xEE, 0xED, 0xEB, 0xDE, 0xDD, 0xDB, 0xBE, 0xBD, 0xBB, 0xB7, 0x7E, 0x7D, 0x7B, 0x77, 0x6F};
    for (int i = 0; i < 16; ++i) if (k[i] == sym) return i;
    return -1;
}

/** One frame from one row of gaps, or -1. ★ The whole row must be the frame — 72 pulses, so 71 gaps (70–72 allowed),
 *  the frame starting at the first: the symbol table alone is a weak test (any PPM row with two long gaps per
 *  seven passes it — La Crosse and Oregon bursts did, before). */
inline int64_t frame(const Bits& g, int nib[10]) {
    if (g.size() < 70 || g.size() > 72) return -1;
    Bits line;
    for (uint8_t x : g) { line.push_back(1); if (x) line.push_back(0); }
    if (line.size() < 90) return -1;
    size_t i = 1;                                   // line[0]: the start 1
    for (int k = 0; k < 10; ++k) {
        if (i + 9 > line.size() || line[i] != 1) return -1;
        nib[k] = nibble(uint8_t(bitsAt(line, i + 1, 8)));
        if (nib[k] < 0) return -1;
        i += 9;
    }
    int64_t v = 0; for (int k = 0; k < 10; ++k) v = v << 4 | nib[k];
    return v;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    // ★ AND TWICE ALIKE in the burst (a press sends the frame several times, ~10 ms apart)
    std::vector<int64_t> seen;
    for (const Bits& g : kit::ppmRows(b.ook, 250, 1250, 1600, 120, 450, 0.4)) {
        int nib[10];
        const int64_t v = frame(g, nib);
        if (v < 0) continue;
        if (std::find(seen.begin(), seen.end(), v) == seen.end()) { seen.push_back(v); continue; }
        const int param = nib[0] << 4 | nib[1], sub = nib[2], cmd = nib[3];
        uint32_t id = 0; for (int k = 4; k < 10; ++k) id = id << 4 | uint32_t(nib[k]);
        Reading r = remoteReading("doorbell", "LightwaveRF", "switch", 20, id);
        r.button = std::to_string(sub + 1);
        r.extra = cmd == 1 ? "on" : cmd == 0 ? "off" : cmd == 2 ? "mood" : "command " + std::to_string(cmd);
        if (param && cmd == 1) r.extra += " \xc2\xb7 level " + std::to_string(param);
        r.fact("subunit", (long long)sub); r.fact("command", (long long)cmd); r.fact("parameter", (long long)param);
        out.push_back(r);
        return true;
    }
    return false;
}

} // namespace lightwave

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  GE COLOR EFFECTS (G-35) Christmas-light remote — 433 MHz FSK, ~52 µs chips. Sources: Robert Quattlebaum, "Hacking
//  Christmas Lights", deepdarc.com, 2010-11-27 and Luke Cyca, "G35 RF Remote", lukecyca.com, 2013 — chips 10 = 0, 1100 = 1;
//  a preamble of 1100 repeats, then 8 high and 8 low chips; then 17 bits: 00 · a 6-bit unit ID · an 8-bit command (0xAA
//  on, 0x55 off, 0x5A change, else a function) · 0. No check beyond those fixed bits: heard twice alike in the burst.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace gecolor {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    if (b.fsk.empty()) return false;
    std::vector<uint32_t> seen;
    for (const Bits& row : kit::nrzRows(b.fsk, 52, 12, true, 40)) {
        for (size_t s : kit::findAll(row, 0xCCFF00, 24)) {
            size_t i = s + 24; Bits d;
            while (i + 1 < row.size() && d.size() < 18) {
                if (row[i] == 1 && row[i + 1] == 0) { d.push_back(0); i += 2; }
                else if (i + 3 < row.size() && row[i] == 1 && row[i + 1] == 1 && row[i + 2] == 0 && row[i + 3] == 0) { d.push_back(1); i += 4; }
                else break;
            }
            if (d.size() != 17 || d[0] || d[1] || d[16]) continue;
            const uint32_t v = bitsAt(d, 0, 17);
            if (std::find(seen.begin(), seen.end(), v) == seen.end()) { seen.push_back(v); continue; }
            const int id = int(bitsAt(d, 2, 6)), cmd = int(bitsAt(d, 8, 8));
            Reading r = remoteReading("doorbell", "GE", "Color Effects remote", 21, uint64_t(id));
            r.extra = cmd == 0xAA ? "on" : cmd == 0x55 ? "off" : cmd == 0x5A ? "change" : "function " + std::to_string(cmd);
            char c[8]; std::snprintf(c, sizeof c, cmd == 0xAA ? "on" : cmd == 0x55 ? "off" : cmd == 0x5A ? "change" : "0x%x", cmd);
            r.fact("command", c);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

} // namespace gecolor

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  MICROCHIP HCS361 KeeLoq encoders (car and gate remotes: Lear, Marelli, Jeep / Chrysler fobs) — Microchip HCS361
//  datasheet DS40146F: PWM, TE 100–400 µs, a bit = 3 TE (1 TE high = 1, 2 TE high = 0), a 10 TE high + 10 TE low sync
//  after a short preamble; 67 bits LSB first: 32 encrypted · 28 serial · buttons S3 S0 S1 S2 · VLOW · a 2-bit CRC over the
//  first 65 (the datasheet's serial CRC; its VLOW-flipped value is accepted too). ★ PRIVACY: only "Key fob · Microchip
//  HCS361 · button 2" — never the serial, never the hop code. The 2-bit CRC is weak: confirm.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace hcs361 {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    const Runs& r = b.ook;
    for (size_t i = 0; i + 2 + 67 <= r.size(); ++i) {   // (PIWM: one run a bit; PWM needs twice that, checked below)
        if (r[i] <= 0 || r[i + 1] >= 0) continue;
        double te = r[i] / 10.0;
        if (te < 80 || te > 450 || !near(r[i + 1], 10 * te, 0.25)) {
            /* ★ 2026-11-12: the other sync (rtl_433's hcs361.c notes, the corpus's Microchip/HCS361/04): a preamble of TE
             *  marks with 2 TE gaps (reads AAA…), then the 10 TE header gap */
            if (i < 12) continue;
            te = r[i];
            if (te < 80 || te > 450 || !near(r[i + 1], 10 * te, 0.2)) continue;
            int pulses = 0;
            for (size_t k = i; k >= 2 && near(r[k - 2], te, 0.25) && near(r[k - 1], 2 * te, 0.25); k -= 2) ++pulses;
            if (pulses < 5) continue;
        }
        // the data: PWM (a mark a bit, 3 TE each) — or ★ 2026-11-12 the VPWM / "PIWM, direct coding" format of the notes
        // and the datasheet's modes, after either sync: EVERY run, mark and gap alike, a bit — 1 TE = 1, 2 TE = 0
        Bits bits; size_t k = i + 2;
        while (bits.size() < 67 && k < r.size() && r[k] > 0) {
            const int mk = r[k];
            const bool one = mk < 1.5 * te;
            if (!near(mk, one ? te : 2 * te, 0.4)) break;
            if (bits.size() < 66 && (k + 1 >= r.size() || r[k + 1] >= 0 || !near(mk - r[k + 1], 3 * te, 0.3))) break;
            bits.push_back(one ? 1 : 0);
            k += 2;
        }
        if (bits.size() != 67) {
            bits.clear();
            for (k = i + 2; bits.size() < 67 && k < r.size(); ++k) {
                if (near(r[k], te, 0.3)) bits.push_back(1);
                else if (near(r[k], 2 * te, 0.25)) bits.push_back(0);
                else break;
            }
        }
        if (bits.size() != 67) continue;
        int crc = 0, crcLow = 0;
        for (int j = 0; j < 65; ++j) {
            const int bit = bits[size_t(j)];
            if (j == 64) { const int c = ((crc >> 1) ^ (bit ^ 1)) & 1; crcLow = c | (((c ^ crc) << 1) & 2); }
            const int c = ((crc >> 1) ^ bit) & 1;
            crc = c | (((c ^ crc) << 1) & 2);
        }
        const int got = bits[65] << 1 | bits[66];
        if (got != crc && got != crcLow) continue;
        uint32_t serial = 0; for (int j = 0; j < 28; ++j) serial |= uint32_t(bits[size_t(32 + j)]) << j;
        if (serial == 0) continue;
        const int s3 = bits[60], s0 = bits[61], s1 = bits[62], s2 = bits[63];
        Reading rd = remoteReading("keyfob", "Microchip HCS361", "Key fob / remote", 22, serial);
        std::string bt; const int bv[4] = {s0, s1, s2, s3};
        for (int q = 0; q < 4; ++q) if (bv[q]) { if (!bt.empty()) bt += "+"; bt += char('1' + q); }
        rd.button = bt;
        rd.battOk = bits[64] ? 0 : 1;
        rd.confirm = true;
        rd.fact("button", (long long)(s0 | s1 << 1 | s2 << 2 | s3 << 3));
        out.push_back(rd);
        return true;
    }
    return false;
}

} // namespace hcs361

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  NEXA / KLIKAANKLIKUIT / PROOVE / HOME EASY "self-learning" switches, remotes and door sensors (also Anslut, Intertechno
//  ITLS, Smartwares, REV Telecontrol) — 433.92 MHz OOK. Source: "RF Protokoll – Proove self learning", elektronikforumet.com
//  wiki: pulses of T ≈ 270 µs; a gap of T or 5T after each — every data bit sent as two such (1 → long-short as the
//  first-of-pair rule reads it); a sync gap of ~10T before, ~40T after; 32 data bits (36 with a dim level): a 26-bit
//  address · group · on/off · channel 2 + unit 2 (both inverted) — KlikAanKlikUit reads those last four as one unit
//  number; an on/off pair sent "11" means DIM, with 4 level bits added (rtl_433's newkaku.c notes). Five to fifteen
//  repeats: twice alike in the burst.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace nexa {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    const auto rows = kit::ppmRows(b.ook, 270, 1300, 2000, 120, 500, 0.45);
    for (const Bits& row0 : rows) {
        Bits row = row0;
        if (row.size() == 65 || row.size() == 73) row.pop_back();   // the stop pulse's gap read as a bit
        if (row.size() != 64 && row.size() != 72) continue;
        if (!kit::twice(rows, row0)) continue;
        Bits d; bool ok = true, dim = false;
        for (size_t i = 0; i + 1 < row.size() && ok; i += 2) {
            if (row[i] == row[i + 1]) { if (i == 54 && row[i] == 1) { dim = true; d.push_back(1); continue; } ok = false; break; }
            d.push_back(row[i]);
        }
        if (!ok || d.size() < 32) continue;
        const uint32_t id = bitsAt(d, 0, 26);
        if (id == 0 || id == 0x3FFFFFF) continue;
        const int group = d[26], on = d[27];
        const int chan = int(bitsAt(d, 28, 2)) ^ 3, unitP = int(bitsAt(d, 30, 2)) ^ 3, unitK = int(bitsAt(d, 28, 4));
        Reading r = remoteReading("doorbell", "Nexa / KlikAanKlikUit", "self-learning", 23, id);
        r.button = std::to_string(unitK + 1);
        r.extra = dim ? "dim" : on ? "on" : "off";
        if (dim && d.size() >= 36) r.extra += " \xc2\xb7 level " + std::to_string(bitsAt(d, 32, 4));
        if (group) r.extra += " \xc2\xb7 group";
        // ★ the bench's values: the write-ups disagree on what to call these fields — rtl_433's Intertechno reading
        //   (an address starting 0x56 / 0x69 on the air) reports raw on-air nibbles where the others report on/off
        const uint32_t lead = bitsAt(row, 0, 8);
        if (lead == 0x56 || lead == 0x69) {
            r.fact("command", (long long)bitsAt(row, 53, 3)); r.fact("master", (long long)bitsAt(row, 56, 4)); r.fact("slave", (long long)bitsAt(row, 60, 4));
        } else r.fact("command", on || dim ? "On" : "Off");
        r.fact("state", on || dim ? "ON" : "OFF");
        r.fact("group", (long long)group); r.fact("group_call", group ? "Yes" : "No"); r.fact("dim", dim ? "Yes" : "No");
        r.fact("channel", (long long)chan);
        (void)unitP;
        out.push_back(r);
        return true;
    }
    return false;
}

} // namespace nexa

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  X10 RF (lamp / appliance remotes and their motion sensors, 310 / 433 MHz) — OOK, NEC-like: a 9 ms mark and 4.5 ms gap,
//  then 32 bits of 562 µs marks with a 562 µs or a 1687 µs gap; five copies. Source: WGL Designs, "W800RF32 protocol"
//  (wgldesigns.com/protocols/w800rf32_protocol.txt): byte 2 = ¬byte 1, byte 4 = ¬byte 3; the house code (the standard X10
//  RF table — not the power-line one: A = 0110, B = 0111, C = 0100 … P = 0011) in byte 1's top nibble; the unit in byte 1 bit 2 and byte 3 bits 6, 4, 3; byte 3 bit 5 =
//  off; byte 3 bit 7 = a special (0x80 all off, 0x90 all lights on, 0x88 bright, 0x98 dim). The fixed bits as rtl_433's
//  x10_rf.c checks them. ★ The house + unit is the address: secret.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace x10 {

inline char house(int nib) {
    static const int code[16] = {0x6, 0x7, 0x4, 0x5, 0x8, 0x9, 0xA, 0xB, 0xE, 0xF, 0xC, 0xD, 0x0, 0x1, 0x2, 0x3};   // A … P on the air
    for (int i = 0; i < 16; ++i) if (code[i] == nib) return char('A' + i);
    return '?';
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    const auto rows = kit::ppmRows(b.ook, 562, 1687, 3000, 300, 900, 0.35);
    for (const Bits& w0 : rows) {
        Bits w = w0;
        if (w.size() == 33) w.pop_back();
        if (w.size() != 32) continue;   // ★ not "twice in the burst": the copies come 40 ms apart, often a burst each
        const auto x = bytesAt(w, 0, 4);   // ★ bytes as the long-gap = 1 reading gives them (the doc calls that 0; the checks are symmetric)
        if ((x[0] ^ x[1]) != 0xFF || (x[2] ^ x[3]) != 0xFF) continue;
        if ((x[0] & 0x0B) != 0x00 || (x[1] & 0x0B) != 0x0B || (x[2] & 0x07) != 0 || (x[3] & 0x07) != 0x07) continue;
        const char hc = house(x[0] >> 4);
        int unit = ((x[0] & 0x04) << 1 | (x[2] & 0x40) >> 4 | (x[2] & 0x08) >> 2 | (x[2] & 0x10) >> 4) + 1;
        std::string ev = (x[2] & 0x20) ? "OFF" : "ON";
        if (x[2] & 0x80) {
            unit = 0;
            ev = x[2] == 0x98 ? "DIM" : x[2] == 0x88 ? "BRI" : x[2] == 0x90 ? "ALL LTS ON" : x[2] == 0x80 ? "ALL OFF" : "UNKNOWN";
        }
        Reading r = remoteReading("doorbell", "X10", "remote", 24, uint64_t(hc) << 8 | uint64_t(unit));
        r.confirm = !kit::twice(rows, w0);   // one copy in this burst: shown once heard twice alike
        std::string low = ev; for (auto& c : low) c = char(std::tolower(c));
        r.extra = low;
        r.fact("state", ev.c_str()); r.fact("channel", std::string(1, hc).c_str());
        out.push_back(r);
        return true;
    }
    return false;
}

} // namespace x10

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  SOMFY RTS (blinds, awnings, shutters; 433.42 MHz) — OOK, ~604 µs symbols. Sources: "Somfy RTS protocol",
//  pushstack.wordpress.com, and US patent 8 189 620: a hardware sync (2416 µs on / off, twice; seven times on a repeat),
//  a ~4.8 ms software sync and a 604 µs gap, then 56 Manchester bits (low-then-high = 1), each byte XORed with the
//  previous scrambled one; descrambled: a seed · command nibble + checksum nibble (all 14 nibbles XOR to 0) · a 16-bit
//  rolling counter · the 24-bit address. A command of 0xF puts the button in the seed's low nibble (TEL-FIX and
//  SCE-R1 remotes, per rtl_433's somfy_rts.c notes). ★ PRIVACY: the address and the rolling counter are never shown.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace somfy {

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    static const char* const ctl[16] = {"? (0)", "My (1)", "Up (2)", "My + Up (3)", "Down (4)", "My + Down (5)", "Up + Down (6)",
                                        "My + Up + Down (7)", "Prog (8)", "Sun + Flag (9)", "Flag (10)", "? (11)", "? (12)",
                                        "? (13)", "? (14)", "? (15)"};
    static const char* const seedCtl[16] = {"? (0)", "? (1)", "? (2)", "? (3)", "? (4)", "Stop (5)", "Up (6)", "? (7)",
                                            "Down (8)", "? (9)", "? (10)", "? (11)", "Prog (12)", "? (13)", "? (14)", "? (15)"};
    for (const Bits& row : kit::nrzRows(b.ook, 604, 20, false, 120)) {
        // the end of a sync: … 1111 0000 then the software sync 1111 1111 (7 or 8 chips) and one 0
        for (uint32_t pat : {0x1E1E1FEu, 0x0F0F0FEu}) {
            const int n = pat == 0x1E1E1FEu ? 25 : 24;
            for (size_t s : kit::findAll(row, pat, n)) {
                const Bits d = kit::manchesterAt(row, s + size_t(n), 80);
                if (d.size() < 56) continue;
                auto by = bytesAt(d, 0, 7);
                for (int i = 6; i > 0; --i) by[size_t(i)] ^= by[size_t(i - 1)];
                uint8_t x = kit::xorBytes(by.data(), 7);
                if (((x & 0xF) ^ (x >> 4)) != 0) continue;
                const int control = by[1] >> 4;
                const uint32_t addr = uint32_t(by[6]) << 16 | uint32_t(by[5]) << 8 | by[4];
                if (addr == 0 || addr == 0xFFFFFF) continue;
                const char* cs = control == 0xF ? seedCtl[by[0] & 0xF] : ctl[control];
                Reading r = remoteReading("doorbell", "Somfy", "RTS remote", 25, addr);
                std::string w = cs; const size_t sp = w.find(" ("); if (sp != std::string::npos) w.resize(sp);
                for (auto& c : w) c = char(std::tolower(c));
                r.extra = w;
                r.fact("control", cs);
                out.push_back(r);
                return true;
            }
        }
    }
    return false;
}

} // namespace somfy

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  FIXED-CODE GATE / GARAGE REMOTES AND KEY-FINDER TAGS — eleven pulse-width formats (clean-room rewrite 2026-12-02,
//  docs/v12/CLEAN-ISM.md). Facts: the manufacturers' nominal timings and bit layouts as the rtl_433_tests corpus READMEs
//  and the public format notes they cite give them (Flipper Zero replays at 433.92 MHz). Every bit is one mark and one
//  space whose widths add up to a fixed bit period; a message is a fixed number of bits, repeated while held. None has
//  a check field, so a message is believed only on its exact bit count, its two mark widths, its bit period on every
//  bit (KeyFinder: each space short or long — its fixed 1111 tail keeps short spaces), its fixed bits (switch pairs,
//  a start mark, a fixed tail) and a gap before and after it.
//  ★ TOLERANCES ARE OUR OWN MEASUREMENTS (gate 2 of the rewrite): every listed corpus recording through the real front
//    end and our own run-length dump (scratch tool runs_dump, docs/v12/CLEAN-ISM.md §Measurements). Our envelope widens
//    every mark by 12–40 µs and narrows its space by the same, so the centres below are MEASURED (front-end) widths, not
//    the nominal ones: e.g. Clemsa marks 372–408 / 2680–2716 µs (nominal 385 / 2695), spaces 348–384 / 2656–2692. The
//    spread inside any one recording was ≤ 40 µs. Windows: a long mark ±9 %, a short mark ±max(70 µs, 16 %), the bit
//    period ±9 % — the nearest look-alikes (Roger 1018 µs vs KeyFinder 1214 µs long marks, Elplast 1578 vs BETT 2006)
//    stay apart. A message ends at a space over 1.6× the longest in-message space (KeyFinder's 4 ms repeat gap is
//    2.5× its long space; every other format's gap is 4–10×).
//  ★ A message of one mark width only (BETT / Elplast 3FFFF: every mark long) says nothing about the format's other
//    width, so it is believed only when it comes twice in the burst. Anything heard once is shown once heard twice
//    (Reading::confirm).
//  ★ PRIVACY: the code is the remote's key — secret (the Tracker hashes it); only a button number is shown.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace gatecode {

struct Format {
    const char* make; const char* model; uint16_t family;
    int marks, marksAlt;          ///< marks in a message (a start mark included); marksAlt = a second accepted length, 0 none
    double shortMark, longMark;   ///< µs, as our front end measures them
    double period;                ///< µs, a mark plus its partner space
    bool spaceFirst;              ///< the partner space comes BEFORE its mark (Nice FLO, Ansonic): the message leads with a start mark
    bool shortIsOne;
    int switchPairs;              ///< leading two-bit DIP switch pairs ('01' never sent), counted from `switchAt`
    int switchAt;
    int buttonAt, buttonBits;     ///< bit position (code bits, MSB first) and width of a button field; -1 none
    uint32_t tail, tailBits;      ///< fixed last bits (KeyFinder 1111); tailBits 0 = none
    bool anySpace;                ///< spaces are short or long, not the mark's complement (KeyFinder: its 1111 tail keeps short spaces)
};

/* Measured centres (runs_dump, corpus folders in brackets) — mark short / long, period = mark + its space:
 *  Clemsa 390 / 2698, 3064 [clemsa]       MasterCode 1082 / 2170, 3228 [clemsa]   Allstar 622 / 4014, 4612 [allstar]
 *  BETT 358 / 2006, 2340 [bett]           Elplast 228 / 1578, 1780 [elplast]       Nice FLO 722 / 1414, 2108 [nice_flo]
 *  Ansonic 556 / 1118, 1648 [ansonic]     MultiCode 522 / 1510, 2008 [linear]      Delta-3 522 / 2006, 4000 [linear]
 *  Roger 522 / 1018, 1516 [roger]         KeyFinder 422 / 1214, 1614 [keyfinder] */
inline const std::vector<Format>& formats() {
    static const std::vector<Format> f = {
        // make            model                     fam    marks alt  short   long  period spFirst 1=short sw  at  btn  bits tail tailBits anySpace
        {"Clemsa",        "gate remote",             0x301, 18, 0,  390, 2698, 3064, false, false, 8, 0, 16, 2, 0, 0, false},
        {"Clemsa",        "MasterCode remote",       0x302, 36, 0, 1082, 2170, 3228, false, false, 8, 16, 32, 2, 0, 0, false},
        {"Allstar",       "Firefly garage remote",   0x303, 18, 0,  622, 4014, 4612, false, false, 9, 0, -1, 0, 0, 0, false},
        {"BETT",          "gate remote",             0x304, 18, 0,  358, 2006, 2340, false, false, 9, 0, -1, 0, 0, 0, false},
        {"Elplast",       "gate remote",             0x305, 18, 0,  228, 1578, 1780, false, false, 0, 0, -1, 0, 0, 0, false},
        {"Nice",          "FLO gate remote",         0x306, 13, 25, 722, 1414, 2108, true,  true,  0, 0, -1, 0, 0, 0, false},
        {"Ansonic",       "gate remote",             0x307, 13, 0,  556, 1118, 1648, true,  false, 0, 0, 9, 2, 0, 0, false},
        {"Linear",        "MultiCode remote",        0x308, 10, 0,  522, 1510, 2008, false, false, 0, 0, -1, 0, 0, 0, false},
        {"Linear",        "Delta-3 remote",          0x309,  8, 0,  522, 2006, 4000, false, true,  0, 0, -1, 0, 0, 0, false},
        {"Roger",         "gate remote",             0x30A, 28, 0,  522, 1018, 1516, false, false, 0, 0, 16, 4, 0, 0, false},
        {"KeyFinder",     "key finder tag",          0x30B, 28, 0,  422, 1214, 1614, false, true,  0, 0, 20, 4, 0xF, 4, true},
    };
    return f;
}

struct MS { int mark, spaceBefore, spaceAfter; };

/** One format over a run list: every message it accepts, as code bits (a start mark dropped), with `uniform` set when
 *  all its marks were one width. */
inline void messages(const Runs& r, const Format& F, std::vector<std::pair<Bits, bool>>& found) {
    const double longSpace = F.period - F.shortMark;
    const double endGap = 1.6 * longSpace;
    const double sTol = std::max(70.0, 0.16 * F.shortMark), lTol = 0.09 * F.longMark, pTol = 0.09 * F.period;
    // marks with the spaces either side (a space past the burst's ends counts as a gap)
    std::vector<MS> m;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i] <= 0) continue;
        const int before = (i > 0 && r[i - 1] < 0) ? -r[i - 1] : 1 << 28;
        const int after = (i + 1 < r.size() && r[i + 1] < 0) ? -r[i + 1] : 1 << 28;
        m.push_back({r[i], before, after});
    }
    size_t i = 0;
    while (i < m.size()) {
        // a message starts after a gap
        if (m[i].spaceBefore <= endGap) { ++i; continue; }
        size_t j = i;
        while (j < m.size() && m[j].spaceAfter <= endGap) ++j;   // j = the message's last mark
        if (j >= m.size()) break;
        const int n = int(j - i + 1);
        if (n == F.marks || (F.marksAlt && n == F.marksAlt)) {
            Bits bits; bool ok = true; int nShort = 0, nLong = 0;
            for (size_t k = i; k <= j && ok; ++k) {
                const double w = m[k].mark;
                const bool isShort = std::fabs(w - F.shortMark) <= sTol, isLong = std::fabs(w - F.longMark) <= lTol;
                if (isShort == isLong) { ok = false; break; }
                (isShort ? nShort : nLong)++;
                // the partner space: after the mark, or before it (space-first formats; the start mark has none)
                const bool hasPartner = F.spaceFirst ? k > i : k < j;
                if (hasPartner) {
                    const double sp = F.spaceFirst ? m[k].spaceBefore : m[k].spaceAfter;
                    const bool fits = F.anySpace ? std::fabs(sp - (F.period - F.longMark)) <= sTol || std::fabs(sp - (F.period - F.shortMark)) <= lTol
                                                 : std::fabs(w + sp - F.period) <= pTol;
                    if (!fits) { ok = false; break; }
                }
                bits.push_back(uint8_t(isShort == F.shortIsOne));
            }
            if (ok && F.spaceFirst) {
                // the start mark is a short mark: it carries no code bit
                if (!(std::fabs(m[i].mark - F.shortMark) <= sTol)) ok = false;
                else bits.erase(bits.begin());
            }
            if (ok) found.push_back({bits, nShort == 0 || nLong == 0});
        }
        i = j + 1;
    }
}

inline uint64_t value(const Bits& b, size_t from, size_t n) { uint64_t v = 0; for (size_t k = 0; k < n; ++k) v = v << 1 | b[from + k]; return v; }

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    if (b.ook.empty()) return false;
    for (const Format& F : formats()) {
        std::vector<std::pair<Bits, bool>> found;
        messages(b.ook, F, found);
        for (const auto& [bits, uniform] : found) {
            const size_t nb = bits.size();
            bool ok = true;
            for (int p = 0; p < F.switchPairs && ok; ++p)                      // a DIP switch is 11 (+), 10 (0) or 00 (−)
                if (bits[size_t(F.switchAt + 2 * p)] == 0 && bits[size_t(F.switchAt + 2 * p + 1)] == 1) ok = false;
            if (ok && F.tailBits && value(bits, nb - F.tailBits, F.tailBits) != F.tail) ok = false;
            const uint64_t code = value(bits, 0, nb);
            if (!ok || code == 0) continue;
            int twice = 0;
            for (const auto& o : found) if (o.first == bits) ++twice;
            if (uniform && twice < 2) continue;                                  // one mark width only: needs a repeat
            long long button = -1;
            uint64_t key = code;
            if (F.buttonAt >= 0) {
                button = (long long)value(bits, size_t(F.buttonAt), size_t(F.buttonBits));
                // the remote's row is its code without the button (one row per remote, not per button)
                key &= ~(((uint64_t(1) << F.buttonBits) - 1) << (nb - size_t(F.buttonAt) - size_t(F.buttonBits)));
                if (F.family == 0x30A && button == 0) continue;                  // Roger: one bit per button, never none
            }
            // ★★ ROW KEY = THE PRE-REWRITE BUILD'S (12-02, b101-ism-evohome; black box over the corpus): trackers, nicknames and day logs stay continuous across the upgrade.
            //   Nice FLO 12-bit: the code with its start mark as a leading 1 (0x16B3 for code 6B3). The 24-bit form had no
            //   pre-rewrite key (that build did not decode it), so it stays as read.
            if (F.family == 0x306 && nb == 12) key |= uint64_t(1) << 12;
            Reading rd = remoteReading("doorbell", F.make, F.model, F.family, key);
            if (button >= 0) { rd.button = std::to_string(button); rd.fact("button", button); }
            rd.confirm = twice < 2;
            out.push_back(rd);
            return true;
        }
    }
    return false;
}

} // namespace gatecode

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  CAR KEY FOBS WITH A KNOWN FRAME — Continental KR5V2X (Honda), MIC 6SC2, GM, Chrysler. Each decoder says where its
//  facts came from; all are rolling-code keys: nothing is decrypted, and the fob's ID only keys its row (secret).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace carfob {

inline Reading fob(const char* make, uint64_t fam, uint64_t id, int code, const char* word) {
    Reading r = remoteReading("keyfob", make, "Key fob", fam, id);
    r.button = word;
    r.fact("button_code", (long long)code);
    return r;
}

/* CONTINENTAL KR5V2X (72147-SNA-A01, OEM for Honda) — clean-room rewrite 2026-12-02 (docs/v12/CLEAN-ISM.md). Facts:
 *  the corpus README (what each button sends), FCC ID KR5V2X, and the frames decoded in the rewrite's spec. 313.8 MHz
 *  2-FSK, Manchester, ~100 µs half-bits (we measure ~104); upper tone then lower = 1. After a long wake-up the preamble
 *  ends …1111 0000 1111 0000 0110; then 14 bytes: fob ID 4 · unknown 1 · button (high nibble) 1 · press counter 3 ·
 *  rolling code 4 · a byte that makes the XOR of all 14 zero. Buttons: 1 lock, 3 unlock, 9 boot (long press), 0xA boot
 *  or panic (short press), 0xB panic (held). Our own guard on top of the XOR: no all-0 / all-1 ID, counter or rolling
 *  code, and a known button. Only the button is shown. */
inline bool continental(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& d : kit::manchesterRows(b, 102, 132)) {
        for (size_t s : kit::findAll(d, 0xF0F06, 20)) {
            const size_t at = s + 20;
            if (at + 112 > d.size()) break;
            const auto by = bytesAt(d, at, 14);
            if (kit::xorBytes(by.data(), 14) != 0) continue;
            // the three secret fields, each big-endian; none may be all 0s or all 1s
            auto degenerate = [&](int from, int len) {
                bool zero = true, ones = true;
                for (int k = from; k < from + len; ++k) { zero &= by[size_t(k)] == 0; ones &= by[size_t(k)] == 0xFF; }
                return zero || ones;
            };
            if (degenerate(0, 4) || degenerate(6, 3) || degenerate(9, 4)) continue;
            uint32_t id = 0; for (int k = 0; k < 4; ++k) id = id << 8 | by[size_t(k)];
            const int key = by[5] >> 4;
            const char* w = key == 1 ? "lock" : key == 3 ? "unlock" : key == 9 ? "boot (held)" : key == 0xA ? "boot / panic"
                          : key == 0xB ? "panic (held)" : nullptr;
            if (!w) continue;
            Reading r = remoteReading("keyfob", "Continental", "Key fob", 0x311, id);
            r.button = w;
            r.fact("button", (long long)key);
            out.push_back(r);
            return true;
        }
    }
    return false;
}

inline bool sixsc2(const Burst& b, std::vector<Reading>& out) {
    // ★ 2026-11-12: the frame's FIRST half-bit is a gap (the "zero-bit" Manchester of the notes) — the slice starts at the
    //   first mark, so a row decoded from there lost the preamble's first bit (corpus 1/6). Each row is tried again with
    //   that half-bit put back.
    std::vector<Bits> rows = kit::manchesterRows(b, 250, 80);
    for (const Bits& c0 : kit::nrzRows(b.ook, 250, 8, false, 160)) {
        if (c0.empty() || !c0[0]) continue;
        Bits c(1, 0); c.insert(c.end(), c0.begin(), c0.end());
        const Bits d = kit::manchesterAt(c, 0, 200, false);
        if (d.size() >= 80) rows.push_back(d);
    }
    for (const Bits& d : rows) {
        for (size_t s : kit::findAll(d, 0x5554, 16)) {
            if (s + 88 > d.size()) break;
            const auto by = bytesAt(d, s, 11);
            if (kit::xorBytes(by.data() + 2, 9) != 0) continue;
            const int bt = kit::rev8(by[6]) & 0xF;
            const char* w = bt == 1 ? "unlock" : bt == 2 ? "lock" : bt == 3 ? "trunk" : bt == 4 ? "panic" : nullptr;
            if (!w) continue;
            const uint32_t enc = uint32_t(by[2]) << 24 | uint32_t(by[3]) << 16 | uint32_t(by[4]) << 8 | by[5];
            if (enc == 0 || enc == 0xFFFFFFFF) continue;
            Reading r = fob("MIC 6SC2", 41, enc, bt, w);   // ★ no fixed ID on the air: the rolling word, hashed, keys the row
            r.confirm = true;                               //   (a new hash each press) — so only a repeat confirms it
            out.push_back(r);
            return true;
        }
    }
    return false;
}

inline bool gm(const Burst& b, std::vector<Reading>& out) {
    for (const Bits& w : kit::ppmRows(b.ook, 300, 500, 2000, 100, 700, 0.3)) {
        if (w.size() < 113) continue;
        // ★ 2026-11-12: our PPM row ends at the last GAP — the frame's final bit, after the last mark, is not in it — so
        //   the 112 bits end at the row's end (the corpus: 0/5 → 5/5); the one-bit-longer reading is still tried
        std::vector<uint8_t> by;
        for (size_t tail : {size_t(112), size_t(113)}) {
            auto t = bytesAt(w, w.size() - tail, 14);
            if (t[0] != 0xFF) continue;
            const int bs = (t[2] >> 4) + (t[2] & 0xF);
            if (bs == 0 || (bs & 0xF) != 0) continue;
            const unsigned sum = kit::sumBytes(t.data() + 1, 13);
            if (sum == 0 || (sum & 0xFF) != 0) continue;
            by = t; break;
        }
        if (by.empty()) continue;
        const int bt = by[2] & 7;
        const char* wd = bt == 1 ? "unlock" : bt == 2 ? "lock" : bt == 3 ? "trunk" : bt == 4 ? "panic" : "?";
        const uint64_t id = uint64_t(by[1]) << 32 | uint64_t(by[3]) << 24 | uint64_t(by[4]) << 16 | uint64_t(by[5]) << 8 | by[6];
        out.push_back(fob("GM", 42, id, bt, wd));
        return true;
    }
    return false;
}

/* CHRYSLER / JEEP / DODGE 315 MHz FIXED-CODE FOB (models 56008761, 56008762, 04686366, 56021903AA; FCC ID GQ43VT7T) —
 *  clean-room rewrite 2026-12-02 (docs/v12/CLEAN-FINAL.md). Facts: the rtl_433_tests corpus README and recordings
 *  (test data only) and the FCC filing; timings measured on those recordings with our own envelope tool.
 *  OOK pulse-width: every bit is one mark then one space, the MARK carries it (≈ 1 unit = 0, ≈ 2 units = 1; a unit
 *  ≈ 320 µs) and the bit period (≈ 4.0–4.2 ms) is constant within a fob but differs between fobs — so marks are read
 *  against the row's own marks, never against absolute spaces. A press sends three rows ~16 ms apart: a wake-up (a
 *  ~7 ms lead mark, then 25 zeros), the 48-bit frame plus a trailing 0, and the 48-bit frame again. Frame: six bytes,
 *  each sent LSB first — fob ID (bytes 0–3, big-endian, SECRET), byte 4 = buttons in the high nibble (1 unlock, 2 lock,
 *  4 panic) with bit 2 set when several are pressed together, byte 5 = the 8-bit sum of bytes 0–4.
 *  ★ An 8-bit sum is weak: a row must hold EXACTLY 48 bits (or 49 ending in 0) in clean pulse-width form, the frame may
 *  not be all-0 or all-1, its buttons must agree with the several-buttons bit, and a frame heard once is only shown
 *  after a repeat (confirm) — heard twice alike within the burst, it stands. */
namespace chryslerfob {
/** The bit rows of a run list in this fob's form: each row is its marks' bits (long = 1), cut at any space or mark
 *  that cannot be inside a row. Rows whose marks are not two clean widths, or whose periods wander, are dropped. */
inline std::vector<Bits> rows(const Runs& r) {
    std::vector<Bits> out;
    std::vector<int> marks, periods;
    auto close = [&] {
        const size_t n = marks.size();
        if (n == 48 || n == 49) {
            int lo = marks[0], hi = marks[0];
            for (int m : marks) { lo = std::min(lo, m); hi = std::max(hi, m); }
            bool ok = lo >= 150 && hi <= 1000 && hi >= lo * 3 / 2 && hi <= lo * 3;
            const int cut = (lo + hi) / 2;
            int sLo = 1 << 30, sHi = 0, lLo = 1 << 30, lHi = 0;
            for (int m : marks) {
                if (m < cut) { sLo = std::min(sLo, m); sHi = std::max(sHi, m); } else { lLo = std::min(lLo, m); lHi = std::max(lHi, m); }
            }
            ok = ok && sHi * 4 <= sLo * 5 + 4 * 60 && lHi * 4 <= lLo * 5 + 4 * 60;   // each width within ~25 % (+60 µs)
            if (ok && periods.size() >= 40) {
                std::vector<int> p = periods;
                std::nth_element(p.begin(), p.begin() + long(p.size() / 2), p.end());
                const int med = p[p.size() / 2];
                ok = med >= 900 && med <= 6000;                        // fobs measured 3975–4200 µs; test-ism's synthetic 1050
                for (int q : periods) ok = ok && std::abs(q - med) * 10 <= med;   // within 10 % of the row's own period
            } else ok = false;
            if (ok) { Bits b; for (int m : marks) b.push_back(m >= cut); out.push_back(std::move(b)); }
        }
        marks.clear(); periods.clear();
    };
    for (size_t i = 0; i < r.size(); ++i) {
        const int d = r[i];
        if (d > 0) {
            if (d > 1200) { close(); continue; }                          // the wake-up's lead mark: not a bit
            marks.push_back(d);
            if (i + 1 < r.size() && r[i + 1] < 0) {
                const int gap = -r[i + 1];
                if (gap > 6000) { close(); ++i; continue; }               // the ~16 ms gap between rows
                periods.push_back(d + gap);
                ++i;
            } else close();
        } else if (-d > 6000) close();
    }
    close();
    return out;
}
} // namespace chryslerfob

inline bool chrysler(const Burst& b, std::vector<Reading>& out) {
    std::array<uint8_t, 6> best{};
    int bestN = 0;
    for (const Runs& runs : kit::keyedRuns(b)) {
        std::vector<std::array<uint8_t, 6>> frames;                       // this slice's good packets, in order
        for (const Bits& row : chryslerfob::rows(runs)) {
            if (row.size() == 49 && row[48]) continue;                    // the first packet's extra bit is always 0
            std::array<uint8_t, 6> by{};
            for (int i = 0; i < 48; ++i) if (row[size_t(i)]) by[size_t(i / 8)] |= uint8_t(1u << (i % 8));   // LSB first
            if (uint8_t(kit::sumBytes(by.data(), 5)) != by[5]) continue;
            bool zero = true, ones = true;
            for (uint8_t v : by) { zero &= v == 0; ones &= v == 0xFF; }
            if (zero || ones) continue;
            const int buttons = by[4] >> 4, several = (by[4] >> 2) & 1;
            const int pressed = (buttons & 1) + (buttons >> 1 & 1) + (buttons >> 2 & 1) + (buttons >> 3 & 1);
            if (several ? pressed < 2 : pressed != 1) continue;           // the flag and the buttons must agree
            frames.push_back(by);
        }
        // the packet heard most often in ONE slice (two rows of the same press), never counted across slices
        for (const auto& f : frames) {
            const int n = int(std::count(frames.begin(), frames.end(), f));
            if (n > bestN) { bestN = n; best = f; }
        }
    }
    if (!bestN) return false;
    const auto& by = best;
    const uint32_t id = uint32_t(by[0]) << 24 | uint32_t(by[1]) << 16 | uint32_t(by[2]) << 8 | by[3];
    const int buttons = by[4] >> 4;
    std::string word;
    for (const auto& nb : { std::pair<int, const char*>{1, "unlock"}, {2, "lock"}, {4, "panic"}, {8, "button 8"} })
        if (buttons & nb.first) word += (word.empty() ? "" : " + ") + std::string(nb.second);
    if (by[4] & 0x04) word += " (several buttons)";
    Reading r = fob("Chrysler", 43, id, buttons, word.c_str());
    r.confirm = bestN < 2;                                                // heard once: shown only after a repeat
    out.push_back(r);
    return true;
}

inline bool decode(const Burst& b, std::vector<Reading>& out) {
    return continental(b, out) || sixsc2(b, out) || gm(b, out) || chrysler(b, out);
}

} // namespace carfob

/** The remote families, strongest checks first. */
inline bool decodeRemotes(const Burst& b, std::vector<Reading>& out) {
    if (lightwave::decode(b, out)) return true;
    if (gecolor::decode(b, out)) return true;
    if (hcs361::decode(b, out)) return true;
    if (nexa::decode(b, out)) return true;
    if (x10::decode(b, out)) return true;
    if (somfy::decode(b, out)) return true;
    if (carfob::decode(b, out)) return true;
    if (gatecode::decode(b, out)) return true;
    return false;
}

} // namespace vibeism
