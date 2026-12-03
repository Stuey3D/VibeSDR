// vibe_rs41.h — V12 RS41 radiosonde: THE FRAME (whitening, Reed–Solomon, blocks, GPS, calibration, temperature).
// docs/v12/RS41.md. Our own code, built from LISTENER DOCUMENTATION of the RS41 frame (Stuart, 2026-11-15: Vaisala
// publishes no standard; community write-ups are the standard here, and real reports from users will confirm it).
// GPL decoders were not copied. ★ NOTHING HERE HAS BEEN DECODED OFF AIR YET — RS41.md lists which facts are unverified.
//
// The frame as the listener documentation describes it (byte offsets in the de-whitened frame):
//   0…7     the header, 8 bytes (on air: 10 B6 CA 11 22 96 12 F8, i.e. the bytes below XOR the mask)
//   8…31    Reed–Solomon parity of codeword 1 (24 bytes)          ┐ two RS(255,231) codewords over GF(2⁸)/0x11D,
//   32…55   Reed–Solomon parity of codeword 2 (24 bytes)          │ roots α⁰…α²³, shortened; codeword 1 takes the
//   56      the frame type: 0x0F standard (320 bytes), 0xF0 extended (518 bytes)   ┘ EVEN bytes from 56, codeword 2 the odd
//   57…     blocks: id, length, data[length], CRC-16 (CCITT, preset 0xFFFF, over the data only, little-endian)
//           0x79 status (frame number, serial, battery, one 16-byte calibration subframe of 51)
//           0x7A PTU measurements (24-bit counts)   0x7C GPS time   0x7D GPS raw   0x7B GPS position + velocity (ECEF)
//           0x76 padding   0x7E extra data   0x80 encrypted (the military RS41-SGM: nothing to show)
// The whole frame (header included) is XORed with a 64-byte repeating mask before it is sent; bytes go LSB first.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace vibers41 {

constexpr double kBaud = 4800.0;
constexpr int kStdLen = 320, kExtLen = 518, kMaxLen = 518;
constexpr int kParPos = 8, kMsgPos = 56, kTypePos = 56, kBlocksPos = 57;
constexpr int kCalSubframes = 51, kCalLen = kCalSubframes * 16;

/** The whitening mask (64 bytes, repeating from frame byte 0). From the listener documentation; unverified on air. */
inline const uint8_t* mask() {
    static const uint8_t m[64] = {
        0x96, 0x83, 0x3E, 0x51, 0xB1, 0x49, 0x08, 0x98, 0x32, 0x05, 0x59, 0x0E, 0xF9, 0x44, 0xC6, 0x26,
        0x21, 0x60, 0xC2, 0xEA, 0x79, 0x5D, 0x6D, 0xA1, 0x54, 0x69, 0x47, 0x0C, 0xDC, 0xE8, 0x5C, 0xF1,
        0xF7, 0x76, 0x82, 0x7F, 0x07, 0x99, 0xA2, 0x2C, 0x93, 0x7C, 0x30, 0x63, 0xF5, 0x10, 0x2E, 0x61,
        0xD0, 0xBC, 0xB4, 0xB6, 0x06, 0xAA, 0xF4, 0x23, 0x78, 0x6E, 0x3B, 0xAE, 0xBF, 0x7B, 0x4C, 0xC1,
    };
    return m;
}
/** The header as it is SENT (after whitening). */
inline const uint8_t* headerOnAir() { static const uint8_t h[8] = { 0x10, 0xB6, 0xCA, 0x11, 0x22, 0x96, 0x12, 0xF8 }; return h; }
/** The header's 64 bits in send order (bytes in order, each LSB first), the first bit sent in bit 63. */
inline uint64_t headerBits() {
    uint64_t p = 0;
    for (int i = 0; i < 8; ++i) for (int b = 0; b < 8; ++b) p = (p << 1) | ((headerOnAir()[i] >> b) & 1u);
    return p;
}

/** CRC-16, polynomial 0x1021, preset 0xFFFF, MSB first, no final XOR (the block check). */
inline uint16_t crc16(const uint8_t* d, size_t n) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < n; ++i) {
        c ^= uint16_t(d[i]) << 8;
        for (int b = 0; b < 8; ++b) c = (c & 0x8000) ? uint16_t((c << 1) ^ 0x1021) : uint16_t(c << 1);
    }
    return c;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  Reed–Solomon (255,231) over GF(2⁸) / x⁸+x⁴+x³+x²+1 (0x11D), generator roots α⁰ … α²³. Codeword byte i is the
