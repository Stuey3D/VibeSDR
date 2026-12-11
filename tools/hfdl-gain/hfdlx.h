// vibe_hfdl.h — V12 HFDL: the HF aircraft datalink. PSK at 1800 symbols/s on USB (the carrier 1440 Hz above the dial),
// the preamble, an adaptive equaliser trained on every probe, the descrambler and deinterleaver, a soft K=7 Viterbi,
// and the PDUs (MPDU, LPDU, HFNPDU, ACARS inside). docs/v12/AVIATION.md §HFDL.
//
// ★★★ SOURCES. ITU-R M.1458 (free): M-PSK, 1800 Bd, the carrier at the SSB reference + 1440 Hz, raised-cosine shaping.
//     Everything else lives in ICAO Doc 9741 / ARINC 635 (paid); those facts were READ in dumphfdl (GPL-3.0-or-later,
//     read for inspiration only, no code copied): the A (127) and M1 (127, eight cyclic shifts = the eight rate/slot
//     modes) sequences, M2, the 15-symbol probe T (0x9AF), the frame of 30 data + 15 probe symbols (72 or 168 of them), the
//     15-bit scrambler restarted every 120 data symbols, the 40-row interleaver and its column steps (17 / 23), the
//     (171,133) K=7 code (rate ¼ = each coded bit sent twice), the PDU layouts and their CRC. Our own code throughout.
// ★★ THE RECEIVER (per channel, at exactly 4 samples a symbol = 7200 S/s):
//    1. DETECT the A sequence by DIFFERENTIAL correlation (y[n]·y*[n−4] against a_k·a_{k−1}): blind to the carrier's
//       frequency, so a ±20 Hz aircraft and HF Doppler do not smear it; the A1/A2 pair is told apart by which peak is
//       first.
//    2. BUFFER the whole burst (its length is known from M1), then work on it as a block — non-causally:
//       • timing: the fractional offset (¼-sample steps) with the highest 16-symbol coherence over A1+A2;
//       • frequency: the phase slope of 16-symbol segment correlations over the 254 known A symbols;
//       • M1: which of the eight shifts (the mode: BPSK/QPSK/8PSK, single/double slot);
//       • a T/2-spaced NLMS equaliser (15 taps) with a decision-directed carrier loop, TRAINED TWICE over the 531
//         known preamble symbols, then decision-directed through the data and re-trained on every 15-symbol probe.
//    3. soft values (the equaliser output against the noise measured on the probes) → descramble → deinterleave →
//       the rate-¼ pairs ADDED (soft combining) → Viterbi → the PDU bytes (LSB first).
#pragma once
#include "vibe_avi_front.h"
#include "vibe_acars.h"
#include "vibe_hfdl_stations.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace vibehfdlx {
using vibehfdl::kGroundStations;

using cf32 = vibedsp::cf32;
static constexpr double kSymRate = 1800.0;
static constexpr int kSps = 4;
static constexpr double kWorkRate = kSymRate * kSps;   ///< 7200 S/s
static constexpr double kCarrierOffsetHz = 1440.0;      ///< above the USB dial (ITU-R M.1458)

static constexpr int kALen = 127, kM1Len = 127, kM2Len = 15, kTLen = 15, kDataLen = 30;
static constexpr int kPreambleKnown = 2 * kALen + kM1Len + kM2Len + 9 * kTLen;   ///< 531 symbols after the pre-key

/** The A sequence (127 BPSK symbols): bit 0 → +1, 1 → −1, first symbol on the air first. */
inline const std::array<int8_t, kALen>& aSeq() {
    static const std::array<int8_t, kALen> a = [] {
        static const uint8_t oct[16] = { 0x5B, 0xBC, 0x74, 0x57, 0x03, 0xD9, 0x89, 0x39, 0xF2, 0x08, 0xD5, 0x36, 0x94, 0x2C, 0x32, 0xFE };
        std::array<int8_t, kALen> r{};
        for (int i = 0; i < kALen; ++i) r[size_t(i)] = int8_t(((oct[i / 8] >> (7 - i % 8)) & 1) ? -1 : 1);
        return r;
    }();
    return a;
}
/** M1's base sequence (127 bits) and the eight shifts: index = the mode (0–3 single slot 300/600/1200/1800 bit/s, 4–7
 *  the same, double slot). */
inline int m1Bit(int i) {
    static const char* s = "0111011011110100010110010111110001000000110011011000111001110101110000100110000010101011010010010100111100100011010100001111111";
    return s[i % kM1Len] - '0';
}
static constexpr int kM1Shift[8] = { 72, 82, 113, 123, 61, 103, 93, 9 };
inline int8_t m1Sym(int mode, int j) { return int8_t(m1Bit(kM1Shift[mode] + j) ? -1 : 1); }
/** The probe / training sequence T (15 symbols), 0x9AF MSB first. */
inline int8_t tSym(int j) { return int8_t(((0x9AFu >> (14 - j)) & 1) ? -1 : 1); }

struct Mode { int bitsPerSym, segments, rate, colShift; };   // rate 4 = each coded bit twice
inline Mode modeOf(int m) {
    const int bps = (m & 3) == 0 || (m & 3) == 1 ? 1 : (m & 3) == 2 ? 2 : 3;
    return { bps, m < 4 ? 72 : 168, (m & 3) == 0 ? 4 : 2, m < 4 ? 17 : 23 };
}
inline int bitRate(int m) { static const int r[4] = { 300, 600, 1200, 1800 }; return r[m & 3]; }

/* ★★ 12-01 the detector: detQ 0.3 → 0.2, detPair 0.8 → 0.6. Same-IQ against dumphfdl 1.7.0 on the RX888 box (night):
 *  6535 kHz 14 → 17 of dumphfdl's 20 LPDUs, 8.9 MHz 14 → 15 of 15; 20 min of noise: 32 detections, no burst worked, no
 *  message (the CRC). The cost is a preamble analysed now and then (~2 per minute of noise). */
struct Tuning { float minCoh = 0.25f, tSpan = 4.0f; float detQ = 0.2f, detPair = 0.6f; float mu = 0.06f; float pllA = 0.05f, pllB = 0.002f; int eqTaps = 11; bool scrambleOld = true; bool segSigma = true; };
inline Tuning& tuning() { static Tuning t; return t; }
/** ★ hfdl-gain experiments (all off = the shipped decoder, bit for bit). */
struct Exp { bool cohDet = false; float cohQ = 0.55f, cohGate = 0; int pairSlack = 0; float m1Min = 0.3f, m1Ratio = 1.4f; int multi = 0; bool ddOff = false; int iter = 0; bool always = false; bool bidir = false; float clip = 0; float muIter = 1.0f; int dump = 0; bool fres = false; float fresHz = 250, fresCoh = 0, fresM1 = 0; bool fresFirst = false; };
inline Exp& exp() { static Exp e; return e; }
/** ★ hfdl-gain2: the last preamble's M1 scores per mode — seg = the shipped 16-symbol segment metric, coh = coherent with
 *  the phase interpolated between A2's end and the nine T probes after M2 (M1 + M2 = 142 symbols). */
