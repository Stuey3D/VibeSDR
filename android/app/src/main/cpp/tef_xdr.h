// tef_xdr.h — the XDR serial protocol of a TEF6686 receiver (PE5PVB TEF6686_ESP32 firmware and its forks, e.g.
// "Megatron"), as a header-only codec: command builders out, line parser in, and an RDS group → bit-stream
// encoder so the tuner's already-decoded groups can be fed through our own RdsDecoder (vibedsp) unchanged.
//
// ★★★ EVERYTHING HERE IS FROM THE FIRMWARE SOURCE, not guessed (PE5PVB/TEF6686_ESP32 @7637c3e, comms.cpp
//     XDRGTKRoutine + rds.cpp; cross-read with NoobishSVK/fm-dx-webserver datahandler.js), and the line shapes were
//     checked against the real receiver on the RX888 Beast (2026-12-06):
//       x            → "OK", "T<kHz>", "G<eq><ims>"         (serial: no password)
//       T<kHz>       → tune, kHz on EVERY band (LW 144–513, MW 520–1791, SW 1700–27000, OIRT 65000–74000,
//                      FM 64000/65000–108000). Anything else is not tuned (RDS cleared, T echoed). Airband: none.
//       M0 / M1      → FM / AM at that band's LAST frequency (echo M, then T)
//       W<hz>        → bandwidth: 0 = auto (FM only); FM 56000…311000 (16 filters); in AM the first four
//                      W values select 3 / 4 / 6 / 8 kHz. No AM auto. Echo W<hz>.
//       G<eq><ims>   → cEQ and iMS, 1 = on ("G10" = cEQ on, iMS off)
//       D0/D1/D2     → de-emphasis 50 µs / 75 µs / off
//       A0..A3       → RF AGC threshold (FM 92/90/87/84 dBµV, AM 102/99/96/94)
//       B0 / B1      → stereo allowed / forced mono
//       Z0 / Z1      → antenna input (2, 3 are no-ops on this firmware)
//       Q0           → squelch always open (fm-dx-webserver sends it at start; so do we)
//       X            → end of session (the firmware restores its own volume)
//     Lines it sends unprompted:
//       Ss37.7,2,4,236  (+ an empty line) every 66 ms — Ss stereo pilot, Sm mono, SM forced mono, SS forced
//                       (stereo); then level (dBf), WAM/multipath %, USN/ultrasonic noise %, IF bandwidth kHz.
//                       In AM: "Sm" and the two middle fields are co-channel and noise.
//       P<PI hex>[?…]   block A; the number of '?' is the firmware's doubt (0 sure … 3 unlikely). Before each R.
//       R<B><C><D><EE>  blocks B, C, D (4 hex each) and an error byte: bits 1-0 = B, 3-2 = C, 5-4 = D; each 2-bit
//                       level 0 none, 1 small corrected, 2 large corrected, 3 uncorrectable. Repeats suppressed.
//       T, M, W, G, D, A, B, Z, Q, F … echoes.
//  ★ On open the CH340's DTR and RTS MUST be released (TIOCMBIC) or the ESP32 resets / stays silent — the tty
//    transport (icom_transport.cpp TtyTransport) clears both as its first syscall and never raises them.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace tef {

/** FM filters the firmware offers, in Hz (doBW order). */
static constexpr int kFmBw[16] = { 56000, 64000, 72000, 84000, 97000, 114000, 133000, 151000,
                                   168000, 184000, 200000, 217000, 236000, 254000, 287000, 311000 };
/** AM filters in Hz, and the W value that selects each (the firmware reuses the first four FM indices). */
static constexpr int kAmBw[4]  = { 3000, 4000, 6000, 8000 };
static constexpr int kAmBwW[4] = { 56000, 64000, 72000, 84000 };

/** The receiver's ranges in kHz (constants.h + the T handler). The FM floor is 64 MHz on a TEF6686/7/8 build
 *  of the firmware with OIRT (65 MHz on others); 64 is what we offer, and a refusal comes back as no T change. */
struct RangeKhz { long lo, hi; bool fm; };
static constexpr RangeKhz kRanges[] = {
    { 144, 513, false },      // LW
    { 520, 1791, false },     // MW (9 or 10 kHz raster)
    { 1700, 27000, false },   // SW
    { 64000, 108000, true },  // OIRT + CCIR FM
};
inline bool khzTunable(long khz, bool* fm = nullptr) {
    for (const auto& r : kRanges) if (khz >= r.lo && khz <= r.hi) { if (fm) *fm = r.fm; return true; }
    return false;
}
/** ★ The mode FOLLOWS THE BAND: FM 64–108 MHz, AM below 27 MHz. Nothing else to choose. */
inline bool khzIsFm(long khz) { return khz >= 64000; }