//  coefficient of xⁱ: parity in 0…23, data from 24 (a shortened codeword's unused top is zero).
//  Errors and erasures (Berlekamp–Massey, Chien, Forney) — the same algorithm as our VDL2 RS (vibe_vdl2_fec.h), here
//  for 24 checks and the ascending byte order.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
class Rs {
public:
    static constexpr int N = 255, R = 24, K = N - R, FCR = 0;
    static const Rs& get() { static Rs r; return r; }

    uint8_t mul(uint8_t a, uint8_t b) const { return (a && b) ? exp_[log_[a] + log_[b]] : 0; }
    uint8_t div(uint8_t a, uint8_t b) const { return a ? exp_[(log_[a] + 255 - log_[b]) % 255] : 0; }
    uint8_t pw(int e) const { return exp_[((e % 255) + 255) % 255]; }

    /** Parity for cw[24…254] into cw[0…23]: the remainder of x²⁴·M(x) by g(x). */
    void encode(uint8_t* cw) const {
        uint8_t rem[R] = {0};
        for (int i = N - 1; i >= R; --i) {
            const uint8_t fb = cw[i] ^ rem[R - 1];
            for (int k = R - 1; k >= 1; --k) rem[k] = rem[k - 1] ^ mul(fb, gen_[k]);
            rem[0] = mul(fb, gen_[0]);
        }
        std::memcpy(cw, rem, R);
    }
    void syndromes(const uint8_t* cw, uint8_t* S) const {
        for (int j = 0; j < R; ++j) {
            const uint8_t a = pw(FCR + j);
            uint8_t s = 0;
            for (int i = N - 1; i >= 0; --i) s = mul(s, a) ^ cw[i];
            S[j] = s;
        }
    }
    /** Decode in place. `eras` = erased byte positions (degrees). `used` = how many bytes from 0 are real (parity +
     *  data); an error located beyond them (a shortened codeword's zero padding) means failure. Returns bytes changed or −1. */
    int decode(uint8_t* cw, const int* eras, int ne, int used) const {
        uint8_t S[R];
        syndromes(cw, S);
        bool any = false;
        for (int j = 0; j < R; ++j) any |= S[j] != 0;
        if (!any) return 0;
        if (ne > R) return -1;
        uint8_t L[R + 1] = {1}, B[R + 1], T[R + 1];
        for (int k = 0; k < ne; ++k) {
            const uint8_t X = pw(eras[k]);
            for (int d = std::min(k + 1, R); d >= 1; --d) L[d] ^= mul(X, L[d - 1]);
        }
        std::memcpy(B, L, sizeof B);
        int deg = ne;
        for (int r = ne; r < R; ++r) {
            uint8_t d = 0;
            for (int i = 0; i <= deg && i <= r; ++i) d ^= mul(L[i], S[r - i]);
            for (int i = R; i >= 1; --i) B[i] = B[i - 1];
            B[0] = 0;
            if (!d) continue;
            for (int i = 0; i <= R; ++i) T[i] = L[i] ^ mul(d, B[i]);
            if (2 * deg <= r + ne) {
                deg = r + 1 + ne - deg;
                for (int i = 0; i <= R; ++i) B[i] = div(L[i], d);
            }
            std::memcpy(L, T, sizeof L);
        }
        int dl = R; while (dl > 0 && !L[dl]) --dl;
        if (dl == 0 || 2 * (dl - ne) + ne > R) return -1;
        uint8_t O[R] = {0};
        for (int i = 0; i < R; ++i) for (int j = 0; j <= i && j <= dl; ++j) O[i] ^= mul(L[j], S[i - j]);
        int found = 0, pos[R]; uint8_t val[R];
        for (int i = 0; i < N; ++i) {
            const uint8_t xi = pw(-i);                     // X⁻¹, X = αⁱ
            uint8_t v = 0, p = 1;
            for (int k = 0; k <= dl; ++k) { v ^= mul(L[k], p); p = mul(p, xi); }
            if (v) continue;
            if (found == dl || i >= used) return -1;
            uint8_t num = 0; p = 1;
            for (int k = 0; k < R; ++k) { num ^= mul(O[k], p); p = mul(p, xi); }
            uint8_t den = 0; p = 1;
            for (int k = 1; k <= dl; k += 2) { den ^= mul(L[k], p); p = mul(p, mul(xi, xi)); }
            if (!den) return -1;
            val[found] = mul(pw(i * (1 - FCR)), div(num, den));   // X^(1−FCR) · Ω(X⁻¹) / Λ'(X⁻¹)
            pos[found++] = i;
        }
        if (found != dl) return -1;
        for (int k = 0; k < found; ++k) cw[pos[k]] ^= val[k];
        syndromes(cw, S);
        for (int j = 0; j < R; ++j) if (S[j]) return -1;
        int changed = 0;
        for (int k = 0; k < found; ++k) changed += val[k] != 0;
        return changed;
    }

private:
    Rs() {
        int x = 1;
        for (int i = 0; i < 255; ++i) { exp_[i] = uint8_t(x); log_[x] = uint8_t(i); x <<= 1; if (x & 0x100) x ^= 0x11D; }
        for (int i = 255; i < 512; ++i) exp_[i] = exp_[i - 255];
        log_[0] = 0;
        uint8_t g[R + 1] = {1};
        for (int j = 0; j < R; ++j) {
            const uint8_t r = pw(FCR + j);
            for (int k = j + 1; k >= 1; --k) g[k] = g[k - 1] ^ mul(g[k], r);
            g[0] = mul(g[0], r);
        }
        std::memcpy(gen_, g, sizeof gen_);
    }
    uint8_t exp_[512]{}, log_[256]{}, gen_[R + 1]{};
};