struct M1Log { float seg[8] = {}, coh[8] = {}; };
inline M1Log& m1log() { static M1Log l; return l; }
/** One analysed burst, as decoded (kind: 1 SPDU good, 2 SPDU bad, 3 MPDU header good, 4 header bad). */
struct BurstRec {
    int chan = -1; double hz = 0, t = 0; int mode = -1; float coh = 0, m1 = 0, m1b = 0, snr = 0, fHz = 0;
    int kind = 0, lpduAll = 0, lpduOk = 0, nMsgs = 0, pass = 0, firstOk = 0, firstKind = 0, taps = 0, rescued = 0;
    std::vector<uint8_t> bytes, bits; std::vector<vibedsp::cf32> dsyms, win, ref; std::vector<float> segSig, segErr;
};
/** A preamble that was not worked: why = 1 A coherence too low, 2 the carrier > 250 Hz off, 3 M1 unclear. */
inline std::function<void(int, double, double, int, float, float, float)>& syncHook() { static std::function<void(int, double, double, int, float, float, float)> h; return h; }
inline std::function<void(const BurstRec&)>& burstHook() { static std::function<void(const BurstRec&)> h; return h; }
inline std::function<void(int, int64_t, cf32)>& tapHook() { static std::function<void(int, int64_t, cf32)> h; return h; }
inline bool qtrace() { static const bool d = std::getenv("HX_QTRACE") != nullptr; return d; }
inline bool debug() { static const bool d = std::getenv("HFDL_DEBUG") != nullptr; return d; }

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  THE CODING LAYERS: descrambler, deinterleaver, Viterbi, the frame check. The descrambler, deinterleaver and frame
//  check were rewritten clean-room 2026-12-02 (docs/v12/CLEAN-FINAL.md) from their mathematical definitions.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
/** The data-symbol scrambler: a maximal-length sequence, b[n] = b[n−1] ⊕ b[n−15] (x¹⁵ + x¹⁴ + 1), one bit per DATA
 *  symbol (probes excluded), restarted every 120 data symbols (four 30-symbol frames). At each restart the fifteen
 *  previous bits b[−1] … b[−15] are 0x4D4B read from its bit 0 upwards. A 1 turns the symbol by π. */
struct Scrambler {
    static constexpr uint16_t kSeed = 0x4D4B;
    static constexpr int kRestart = 120;
    uint16_t hist = kSeed;     ///< bit j = b[n − 1 − j]
    int used = 0;
    bool next() {
        if (used == kRestart) { hist = kSeed; used = 0; }
        const uint16_t b = uint16_t((hist ^ (hist >> 14)) & 1);
        hist = uint16_t(((hist << 1) | b) & 0x7FFF);
        ++used;
        return b != 0;
    }
};

/** The block deinterleaver as a read order: the output's k-th value is the received value order[k]. 40 rows, C = N/40
 *  columns; received value i sits at row i mod 40, column (⌊i/40⌋ − s·i) mod C (s = 17 single slot, 23 double); the
 *  output walks column after column, stepping 9 rows (mod 40) each time. */
inline std::vector<int> deinterleaveOrder(int n, int colShift) {
    constexpr int kRows = 40, kRowStep = 9;
    std::vector<int> order;
    if (n <= 0 || n % kRows) return order;
    const int cols = n / kRows;
    std::vector<int> cell(size_t(n), 0);                     // cell[row · C + col] = received index
    for (int i = 0; i < n; ++i) {
        const long long c = ((long long)(i / kRows) - (long long)colShift * i) % cols;
        cell[size_t((i % kRows) * cols + int(c < 0 ? c + cols : c))] = i;
    }
    order.resize(size_t(n));
    for (int k = 0; k < n; ++k) order[size_t(k)] = cell[size_t(((kRowStep * k) % kRows) * cols + k / kRows)];
    return order;
}

/** Soft K=7 rate-½ Viterbi, generators 0x6D (first) and 0x4F, encoder register = (state << 1 | bit), started and ended in
 *  state 0. `soft[2i], soft[2i+1]` = the pair for bit i, positive = 0. Returns the decoded bits (0/1). */
inline std::vector<uint8_t> viterbi27(const std::vector<float>& soft) {
    const int nb = int(soft.size() / 2);
    static const std::array<uint8_t, 128> outs = [] {
        std::array<uint8_t, 128> o{};
        for (int r = 0; r < 128; ++r) o[size_t(r)] = uint8_t((__builtin_popcount(r & 0x6D) & 1) | ((__builtin_popcount(r & 0x4F) & 1) << 1));
        return o;
    }();
    std::vector<float> pm(64, -1e30f), nm(64);
    pm[0] = 0;
    std::vector<uint64_t> dec(size_t(nb), 0);
    for (int i = 0; i < nb; ++i) {
        const float s0 = soft[size_t(2 * i)], s1 = soft[size_t(2 * i + 1)];
        float bm[4];
        for (int o = 0; o < 4; ++o) bm[o] = ((o & 1) ? -s0 : s0) + ((o & 2) ? -s1 : s1);
        uint64_t d = 0;
        for (int ns = 0; ns < 64; ++ns) {
            // ns = ((ps << 1) | b) & 63 → b = ns & 1; ps = (ns >> 1) | (hi << 5), hi ∈ {0,1}
            const int b = ns & 1;
            const int p0 = ns >> 1, p1 = (ns >> 1) | 32;
            const float m0 = pm[size_t(p0)] + bm[outs[size_t(((p0 << 1) | b) & 127)]];
            const float m1 = pm[size_t(p1)] + bm[outs[size_t(((p1 << 1) | b) & 127)]];
            if (m1 > m0) { nm[size_t(ns)] = m1; d |= 1ull << ns; } else nm[size_t(ns)] = m0;
        }
        dec[size_t(i)] = d;
        pm.swap(nm);
    }
    std::vector<uint8_t> bits((size_t)nb);
    int s = 0;
    for (int i = nb - 1; i >= 0; --i) {
        bits[size_t(i)] = uint8_t(s & 1);
        const int hi = int((dec[size_t(i)] >> s) & 1);
        s = (s >> 1) | (hi << 5);
    }
    return bits;
}

/** The HFDL frame check over `n` bytes, sent low byte first right after them: the CRC catalogued as CRC-16/IBM-SDLC
 *  (x¹⁶ + x¹² + x⁵ + 1, reflected, preset all ones, final complement; check value 0x906E). */