// ── commands ────────────────────────────────────────────────────────────────────────────────
inline std::string cmdHello()            { return "x\n"; }
inline std::string cmdBye()              { return "X\n"; }
inline std::string cmdTune(long khz)     { return "T" + std::to_string(khz) + "\n"; }
inline std::string cmdMode(bool fm)      { return fm ? "M0\n" : "M1\n"; }
inline std::string cmdEqIms(bool eq, bool ims) { return std::string("G") + (eq ? "1" : "0") + (ims ? "1" : "0") + "\n"; }
inline std::string cmdDeemph(int us)     { return us == 75 ? "D1\n" : us == 0 ? "D2\n" : "D0\n"; }
inline std::string cmdAgc(int idx)       { return "A" + std::to_string(idx < 0 ? 0 : idx > 3 ? 3 : idx) + "\n"; }
inline std::string cmdMono(bool mono)    { return mono ? "B1\n" : "B0\n"; }
inline std::string cmdAntenna(int a)     { return "Z" + std::to_string(a ? 1 : 0) + "\n"; }
inline std::string cmdSquelchOpen()      { return "Q0\n"; }
/** Bandwidth in Hz for this mode; 0 = auto (FM only). "" = not a width this receiver has. */
inline std::string cmdBandwidth(bool fm, int hz) {
    if (fm) {
        if (hz == 0) return "W0\n";
        for (int w : kFmBw) if (w == hz) return "W" + std::to_string(w) + "\n";
        return "";
    }
    for (int i = 0; i < 4; i++) if (kAmBw[i] == hz) return "W" + std::to_string(kAmBwW[i]) + "\n";
    return "";
}

// ── lines in ────────────────────────────────────────────────────────────────────────────────
enum class Kind { None, Ok, Freq, Mode, Signal, Pi, Rds, EqIms, Bw, Deemph, Agc, Mono, Antenna, Other };

struct Line {
    Kind kind = Kind::None;
    long value = 0;            ///< Freq: kHz · Mode: 0 FM / 1 AM · Bw: Hz as sent in W (0 = auto) · Deemph: D index …
    // Signal
    bool stereo = false;       ///< the pilot is locked (Ss / SS)
    bool forcedMono = false;   ///< SM / SS
    bool amLine = false;       ///< "Sm" can be either: the caller knows the mode; kept for completeness
    double level = 0;          ///< dBf
    int wam = -1, usn = -1, bwKhz = -1;
    // Pi / Rds
    uint16_t pi = 0;
    int piDoubt = 0;           ///< number of '?' after the PI (0 = sure)
    uint16_t b = 0, c = 0, d = 0;
    int errB = 0, errC = 0, errD = 0;
    // EqIms
    bool eq = false, ims = false;
};

inline int hexNib(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}
inline bool hex4(const char* p, uint16_t& out) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) { const int n = hexNib(p[i]); if (n < 0) return false; v = (v << 4) | (unsigned)n; }
    out = (uint16_t)v; return true;
}
inline bool allDigits(const char* p, bool allowMinus = true) {
    if (allowMinus && *p == '-') p++;
    if (!*p) return false;
    for (; *p; p++) if (*p < '0' || *p > '9') return false;
    return true;
}