/** The frame's length from its type byte (≤ 2 bits wrong accepted), or 0 = neither. */
inline int lengthForType(uint8_t t) {
    const int a = __builtin_popcount(unsigned(t ^ 0x0F)), b = __builtin_popcount(unsigned(t ^ 0xF0));
    if (a <= 2 && a < b) return kStdLen;
    if (b <= 2 && b < a) return kExtLen;
    return 0;
}

/** The two codewords of a de-whitened frame of `len` bytes: assemble, correct, write back. `soft[i]` (optional, one per
 *  frame byte: the weakest bit's confidence) drives the erasure retries. Returns the bytes corrected, or −1. */
inline int correct(uint8_t* f, int len, const float* soft = nullptr) {
    const Rs& rs = Rs::get();
    const int half = (len - kMsgPos) / 2;
    int total = 0;
    for (int c = 0; c < 2; ++c) {
        uint8_t cw[255] = {0};
        for (int i = 0; i < Rs::R; ++i) cw[i] = f[kParPos + c * Rs::R + i];
        for (int j = 0; j < half; ++j) cw[Rs::R + j] = f[kMsgPos + 2 * j + c];
        auto frameIdx = [&](int deg) { return deg < Rs::R ? kParPos + c * Rs::R + deg : kMsgPos + 2 * (deg - Rs::R) + c; };
        uint8_t w[255];
        std::memcpy(w, cw, sizeof w);
        int r = rs.decode(w, nullptr, 0, Rs::R + half);
        if (r < 0 && soft) {
            // ★ errors-only failed: erase the weakest bytes (2e + E ≤ 24, so at least four checks always remain)
            std::vector<std::pair<float, int>> s;
            for (int d = 0; d < Rs::R + half; ++d) s.push_back({ soft[frameIdx(d)], d });
            std::sort(s.begin(), s.end());
            for (int ne : { 4, 8, 12, 16, 20 }) {
                int er[24];
                for (int k = 0; k < ne; ++k) er[k] = s[size_t(k)].second;
                std::memcpy(w, cw, sizeof w);
                r = rs.decode(w, er, ne, Rs::R + half);
                if (r >= 0) break;
            }
        }
        if (r < 0) return -1;
        total += r;
        for (int d = 0; d < Rs::R + half; ++d) f[frameIdx(d)] = w[d];
    }
    return total;
}

/** Writes both codewords' parity into a de-whitened frame (the encoder's half). */
inline void addParity(uint8_t* f, int len) {
    const Rs& rs = Rs::get();
    const int half = (len - kMsgPos) / 2;
    for (int c = 0; c < 2; ++c) {
        uint8_t cw[255] = {0};
        for (int j = 0; j < half; ++j) cw[Rs::R + j] = f[kMsgPos + 2 * j + c];
        rs.encode(cw);
        for (int i = 0; i < Rs::R; ++i) f[kParPos + c * Rs::R + i] = cw[i];
    }
}