inline uint16_t fcs16(const uint8_t* b, size_t n) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < n; ++i) { c ^= b[i]; for (int k = 0; k < 8; ++k) c = uint16_t(c & 1 ? (c >> 1) ^ 0x8408 : c >> 1); }
    return uint16_t(~c);
}
inline bool crcOk(const uint8_t* b, size_t n) { return fcs16(b, n) == uint16_t(b[n] | b[n + 1] << 8); }

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  THE PDUs (rewritten clean-room 2026-12-02, docs/v12/CLEAN-FINAL.md — field layouts are ICAO Doc 9741 / ARINC 635
//  facts as restated in that file's specification; the parsing below is our own)
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
inline uint8_t rev8(uint8_t b) { uint8_t r = 0; for (int i = 0; i < 8; ++i) if (b >> i & 1) r = uint8_t(r | 0x80 >> i); return r; }
/** A 24-bit ICAO address: three bytes, each bit-reversed, the first the most significant. */
inline uint32_t icaoAt(const uint8_t* p) { return uint32_t(rev8(p[0])) << 16 | uint32_t(rev8(p[1])) << 8 | rev8(p[2]); }
/** A 20-bit two's-complement coordinate → degrees (× 180 / (2¹⁹ − 1)). */
inline double coordDeg(uint32_t raw) {
    int32_t v = int32_t(raw & 0xFFFFF);
    if (v & 0x80000) v -= 0x100000;
    return double(v) * 180.0 / 524287.0;
}
/** A reported position is used only with neither raw field at the "no fix" value 0x7FFFF, both finite and on the globe. */
inline bool validPos(uint32_t rawLat, uint32_t rawLon, double lat, double lon) {
    return rawLat != 0x7FFFF && rawLon != 0x7FFFF && std::isfinite(lat) && std::isfinite(lon) && std::fabs(lat) <= 90.0 && std::fabs(lon) <= 180.0;
}
/** A ground station's short display name ("" = show its number) — from vibe_hfdl_stations.h (attributed data). */
inline const char* gsName(int id) {
    for (const auto& s : kGroundStations) if (s.id == id) return s.name;
    return "";
}

/** One LPDU as decoded (aircraft-sourced or uplink). */
struct Message {
    bool downlink = true;
    int srcId = -1, dstId = -1;        ///< aircraft id (on this ground station) / ground station id
    int lpduType = -1;                 ///< 0x0D unnumbered data, 0x1D acked data, 0x8F logon request, …
    std::string typeName;
    uint32_t icao = 0;                 ///< logon PDUs
    int hfnpdu = -1;                   ///< 0xD1 performance data, 0xD5 frequency data, 0xFF ACARS, …
    std::string flight;
    double lat = NAN, lon = NAN;
    int assignedId = -1;               ///< a logon confirm's (uplink): the aircraft ID the ground station gave this ICAO
    bool hasAcars = false, acarsCrcOk = false;
    vibeacars::Block acars;
    // the burst
    int channel = -1; double hz = 0, t = 0; int mode = -1; float snrDb = 0, freqErrHz = 0;
};

/** The LPDU type in plain words (our own wording). */
inline std::string lpduName(int type) {
    switch (type) {
        case 0x0D: return "Data";
        case 0x1D: return "Data, acknowledgement asked";
        case 0x8F: return "Logon request";
        case 0xBF: return "Logon request (direct link)";
        case 0x4F: return "Logon resume request";
        case 0x9F: return "Logon accepted";
        case 0x5F: return "Logon resume accepted";
        case 0x3F: return "Logoff";
        case 0x2F: return "Logon refused";
        default: { char b[24]; std::snprintf(b, sizeof b, "LPDU type %02X", type & 0xFF); return b; }
    }
}
/** How many bytes an LPDU type's own fields take, the type byte included (0 = unknown: nothing more is read). */
inline int lpduOwnLen(int type) {
    switch (type) {
        case 0x0D: case 0x1D: return 1;
        case 0x8F: case 0xBF: case 0x4F: return 4;                 // + ICAO address
        case 0x9F: case 0x5F: return 8;                            // + ICAO, the aircraft ID given, 3 more bytes
        case 0x3F: case 0x2F: return 5;                            // + ICAO, a reason code
        default: return 0;
    }
}

/** An HFNPDU (`h`, `n` bytes; 0xFF then its type): the type is recorded; a performance (0xD1) or frequency (0xD5) report
 *  gives the flight and position, enveloped data (0xFF) the ACARS block, handed to the ACARS parser. */
inline void parseHfnpdu(const uint8_t* h, size_t n, Message& m) {
    if (n < 2 || h[0] != 0xFF) return;
    m.hfnpdu = h[1];
    if ((h[1] == 0xD1 || h[1] == 0xD5) && n >= 15) {
        size_t a = 2, e = 8;                                       // the flight: six characters, spaces trimmed
        while (a < e && h[a] == ' ') ++a;
        while (e > a && h[e - 1] == ' ') --e;
        m.flight.assign(reinterpret_cast<const char*>(h + a), e - a);
        const uint32_t rawLat = uint32_t(h[8]) | uint32_t(h[9]) << 8 | uint32_t(h[10] & 0x0F) << 16;
        const uint32_t rawLon = uint32_t(h[10] >> 4) | uint32_t(h[11]) << 4 | uint32_t(h[12]) << 12;
        const double lat = coordDeg(rawLat), lon = coordDeg(rawLon);
        if (validPos(rawLat, rawLon, lat, lon)) { m.lat = lat; m.lon = lon; }
        return;
    }
    if (h[1] != 0xFF) return;
    // ★ enveloped data: one ACARS block as VHF sends it after its sync — [SOH] mode … ETX BCS BCS DEL
    size_t from = 2;
    if (from < n && h[from] == 0x01) ++from;
    if (n - from < 16 || (h[n - 1] & 0x7F) != 0x7F) return;
    const size_t end = n - 1;                                      // the DEL dropped
    // CRC-16/KERMIT (0x1021 reflected, preset 0, no complement) over the block and its BCS: 0 when good
    uint16_t c = 0;
    for (size_t i = from; i < end; ++i) { c ^= h[i]; for (int k = 0; k < 8; ++k) c = uint16_t(c & 1 ? (c >> 1) ^ 0x8408 : c >> 1); }
    std::vector<uint8_t> blk;
    blk.reserve(end - 2 - from);
    for (size_t i = from; i < end - 2; ++i) blk.push_back(uint8_t(h[i] & 0x7F));
    vibeacars::Block ab;
    if (!vibeacars::parse(blk, ab)) return;
    m.hasAcars = true;
    m.acarsCrcOk = c == 0;
    m.acars = ab;
    if (m.flight.empty()) m.flight = ab.flight;
}

/** One LPDU (`p`, `len` bytes including its own frame check) into a record; false = too short or a bad check. */
inline bool parseLpdu(const uint8_t* p, size_t len, Message& m) {
    if (len < 3 || !crcOk(p, len - 2)) return false;
    m.lpduType = p[0];
    m.typeName = lpduName(p[0]);
    const size_t body = len - 2;
    const int own = lpduOwnLen(p[0]);
    if (own > 1 && body >= size_t(own)) {
        m.icao = icaoAt(p + 1);
        if (p[0] == 0x9F || p[0] == 0x5F) m.assignedId = p[4];
    }
    if (own >= 1 && body > size_t(own)) parseHfnpdu(p + own, body - size_t(own), m);
    return true;
}

/** An MPDU (byte 0 bit 0 set; an SPDU — the ground station's squitter — gives nothing): its header, checked, then each
 *  LPDU in order, one record per good LPDU. Downlink: [flags, L LPDUs][ground station][aircraft][3 link bytes][L lengths
 *  − 1][check]. Uplink: [flags, A − 1 aircraft blocks][ground station] then per block [aircraft][Lₐ in bits 4–7][Lₐ lengths
 *  − 1], then the check. Records: downlink srcId = aircraft, dstId = ground station; uplink the other way round. */
inline std::vector<Message> parseMpdu(const uint8_t* b, size_t n) {
    std::vector<Message> out;
    if (n < 4 || !(b[0] & 1)) return out;
    const bool down = (b[0] & 2) != 0;
    const int gs = b[1] & 0x7F;
    std::vector<std::pair<int, size_t>> lpdus;                    // (aircraft, length) in order
    size_t hdr;
    if (down) {
        const int L = (b[0] >> 2) & 0x0F;
        hdr = 6 + size_t(L);
        if (n < hdr + 2) return out;
        for (int i = 0; i < L; ++i) lpdus.push_back({ b[2], size_t(b[6 + i]) + 1 });
    } else {
        const int A = ((b[0] >> 4) & 7) + 1;
        size_t at = 2;
        for (int k = 0; k < A; ++k) {
            if (at + 2 > n) return out;
            const int ac = b[at], La = b[at + 1] >> 4;
            at += 2;
            if (at + size_t(La) > n) return out;
            for (int i = 0; i < La; ++i) lpdus.push_back({ ac, size_t(b[at + size_t(i)]) + 1 });
            at += size_t(La);
        }
        hdr = at;
        if (n < hdr + 2) return out;
    }
    if (!crcOk(b, hdr)) return out;
    size_t at = hdr + 2;
    for (const auto& [ac, len] : lpdus) {
        if (at + len > n) break;
        Message m;
        m.downlink = down;
        m.srcId = down ? ac : gs;
        m.dstId = down ? gs : ac;
        if (parseLpdu(b + at, len, m)) out.push_back(std::move(m));
        at += len;
    }
    return out;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  ONE CHANNEL
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
struct Stats { uint64_t detections = 0, noM1 = 0, bursts = 0, pdus = 0, crcBad = 0, messages = 0, rescued = 0; };

/** ★ hfdl-gain2: an in-place radix-2 FFT of 512 points (the preamble's frequency search). */
inline void fft512(cf32* a) {
    constexpr int N = 512;
    static const std::array<cf32, N / 2> tw = [] { std::array<cf32, N / 2> t{}; for (int i = 0; i < N / 2; ++i) t[size_t(i)] = std::polar(1.0f, float(-2 * M_PI * i / N)); return t; }();
    for (int i = 1, j = 0; i < N; ++i) {
        int bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (int len = 2; len <= N; len <<= 1)
        for (int i = 0; i < N; i += len)
            for (int k = 0; k < len / 2; ++k) {
                const cf32 u = a[i + k], v = a[i + k + len / 2] * tw[size_t(k * (N / len))];
                a[i + k] = u + v; a[i + k + len / 2] = u - v;
            }
}

class Demod {
public:
    explicit Demod(double fs) : fs_(fs), step_(fs / kWorkRate) {
        // a low-pass for the channel (the signal is ±1.2 kHz): flat to 1.3 kHz, shut by 2.2 kHz, at 7200 S/s
        lp_.reset(new vibedsp::FirDecimator(vibedsp::designLowpass(1750.0 / kWorkRate, 900.0 / kWorkRate, true), 1));
        const auto& a = aSeq();
        for (int k = 1; k < kALen; ++k) bb_[size_t(k - 1)] = float(a[size_t(k)] * a[size_t(k - 1)]);
    }
    void setChannel(int c, double hz) { chan_ = c; hz_ = hz; }
    const Stats& stats() const { return st_; }

    template <class Out> void feed(const cf32* z, int n, Out&& out) {
        rs_.clear();
        for (int i = 0; i < n; ++i) {
            h_[0] = h_[1]; h_[1] = h_[2]; h_[2] = h_[3]; h_[3] = z[i];
            while (mu_ < 1.0) {
                const float m = float(mu_);
                const cf32 p0 = h_[0], p1 = h_[1], p2 = h_[2], p3 = h_[3];
                const cf32 a0 = -0.5f * p0 + 1.5f * p1 - 1.5f * p2 + 0.5f * p3, a1 = p0 - 2.5f * p1 + 2.0f * p2 - 0.5f * p3, a2 = -0.5f * p0 + 0.5f * p2;
                rs_.push_back(((a0 * m + a1) * m + a2) * m + p1);
                mu_ += step_;
            }
            mu_ -= 1.0;
        }
        y_.resize(rs_.size() + 4);
        const int k = lp_->process(rs_.data(), int(rs_.size()), y_.data());
        for (int i = 0; i < k; ++i) sample_(y_[size_t(i)], out);
    }

private:
    static constexpr int kRing = 4096;    // > A1 + A2 (254 symbols × 4) plus margin
    template <class Out> void sample_(cf32 v, Out& out) {
        const int64_t n = ++n_;
        if (tapHook()) tapHook()(chan_, n, v);
        ring_[size_t(n & (kRing - 1))] = v;
        const cf32 d = v * std::conj(ring_[size_t((n - kSps) & (kRing - 1))]);
        dif_[size_t(n & (kRing - 1))] = d;
        difAbs_[size_t(n & (kRing - 1))] = std::abs(d);
        // ★ the differential correlator: D(n) = Σ_k bb[k]·d[n − 4(125−k)]
        cf32 D(0, 0); float sa = 0;
        for (int k = 0; k < 126; ++k) {
            const size_t ix = size_t((n - 4 * (125 - k)) & (kRing - 1));
            D += bb_[size_t(k)] * dif_[ix]; sa += difAbs_[ix];
        }
        const float q = sa > 0 ? std::abs(D) / sa : 0;
        qh_[size_t(n & (kRing - 1))] = q;
        /* ★★ THE PAIR, NOT ONE A. A1 and A2 are the same 127 symbols back to back, so the true A2 end has Q there AND
         *  508 samples (127 symbols) before; a partial overlap with the pre-key, an impulse or a level step (the
         *  "phantom" detections on both 6535 and 6619 at once) has one or neither. P = Q(n) + Q(n−508) is held over
         *  256 samples and its peak taken (a strong burst used to commit 36 symbols early on the first crossing). */
        /* ★★★ 12-01 NO BLIND SECONDS AFTER A BURST. The correlator ran only outside a burst, and a burst was held until the
         *  LONGEST frame's end (a double-slot one, 4.2 s) plus 200 symbols of cool-down — so the burst in the NEXT slot
         *  (2.13 s on) was never seen: on the RX888's 6535 kHz (12-01) KAC351's logon was decoded and ANA216's, two seconds
         *  later, was not; KNE572 and CAL082 the same. Now the correlator runs on every sample, the burst is analysed as
         *  soon as its preamble is in (the mode gives its true length), decoded at its own end, and detection resumes there. */
        float q1 = qh_[size_t((n - 4 * kALen) & (kRing - 1))];
        // ★ hfdl-gain: the A1 peak within ±slack samples of exactly 127 symbols back (multipath / a clock a little off
        //   make the two narrow differential peaks land a sample or two from 508 apart)
        for (int d = 1; d <= exp().pairSlack; ++d)
            q1 = std::max(q1, std::max(qh_[size_t((n - 4 * kALen - d) & (kRing - 1))], qh_[size_t((n - 4 * kALen + d) & (kRing - 1))]));
        const float pq = q + q1;
        /* ★ hfdl-gain: a SECOND detector, coherent over 8-symbol segments (16 of them) of the A sequence — no noise×noise
         *  term, so it holds where the differential one fades (a tone or a burst of noise in the channel). */
        float sc = 0, sc1 = 0;
        if (exp().cohDet && q < exp().cohGate) sh_[size_t(n & (kRing - 1))] = 0;   // ★ gated: no A end can be here
        else if (exp().cohDet) {
            const auto& A = aSeq();
            cf32 acc(0, 0); float tot = 0, sumAbs = 0;
            for (int k = 0; k < kALen; ++k) {
                const cf32 v2 = ring_[size_t((n - 4 * (126 - k)) & (kRing - 1))];
                acc += float(A[size_t(k)]) * v2; sumAbs += std::abs(v2);
                if ((k & 7) == 7 || k == kALen - 1) { tot += std::abs(acc); acc = cf32(0, 0); }
            }
            sc = sumAbs > 0 ? tot / sumAbs : 0;
            sh_[size_t(n & (kRing - 1))] = sc;
        }
        if (exp().cohDet) {
            sc = sh_[size_t(n & (kRing - 1))];
            sc1 = sh_[size_t((n - 4 * kALen) & (kRing - 1))];
            for (int d = 1; d <= 2; ++d) sc1 = std::max(sc1, std::max(sh_[size_t((n - 4 * kALen - d) & (kRing - 1))], sh_[size_t((n - 4 * kALen + d) & (kRing - 1))]));
        }
        const bool cohHit = exp().cohDet && sc + sc1 > 2 * exp().cohQ + 0.1f && std::min(sc, sc1) > exp().cohQ;
        if (qtrace() && q > 0.3f) std::fprintf(stderr, "  [qq ch%d n=%lld %.4f] q %.2f\n", chan_, (long long)n, double(n) / kWorkRate, q);
        if (qtrace()) {
            if (pq > trPq_) { trPq_ = pq; trQ_ = q; trQ1_ = q1; }
            if ((n & 1023) == 0) { std::fprintf(stderr, "  [q ch%d %.2f] max P %.2f (q %.2f q1 %.2f)%s\n", chan_, double(n) / kWorkRate, trPq_, trQ_, trQ1_, inBurst_ ? " IN" : ""); trPq_ = 0; }
        }
        if (inBurst_) {
            burst_.push_back(v);
            /* ★★ A BETTER PAIR WHILE THE PREAMBLE IS BUFFERED: a long pre-key (or a partial overlap) can commit the detector
             *  before the true A2 end; if the preamble then fails, the burst is re-armed at the best pair seen since. */
            const float metricB = pq + (exp().cohDet ? sc + sc1 : 0);
            if (!analysed_ && n > startN_ && ((pq > tuning().detPair && std::min(q, q1) > tuning().detQ) || cohHit) && metricB > altQ_) { altQ_ = metricB; altN_ = n; altW_ = std::arg(D); }
            if (int(burst_.size()) >= need_) {
                if (!analysed_) {
                    if (!analyse_()) {
                        const bool re = altN_ > 0 && n - altN_ < 2 * 4 * kALen;
                        const int64_t aN = altN_; const float aW = altW_, aQ = altQ_;
                        endBurst_();
                        if (re) { cand_ = true; bestQ_ = aQ; bestN_ = aN; bestW_ = aW; }   // the hold below decides, as for any pair
                        return;
                    }
                    analysed_ = true;
                    need_ = int(std::ceil(pT_)) + 4 * (pTotal_ + 2) + 2 * std::max(5, tuning().eqTaps | 1) + 8;
                    if (int(burst_.size()) < need_) return;
                }
                decode_(out);
                endBurst_();
            }
            return;
        }
        if (cool_ > 0) { --cool_; return; }
        if (debug() && !cand_) noiseP_ += 1e-4 * (std::norm(v) - noiseP_);   // ★ diagnosis only: the level between bursts
        if (n < 4 * 260) return;
        if (cand_) {
            const float metric = pq + (exp().cohDet ? sc + sc1 : 0);
            if (metric > bestQ_) { bestQ_ = metric; bestN_ = n; bestW_ = std::arg(D); }
            /* ★★ HELD PAST THE PAIR'S OWN SPACING (2026-11-16). The hold was 256 samples (64 symbols), shorter than the 508
             *  between A1's end and A2's: on a STRONG burst (≥ 16 dB, the synthetic set — never seen in the recordings, whose
             *  bursts are weaker) the pre-key's Q passed detQ, the pair rule armed at A1's end, the hold ran out before A2's
             *  end arrived, and the burst was worked 127 symbols early — A coherent, M1 "unclear", 0 messages at 20–40 dB.
             *  A2's end (both halves of the pair) always beats A1's (one half), so the hold covers it. */
            if (n - bestN_ > 4 * kALen + 64) {   // ★ a strong burst's partial overlaps (and A1's own end) peak before the true one
                st_.detections++;
                if (debug()) std::fprintf(stderr, "  [hfdl ch%d] commit at %.2f s (peak %.2f s, P %.2f)\n", chan_, double(n) / kWorkRate, double(bestN_) / kWorkRate, bestQ_);
                coarseW_ = bestW_;                 // ★ the carrier's step a symbol, from the differential correlator
                startBurst_(bestN_ - 4 * kALen);   // A1's end
                cand_ = false;
            }
        } else if ((pq > tuning().detPair && std::min(q, q1) > tuning().detQ) || cohHit) { cand_ = true; bestQ_ = pq + (exp().cohDet ? sc + sc1 : 0); bestN_ = n; bestW_ = std::arg(D); }
    }

    /** The burst's samples from 2 symbols before A1's first symbol, to the longest frame's end (refined in process_). */
    void startBurst_(int64_t aEnd) {
        const int64_t a1Start = aEnd - 4 * 126;
        burst_.clear();
        // ★ from 127 symbols EARLIER too: if A1 faded and this was A2, A1 is there (process_ tries both)
        for (int64_t m = a1Start - 8 - 4 * kALen; m <= n_; ++m) burst_.push_back(ring_[size_t(m & (kRing - 1))]);
        burstOff_ = 8 + 4 * kALen;                         // A1's first symbol (if this was A1) at burst_[burstOff_]
        // ★ first the preamble (A1 A2 M1 + margin): analyse_() then sets the burst's true end from its mode
        need_ = burstOff_ + 4 * (2 * kALen + kM1Len + 8) + 16;
        analysed_ = false;
        inBurst_ = true;
        startN_ = aEnd + 4 * kALen; altN_ = 0; altQ_ = 0;   // ★ only a pair AFTER the one committed can replace it
        burstT_ = double(a1Start) / kWorkRate;
    }

    cf32 at_(double t) const {   // the burst at a fractional sample index
        const int i = int(std::floor(t));
        if (i < 0 || i + 1 >= int(burst_.size())) return cf32(0, 0);
        const float f = float(t - i);
        return burst_[size_t(i)] * (1 - f) + burst_[size_t(i + 1)] * f;
    }

    void endBurst_() { if (debug()) std::fprintf(stderr, "  [hfdl ch%d] burst t=%.2f ends at %.2f s\n", chan_, burstT_, double(n_) / kWorkRate); inBurst_ = false; analysed_ = false; burst_.clear(); cool_ = 8; altN_ = 0; altQ_ = 0; }

    /** The preamble: timing, frequency, carrier phase and the mode (M1). False = no burst here. */
    /** ★ hfdl-gain2 FREQUENCY RESCUE: a preamble the shipped analysis rejects is analysed again with the carrier found by
     *  an FFT over A1+A2 at each timing candidate, instead of the differential correlator's step (noise on a weak burst). */
    bool analyse_() {
        pResc_ = 0;
        if (!exp().fres) return analyseOnce_(false, true);
        if (exp().fresFirst && analyseOnce_(true, false)) { pResc_ = 2; return true; }   // experiment: the FFT carrier first
        if (analyseOnce_(false, false)) return true;
        if (analyseOnce_(true, true)) { st_.rescued++; pResc_ = 1; if (debug()) std::fprintf(stderr, "  [hfdl ch%d t=%.2f] rescued: f %+.1f Hz (coarse %+.0f)\n", chan_, burstT_, pF_ / (2 * M_PI) * kSymRate, coarseW_ / (2 * M_PI) * kSymRate); return true; }
        return false;
    }
    bool analyseOnce_(bool fres, bool report) {
        const auto& A = aSeq();
        // 1. timing and frequency from A1 + A2 (254 known symbols): ¼-sample steps over ±2 samples
        double bestT = 0; float bestCoh = -1; double bestF = 0;
        for (int which = 0; which < 2; ++which)
        for (double off = -tuning().tSpan; off <= tuning().tSpan; off += 0.25) {
            const double t0 = burstOff_ - (which ? 4 * kALen : 0) + off;   // which = 1: the detection was A2
            float w0 = coarseW_;
            if (fres) {   // the carrier: the strongest line of A-stripped A1+A2 within ±260 Hz
                cf32 buf[512];
                for (int k = 0; k < 512; ++k) buf[k] = k < 2 * kALen ? at_(t0 + 4.0 * k) * float(A[size_t(k % kALen)]) : cf32(0, 0);
                fft512(buf);
                int bb = 0; float bm = -1;
                for (int b = -74; b <= 74; ++b) { const float m = std::norm(buf[(b + 512) & 511]); if (m > bm) { bm = m; bb = b; } }
                w0 = float(2 * M_PI * bb / 512.0);
            }
            // 16-symbol segments
            cf32 seg[16]; float mag = 0;
            for (int s = 0; s < 15; ++s) {
                cf32 c(0, 0);
                for (int k = 0; k < 16; ++k) {
                    const int idx = s * 16 + k;
                    const cf32 v = at_(t0 + 4.0 * idx) * std::polar(1.0f, -w0 * float(idx));   // the coarse frequency out
                    c += v * float(A[size_t(idx % kALen)]);
                    mag += std::abs(v);
                }
                seg[s] = c;
            }
            float coh = 0; for (int s = 0; s < 15; ++s) coh += std::abs(seg[s]);
            coh /= (mag + 1e-12f);
            if (coh > bestCoh) {
                bestCoh = coh; bestT = t0;
                cf32 r(0, 0); for (int s = 1; s < 15; ++s) r += seg[s] * std::conj(seg[s - 1]);
                bestF = w0 + std::arg(r) / 16.0;      // rad a symbol: coarse + the segments' slope
            }
        }
        if (bestCoh < tuning().minCoh) { if (!report) return false; if (syncHook()) syncHook()(chan_, hz_, burstT_, 1, bestCoh, 0, 0); if (debug()) std::fprintf(stderr, "  [hfdl ch%d t=%.2f] A coherence %.2f: no burst\n", chan_, burstT_, bestCoh); return false; }
        /* ★★ 12-01 AN A IS NEVER 900 Hz OFF. The pre-key (alternating symbols: a tone 900 Hz from the carrier) can pass the
         *  differential detector and then a weak coherence test with the "carrier" on the tone — and the false burst held
         *  the channel while the true A1/A2 went by. An aircraft is within tens of Hz (Doppler included); ±250 Hz is the
         *  limit, and the preamble's re-arm then takes the true pair. */
        if (fres && (std::fabs(bestF / (2 * M_PI) * kSymRate) > exp().fresHz || bestCoh < exp().fresCoh)) { if (report && syncHook()) syncHook()(chan_, hz_, burstT_, 4, bestCoh, 0, 0); return false; }   // ★ the rescue's own gate
        if (std::fabs(bestF / (2 * M_PI) * kSymRate) > 250.0) {
            if (!report) return false;
            if (syncHook()) syncHook()(chan_, hz_, burstT_, 2, bestCoh, 0, 0);
            if (debug()) std::fprintf(stderr, "  [hfdl ch%d t=%.2f] A at %+.0f Hz: not a burst\n", chan_, burstT_, bestF / (2 * M_PI) * kSymRate);
            return false;
        }
        // the carrier: derotate by bestF, phase from A1+A2
        auto sym = [&](int k) { return at_(bestT + 4.0 * k) * std::polar(1.0f, -float(bestF * k)); };
        cf32 ph(0, 0);
        for (int k = 0; k < 2 * kALen; ++k) ph += sym(k) * float(A[size_t(k % kALen)]);
        const float phi0 = std::arg(ph);
        // 2. M1: which of the eight modes (coherent, 16-symbol segments so a slow phase drift does not hurt)
        int mode = -1; float bestM = 0, second = 0;
        for (int m = 0; m < 8; ++m) {
            float s = 0, mag = 0;
            for (int g = 0; g < 8; ++g) {
                cf32 c(0, 0);
                for (int k = g * 16; k < std::min(kM1Len, g * 16 + 16); ++k) { const cf32 v = sym(2 * kALen + k); c += v * float(m1Sym(m, k)); mag += std::abs(v); }
                s += std::abs(c);
            }
            s /= (mag + 1e-12f);
            m1log().seg[m] = s;
            if (s > bestM) { second = bestM; bestM = s; mode = m; } else if (s > second) second = s;
        }
        {   // ★ hfdl-gain2 diagnostic: the coherent M1(+M2) metric with the phase interpolated A2 end → T block
            cf32 pa(0, 0), pt(0, 0); float magAll = 0;
            for (int k = 2 * kALen - 32; k < 2 * kALen; ++k) pa += sym(k) * float(A[size_t(k % kALen)]);
            const int t0 = 2 * kALen + kM1Len + kM2Len;
            for (int k = t0; k < kPreambleKnown; ++k) pt += sym(k) * float(tSym((k - t0) % kTLen));
            const float ca = 2 * kALen - 16.5f, ct = t0 + (kPreambleKnown - t0) / 2.0f - 0.5f;
            float d = std::arg(pt * std::conj(pa));
            const float a0 = std::arg(pa);
            std::vector<cf32> rot(size_t(kM1Len + kM2Len));
            for (int k = 0; k < kM1Len + kM2Len; ++k) {
                const int kk = 2 * kALen + k;
                const float ph = a0 + d * (kk - ca) / (ct - ca);
                rot[size_t(k)] = sym(kk) * std::polar(1.0f, -ph); magAll += std::abs(rot[size_t(k)]);
            }
            for (int m = 0; m < 8; ++m) {
                float c = 0;
                for (int k = 0; k < kM1Len + kM2Len; ++k) c += rot[size_t(k)].real() * float(m1Sym(m, k < kM1Len ? k : k - kM1Len));
                m1log().coh[m] = c / (magAll + 1e-12f);
            }
        }
        if (fres && bestM < exp().fresM1) { if (report && syncHook()) syncHook()(chan_, hz_, burstT_, 4, bestCoh, bestM, 0); return false; }
        if (mode < 0 || bestM < exp().m1Min || bestM < second * exp().m1Ratio) {
            if (!report) return false;
            st_.noM1++;
            if (syncHook()) syncHook()(chan_, hz_, burstT_, 3, bestCoh, bestM, second);
            if (debug()) std::fprintf(stderr, "  [hfdl ch%d t=%.2f] A coherence %.2f, M1 unclear (%.2f vs %.2f) coarse %+.0f Hz f %+.0f Hz\n", chan_, burstT_, bestCoh, bestM, second, coarseW_ / (2 * M_PI) * kSymRate, bestF / (2 * M_PI) * kSymRate);
            return false;
        }
        pT_ = bestT; pF_ = bestF; pPhi0_ = phi0; pMode_ = mode; pCoh_ = bestCoh; pM_ = bestM; pSecond_ = second;
        pTotal_ = kPreambleKnown + modeOf(mode).segments * (kDataLen + kTLen);
        pm1_ = m1log();
        return true;
    }

    /** The whole burst, once it is in: the equaliser, the soft bits, the Viterbi, the PDUs.
     *  ★ hfdl-gain experiments (exp()): data-aided re-equalisation from the Viterbi's own re-encoded output, a backward
     *  equaliser pass combined with the forward one, LLR clipping. The record of every burst goes to burstHook(). */
    struct Att {
        std::vector<Message> msgs; std::vector<uint8_t> bytes, bits; std::vector<float> coded;
        std::vector<cf32> dsyms; std::vector<float> segSig, segErr; float snr = 0; int lpduOk = 0, lpduAll = 0, kind = 0;
        std::vector<cf32> win;   // per data symbol: the equaliser's input window (L values), for the NN dump
        std::vector<float> symSig;   // per data symbol: the noise variance used
    };
    template <class Out> void decode_(Out& out) {
        const auto& A = aSeq();
        const double bestT = pT_, bestF = pF_;
        const float phi0 = pPhi0_, bestCoh = pCoh_, bestM = pM_, second = pSecond_;
        const int mode = pMode_;
        auto sym = [&](int k) { return at_(bestT + 4.0 * k) * std::polar(1.0f, -float(bestF * k)); };
        st_.bursts++;
        const Mode md = modeOf(mode);
        const int nData = md.segments * kDataLen;
        const int total = kPreambleKnown + md.segments * (kDataLen + kTLen);
        const int M = 1 << md.bitsPerSym;
        auto known = [&](int k) -> float {
            if (k < kALen) return A[size_t(k)];
            if (k < 2 * kALen) return A[size_t(k - kALen)];
            if (k < 2 * kALen + kM1Len) return m1Sym(mode, k - 2 * kALen);
            if (k < 2 * kALen + kM1Len + kM2Len) return m1Sym(mode, k - 2 * kALen - kM1Len);
            if (k < kPreambleKnown) return tSym((k - 2 * kALen - kM1Len - kM2Len) % kTLen);
            const int r = (k - kPreambleKnown) % (kDataLen + kTLen);
            return r >= kDataLen ? tSym(r - kDataLen) : 0.0f;
        };
        auto dataIndex = [&](int k) { const int r = (k - kPreambleKnown) % (kDataLen + kTLen); return r < kDataLen ? ((k - kPreambleKnown) / (kDataLen + kTLen)) * kDataLen + r : -1; };
        // soft values → deinterleave → Viterbi → bytes → PDUs
        auto finish = [&](Att& a) {
            Scrambler scr;
            a.coded.clear(); a.coded.reserve(size_t(nData * md.bitsPerSym));
            for (size_t di = 0; di < a.dsyms.size(); ++di) {
                cf32 o = a.dsyms[di];
                const float sg = a.symSig.empty() ? a.segSig[di / kDataLen] : a.symSig[di];
                if (scr.next()) o = -o;
                if (md.bitsPerSym == 1) a.coded.push_back(2 * o.real() / sg);
                else {
                    float best0[3] = { -1e30f, -1e30f, -1e30f }, best1[3] = { -1e30f, -1e30f, -1e30f };
                    for (int i = 0; i < M; ++i) {
                        const cf32 pt = std::polar(1.0f, float(i) * 2 * float(M_PI) / M);
                        const float met = -std::norm(o - pt) / sg;
                        const int lab = i ^ (i >> 1);
                        for (int b = 0; b < md.bitsPerSym; ++b) { float& slot = ((lab >> (md.bitsPerSym - 1 - b)) & 1) ? best1[b] : best0[b]; slot = std::max(slot, met); }
                    }
                    for (int b = 0; b < md.bitsPerSym; ++b) a.coded.push_back(best0[b] - best1[b]);
                }
            }
            if (exp().clip > 0) {
                double s = 0; for (float c : a.coded) s += std::fabs(c);
                const float lim = float(exp().clip * s / std::max<size_t>(1, a.coded.size()));
                for (float& c : a.coded) c = std::clamp(c, -lim, lim);
            }
            const std::vector<int> order = deinterleaveOrder(int(a.coded.size()), md.colShift);
            std::vector<float> v; v.reserve(a.coded.size());
            for (int idx : order) v.push_back(a.coded[size_t(idx)]);
            if (md.rate == 4) { std::vector<float> c2(v.size() / 2); for (size_t i = 0; i < c2.size(); ++i) c2[i] = v[2 * i] + v[2 * i + 1]; v.swap(c2); }
            a.bits = viterbi27(v);
            a.bytes.assign((a.bits.size() + 7) / 8, 0);
            for (size_t i = 0; i < a.bits.size(); ++i) a.bytes[i / 8] |= uint8_t(a.bits[i] << (i % 8));
            a.msgs = parseMpdu(a.bytes.data(), a.bytes.size());
            classify_(a);
        };
        // re-encode decoded bits → the scrambled data symbols that were sent (the exact labels)
        auto reencode = [&](const std::vector<uint8_t>& bits) {
            const int coded = nData * md.bitsPerSym, info = coded / md.rate;
            std::vector<int> c; c.reserve(size_t(coded));
            int r = 0;
            for (int i = 0; i < info; ++i) {
                const int b = i < int(bits.size()) ? bits[size_t(i)] : 0;
                r = ((r << 1) | b) & 127;
                const int c0 = __builtin_popcount(r & 0x6D) & 1, c1 = __builtin_popcount(r & 0x4F) & 1;
                if (md.rate == 4) { c.push_back(c0); c.push_back(c0); c.push_back(c1); c.push_back(c1); } else { c.push_back(c0); c.push_back(c1); }
            }
            const auto order = deinterleaveOrder(coded, md.colShift);
            std::vector<int> tx((size_t)coded);
            for (int i = 0; i < coded; ++i) tx[size_t(order[size_t(i)])] = c[size_t(i)];
            std::vector<cf32> ds; ds.reserve(size_t(nData));
            Scrambler scr; size_t ci = 0;
            for (int d = 0; d < nData; ++d) {
                int lab = 0; for (int b = 0; b < md.bitsPerSym; ++b) lab = (lab << 1) | tx[ci++];
                int idx = 0; for (int i = 0; i < M; ++i) if ((i ^ (i >> 1)) == lab) idx = i;
                cf32 v = std::polar(1.0f, float(idx) * 2 * float(M_PI) / M);
                if (md.bitsPerSym == 1) v = cf32(lab ? -1.f : 1.f, 0);
                if (scr.next()) v = -v;
                ds.push_back(v);
            }
            return ds;
        };
        bool curDdOff = exp().ddOff;
        auto attempt = [&](float muV, int tapsV, double tShift, const std::vector<cf32>* dref, bool wantWin, std::vector<cf32>* bwdOut) -> Att {
            Att a;
            const int L = std::max(5, tapsV | 1), C = L / 2;
            std::vector<cf32> w(size_t(L), cf32(0, 0));
            w[size_t(C)] = cf32(1, 0);
            float phi = phi0, dphi = float(bestF);
            const float mu = muV, pa = tuning().pllA, pb = tuning().pllB;
            const double tB = bestT + tShift;
            std::vector<cf32> x((size_t)L);
            auto eqOut = [&](int k, float ph) {
                const double tc = tB + 4.0 * k;
                float e2 = 0;
                for (int j = 0; j < L; ++j) { x[size_t(j)] = at_(tc + 2.0 * (j - C)) * std::polar(1.0f, -ph); e2 += std::norm(x[size_t(j)]); }
                cf32 o(0, 0);
                for (int j = 0; j < L; ++j) o += w[size_t(j)] * x[size_t(j)];
                return std::make_pair(o, e2);
            };
            auto adapt = [&](cf32 o, cf32 dsym, float e2) {
                const cf32 e = dsym - o;
                const float g = mu / (e2 + 1e-9f);
                for (int j = 0; j < L; ++j) w[size_t(j)] += g * e * std::conj(x[size_t(j)]);
            };
            float amp = 0; for (int k = 0; k < 2 * kALen; ++k) amp += std::abs(sym(k));
            amp /= (2 * kALen);
            for (auto& c : w) c /= amp + 1e-12f;
            for (int pass = 0; pass < 2; ++pass) {
                float p = phi0, dp = float(bestF);
                for (int k = 0; k < kPreambleKnown; ++k) {
                    auto [o, e2] = eqOut(k, p);
                    const float ref = known(k);
                    adapt(o, cf32(ref, 0), e2);
                    const float pe = std::arg(o * ref);
                    p += dp + pa * pe; dp += pb * pe;
                }
                if (pass == 1) { phi = p; dphi = dp; }
            }
            a.dsyms.reserve(size_t(nData));
            float noise = 0; int noiseN = 0;
            float segAcc = 0; int segN = 0;
            auto decide = [&](cf32 o) {
                const float an = std::arg(o);
                const int idx = int(std::lround(an / (2 * float(M_PI) / M)));
                return std::polar(1.0f, float(idx) * 2 * float(M_PI) / M);
            };
            for (int k = kPreambleKnown; k < total; ++k) {
                auto [o, e2] = eqOut(k, phi);
                const float ref = known(k);
                cf32 dsym;
                if (ref != 0) {
                    dsym = cf32(ref, 0); noise += std::norm(o - dsym); ++noiseN;
                    segAcc += std::norm(o - dsym); if (++segN == kTLen) { a.segErr.push_back(segAcc / kTLen); segAcc = 0; segN = 0; }
                } else {
                    const int di = dataIndex(k);
                    dsym = dref ? (*dref)[size_t(di)] : decide(o);
                    a.dsyms.push_back(o);
                    if (wantWin) for (int j = 0; j < L; ++j) a.win.push_back(x[size_t(j)]);
                }
                if (ref != 0 || !curDdOff || dref) adapt(o, dsym, e2);
                const float pe = std::arg(o * std::conj(dsym));
                phi += dphi + pa * pe; dphi += pb * pe;
            }
            if (bwdOut) {   // ★ the backward pass: from the forward pass's end state, back through the data to the preamble
                bwdOut->assign(size_t(nData), cf32(0, 0));
                for (int k = total - 1; k >= kPreambleKnown; --k) {
                    phi -= dphi;
                    auto [o, e2] = eqOut(k, phi);
                    const float ref = known(k);
                    cf32 dsym;
                    if (ref != 0) dsym = cf32(ref, 0);
                    else { const int di = dataIndex(k); dsym = dref ? (*dref)[size_t(di)] : decide(o); (*bwdOut)[size_t(di)] = o; }
                    adapt(o, dsym, e2);
                    const float pe = std::arg(o * std::conj(dsym));
                    phi += pa * pe; dphi -= pb * pe;
                }
            }
            const float sigma2 = noiseN ? noise / noiseN : 0.5f;
            a.segSig.assign(size_t(md.segments), sigma2);
            if (tuning().segSigma && !a.segErr.empty()) {
                const auto& segErr = a.segErr;
                const float pre = segErr.size() > size_t(md.segments) ? segErr[segErr.size() - size_t(md.segments) - 1] : segErr.front();
                for (int g = 0; g < md.segments; ++g) {
                    const size_t after = segErr.size() - size_t(md.segments) + size_t(g);
                    const float b = g == 0 ? pre : segErr[after - 1], aa = after < segErr.size() ? segErr[after] : b;
                    a.segSig[size_t(g)] = std::max(0.05f, 0.5f * (aa + b));
                }
            }
            a.snr = 10 * std::log10(1.0f / (sigma2 + 1e-12f));
            return a;
        };
        const bool wantWin = exp().dump != 0;
        int pass = 0;
        // one receiver configuration: forward (or forward+backward) equaliser, then data-aided passes while not good
        auto runCfg = [&](float muV, int tapsV, bool ddOff, bool bidir, int iter, bool always, int& passOut) {
            curDdOff = ddOff;
            std::vector<cf32> bwd;
            Att b = attempt(muV, tapsV, 0.0, nullptr, wantWin, bidir ? &bwd : nullptr);
            if (bidir) for (size_t i = 0; i < b.dsyms.size(); ++i) b.dsyms[i] = 0.5f * (b.dsyms[i] + bwd[i]);   // two looks at each symbol
            finish(b);
            passOut = 0;
            // ★ data-aided passes: the Viterbi's output re-encoded and used as the equaliser's reference through the data
            for (int it = 0; it < iter && (always || !fullyGood_(b)); ++it) {
                const auto ref = reencode(b.bits);
                std::vector<cf32> bw2;
                Att a2 = attempt(muV * exp().muIter, tapsV, 0.0, &ref, wantWin, bidir ? &bw2 : nullptr);
                if (bidir) for (size_t i = 0; i < a2.dsyms.size(); ++i) a2.dsyms[i] = 0.5f * (a2.dsyms[i] + bw2[i]);
                finish(a2);
                if (score_(a2) > score_(b)) { b = std::move(a2); passOut = it + 1; }
                else if (score_(a2) == score_(b) && !fullyGood_(b)) b.bits = a2.bits;   // carry the newer decisions on
            }
            return b;
        };
        Att best = runCfg(tuning().mu, tuning().eqTaps, exp().ddOff, exp().bidir, exp().iter, exp().always, pass);
        const int first = best.lpduOk; const int firstKind = best.kind;
        /* ★ THE SECOND LOOK (exp().multi): a burst that is not wholly good is worked again with other receivers — the
         *  backward+forward equaliser with data-aided passes, the equaliser frozen on the data, a smaller step — and every
         *  CRC-good LPDU any of them gives is kept (once). */
        if (exp().multi && !fullyGood_(best)) {
            auto keyOf = [](const Message& m) {
                char k[96]; std::snprintf(k, sizeof k, "%d/%d/%d/%06X/%d/", m.lpduType, m.srcId, m.dstId, m.icao, m.hfnpdu);
                return std::string(k) + m.flight + "/" + m.acars.msgNo + "/" + m.acars.text + "/" + std::to_string(m.lat);
            };
            std::vector<std::string> have; for (auto& m : best.msgs) have.push_back(keyOf(m));
            struct C { float mu; int taps; bool ddOff, bidir; int iter; };
            const C cs[] = { { tuning().mu, tuning().eqTaps, false, true, 2 }, { tuning().mu, tuning().eqTaps, true, false, 2 }, { tuning().mu * 0.5f, tuning().eqTaps, false, false, 2 } };
            const int nc = std::min<int>(exp().multi, int(sizeof cs / sizeof cs[0]));
            for (int ci = 0; ci < nc && !fullyGood_(best); ++ci) {
                int p2 = 0;
                Att a = runCfg(cs[ci].mu, cs[ci].taps, cs[ci].ddOff, cs[ci].bidir, cs[ci].iter, false, p2);
                bool added = false;
                for (auto& m : a.msgs) { const auto k = keyOf(m); if (std::find(have.begin(), have.end(), k) == have.end()) { have.push_back(k); best.msgs.push_back(m); added = true; } }
                if (score_(a) > score_(best)) { auto keep = std::move(best.msgs); best = std::move(a); best.msgs = std::move(keep); }
                best.lpduOk = int(best.msgs.size());
                if (added) pass = 10 + ci;
            }
        }
        if (best.msgs.empty()) st_.crcBad++;
        if (debug()) {
            std::fprintf(stderr, "  [hfdl ch%d t=%.2f] mode %d (%d bit/s %c), A coh %.2f, M1 %.2f/%.2f, f %+.1f Hz, probe SNR %.1f dB\n", chan_, burstT_, mode,
                         bitRate(mode), mode < 4 ? 'S' : 'D', bestCoh, bestM, second, bestF / (2 * M_PI) * kSymRate, best.snr);
        }
        if (burstHook()) {
            m1log() = pm1_;
            BurstRec r; r.rescued = pResc_; r.chan = chan_; r.hz = hz_; r.t = burstT_; r.mode = mode; r.coh = bestCoh; r.m1 = bestM; r.m1b = second; r.snr = best.snr;
            r.fHz = float(bestF / (2 * M_PI) * kSymRate); r.kind = best.kind; r.lpduAll = best.lpduAll; r.lpduOk = best.lpduOk; r.nMsgs = int(best.msgs.size());
            r.pass = pass; r.firstOk = first; r.firstKind = firstKind; r.bytes = best.bytes; r.bits = best.bits; r.dsyms = best.dsyms; r.segSig = best.segSig; r.segErr = best.segErr;
            r.win = best.win; r.taps = std::max(5, tuning().eqTaps | 1);
            if (wantWin) r.ref = reencode(best.bits);
            burstHook()(r);
        }
        for (auto& m : best.msgs) {
            m.channel = chan_; m.hz = hz_; m.t = burstT_; m.mode = mode; m.snrDb = best.snr;
            m.freqErrHz = float(bestF / (2 * M_PI) * kSymRate);
            st_.messages++;
            out(m);
        }
    }
    /** kind: 1 SPDU good, 2 SPDU bad, 3 MPDU header good (lpduOk of lpduAll good), 4 header bad. */
    static void classify_(Att& a) {
        const auto& b = a.bytes; a.lpduOk = int(a.msgs.size()); a.lpduAll = 0;
        if (b.size() < 66) { a.kind = 4; return; }
        if (!(b[0] & 1)) { a.kind = crcOk(b.data(), 64) ? 1 : 2; return; }
        const bool down = (b[0] & 2) != 0;
        size_t hdr = 0; int L = 0;
        if (down) { L = (b[0] >> 2) & 0x0F; hdr = 6 + size_t(L); }
        else {
            const int Aa = ((b[0] >> 4) & 7) + 1; size_t at = 2;
            for (int k = 0; k < Aa && at + 2 <= b.size(); ++k) { const int La = b[at + 1] >> 4; at += 2 + size_t(La); L += La; }
            hdr = at;
        }
        a.lpduAll = L;
        a.kind = hdr + 2 <= b.size() && crcOk(b.data(), hdr) ? 3 : 4;
    }
    static int score_(const Att& a) { return a.kind == 1 ? 1000 : a.kind == 3 ? 100 + a.lpduOk * 10 : 0; }
    static bool fullyGood_(const Att& a) { return a.kind == 1 || (a.kind == 3 && a.lpduOk == a.lpduAll); }
    double fs_, step_, mu_ = 0, noiseP_ = 0;
    cf32 h_[4] = {};
    std::vector<cf32> rs_, y_;
    std::unique_ptr<vibedsp::FirDecimator> lp_;
    cf32 ring_[kRing] = {}, dif_[kRing] = {};
    float difAbs_[kRing] = {}, qh_[kRing] = {}, sh_[kRing] = {};
    float bb_[126];
    int64_t n_ = 0;
    float trPq_ = 0, trQ_ = 0, trQ1_ = 0;
    bool cand_ = false; float bestQ_ = 0, bestW_ = 0, coarseW_ = 0; int64_t bestN_ = 0;
    int64_t startN_ = 0, altN_ = 0; float altQ_ = 0, altW_ = 0;
    bool inBurst_ = false, analysed_ = false; int need_ = 0, burstOff_ = 0, cool_ = 0; double burstT_ = 0;
    double pT_ = 0, pF_ = 0; float pPhi0_ = 0, pCoh_ = 0, pM_ = 0, pSecond_ = 0; int pMode_ = 0, pTotal_ = 0;   // analyse_() → decode_()
    std::vector<cf32> burst_;
    M1Log pm1_; int pResc_ = 0;
    Stats st_;
    int chan_ = -1; double hz_ = 0;
};

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  Many channels from one capture (the offline tool, and a wide capture); a listener's dial uses one Demod directly
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
class Receiver {
public:
    /** `dialHz` = the HFDL frequencies (the USB dial, kHz × 1000); each channel is centred 1440 Hz above. */
    Receiver(double rate, double hwCentreHz, const std::vector<double>& dialHz)
        : mc_(rate, hwCentreHz, carriers_(dialHz), 3000, 7200, 400) {
        for (size_t c = 0; c < dialHz.size(); ++c) {
            demod_.emplace_back(new Demod(mc_.chanRate()));
            demod_.back()->setChannel(int(c), dialHz[c]);
        }
    }
    template <class Out> void feed(const cf32* iq, size_t n, Out&& out) {
        mc_.feed(iq, n, [&](int c, const cf32* z, int k) { demod_[size_t(c)]->feed(z, k, out); });
    }
    const vibeavi::MultiChannel& front() const { return mc_; }
    const Demod& demod(size_t c) const { return *demod_[c]; }
    size_t channels() const { return demod_.size(); }

private:
    static std::vector<double> carriers_(const std::vector<double>& d) { std::vector<double> v; for (double x : d) v.push_back(x + kCarrierOffsetHz); return v; }
    vibeavi::MultiChannel mc_;
    std::vector<std::unique_ptr<Demod>> demod_;
};

}  // namespace vibehfdlx