/** One line from the receiver (without its newline; a trailing '\r' is tolerated). False = empty or unknown. */
inline bool parseLine(std::string s, Line& L) {
    L = Line{};
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
    if (s.empty()) return false;
    const char* p = s.c_str();
    if (s == "OK") { L.kind = Kind::Ok; return true; }
    const char k = p[0];
    const char* a = p + 1;
    switch (k) {
    case 'T': if (!allDigits(a, false)) return false; L.kind = Kind::Freq; L.value = std::atol(a); return true;
    case 'M': if (!allDigits(a, false)) return false; L.kind = Kind::Mode; L.value = std::atol(a); return true;
    case 'W': if (!allDigits(a, false)) return false; L.kind = Kind::Bw; L.value = std::atol(a); return true;
    case 'D': if (!allDigits(a, false)) return false; L.kind = Kind::Deemph; L.value = std::atol(a); return true;
    case 'A': if (!allDigits(a, false)) return false; L.kind = Kind::Agc; L.value = std::atol(a); return true;
    case 'B': if (!allDigits(a, false)) return false; L.kind = Kind::Mono; L.value = std::atol(a); return true;
    case 'Z': if (!allDigits(a, false)) return false; L.kind = Kind::Antenna; L.value = std::atol(a); return true;
    case 'G':
        if (std::strlen(a) != 2 || (a[0] != '0' && a[0] != '1') || (a[1] != '0' && a[1] != '1')) return false;
        L.kind = Kind::EqIms; L.eq = a[0] == '1'; L.ims = a[1] == '1'; return true;
    case 'P': {
        if (std::strlen(a) < 4 || !hex4(a, L.pi)) return false;
        int q = 0;
        for (const char* r = a + 4; *r; r++) { if (*r == '?') q++; else return false; }
        L.kind = Kind::Pi; L.piDoubt = q; return true;
    }
    case 'R': {
        if (std::strlen(a) != 14) return false;
        if (!hex4(a, L.b) || !hex4(a + 4, L.c) || !hex4(a + 8, L.d)) return false;
        const int h = hexNib(a[12]), l = hexNib(a[13]);
        if (h < 0 || l < 0) return false;
        const int e = (h << 4) | l;
        L.errB = e & 3; L.errC = (e >> 2) & 3; L.errD = (e >> 4) & 3;
        L.kind = Kind::Rds; return true;
    }
    case 'S': {
        // Ss / Sm / SS / SM then "level,wam,usn,bw". (A bare S… with other letters is the scanner's — ignored.)
        if (s.size() < 3) return false;
        const char t = p[1];
        if (t != 's' && t != 'm' && t != 'S' && t != 'M') return false;
        L.stereo = t == 's' || t == 'S';
        L.forcedMono = t == 'S' || t == 'M';
        L.amLine = t == 'm';
        /* ★★★ THE FIRMWARE PRINTS A NEGATIVE LEVEL AS "-9.-1" (and -0.5 as "0.-5"): two C integer divisions, each
         *  truncating toward zero, each carrying its own sign (comms.cpp: ((S*100)+10875)/1000 "." ((S*100)+10875)/100%10).
         *  strtod read "-9." and stopped at the second minus — every weak or empty channel failed to parse (found on the
         *  Beast's receiver sweeping an empty band, 2026-12-06). Read as: sign of EITHER part, |int| + |tenth|/10. */
        const char* q = p + 2;
        bool neg = false;
        if (*q == '-') { neg = true; ++q; }
        if (*q < '0' || *q > '9') return false;
        long ip = 0;
        while (*q >= '0' && *q <= '9') ip = ip * 10 + (*q++ - '0');
        double frac = 0;
        if (*q == '.') {
            ++q;
            if (*q == '-') { neg = true; ++q; }
            double scale = 0.1;
            while (*q >= '0' && *q <= '9') { frac += (*q++ - '0') * scale; scale *= 0.1; }
        }
        L.level = (neg ? -1.0 : 1.0) * ((double)ip + frac);
        char* end = const_cast<char*>(q);
        if (*end == ',') { L.wam = (int)std::strtol(end + 1, &end, 10); }
        if (*end == ',') { L.usn = (int)std::strtol(end + 1, &end, 10); }
        if (*end == ',') { L.bwKhz = (int)std::strtol(end + 1, &end, 10); }
        L.kind = Kind::Signal; return true;
    }
    default: break;
    }
    L.kind = Kind::Other;
    return true;
}

// ── RDS: a decoded group back into the 104-bit stream ──────────────────────────────────────
// ★★ WHY RE-ENCODE: our RdsDecoder (vibedsp) already assembles everything a group can carry — PS with its
//    segment confirmation, RT A/B, RT+, ECC, CT, AF, PTY/PTYN, Long PS, EON, ODAs — and it eats bits. A tuner that
//    hands us whole groups is just a perfect demodulator: give it the same 104 bits with correct checkwords and
//    every field the FM path shows comes for free, with one decoder and one set of rules.
//  ★★ PER BLOCK, NOT PER GROUP (2026-12-06, the Beast at 38.9 dBf: "FLEX F" and 71 % of groups thrown away, while the
//     firmware's own screen read FLEX FM). A block the tuner could not correct (level 3) — or block A without a
//     believable PI — goes in with a checkword that no correctable burst explains, so our decoder marks THAT block bad
//     and uses the rest exactly as it does off air: a PS segment needs only B and D, a bad C costs it nothing. Dropping
//     the whole group for any bad block lost most PS segments on a fading station. Corrected levels 1–2 are the
//     tuner's own repair and are trusted. The grid stays aligned (every group is 104 bits).