inline void whiten(uint8_t* f, int len) { for (int i = 0; i < len; ++i) f[i] ^= mask()[i & 63]; }

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  Geodesy: ECEF (WGS-84) → latitude, longitude, height; ECEF velocity → east, north, up.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
inline void ecefToLla(double x, double y, double z, double& latDeg, double& lonDeg, double& h) {
    const double a = 6378137.0, f = 1 / 298.257223563, b = a * (1 - f), e2 = f * (2 - f), ep2 = (a * a - b * b) / (b * b);
    const double p = std::hypot(x, y);
    const double th = std::atan2(z * a, p * b);
    const double st = std::sin(th), ct = std::cos(th);
    const double lat = std::atan2(z + ep2 * b * st * st * st, p - e2 * a * ct * ct * ct);
    const double lon = std::atan2(y, x);
    const double sl = std::sin(lat);
    const double N = a / std::sqrt(1 - e2 * sl * sl);
    h = p / std::cos(lat) - N;
    latDeg = lat * 180.0 / M_PI; lonDeg = lon * 180.0 / M_PI;
}
inline void llaToEcef(double latDeg, double lonDeg, double h, double& x, double& y, double& z) {
    const double a = 6378137.0, f = 1 / 298.257223563, e2 = f * (2 - f);
    const double lat = latDeg * M_PI / 180, lon = lonDeg * M_PI / 180;
    const double N = a / std::sqrt(1 - e2 * std::sin(lat) * std::sin(lat));
    x = (N + h) * std::cos(lat) * std::cos(lon); y = (N + h) * std::cos(lat) * std::sin(lon); z = (N * (1 - e2) + h) * std::sin(lat);
}
inline void ecefVelToEnu(double latDeg, double lonDeg, double vx, double vy, double vz, double& ve, double& vn, double& vu) {
    const double la = latDeg * M_PI / 180, lo = lonDeg * M_PI / 180;
    const double sla = std::sin(la), cla = std::cos(la), slo = std::sin(lo), clo = std::cos(lo);
    ve = -slo * vx + clo * vy;
    vn = -sla * clo * vx - sla * slo * vy + cla * vz;
    vu = cla * clo * vx + cla * slo * vy + sla * vz;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  One decoded frame (only the blocks whose CRC passed are read).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
struct Frame {
    int len = 0;                    ///< 320 or 518
    int rsFixed = 0;                ///< bytes Reed–Solomon corrected
    bool statusOk = false;          ///< the 0x79 block's CRC passed (frame number, serial, calibration)
    int frameNo = -1;
    std::string serial;             ///< e.g. "S1234567"
    double batteryV = NAN;
    int calIndex = -1;              ///< 0…50
    int pcbTempC = -999;            ///< ★ b101 the 0x79 block's byte 0x10: the PCB reference area's temperature, °C (bazjo)
    int statusFlags = -1;           ///< ★ b101 the 0x79 block's bit field at 0x0D (bazjo: bit 0 = flight mode, else the
                                    ///<   START PHASE on the ground; bit 1 = descending) — −1 = not read
    uint8_t cal[16] = {0};
    bool ptuOk = false;
    uint32_t meas[12] = {0};        ///< the PTU block's 24-bit counts (0…2: temperature sensor and its two references)
    double pSensorC = NAN;          ///< ★ b101 the pressure module's own temperature (0x7A bytes 38–39, int16 1/100 °C)
    bool timeOk = false;
    int gpsWeek = 0; uint32_t towMs = 0;
    bool posOk = false;
    double lat = NAN, lon = NAN, alt = NAN;      ///< WGS-84 degrees, metres (ellipsoid height)
    double vE = NAN, vN = NAN, vU = NAN;         ///< m/s
    int sats = 0; double pdop = NAN;
    bool encrypted = false;         ///< a 0x80 block (RS41-SGM): the position is not ours to read
    int blocksOk = 0, blocksBad = 0;
    // ★ V12 other sonde types (docs/v12/SONDES-TYPES.md): which decoder made this frame. RS41 frames leave these as
    //   they are; a DFM / M10 / M20 frame carries its own serial (already proven by that type's checks), its temperature
    //   (only where its calibration is complete — never a guess) and how far that calibration has got.
    const char* kind = "RS41";      ///< "RS41", "DFM", "M10", "M20" — the row's key with the serial
    std::string model;              ///< the finer type where the frame says it ("DFM-09", "DFM-17", "M10+") — else empty
    double tempC = NAN;             ///< non-RS41: the decoder's temperature (NAN = none / not yet)
    int calN = -1, calOf = -1;      ///< non-RS41: calibration pieces received / needed (calOf 0 = no temperature for this type)
    double unixTime = 0;            ///< non-RS41: the frame's UTC time from its GPS, 0 = none
    // the receiver's own measures, filled by the demodulator
    double hz = 0;                  ///< where the channel sat (absolute)
    double offsetHz = 0;            ///< the frame's measured frequency error from that
    double snrDb = 0;
};

inline bool serialPlausible(const std::string& s) {
    if (s.size() != 8) return false;
    for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))) return false;
    return s[0] >= 'A' && s[0] <= 'Z';
}

inline uint32_t u24(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16; }
inline uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
inline int16_t  i16(const uint8_t* p) { return int16_t(u16(p)); }
inline uint32_t u32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
inline int32_t  i32(const uint8_t* p) { return int32_t(u32(p)); }

/** Read a corrected, de-whitened frame's blocks into `fr` (fr.len set). */
inline void parse(const uint8_t* f, Frame& fr) {
    int pos = kBlocksPos;
    while (pos + 4 <= fr.len) {
        const uint8_t id = f[pos], n = f[pos + 1];
        if (pos + 4 + n > fr.len) break;
        const uint8_t* d = f + pos + 2;
        const bool ok = crc16(d, n) == u16(d + n);
        if (!ok) { ++fr.blocksBad; pos += 4 + n; continue; }
        ++fr.blocksOk;
        if (id == 0x79 && n >= 40) {
            fr.statusOk = true;
            fr.frameNo = u16(d);
            fr.serial.assign(reinterpret_cast<const char*>(d + 2), 8);
            fr.batteryV = d[10] / 10.0;
            fr.calIndex = d[23] < kCalSubframes ? d[23] : -1;
            fr.statusFlags = u16(d + 0x0D);
            fr.pcbTempC = int8_t(d[0x10]);
            std::memcpy(fr.cal, d + 24, 16);
        } else if (id == 0x7A && n >= 42) {
            fr.ptuOk = true;
            for (int k = 0; k < 12; ++k) fr.meas[k] = u24(d + 3 * k);
            fr.pSensorC = i16(d + 38) / 100.0;
        } else if (id == 0x7C && n >= 6) {
            fr.timeOk = true;
            fr.gpsWeek = u16(d); fr.towMs = u32(d + 2);
        } else if (id == 0x7B && n >= 21) {
            const double x = i32(d) / 100.0, y = i32(d + 4) / 100.0, z = i32(d + 8) / 100.0;
            const double r = std::sqrt(x * x + y * y + z * z);
            if (r > 6300e3 && r < 6460e3) {          // ★ within the Earth's radii, up to ~80 km — else not a fix
                ecefToLla(x, y, z, fr.lat, fr.lon, fr.alt);
                ecefVelToEnu(fr.lat, fr.lon, i16(d + 12) / 100.0, i16(d + 14) / 100.0, i16(d + 16) / 100.0, fr.vE, fr.vN, fr.vU);
                fr.sats = d[18];
                fr.pdop = d[20] / 10.0;
                fr.posOk = fr.alt > -1000 && fr.alt < 60000;
            }
        } else if (id == 0x80) {
            fr.encrypted = true;
        }
        pos += 4 + n;
    }
    if (fr.statusOk && !serialPlausible(fr.serial)) { fr.statusOk = false; fr.serial.clear(); }
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  Calibration: 51 subframes of 16 bytes, one per frame. Only a COMPLETE set is used — never a guessed PTU.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
struct Calibration {
    uint8_t bytes[kCalLen] = {0};
    uint64_t have = 0;               ///< bit i = subframe i received (CRC-good status block)
    uint64_t live = 0;               ///< ★ b101 bit i = subframe i heard by THIS run (not restored from vibe_rs41_calstore.h)
    void add(int idx, const uint8_t* b) { if (idx < 0 || idx >= kCalSubframes) return; std::memcpy(bytes + 16 * idx, b, 16); have |= 1ull << idx; live |= 1ull << idx; }
    int count() const { return __builtin_popcountll(have); }
    bool complete() const { return count() == kCalSubframes; }
    float f32(int off) const { float v; std::memcpy(&v, bytes + off, 4); return v; }
    /** The transmit frequency the sonde says it is on (subframe 0, bytes 2–3), Hz; 0 = not yet. Listener docs: 400 MHz +
     *  value × 10 kHz / 64. */
    double txHz() const { if (!(have & 1)) return 0; return 400e6 + double(u16(bytes + 2)) * 10e3 / 64.0; }
    bool has(int sub) const { return sub >= 0 && sub < kCalSubframes && (have >> sub & 1); }
    /** ★ b101 the sonde's own type string at 0x218 ("RS41-SG", "RS41-SGP", "RS41-SGM" — subframe 33), '' until heard or
     *  when it is not printable (bazjo subframe table). */
    std::string typeName() const {
        if (!has(0x21)) return "";
        std::string t;
        for (int i = 0; i < 8; ++i) { const char ch = char(bytes[0x218 + i]); if (ch == ' ' || ch == 0) break; if (ch < 0x21 || ch > 0x7E) return ""; t += ch; }
        return t.rfind("RS41", 0) == 0 ? t : "";
    }
    /** ★ b101 the burst-kill timer the sonde was set with, s (0x316, subframe 49) — −1 none / not heard. */
    int killTimerS() const { if (!has(0x31)) return -1; const int v = u16(bytes + 0x316); return v == 0xFFFF || v == 0 ? -1 : v; }
    /** ★ b101 frames (≈ seconds) left until the kill fires (0x320, subframe 50, run-time) — −1 inactive / not heard. */
    /** ★ b101 run-time: a copy restored from vibe_rs41_calstore.h is never shown — only one heard this run (live). */
    int killCountdownS() const { if (!has(0x32) || !(live >> 0x32 & 1)) return -1; const int v = int16_t(u16(bytes + 0x320)); return v < 0 ? -1 : v; }
};

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  ★ b101 PTU — temperature, humidity, pressure (rewritten clean-room 2026-12-02; docs/v12/CLEAN-FINAL.md).
//  The sensor model and the calibration-block layout follow DF9DQ's RS41 decoder in the "Ra" receiver firmware
//  (einergehtnochrein/ra-firmware, src/rs41/, BSD-3-Clause — model and layout only, no code); saturation vapour
//  pressure from Hyland & Wexler (1983, ASHRAE Trans. 89(2A)); the standard atmosphere from ICAO Doc 7488 / ISO 2533;
//  the dew point in the Magnus form of Alduchov & Eskridge (1996, J. Appl. Meteor. 35). Every quantity needs the
//  COMPLETE 51-fragment block — never a guess, never a default, never another sonde's block.
//
//  The measurement block (0x7A) holds four groups of three 24-bit counts: the sensor, its lower and its upper
//  reference — 0…2 air temperature, 3…5 humidity capacitor, 6…8 the humidity sensor's own (heated) temperature,
//  9…11 pressure (RS41-SGP only) — and at bytes 38–39 the pressure module's temperature (int16, 1/100 °C). Every
//  channel is a straight line between its two references: q = (m − r_lo)/(r_hi − r_lo), value = V_lo + (V_hi − V_lo)·q.
//  ★ PRESSURE IS UNVERIFIED ON AIR: no RS41-SGP has been recorded yet; its maths is pinned only on a synthetic block.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
// Offsets into the 816-byte calibration block (float32, little-endian; several are odd — read byte-wise via f32()).
constexpr int kCalRf1 = 0x03D, kCalRf2 = 0x041;     // the temperature channels' reference resistors, Ω (shared by both)
constexpr int kCalCf1 = 0x045, kCalCf2 = 0x049;     // the humidity channel's reference capacitors, pF
constexpr int kCalCo1 = 0x04D;                      // air sensor: a₀, a₁, a₂ of T₀ = a₀ + a₁x + a₂x²
constexpr int kCalT1  = 0x059;                      // air sensor: resistance scale, then correction c₀ (°C), c₁ (gain), …
constexpr int kCalH   = 0x075;                      // humidity: dry capacitance H₀ (pF), normalised-capacitance scale H₁
constexpr int kCalMtxU = 0x07D;                     // humidity: 7 × 6 grid g(j, k) at +4·(6j + k)
constexpr int kCalCo2 = 0x125;                      // humidity sensor's temperature: quadratic, as kCalCo1
constexpr int kCalT2  = 0x131;                      // humidity sensor's temperature: scale + corrections, as kCalT1
constexpr int kCalType = 0x218;                     // the model name, 10 ASCII bytes ("RS41-SG", "RS41-SGP")
constexpr int kCalP   = 0x25E;                      // pressure: 18 floats s₀…s₁₇ (pressureHpa)
constexpr int kCalCorHp = 0x2A6;                    // humidity pressure correction: β₀…β₂
constexpr int kCalCorHt = 0x2BA;                    // humidity pressure correction: w(j, k) at +4·(4j + k), j 0…2, k 0…3

/** A sensor count within this many counts of either reference is the multiplexer reporting the reference, not the
 *  sensor (it falls near −65…−72 °C with a 750 Ω reference) — no reading. */
constexpr uint32_t kRefGuard = 3;
inline bool onReference(const uint32_t* m3) {
    const auto near = [](uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) <= kRefGuard; };
    return near(m3[0], m3[1]) || near(m3[0], m3[2]);
}