/** EN 50067 checkword: the 10-bit remainder of data·x^10 modulo g(x) = x^10+x^8+x^7+x^5+x^4+x^3+1. */
inline uint16_t rdsCheck(uint16_t data) {
    uint32_t r = (uint32_t)data << 10;
    for (int i = 25; i >= 10; i--) if (r & (1u << i)) r ^= (0x5B9u << (i - 10));
    return (uint16_t)(r & 0x3FF);
}
static constexpr uint16_t kOffA = 0x0FC, kOffB = 0x198, kOffC = 0x168, kOffCp = 0x350, kOffD = 0x1B4;

/** The syndrome of a 26-bit word (linear: the data part's checkword XOR the check bits). */
inline uint16_t rdsSyndrome(uint32_t w) { return (uint16_t)((rdsCheck((uint16_t)(w >> 10)) ^ w) & 0x3FF); }
/** A syndrome no burst of ≤ 5 bits anywhere in a block explains (the most our decoder ever repairs): XORed into a
 *  checkword, it makes a block our RdsDecoder can only call bad — never "repair" into invented data. */
inline uint16_t rdsBadSyndrome() {
    static const uint16_t s = [] {
        bool used[1024] = {};
        for (int len = 1; len <= 5; ++len) {
            const uint32_t ends = len == 1 ? 1u : (1u | (1u << (len - 1)));
            const int interior = len <= 2 ? 0 : len - 2;
            for (uint32_t mid = 0; mid < (1u << interior); ++mid)
                for (int sh = 0; sh + len <= 26; ++sh) used[rdsSyndrome(((ends | (mid << 1)) << sh) & 0x3FFFFFF)] = true;
        }
        for (uint16_t k = 1; k < 1024; ++k) if (!used[k]) return k;
        return (uint16_t)0x3FF;
    }();
    return s;
}

/** Calls push(bit) 104 times: blocks A–D, MSB first, each 16 data bits + (checkword XOR offset). `badMask` bit k
 *  (0 = A … 3 = D) marks a block the tuner could not correct: its checkword is spoiled beyond repair (rdsBadSyndrome).
 *  Bit k + 4 marks a block the TUNER REPAIRED: one checkword bit is flipped, so our decoder repairs it too and counts
 *  the group as repaired — untrusted — and a PS segment from it commits only once seen the same twice (rds.cpp). */
template <class Push>
inline void groupBits(uint16_t a, uint16_t b, uint16_t c, uint16_t d, Push&& push, unsigned badMask = 0) {
    const bool verB = (b >> 11) & 1;
    const uint16_t data[4] = { a, b, c, d };
    const uint16_t off[4] = { kOffA, kOffB, verB ? kOffCp : kOffC, kOffD };
    for (int k = 0; k < 4; k++) {
        uint16_t chk = (uint16_t)(rdsCheck(data[k]) ^ off[k]);
        if (badMask & (1u << k)) chk ^= rdsBadSyndrome();
        else if (badMask & (16u << k)) chk ^= 1u;
        const uint32_t blk = ((uint32_t)data[k] << 10) | chk;
        for (int i = 25; i >= 0; i--) push((int)((blk >> i) & 1));
    }
}

/** ★★★ Which blocks of this group are bad (bits 0–3 = A–D) or merely repaired (bits 4–7). PE5PVB's error levels:
 *  0 none, 1 small error corrected, 2 LARGE error corrected, 3 uncorrectable. A level-2 "correction" is a guess the
 *  tuner often gets wrong — BBC R3 at S9 with 10 % multipath read "BBO Ê5AG" (Stuart 12-06) — so 2 and 3 are BAD;
 *  1 is REPAIRED (accepted only when it repeats). PI: only a SURE PI (no '?') is good — ★★ 12-09 (Stuart: Heart's logo
 *  on Diverse FM, no RDS, after half a minute) the firmware REPEATS its last PI on every group, so a '?' PI read out of the
 *  noise "repeated" itself and the decoder confirmed it; a doubtful PI is BAD now, and only sure ones can confirm a station. */
inline unsigned groupBadMask(const Line& r, int piDoubt, bool havePi) {
    const unsigned bad = (havePi && piDoubt == 0 ? 0u : 1u) | (r.errB >= 2 ? 2u : 0u) | (r.errC >= 2 ? 4u : 0u) | (r.errD >= 2 ? 8u : 0u);
    const unsigned fixed = (r.errB == 1 ? 2u : 0u) | (r.errC == 1 ? 4u : 0u) | (r.errD == 1 ? 8u : 0u);
    return bad | ((fixed & ~bad) << 4);
}

}  // namespace tef