/** One Pt1000 channel (counts m3[0..2]) through the shared resistor references: R → x = R·scale → T₀ (the sonde's own
 *  quadratic) → T = (T₀ + c₀)(1 + c₁). `quad` and `cor` are the channel's offsets (kCalCo1/kCalT1 or kCalCo2/kCalT2).
 *  NAN when the block is incomplete, a reference is not finite or the references are not ordered. */
inline double ptTemperature(const Calibration& c, const uint32_t* m3, int quad, int cor) {
    if (!c.complete()) return NAN;
    const double rLo = c.f32(kCalRf1), rHi = c.f32(kCalRf2);
    if (!std::isfinite(rLo) || !std::isfinite(rHi) || !(rHi > rLo) || !(m3[2] > m3[1])) return NAN;
    const double q = (double(m3[0]) - double(m3[1])) / (double(m3[2]) - double(m3[1]));
    const double x = (rLo + (rHi - rLo) * q) * double(c.f32(cor));
    const double t0 = double(c.f32(quad)) + double(c.f32(quad + 4)) * x + double(c.f32(quad + 8)) * x * x;
    return (t0 + double(c.f32(cor + 4))) * (1.0 + double(c.f32(cor + 8)));
}
/** The air temperature, °C — NAN unless calibrated, off its references and plausible (−100…+60 °C). */
inline double temperature(const Calibration& c, const uint32_t* meas) {
    if (onReference(meas)) return NAN;
    const double t = ptTemperature(c, meas, kCalCo1, kCalT1);
    return (std::isfinite(t) && t >= -100.0 && t <= 60.0) ? t : NAN;
}
/** The humidity sensor's own (heated, so warmer than the air) temperature, °C — NAN unless calibrated, off its
 *  references and plausible (−100…+80 °C). */
inline double humiditySensorTemperature(const Calibration& c, const uint32_t* meas) {
    if (onReference(meas + 6)) return NAN;
    const double t = ptTemperature(c, meas + 6, kCalCo2, kCalT2);
    return (std::isfinite(t) && t >= -100.0 && t <= 80.0) ? t : NAN;
}

/** Saturation vapour pressure over liquid water, Pa (Hyland & Wexler 1983) — over water below 0 °C too, the WMO
 *  radiosonde convention. Θ = t + 273.15 K, no temperature-scale adjustment. */
inline double satVapourPa(double tC) {
    const double th = tC + 273.15;
    if (!(th > 0)) return NAN;
    return std::exp(-5800.2206 / th + 1.3914993 + 6.5459673 * std::log(th) - 0.048640239 * th
                    + 4.1764768e-5 * th * th - 1.4452093e-8 * th * th * th);
}

/** The International Standard Atmosphere's pressure, hPa, at GEOMETRIC height `hGeo` m (ICAO Doc 7488 / ISO 2533:
 *  geopotential H = r·h/(r + h), then the layers to 47 km). NAN outside −500…47 000 m. Used only inside the humidity
 *  correction when the sonde has no pressure sensor — never shown as a pressure. */
inline double isaPressureHpa(double hGeo) {
    if (!(hGeo > -500.0 && hGeo < 47000.0)) return NAN;
    constexpr double r = 6356766.0, gMR = 9.80665 * 0.0289644 / 8.3144598;
    const double H = r * hGeo / (r + hGeo);
    struct Layer { double base, p, t, lapse; };
    static const Layer layers[4] = { { 0, 1013.25, 288.15, -0.0065 }, { 11000, 226.32, 216.65, 0.0 },
                                     { 20000, 54.748, 216.65, 0.001 }, { 32000, 8.6802, 228.65, 0.0028 } };
    int i = 3;
    while (i > 0 && H < layers[i].base) --i;
    const Layer& L = layers[i];
    const double dH = H - L.base;
    if (L.lapse == 0.0) return L.p * std::exp(-gMR * dH / L.t);
    return L.p * std::pow(1.0 + L.lapse * dH / L.t, -gMR / L.lapse);
}

/** Dew point, °C, from the air temperature and RH % (Magnus form, a = 17.625, b = 243.04 °C; Alduchov & Eskridge 1996).
 *  NAN for RH ≤ 0 or > 100.5. */
inline double dewPointC(double tC, double rh) {
    if (!(rh > 0.0) || rh > 100.5 || !std::isfinite(tC)) return NAN;
    constexpr double a = 17.625, b = 243.04;
    const double g = std::log(std::min(rh, 100.0) / 100.0) + a * tC / (b + tC);
    return b * g / (a - g);
}

/** True when the complete block names the sonde "RS41-SGP" (its first 8 characters exactly). */
inline bool hasPressureSensor(const Calibration& c) {
    return c.complete() && std::memcmp(c.bytes + kCalType, "RS41-SGP", 8) == 0;
}

/** Pressure, hPa (RS41-SGP). With q = (m9 − m10)/(m11 − m10) and the module temperature y (°C), the 18 stored floats
 *  s₀…s₁₇ give x = s₆ / q and p = Σⱼ Aⱼ·xʲ, each Aⱼ a polynomial in y. Storage order (DF9DQ's layout): the six y⁰ terms
 *  of A₀…A₅, the scale s₆, the y¹ terms of A₀…A₃, the y² terms of A₀…A₃, the y³ terms of A₀…A₂. NAN for any other
 *  model, an incomplete block, a degenerate q, no module temperature, or a result outside 1…1100 hPa.
 *  ★ UNVERIFIED ON AIR. */
inline double pressureHpa(const Calibration& c, const uint32_t* meas, double moduleC) {
    if (!hasPressureSensor(c) || !std::isfinite(moduleC)) return NAN;
    const uint32_t m = meas[9], lo = meas[10], hi = meas[11];
    if (hi == lo || m == lo) return NAN;
    const double q = (double(m) - double(lo)) / (double(hi) - double(lo));
    const auto s = [&](int i) { return double(c.f32(kCalP + 4 * i)); };
    // which s holds A_j's y^k term (−1: none), from the storage order above
    static const int8_t at[6][4] = { { 0, 7, 11, 15 }, { 1, 8, 12, 16 }, { 2, 9, 13, 17 },
                                     { 3, 10, 14, -1 }, { 4, -1, -1, -1 }, { 5, -1, -1, -1 } };
    const double x = s(6) / q, y = moduleC;
    double p = 0, xj = 1;
    for (int j = 0; j < 6; ++j) {
        double a = 0, yk = 1;
        for (int k = 0; k < 4; ++k) { if (at[j][k] >= 0) a += s(at[j][k]) * yk; yk *= y; }
        p += a * xj;
        xj *= x;
    }
    return (std::isfinite(p) && p >= 1.0 && p <= 1100.0) ? p : NAN;
}

/** Relative humidity, % over water, at the AIR's temperature `tC`, from the capacitor counts, the humidity sensor's own
 *  temperature `tuC` and a pressure `pHpa` for the sensor's pressure correction (the sonde's own, else the standard
 *  atmosphere's at the GPS height; NAN or ≤ 0 = no correction). C → K = (C/H₀ − 1)·H₁; τ = (Tu − 20)/180; the
 *  correction K ← K − Σⱼ Wⱼ(τ)·βⱼ·(s/(1 + βⱼs) − Kʲ/(1 + βⱼ)), s = p/1000; U_s = Σⱼ Σₖ g(j,k)·Kʲ·τᵏ at the sensor;
 *  RH = U_s·eₛ(Tu)/eₛ(T). Outside −5…110 % is a wrong calibration, not weather (NAN); otherwise clamped to 0…100. */
inline double humidity(const Calibration& c, const uint32_t* meas, double tC, double tuC, double pHpa) {
    if (!c.complete() || !std::isfinite(tC) || !std::isfinite(tuC)) return NAN;
    const uint32_t m = meas[3], lo = meas[4], hi = meas[5];
    if (hi == lo) return NAN;
    const double cLo = c.f32(kCalCf1), cHi = c.f32(kCalCf2), h0 = c.f32(kCalH), h1 = c.f32(kCalH + 4);
    if (!std::isfinite(cLo) || !std::isfinite(cHi) || !std::isfinite(h1) || !(std::fabs(h0) > 1e-9)) return NAN;
    const double q = (double(m) - double(lo)) / (double(hi) - double(lo));
    const double C = cLo + (cHi - cLo) * q;
    double K = (C / h0 - 1.0) * h1;
    const double tau = (tuC - 20.0) / 180.0;
    if (std::isfinite(pHpa) && pHpa > 0) {
        const double sb = pHpa / 1000.0;
        double delta = 0, kj = 1;
        for (int j = 0; j < 3; ++j) {
            double W = 0, tk = 1;
            for (int k = 0; k < 4; ++k) { W += double(c.f32(kCalCorHt + 4 * (4 * j + k))) * tk; tk *= tau; }
            const double beta = c.f32(kCalCorHp + 4 * j);
            delta += W * beta * (sb / (1.0 + beta * sb) - kj / (1.0 + beta));
            kj *= K;
        }
        K -= delta;
    }
    double us = 0, kj = 1;
    for (int j = 0; j < 7; ++j) {
        double tk = 1;
        for (int k = 0; k < 6; ++k) { us += double(c.f32(kCalMtxU + 4 * (6 * j + k))) * kj * tk; tk *= tau; }
        kj *= K;
    }
    const double eu = satVapourPa(tuC), ea = satVapourPa(tC);
    if (!(eu > 0) || !(ea > 0)) return NAN;
    const double rh = us * eu / ea;
    if (!std::isfinite(rh) || rh < -5.0 || rh > 110.0) return NAN;
    return std::min(100.0, std::max(0.0, rh));
}

/** GPS week + time of week (ms) → UNIX seconds (UTC: 18 leap seconds since 2017). */
inline double gpsToUnix(int week, uint32_t towMs) { return 315964800.0 + double(week) * 604800.0 + towMs / 1000.0 - 18.0; }

}  // namespace vibers41
