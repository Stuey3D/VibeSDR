// test-ism.cpp — V12 ISM decoder (vibe_ism*.h): every protocol on its published worked examples where the source
// gives one, then end to end — bursts ENCODED FROM THE SAME PUBLISHED SPECS, modulated into noisy IQ at the rates the
// radios run, through the real front end (detector → channel → slicer) and the decoders. Then the front end's
// robustness (drift ±150 kHz, SNR, several transmitters at once, pure noise = nothing), the PRIVACY rule on the JSON,
// and a CPU row. docs/v12/ISM-DECODER.md §Tests.
// ★ Silent: no audio anywhere. ★ The encoders below are written from the specs, independently of the decoders' code
//   paths (bits → runs), so a decoder that misreads a spec fails here.
#include <functional>
#include "vibe_ism_service.h"
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace vibeism;
static int fails = 0, checks = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); ++fails; } } while (0)
static bool approx(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

// ── a run builder: +mark / −space µs, merging like signs ─────────────────────────────────────────────────────────────
struct Tx {
    Runs r;
    void add(double us) { const int d = int(std::lround(us)); if (!d) return; if (!r.empty() && ((r.back() > 0) == (d > 0))) r.back() += d; else r.push_back(d); }
    void mark(double us) { add(us); }
    void space(double us) { add(-us); }
};
static std::vector<uint8_t> hexBytes(const char* h) {
    std::vector<uint8_t> o; for (size_t i = 0; h[i] && h[i + 1]; i += 2) { while (h[i] == ' ') ++i; unsigned v; std::sscanf(h + i, "%2x", &v); o.push_back(uint8_t(v)); }
    return o;
}
static Bits bytesToBits(const std::vector<uint8_t>& b) { Bits o; for (uint8_t x : b) for (int i = 7; i >= 0; --i) o.push_back((x >> i) & 1); return o; }

// ── IQ synthesis ─────────────────────────────────────────────────────────────────────────────────────────────────────
struct Sig { Runs runs; bool fsk = false; double offHz = 0, amp = 0.3, devHz = 35e3, startS = 0.05;
             double fskOffOverUs = 0;   ///< FSK: a space longer than this is the carrier OFF (frames repeated inside one burst)
};
static std::vector<cf> synth(const std::vector<Sig>& sigs, double rate, double lenS, double noise, uint32_t seed) {
    std::vector<cf> x(size_t(rate * lenS));
    std::mt19937 rng(seed);
    std::normal_distribution<float> g(0, float(noise));
    for (auto& v : x) v = cf(g(rng), g(rng));
    for (const Sig& s : sigs) {
        double t = s.startS, ph = 0;
        for (int d : s.runs) {
            const size_t a = size_t(t * rate);
            t += std::abs(d) * 1e-6;
            const size_t e = std::min(x.size(), size_t(t * rate));
            const double f = s.fsk ? s.offHz + (d > 0 ? s.devHz : -s.devHz) : s.offHz;
            for (size_t i = a; i < e; ++i) {
                ph += 2 * M_PI * f / rate;
                const bool off = s.fsk && s.fskOffOverUs > 0 && d < 0 && -d > s.fskOffOverUs;
                if ((s.fsk && !off) || d > 0) x[i] += cf(float(s.amp * std::cos(ph)), float(s.amp * std::sin(ph)));
            }
        }
    }
    return x;
}
static std::vector<Reading> runFront(const std::vector<cf>& x, double rate, std::vector<Burst>* bursts = nullptr, double chanRate = 0,
                                    double centreHz = 433.92e6) {
    FrontEnd fe(rate);
    fe.setDcGuardHz(15e3);
    if (chanRate > 0) { fe.setChanRate(chanRate); fe.setKeepBaseband(true); }   // ★ the 868 band's wider channel (V12 wM-Bus)
    std::vector<Reading> out;
    auto on = [&](const Burst& b) { if (bursts) bursts->push_back(b); Service::decodeBurst(b, centreHz, out); };
    for (size_t i = 0; i < x.size(); i += 16384) fe.feed(x.data() + i, std::min<size_t>(16384, x.size() - i), on);
    fe.flush(on);
    return out;
}

// ── ENCODERS (from the published specs) ──────────────────────────────────────────────────────────────────────────────
// Oregon: OOK Manchester, 1024 Hz, bit 1 = on then off; pulses trimmed at their end.
static void manchesterTx(Tx& tx, const Bits& bits, double half, double trim) {
    std::vector<uint8_t> lv;
    for (uint8_t b : bits) { lv.push_back(b ? 1 : 0); lv.push_back(b ? 0 : 1); }
    for (size_t i = 0; i < lv.size();) {
        size_t j = i; while (j < lv.size() && lv[j] == lv[i]) ++j;
        const double d = (j - i) * half;
        if (lv[i]) { tx.mark(d - trim); tx.space(trim); } else tx.space(d);
        i = j;
    }
}
static std::vector<int> oregonNibbles(const char* hex) { std::vector<int> n; for (const char* p = hex; *p; ++p) { const char c = *p; n.push_back(c <= '9' ? c - '0' : c - 'A' + 10); } return n; }
static Bits oregonBits(const std::vector<int>& nb, int preOnes) {
    Bits b(size_t(preOnes), 1);
    b.push_back(0); b.push_back(1); b.push_back(0); b.push_back(1);
    for (int n : nb) for (int i = 0; i < 4; ++i) b.push_back((n >> i) & 1);
    for (int i = 0; i < 8; ++i) b.push_back(0);   // post-amble
    return b;
}
static std::vector<int> withChecksum(std::vector<int> nb, int len) {
    nb.resize(size_t(len - 2), 0);
    int sum = 0; for (int x : nb) sum += x;
    nb.push_back(sum & 0xF); nb.push_back((sum >> 4) & 0xF);
    return nb;
}
static Runs oregonV3(const std::vector<int>& nb) { Tx tx; manchesterTx(tx, oregonBits(nb, 24), 488.28, 138); return tx.r; }
static Runs oregonV21(const std::vector<int>& nb) {
    const Bits o = oregonBits(nb, 16);
    Bits t; for (uint8_t b : o) { t.push_back(b ^ 1); t.push_back(b); }
    Tx tx; manchesterTx(tx, t, 488.28, 96); tx.space(10900); manchesterTx(tx, t, 488.28, 96);
    return tx.r;
}
static void pwmBits(Tx& tx, const Bits& b, double one, double zero, double gap) { for (uint8_t x : b) { tx.mark(x ? one : zero); tx.space(gap); } }
static Runs wh1080(const char* hex) { Tx tx; Bits b(8, 1); Bits d = bytesToBits(hexBytes(hex)); b.insert(b.end(), d.begin(), d.end()); pwmBits(tx, b, 500, 1500, 1000); return tx.r; }
static Runs wh2(uint16_t id, double t, int h) {
    const int raw = (t < 0 ? 0x800 : 0) | int(std::lround(std::fabs(t) * 10));
    std::vector<uint8_t> by = { uint8_t(id >> 4), uint8_t(((id & 0xF) << 4) | (raw >> 8)), uint8_t(raw & 0xFF), uint8_t(h) };
    by.push_back(crc8(by.data(), 4, 0x31, 0));
    Tx tx; Bits b(8, 1); Bits d = bytesToBits(by); b.insert(b.end(), d.begin(), d.end()); pwmBits(tx, b, 500, 1500, 1000); return tx.r;
}
static Runs nexusTx(int id, int ch, double t, int h, bool batt) {
    int traw = int(std::lround(t * 10)) & 0xFFF;
    Bits w;
    auto put = [&](uint32_t v, int n) { for (int i = n - 1; i >= 0; --i) w.push_back((v >> i) & 1); };
    put(uint32_t(id), 8); put(batt ? 1 : 0, 1); put(0, 1); put(uint32_t(ch - 1), 2); put(uint32_t(traw), 12); put(0xF, 4); put(uint32_t(h), 8);
    Tx tx;
    for (int rep = 0; rep < 12; ++rep) { tx.mark(500); tx.space(4000); for (uint8_t b : w) { tx.mark(500); tx.space(b ? 2000 : 1000); } }
    tx.mark(500);
    return tx.r;
}
static Runs nrzFsk(const Bits& b, double bitUs) { Tx tx; for (uint8_t x : b) { if (x) tx.mark(bitUs); else tx.space(bitUs); } return tx.r; }
static Runs lacrosseTx(int id, double t, int h, bool weak) {
    const int v = int(std::lround((t + 40.0) * 10));
    std::vector<uint8_t> by = { uint8_t(0x90 | (id >> 2)), uint8_t(((id & 3) << 6) | (v / 100)), uint8_t(((v / 10) % 10) << 4 | (v % 10)),
                                uint8_t((weak ? 0x80 : 0) | h) };
    by.push_back(crc8(by.data(), 4, 0x31, 0));
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0x2D, 0xD4}; f.insert(f.end(), by.begin(), by.end()); f.push_back(0);
    return nrzFsk(bytesToBits(f), 1e6 / 17241.0);
}
static Runs acuritePwm(const std::vector<uint8_t>& by) {
    Tx tx;
    for (int rep = 0; rep < 3; ++rep) {
        tx.space(2250);
        for (int i = 0; i < 4; ++i) { tx.mark(600); tx.space(600); }
        for (uint8_t x : bytesToBits(by)) { if (x) { tx.mark(400); tx.space(225); } else { tx.mark(250); tx.space(400); } }
    }
    return tx.r;
}
static Runs acurite782(const char* hex) {
    Tx tx;
    for (int rep = 0; rep < 8; ++rep) { tx.mark(540); tx.space(9000); for (uint8_t x : bytesToBits(hexBytes(hex))) { tx.mark(540); tx.space(x ? 4100 : 2100); } }
    tx.mark(540);
    return tx.r;
}
static Runs currentCostTx(const char* hex8) {
    Bits b = bytesToBits({0x55, 0x55, 0x55, 0x2D, 0xD4});
    for (uint8_t x : bytesToBits(hexBytes(hex8))) { b.push_back(x ? 1 : 0); b.push_back(x ? 0 : 1); }   // 10 = 1, 01 = 0
    for (int i = 0; i < 8; ++i) b.push_back(i & 1);
    return nrzFsk(b, 1e6 / 3918.0);
}
static Runs keeloqTx(uint32_t hop, uint32_t serial, unsigned buttons /*S0..S3 bits 0..3*/, bool vlow, double te = 400, int words = 2) {
    Bits bits;   // LSb first: 32 hop, 28 serial, S3 S0 S1 S2, VLOW, RPT
    for (int i = 0; i < 32; ++i) bits.push_back((hop >> i) & 1);
    for (int i = 0; i < 28; ++i) bits.push_back((serial >> i) & 1);
    bits.push_back((buttons >> 3) & 1); bits.push_back(buttons & 1); bits.push_back((buttons >> 1) & 1); bits.push_back((buttons >> 2) & 1);
    bits.push_back(vlow); bits.push_back(0);
    Tx tx;
    for (int w = 0; w < words; ++w) {
        for (int p = 0; p < 12; ++p) { tx.mark(te); tx.space(p == 11 ? 10 * te : te); }
        for (size_t i = 0; i < bits.size(); ++i) {
            if (bits[i]) { tx.mark(te); tx.space(2 * te); } else { tx.mark(2 * te); tx.space(te); }
        }
        tx.space(39 * te);
    }
    return tx.r;
}
static Runs fixedCodeTx(uint32_t code24, double T = 350, int reps = 6) {
    Tx tx;
    for (int r = 0; r < reps; ++r) {
        tx.mark(T); tx.space(31 * T);
        for (int i = 23; i >= 0; --i) { if ((code24 >> i) & 1) { tx.mark(3 * T); tx.space(T); } else { tx.mark(T); tx.space(3 * T); } }
    }
    tx.mark(T);
    return tx.r;
}
// ── TPMS encoders — each written from the frame facts in vibe_ism_tpms.h's family notes: the frame as CHIPS (one per
//    half-bit), then runs. OOK: 1 = carrier on; FSK: 1 = the high tone.
static Bits bitsOf(uint64_t v, int n) { Bits o; for (int i = n - 1; i >= 0; --i) o.push_back(uint8_t((v >> i) & 1)); return o; }
static Bits bitsOfBytes(const std::vector<uint8_t>& by, size_t from = 0, size_t n = 0) {
    Bits all = bytesToBits(by); if (!n) n = all.size() - from;
    return Bits(all.begin() + long(from), all.begin() + long(from + n));
}
/** Manchester: each bit a chip pair, (1,0) = 1 when hiLoIsOne. */
static void mcChips(std::string& c, const Bits& b, bool hiLoIsOne) { for (uint8_t x : b) c += ((x == 1) == hiLoIsOne) ? "10" : "01"; }
/** Differential Manchester: a change in every middle; a change at the start too when the bit is (changeIsOne ? 1 : 0). */
static void dmcChips(std::string& c, const Bits& b, bool changeIsOne) {
    for (uint8_t x : b) {
        const char last = c.empty() ? '0' : c.back();
        const bool change = (x == 1) == changeIsOne;
        const char first = change ? (last == '1' ? '0' : '1') : last;
        c += first; c += first == '1' ? '0' : '1';
    }
}
static Runs chipsToRuns(const std::string& c, double w) { Tx tx; for (char ch : c) { if (ch == '1') tx.mark(w); else if (ch == '0') tx.space(w); } return tx.r; }
/** Repeat a frame's runs `n` times with `gapUs` of silence (OOK) or of the low tone (FSK) between. */
static Runs repeatRuns(const Runs& one, int n, double gapUs) { Tx t; for (int k = 0; k < n; ++k) { for (int x : one) t.add(x); t.space(gapUs); } return t.r; }

// Schrader GG4: OOK, 120 µs chips; a ~480 µs wake mark, an alternating run-in, the 0xF nibble, then flags, ID 28,
// pressure ×2.5 kPa, °C + 50, CRC-8 0x07 init 0xF0 over the seven bytes from the 0xF nibble.
static Runs schraderGG4Tx(uint32_t id28, int pRaw, int tC, int flags = 0x67) {
    std::vector<uint8_t> by = { uint8_t(0xF0 | (flags >> 4)), uint8_t(((flags & 0xF) << 4) | ((id28 >> 24) & 0xF)), uint8_t(id28 >> 16),
                                uint8_t(id28 >> 8), uint8_t(id28), uint8_t(pRaw), uint8_t(tC + 50) };
    by.push_back(crc8(by.data(), 7, 0x07, 0xF0));
    std::string c = "1111" "0101010101";
    mcChips(c, {1, 1}, true);
    mcChips(c, bitsOfBytes(by, 4), true);
    return chipsToRuns(c + "0", 120);
}
// Porsche 987 (the former "type A"): FSK, 52 µs chips, run-in 0011… ending 0010 + one chip, differential Manchester
// (1 = no change at the bit's start), ID 4, pressure (raw × 2.5 − 100 kPa), °C + 40, 2 status, CRC-16 0x1021 init 0xFFFF.
static Runs porscheTx(uint32_t id, int pRaw, int tC) {
    std::vector<uint8_t> by = { uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t(pRaw), uint8_t(tC + 40), 0x12, 0x34 };
    const uint16_t c16 = crc16(by.data(), 8, 0x1021, 0xFFFF); by.push_back(uint8_t(c16 >> 8)); by.push_back(uint8_t(c16));
    std::string c = "0011 0011 0011 0011 0011 0011 0011 0010 1";
    dmcChips(c, bytesToBits(by), false);
    return chipsToRuns(c + "0101", 52);
}

/** The "VDO" frames (Renault, Hyundai/Kia, Citroën/Jeep, Ford, Abarth, EGQ Q85, truck): FSK 52 µs chips, Manchester with
 *  (0,1) = 1, after a run-in of `pairs` zero bits and a 1 — "…1010 1001" one way up. */
static Runs vdoTx(const Bits& data, int pairs = 16) {
    std::string c; for (int i = 0; i < pairs; ++i) c += "10";
    c += "01";
    mcChips(c, data, false);
    return chipsToRuns(c + "10", 52);
}
// Toyota PMV-C210: run-in 0101 0101 0011 11, a 0 chip, then 72 differential-Manchester bits (1 = no change at the start).
static Runs toyotaC210Tx(uint32_t id, int pRaw, int tRaw, int status = 0x80) {
    std::vector<uint8_t> by = { uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t((status & 0x80) | (pRaw >> 1)),
                                uint8_t(((pRaw & 1) << 7) | (tRaw >> 1)), uint8_t(((tRaw & 1) << 7) | (status & 0x7F)), uint8_t(pRaw ^ 0xFF) };
    by.push_back(crc8(by.data(), 8, 0x07, 0x80));
    std::string c = "0101 0101 0011 11 0";
    dmcChips(c, bytesToBits(by), false);
    return chipsToRuns(c + "01", 52);
}
// Toyota PMV-107J: 100 µs chips, run-in …1111 1100, 66 differential-Manchester bits, CRC-8 0x13 on a 6-zero byte grid.
static Runs pmv107jTx(uint32_t id28, int flags6, int pRaw, int tRaw) {
    Bits d = bitsOf(id28, 28), f = bitsOf(uint64_t(flags6), 6), p = bitsOf(uint64_t(pRaw), 8), np = bitsOf(uint64_t(pRaw ^ 0xFF), 8), t = bitsOf(uint64_t(tRaw), 8);
    for (const Bits* x : {&f, &p, &np, &t}) d.insert(d.end(), x->begin(), x->end());
    Bits al(6, 0); al.insert(al.end(), d.begin(), d.end());
    std::vector<uint8_t> by; for (size_t i = 0; i < 8; ++i) by.push_back(uint8_t(bitsAt(al, 8 * i, 8)));
    const Bits c8 = bitsOf(crc8(by.data(), 8, 0x13, 0), 8); d.insert(d.end(), c8.begin(), c8.end());
    std::string c = "0000 1111 1100";
    dmcChips(c, d, false);
    return chipsToRuns(c + "01", 100);
}
static Runs renaultTx(uint32_t id24, int pRaw10, int tC) {
    std::vector<uint8_t> by = { uint8_t(0xD0 | (pRaw10 >> 8)), uint8_t(pRaw10), uint8_t(tC + 30), uint8_t(id24), uint8_t(id24 >> 8), uint8_t(id24 >> 16), 0xFF, 0xFF };
    by.push_back(crc8(by.data(), 8, 0x07, 0)); return vdoTx(bytesToBits(by));
}
static Runs renault0435RTx(uint32_t id24, int pRaw, int tC) {
    std::vector<uint8_t> by = { uint8_t(id24 >> 16), uint8_t(id24 >> 8), uint8_t(id24), 0xC0, uint8_t(pRaw), uint8_t(tC + 50), 0x10, 0, 0x85 };
    unsigned x = 0; for (int i = 0; i < 9; ++i) if (i != 7) x ^= by[size_t(i)]; by[7] = uint8_t(x); return vdoTx(bytesToBits(by));
}
static Runs hyundaiVdoTx(uint32_t id, int pRaw, int tC) {
    std::vector<uint8_t> by = { 0x21, uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0x03, uint8_t(pRaw), uint8_t(tC + 50), 0x2C };
    by.push_back(crc8(by.data(), 9, 0x07, 0xAA)); return vdoTx(bytesToBits(by));
}
static Runs egqQ85Tx(uint32_t id, int pRaw, int tC) {
    std::vector<uint8_t> by = { uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0x05, uint8_t(pRaw), uint8_t(tC + 55), 0x13 };
    unsigned x = 0; for (uint8_t v : by) x ^= v; by.push_back(uint8_t(x)); by.push_back(0x40);
    const uint16_t c = crc16(by.data(), 10, 0x1021, 0xFFFF); by.push_back(uint8_t(c)); by.push_back(uint8_t(c >> 8));
    return vdoTx(bytesToBits(by));
}
static Runs abarthTx(uint32_t id, int pRaw, int tC) {
    std::vector<uint8_t> by = { uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0x05, uint8_t(pRaw), uint8_t(tC + 50), 0x13 };
    unsigned x = 0; for (uint8_t v : by) x ^= v; by.push_back(uint8_t(x)); return vdoTx(bytesToBits(by));
}
static Runs citroenTx(uint32_t id, int pRaw, int tC) {
    std::vector<uint8_t> by = { 0x20, uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0x01, uint8_t(pRaw), uint8_t(tC + 50), 0x77 };
    unsigned x = 0; for (size_t i = 1; i < by.size(); ++i) x ^= by[i]; by.push_back(uint8_t(x)); return vdoTx(bytesToBits(by));
}
static Runs fordTx(uint32_t id, int psiX4, int tC) {
    std::vector<uint8_t> by = { uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t(psiX4), uint8_t(tC + 56), 0x06 };
    unsigned sm = 0; for (uint8_t v : by) sm += v; by.push_back(uint8_t(sm)); return vdoTx(bytesToBits(by));
}
static Runs truckTx(uint32_t id, int kpa, int tC) {
    std::vector<uint8_t> by = { uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0x02, uint8_t(0x30 | (kpa >> 8)), uint8_t(kpa), uint8_t(int8_t(tC)) };
    unsigned x = 0; for (uint8_t v : by) x ^= v; by.push_back(uint8_t(x));
    Bits b = bitsOf(0xA, 4); Bits d = bytesToBits(by); b.insert(b.end(), d.begin(), d.end()); return vdoTx(b, 40);
}
// Elantra 2012 / Civic (TRW): sync 0111 0001 0101 0101, then Manchester (0,1) = 1, CRC-8 0x07 init 0 over all eight = 0.
static Runs elantraTx(uint32_t id, int kpa, int tC) {
    std::vector<uint8_t> by = { uint8_t(kpa - 60), uint8_t(tC + 50), uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0xC0 };
    by.push_back(crc8(by.data(), 7, 0x07, 0));
    std::string c = "0000 0111 0001 0101 0101"; mcChips(c, bytesToBits(by), false);
    return chipsToRuns(c + "10", 52);
}

// Schrader EG53MA4: OOK 123 µs, Manchester (1,0) = 1: 40 zero bits, then flags (4), ID (3), pressure ×2.5 kPa, °F, sum.
static Runs eg53Tx(uint32_t id24, int pRaw, int tF) {
    std::vector<uint8_t> by = { 0x4C, 0x90, 0x00, 0x70, uint8_t(id24 >> 16), uint8_t(id24 >> 8), uint8_t(id24), uint8_t(pRaw), uint8_t(tF) };
    unsigned sm = 0; for (uint8_t v : by) sm += v; by.push_back(uint8_t(sm));
    std::string c; mcChips(c, Bits(40, 0), true); mcChips(c, bytesToBits(by), true);
    return chipsToRuns(c + "0", 123);
}
// Schrader SMD3MA4 / 3039: OOK PCM 120 µs: 1111 0101… 11, then 38 Manchester bits (1,0) = 1, the 19 pairs summing to 1 mod 4.
static Runs smd3Tx(uint32_t id24, int flags3, int pRaw) {
    Bits d = {1}; for (const Bits& x : {bitsOf(uint64_t(flags3), 3), bitsOf(id24, 24), bitsOf(uint64_t(pRaw), 8)}) d.insert(d.end(), x.begin(), x.end());
    unsigned sum = 0; for (size_t i = 0; i < 36; i += 2) sum += unsigned(d[i] << 1 | d[i + 1]);
    const unsigned ck = (1 + 4 - (sum & 3)) & 3; d.push_back(uint8_t(ck >> 1)); d.push_back(uint8_t(ck & 1));
    std::string c = "1111"; for (int i = 0; i < 7; ++i) c += "0101"; c += "11";
    mcChips(c, d, true);
    return chipsToRuns(c + "0", 120);
}

// Steelmate: FSK 50 µs, Manchester (0,1) = 1, every byte LSB first: 16+ zeros, 0x01, ID (2), bar × 32, °C + 50, battery, sum.
static Runs steelmateTx(uint16_t id, int pRaw, int tC, int batt = 0x85) {
    std::vector<uint8_t> by = { uint8_t(id >> 8), uint8_t(id), uint8_t(pRaw), uint8_t(tC + 50), uint8_t(batt) };
    unsigned sm = 1; for (uint8_t v : by) sm += v; by.push_back(uint8_t(sm));
    Bits d(24, 0); d.push_back(1); for (int i = 0; i < 7; ++i) d.push_back(0);
    for (uint8_t v : by) for (int k = 0; k < 8; ++k) d.push_back(uint8_t((v >> k) & 1));
    std::string c; mcChips(c, d, false);
    return chipsToRuns(c + "10", 50);
}

// Jansite TY02S: the VDO-style run-in, 7 bytes (ID 28, status 4, ×1.7 kPa, °C + 50, an unknown byte), then 0x7FFF.
static Runs jansiteTx(uint32_t id28, int pRaw, int tC) {
    std::vector<uint8_t> by = { uint8_t(id28 >> 20), uint8_t(id28 >> 12), uint8_t(id28 >> 4), uint8_t(((id28 & 0xF) << 4) | 0x2), uint8_t(pRaw), uint8_t(tC + 50), 0x64, 0x7F, 0xFF };
    return vdoTx(bytesToBits(by), 20);
}
// Jansite Solar: Manchester (1,0) = 1 from the first chip: 0xDD33, ID (3), unknown, °C + 55, ×1.6 kPa, unknown, CRC-16 0x8005.
static Runs jansiteSolarTx(uint32_t id24, int pRaw, int tC) {
    std::vector<uint8_t> by = { 0xDD, 0x33, uint8_t(id24 >> 16), uint8_t(id24 >> 8), uint8_t(id24), 0x00, uint8_t(tC + 55), uint8_t(pRaw), 0x00 };
    const uint16_t c = crc16(by.data() + 2, 7, 0x8005, 0); by.push_back(uint8_t(c >> 8)); by.push_back(uint8_t(c));
    std::string ch = "0101 0101 0101 0101"; mcChips(ch, bytesToBits(by), true);
    return chipsToRuns(ch + "0", 51);
}

// GM aftermarket: OOK 120 µs, Manchester (1,0) = 1: 48 zeros, flags (2), ID (5), ×2.75 kPa, °C + 60, sum of nine, 2 bits.
static Runs gmTx(uint64_t id40, int pRaw, int tC, int flags = 0x4C93) {
    std::vector<uint8_t> by = { uint8_t(flags >> 8), uint8_t(flags), uint8_t(id40 >> 32), uint8_t(id40 >> 24), uint8_t(id40 >> 16), uint8_t(id40 >> 8),
                                uint8_t(id40), uint8_t(pRaw), uint8_t(tC + 60) };
    unsigned sm = 0; for (uint8_t v : by) sm += v; by.push_back(uint8_t(sm));
    Bits d(48, 0); Bits b = bytesToBits(by); d.insert(d.end(), b.begin(), b.end()); d.push_back(0); d.push_back(0);
    std::string c; mcChips(c, d, true);
    return chipsToRuns(c + "0", 120);
}
// Honda TRW: FSK 50 µs, the 23-chip marker, then Manchester (0,1) = 1: ×0.2 PSI, °C + 50, ID (4), flags, CRC-8 0x07.
static Runs hondaTx(uint32_t id, int pRaw, int tC) {
    std::vector<uint8_t> by = { uint8_t(pRaw), uint8_t(tC + 50), uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0xE1 };
    by.push_back(crc8(by.data(), 7, 0x07, 0));
    std::string c = "1111 1101 1010 1110 0011 0101 010"; mcChips(c, bytesToBits(by), false);
    return chipsToRuns(c + "10", 50);
}

// Gear Hive: OOK ~104 µs, Manchester (1,0) = 1: zeros, 0x2594, 9 bytes XOR-chained (seeded 0x94), fixed flag bits.
static Runs gearHiveTx(uint32_t id24, int cls, int pRaw, int tC) {
    const int t4 = tC - 21;
    uint8_t p[9] = { 0x60, uint8_t(0x70 | cls), uint8_t(id24 >> 16), uint8_t(id24 >> 8), uint8_t(id24), uint8_t((pRaw + 80 + cls * 64) & 0xFF),
                     uint8_t(0x20 | ((t4 >> 2) & 3)), uint8_t(((t4 & 3) << 6) | 0x35), 0x5A };
    std::vector<uint8_t> raw(9); raw[0] = p[0] ^ 0x94; for (int i = 1; i < 9; ++i) raw[size_t(i)] = p[i] ^ raw[size_t(i - 1)];
    Bits d(24, 0); for (const Bits& x : {bitsOf(0x2594, 16), bytesToBits(raw)}) d.insert(d.end(), x.begin(), x.end());
    d.push_back(0); d.push_back(0);
    std::string c; mcChips(c, d, true);
    return chipsToRuns(c + "0", 104);
}
// SmarTire: OOK PCM 167 µs, sync 0011 0010 1011 0100, a reference chip, differential Manchester (1 = no change), CRC-7;
// the transmitter stops halfway through the last bit.
static Runs smartireTx(uint32_t id22, int type, int value) {
    std::vector<uint8_t> by = { uint8_t(value + 40), uint8_t((type << 6) | (id22 >> 16)), uint8_t(id22 >> 8), uint8_t(id22), 0x03 };
    by.push_back(uint8_t(tyre::crc7(by.data(), 5, 0x45, 0x6F) << 1));
    std::string c = "0000 0011 0010 1011 0100 1";
    Bits d = bytesToBits(by); d.resize(47);
    dmcChips(c, d, false);
    c.pop_back();
    return chipsToRuns(c + "0", 167);
}
// EezTire E618: OOK 50 µs, Manchester (0,1) = 1 from the first mark: 16 zeros, checksum, ID (3), P, T, flags (2).
static Runs eezTx(uint32_t id24, int pRaw, int tC) {
    std::vector<uint8_t> by = { 0, uint8_t(id24 >> 16), uint8_t(id24 >> 8), uint8_t(id24), uint8_t(pRaw), uint8_t(tC + 50), 0x00, 0x00 };
    unsigned sm = 0; for (int i = 1; i < 8; ++i) sm += by[size_t(i)]; if (sm > 0xFF) sm |= 0x80; by[0] = uint8_t(sm);
    Bits d(16, 0); Bits b = bytesToBits(by); d.insert(d.end(), b.begin(), b.end());
    std::string c; mcChips(c, d, false);
    return chipsToRuns(c + "0", 50);
}

// Sefis M3: FSK 52 µs, the 32-chip sync, 9 Manchester bytes ((1,0) = 1), CRC-16 0x1021 init 0 over seven.
static Runs sefisTx(int pageRaw3, int code13, int b2) {
    std::vector<uint8_t> by = { 0x93, 0xC1, uint8_t(b2), 0xF1, uint8_t((pageRaw3 << 5) | (code13 >> 8)), uint8_t(code13), 0x2C };
    const uint16_t c = crc16(by.data(), 7, 0x1021, 0); by.push_back(uint8_t(c >> 8)); by.push_back(uint8_t(c));
    std::string ch = "1010 1010 1010 1010 0110 0110 1001 1001 1001 0110 1010 0110"; mcChips(ch, bytesToBits(by), true);
    return chipsToRuns(ch + "0", 52);
}
// Mercedes-Benz Sprinter: FSK 25 µs, Manchester (1,0) = 1: 1111 1111 0010, state, ID (4), ÷2.75 PSI, °C + 51, counter,
// status, CRC-8 0x2F init 0xAA over all ten = 0.
static Runs sprinterTx(uint32_t id, int pRaw, int tC) {
    std::vector<uint8_t> by = { 0x83, uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t(pRaw), uint8_t(tC + 51), 0x09, 0x6B };
    by.push_back(crc8(by.data(), 9, 0x2F, 0xAA));
    Bits d(8, 0); for (int i = 0; i < 8; ++i) d.push_back(1);
    for (const Bits& x : {bitsOf(0x2, 4), bytesToBits(by)}) d.insert(d.end(), x.begin(), x.end());
    std::string c; mcChips(c, d, true);
    return chipsToRuns(c + "0", 25);
}

// BMW Gen4/Gen5 (Huf/Beru): FSK 25 µs, sync 1010 1010 0101 1001, Manchester (1,0) = 1: brand, ID (4), ×2.45 kPa,
// °C + 52, 3 status, CRC-8 0x2F init 0xAA over all eleven = 0.
static Runs bmwTx(uint32_t id, int pRaw, int tC) {
    std::vector<uint8_t> by = { 0x03, uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t(pRaw), uint8_t(tC + 52), 0x01, 0x6B, 0x68 };
    by.push_back(crc8(by.data(), 10, 0x2F, 0xAA));
    std::string c = "1010 1010 1010 1010 1010 1010 0101 1001"; mcChips(c, bytesToBits(by), true);
    return chipsToRuns(c + "0", 25);
}

// BMW Gen3: FSK 52 µs, sync 1100 1100 1100 1101, a reference chip, differential Manchester (1 = no change), CRC-16 0x1021.
static Runs bmwG3Tx(uint32_t id, int pRaw, int tC) {
    std::vector<uint8_t> by = { uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t(pRaw), uint8_t(tC + 40), 0xF8, 0x02, 0x03 };
    const uint16_t c = crc16(by.data(), 9, 0x1021, 0); by.push_back(uint8_t(c >> 8)); by.push_back(uint8_t(c));
    std::string ch = "1010 1100 1100 1100 1101 0"; dmcChips(ch, bytesToBits(by), false);
    return chipsToRuns(ch + "10", 52);
}
// AVE: FSK 100 µs, sync 1100 ×7 1101, a reference chip, differential Manchester, CRC-8 0x31 init 0xFF over all eight = 0.
static Runs aveTx(uint32_t id, int pRaw, int tC, int mode = 1) {
    std::vector<uint8_t> by = { uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t(pRaw), uint8_t(tC + 50), uint8_t(mode << 6) };
    by.push_back(crc8(by.data(), 7, 0x31, 0xFF));
    std::string ch = "1100 1100 1100 1100 1100 1100 1100 1101 0"; dmcChips(ch, bytesToBits(by), false);
    return chipsToRuns(ch + "10", 100);
}
// Airpuxem: the VDO run-in, Manchester (0,1) = 1: 0x5, ID (4), flags, kPa + 100, °C, battery, CRC-8 0x2F init 0xAA, again.
static Runs airpuxemTx(uint32_t id, int kpa, int tC) {
    const int raw = kpa + 100;
    std::vector<uint8_t> by = { uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t(((raw >> 8 & 1) << 7) | ((raw >> 9 & 1) << 3) | 0x01),
                                uint8_t(raw), uint8_t(int8_t(tC)), 0x7E };
    const uint8_t c = crc8(by.data(), 8, 0x2F, 0xAA); by.push_back(c); by.push_back(c);
    Bits d = bitsOf(0x5, 4); Bits b = bytesToBits(by); d.insert(d.end(), b.begin(), b.end());
    return vdoTx(d, 20);
}
// TyreGuard 400: OOK 100 µs Manchester: 0xFD5FD5F, ID (28), kPa, °C + 40, flags, CRC-8 0x31 init 0xDD over all eleven = 0.
static Runs tyreGuardTx(uint32_t id28, int kpa, int tC) {
    Bits d = bitsOf(0xFD5FD5F, 28);
    for (const Bits& x : {bitsOf(id28, 28), bitsOf(uint64_t(kpa & 0xFF), 8), bitsOf(uint64_t(tC + 40), 8), bitsOf(uint64_t((kpa >> 8 & 7) << 4), 8)})
        d.insert(d.end(), x.begin(), x.end());
    std::vector<uint8_t> by; for (size_t i = 0; i < 10; ++i) by.push_back(uint8_t(bitsAt(d, 8 * i, 8)));
    const Bits c8 = bitsOf(crc8(by.data(), 10, 0x31, 0xDD), 8); d.insert(d.end(), c8.begin(), c8.end());
    std::string c = "0101"; mcChips(c, d, true);
    return chipsToRuns(c + "0", 100);
}
// Schrader RDC3 motorcycle: OOK 122 µs Manchester: twelve ones, 6 ones + ID (24) + ×0.5 kPa (10) + °C + 50, CRC-8 0x07 init 0xE0.
static Runs motoTx(uint32_t id24, int pRaw10, int tC) {
    std::vector<uint8_t> by = { uint8_t(0xFC | (id24 >> 22)), uint8_t(id24 >> 14), uint8_t(id24 >> 6), uint8_t(((id24 & 0x3F) << 2) | (pRaw10 >> 8)), uint8_t(pRaw10), uint8_t(tC + 50) };
    by.push_back(crc8(by.data(), 6, 0x07, 0xE0));
    Bits d(12, 1); Bits b = bytesToBits(by); d.insert(d.end(), b.begin(), b.end());
    std::string c = "0101 01"; mcChips(c, d, false);
    return chipsToRuns(c + "10", 122);
}
// TRW GQ4-70T (Chrysler): OOK 52 µs Manchester: 0x0001, mode, ID (4), flags, ×0.4 PSI, °C + 50, motion, CRC-8 0x07, a nibble.
static Runs trwTx(uint32_t id, int pRaw, int tC) {
    std::vector<uint8_t> by = { 0x5C, uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0x61, uint8_t(pRaw), uint8_t(tC + 50), 0x0E };
    by.push_back(crc8(by.data(), 9, 0x07, 0));
    Bits d = bitsOf(0x0001, 16); Bits b = bytesToBits(by); d.insert(d.end(), b.begin(), b.end());
    for (const Bits& x : {bitsOf(0x4, 4)}) d.insert(d.end(), x.begin(), x.end());
    std::string c; mcChips(c, d, true);
    return chipsToRuns(c + "0", 52);
}

// Kia Rio III: FSK 50 µs, sync 1110 1101 0111 0001, Manchester (0,1) = 1: 4 bits, ÷5 PSI, °C + 50, ID (32), 12 bits, CRC-8
// 0x07 init 0x76 cut to its top 5 bits.
static Runs kiaTx(uint32_t id, int pRaw, int tC) {
    Bits d = bitsOf(0xF, 4);
    for (const Bits& x : {bitsOf(uint64_t(pRaw), 8), bitsOf(uint64_t(tC + 50), 8), bitsOf(id, 32), bitsOf(0x3A5, 12)}) d.insert(d.end(), x.begin(), x.end());
    std::vector<uint8_t> by; for (size_t i = 0; i < 8; ++i) by.push_back(uint8_t(bitsAt(d, 8 * i, 8)));
    const Bits c5 = bitsOf(crc8(by.data(), 8, 0x07, 0x76) >> 3, 5); d.insert(d.end(), c5.begin(), c5.end());
    std::string c = "1010 1010 1110 1101 0111 0001"; mcChips(c, d, false);
    return chipsToRuns(c + "10", 50);
}

// ── WEATHER PASS (2026-11-11) — encoders written from the frame facts in vibe_ism_weather*.h, through the real front end ──
[[nodiscard]] static Bits cat(Bits a, const Bits& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
/** PPM: every bit a `mark` then its space; each row ends with a mark and `rowGap`. */
static Runs ppmRows(const Bits& w, double mark, double s0, double s1, double rowGap, int reps) {
    Tx tx;
    for (int r = 0; r < reps; ++r) { for (uint8_t x : w) { tx.mark(mark); tx.space(x ? s1 : s0); } tx.mark(mark); tx.space(rowGap); }
    return tx.r;
}
/** PWM at a fixed period: mark `one` / `zero`, the rest of `period` space; `syncs` sync pulses (mark = space = `syncUs`)
 *  before every row, or `rowGap` between rows when there are none. */
static Runs pwmRows(const Bits& w, double one, double zero, double period, int reps, double syncUs, int syncs, double rowGap = 0) {
    Tx tx;
    for (int r = 0; r < reps; ++r) {
        for (int k = 0; k < syncs; ++k) { tx.mark(syncUs); tx.space(syncUs); }
        for (uint8_t x : w) { const double m = x ? one : zero; tx.mark(m); tx.space(period - m); }
        if (rowGap > 0) tx.space(rowGap);
    }
    return tx.r;
}
/** Biphase ("DMC"): a level change at every bit start, and mid-bit for a 1. */
static Runs dmcTx(const Bits& w, double half, int reps, double gap) {
    Tx tx;
    for (int r = 0; r < reps; ++r) {
        bool lv = true;
        for (uint8_t x : w) {
            if (x) { if (lv) { tx.mark(half); tx.space(half); } else { tx.space(half); tx.mark(half); } }
            else { if (lv) tx.mark(2 * half); else tx.space(2 * half); lv = !lv; }
        }
        tx.space(gap);
    }
    return tx.r;
}

static Runs sl109hTx(int ch, double t, int h, int id) {
    const int traw = int(std::lround(t * 10)) & 0xFFF, cc = ch == 3 ? 0 : ch;
    Bits body = cat(cat(cat(cat(bitsOf(uint32_t(cc), 2), bitsOf(uint32_t((h / 10) << 4 | (h % 10)), 8)), bitsOf(uint32_t(traw), 12)), bitsOf(0, 4)), bitsOf(uint32_t(id), 8));
    unsigned sum = cc; for (int k = 0; k < 8; ++k) sum += bitsAt(body, size_t(2 + 4 * k), 4);
    return ppmRows(cat(bitsOf(sum & 0xF, 4), body), 500, 2000, 4000, 8900, 6);
}
static Runs fofskWh24(double t, int h) {
    std::vector<uint8_t> by = {0x24, 0xBF, 0x0A, uint8_t(0x00 | ((int(std::lround(t * 10)) + 400) >> 8)), uint8_t((int(std::lround(t * 10)) + 400) & 0xFF),
                               uint8_t(h), 0x08, 0x02, 0x00, 0x4A, 0x00, 0x01, 0x00, 0x00, 0x00};
    by.push_back(crc8(by.data(), 15, 0x31, 0)); by.push_back(uint8_t(wx::addBytes(by.data(), 16)));
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0x2D, 0xD4}; f.insert(f.end(), by.begin(), by.end()); f.push_back(0);
    return nrzFsk(bytesToBits(f), 58.5);
}
static Runs wh1050Tx(double t, int h) {
    const int raw = int(std::lround(t * 10)) + 400;
    std::vector<uint8_t> by = {0x5F, uint8_t(0x50 | (raw >> 8)), uint8_t(raw), uint8_t(h), 0x02, 0x04, 0x01, 0x23};
    by.push_back(crc8(by.data(), 8, 0x31, 0));
    Tx tx; pwmBits(tx, cat(Bits(8, 1), bytesToBits(by)), 500, 1500, 1000); return tx.r;
}
static Runs tx141thTx(int id, double t, int h) {
    const int raw = int(std::lround(t * 10)) + 500;
    std::vector<uint8_t> by = {uint8_t(id), uint8_t(0x00 | (raw >> 8)), uint8_t(raw), uint8_t(h)};
    by.push_back(wx::lfsrDigest8Refl(by.data(), 4, 0x31, 0xF4));
    return pwmRows(bytesToBits(by), 417, 208, 625, 12, 833, 4);
}
static Runs th609Tx(int id, double t, int h) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    std::vector<uint8_t> by = {uint8_t(id), uint8_t(0x20 | (raw >> 8)), uint8_t(raw), uint8_t(h)};
    by.push_back(uint8_t(wx::addBytes(by.data(), 4)));
    return ppmRows(bytesToBits(by), 500, 1000, 2000, 8900, 6);
}
static Runs s3318Tx(int id, int ch, double tF, int h) {
    const int raw = int(std::lround(tF * 10)) + 900;
    std::vector<uint8_t> by = {uint8_t(id), uint8_t(((ch - 1) << 4) | (raw & 0xF)), uint8_t((raw & 0xF0) | (raw >> 8)), uint8_t((h & 0xF) << 4 | h >> 4)};
    const uint8_t flags = 0x0;
    by.push_back(uint8_t(flags << 4 | (wx::crc4(by.data(), 4, 3, 0) ^ flags)));
    return ppmRows(cat(bitsOf(0, 2), bytesToBits(by)), 500, 2000, 4000, 8900, 6);
}
static Runs xc0324Tx(int id, double t, int h) {
    const int raw = int(std::lround(t * 10)) + 400;
    std::vector<uint8_t> by = {0x5F, uint8_t(id), wx::rev8(uint8_t(raw & 0xFF)), uint8_t(wx::rev8(uint8_t(raw >> 8))), wx::rev8(uint8_t(h))};
    by.push_back(uint8_t(wx::xorBytes(by.data(), 5)));
    Bits w; for (int k = 0; k < 3; ++k) w = cat(cat(w, bytesToBits(by)), bitsOf(0, 2));
    return ppmRows(w, 400, 520, 1000, 4000, 1);
}
static Runs hidekiTx(int ch, double t, int h) {
    const int tt = int(std::lround(std::fabs(t) * 10));
    uint8_t p[9] = {uint8_t(ch << 5 | 0x5), 0x0E, 0x1E, uint8_t(((tt / 10) % 10) << 4 | (tt % 10)), uint8_t((t >= 0 ? 0x80 : 0) | 0x40 | (tt / 100)),
                    uint8_t((h / 10) << 4 | (h % 10)), 0x00, 0, 0};
    uint8_t q[9]; for (int k = 0; k < 7; ++k) q[k] = wx::rev8(p[k]);
    q[7] = uint8_t(wx::xorBytes(q, 7)); q[8] = crc8(q, 8, 0x07, 0);
    Bits w = bitsOf(0x0D, 9);
    for (uint8_t v : q) { w = cat(w, bitsOf(uint8_t(~v), 8)); w.push_back(uint8_t(!wx::parity8(v))); }
    return dmcTx(w, 520, 3, 6000);
}
static Runs gtwt03Tx(int id, double t, int h) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    std::vector<uint8_t> by = {uint8_t(id), uint8_t(h), uint8_t(0x00 | (raw >> 8)), uint8_t(raw)};
    uint8_t sum = 0; for (int k = 0; k < 4; ++k) { uint16_t key = 0x3100; for (int bit = 7; bit >= 0; --bit) { if ((by[size_t(k)] >> bit) & 1) sum ^= uint8_t(key); key >>= 1; } }
    by.push_back(uint8_t(sum ^ 0x2D));
    return pwmRows(cat(bytesToBits(by), bitsOf(0, 1)), 625, 256, 881, 10, 855, 4);
}
static Runs cotechTx(int id, double tF, int h) {
    const int raw = int(std::lround(tF * 10)) + 400;
    std::vector<uint8_t> by = {uint8_t(0x10 | (id >> 4)), uint8_t((id & 0xF) << 4), 12, 20, 90, 0x00, 0x2A, uint8_t(0x80 | (raw >> 8)), uint8_t(raw), uint8_t(h), 0x01, 0x00, 0x03};
    uint8_t c = 0xC0; for (uint8_t v : by) { c ^= v; for (int k = 0; k < 8; ++k) c = uint8_t(c & 0x80 ? (c << 1) ^ 0x31 : c << 1); }
    by.push_back(c);
    Tx tx; manchesterTx(tx, cat(bitsOf(0x014, 12), bytesToBits(by)), 500, 0); tx.space(5400);
    return repeatRuns(tx.r, 2, 5400);
}
static Runs ws7000Tx(double t, int h) {
    const int tt = int(std::lround(std::fabs(t) * 10)), hh = h * 10;
    std::vector<uint8_t> n = {1, uint8_t(3 | (t < 0 ? 8 : 0)), uint8_t(tt % 10), uint8_t((tt / 10) % 10), uint8_t(tt / 100), uint8_t(hh % 10), uint8_t((hh / 10) % 10), uint8_t(hh / 100)};
    unsigned x = 0, sum = 0; for (uint8_t v : n) { x ^= v; sum += v; }
    n.push_back(uint8_t(x)); sum += x; n.push_back(uint8_t((sum + 5) & 0xF));
    Bits w = cat(Bits(10, 0), Bits(1, 1));
    for (uint8_t v : n) { for (int k = 0; k < 4; ++k) w.push_back((v >> k) & 1); w.push_back(1); }
    Tx tx; for (uint8_t b : w) { const double m = b ? 400 : 800; tx.mark(m); tx.space(1200 - m); } return tx.r;
}
static Runs f007Tx(int id, int ch, double tF, int h) {
    const int raw = int(std::lround(tF * 10)) + 400;
    std::vector<uint8_t> by = {0x45, uint8_t(id), uint8_t(((ch - 1) << 4) | (raw >> 8)), uint8_t(raw), uint8_t(h)};
    by.push_back(uint8_t(wx::lfsrDigest8(by.data(), 5, 0x98, 0x3E) ^ 0x64));
    Tx tx; manchesterTx(tx, cat(bitsOf(0x01, 8), bytesToBits(by)), 500, 0); tx.space(3000);
    return repeatRuns(tx.r, 3, 3000);
}
static Runs tp11Tx(int id, double t) {
    const int raw = int(std::lround(t * 10)) + 200;
    std::vector<uint8_t> by = {uint8_t(id >> 4), uint8_t((id & 0xF) << 4 | (raw >> 8)), uint8_t(raw)};
    by.push_back(wx::lfsrDigest8Refl(by.data(), 3, 0x51, 0x04));
    return ppmRows(bytesToBits(by), 500, 500, 1500, 3000, 4);
}
static Runs rubicsonTx(int id, double t) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    uint8_t t5[5] = {uint8_t(id), uint8_t(0x80 | (raw >> 8)), uint8_t(raw), 0xF0, 0};
    uint8_t c = 0x6C; for (int i = 0; i < 4; ++i) { c ^= t5[i]; for (int k = 0; k < 8; ++k) c = uint8_t(c & 0x80 ? (c << 1) ^ 0x31 : c << 1); }
    // the CRC byte sits in nibbles 7–8; with it the 5-byte CRC is zero
    Bits w = cat(cat(cat(cat(bitsOf(t5[0], 8), bitsOf(t5[1], 8)), bitsOf(t5[2], 8)), bitsOf(0xF, 4)), bitsOf(c, 8));
    return ppmRows(w, 500, 1000, 2000, 4500, 8);
}
static Runs bresser6Tx(double t, int h) {
    const int tt = int(std::lround(t * 10));
    std::vector<uint8_t> m = {0, 0, 0x18, 0x80, 0x02, 0xC3, 0x18, 0xFF, 0xFF, 0xFF, 0x00, 0x00,
                              uint8_t((tt / 100) << 4 | ((tt / 10) % 10)), uint8_t((tt % 10) << 4 | 0x02), uint8_t((h / 10) << 4 | (h % 10)), 0xFF, 0xF0, 0};
    m[17] = uint8_t(0xFF - (wx::addBytes(m.data() + 2, 15) & 0xFF));
    const uint16_t d = wx::lfsrDigest16(m.data() + 2, 15, 0x8810, 0x5412); m[0] = uint8_t(d >> 8); m[1] = uint8_t(d);
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0x2D, 0xD4}; f.insert(f.end(), m.begin(), m.end()); f.push_back(0);
    return nrzFsk(bytesToBits(f), 124);
}
static Runs efth800Tx(int id, double t, int h) {
    const int raw = int(std::lround(t * 10)) & 0x3FF;
    std::vector<uint8_t> by = {uint8_t(0x10 | (id >> 8)), uint8_t(id), uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4), uint8_t((h / 10) << 4 | (h % 10))};
    by.push_back(crc8(by.data(), 5, 0x31, 0));
    return pwmRows(bytesToBits(by), 500, 250, 730, 2, 750, 4, 4900);
}
static Runs wt450Tx(int house, int ch, double t, int h) {
    const int whole = int(std::floor(t)) + 50, frac = int(std::lround((t - std::floor(t)) * 16)) & 0xF;
    std::vector<uint8_t> by = {uint8_t(0xC0 | house), uint8_t(((ch - 1) << 6) | (h >> 4)), uint8_t((h & 0xF) << 4 | (whole >> 4)), uint8_t((whole & 0xF) << 4 | frac), 0};
    unsigned p = wx::xorBytes(by.data(), 4); p ^= p >> 4; p ^= p >> 2;
    by[4] = uint8_t(p & 3) << 4;   // the parity pair in the last nibble's low bits: bits 34, 35
    Bits w = bitsOf(0, 36); for (int k = 0; k < 32; ++k) w[size_t(k)] = (by[size_t(k / 8)] >> (7 - k % 8)) & 1;
    w[34] = (p >> 1) & 1; w[35] = p & 1;
    return dmcTx(w, 976, 3, 20000);
}

// ── WEATHER PASS 2 (2026-11-12) — encoders from the frame facts in vibe_ism_weather12.h … ──
/** La Crosse View LTV-TH3: FSK NRZ 104 µs, AA preamble, D2 AA 2D D4, ID 24 · seq · temperature 12 · humidity 12 · CRC-8. */
static Runs ltvTh3Tx(uint32_t id, double t, int h) {
    const int raw = int(std::lround(t * 10)) + 400;
    std::vector<uint8_t> m = {uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0x06, uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4 | h >> 8), uint8_t(h)};
    m.push_back(crc8(m.data(), 7, 0x31, 0));
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0xD2, 0xAA, 0x2D, 0xD4}; f.insert(f.end(), m.begin(), m.end()); f.push_back(0x55);
    return nrzFsk(bytesToBits(f), 104);
}
/** Bresser garden soil sensor 0x09: FSK NRZ 50 µs, AA preamble, F3 E9 10 5E 51, 33 bytes, CRC-16 0x1021 init 0xD636. */
static Runs gardenSoilTx(uint32_t src, double tF, int moist) {
    std::vector<uint8_t> m(33, 0);
    const uint32_t dst = 0x1F000D9C;
    for (int k = 0; k < 4; ++k) { m[size_t(k)] = uint8_t(dst >> (8 * k)); m[size_t(4 + k)] = uint8_t(src >> (8 * k)); }
    const int16_t raw = int16_t(std::lround(tF * 10));
    const uint8_t pay[] = {0x0E, 0x06, 0x00, 0x08, 0x88, uint8_t(moist), 0x85, uint8_t(raw), uint8_t(raw >> 8)};
    m[8] = 15; m[9] = 0x09; m[10] = 9;
    for (int k = 0; k < 9; ++k) m[size_t(11 + k)] = pay[k];
    uint16_t c = 0xD636;
    for (int i = 0; i < 31; ++i) { c ^= uint16_t(m[size_t(i)] << 8); for (int k = 0; k < 8; ++k) c = uint16_t(c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1); }
    m[31] = uint8_t(c >> 8); m[32] = uint8_t(c);
    std::vector<uint8_t> f(12, 0xAA); f.insert(f.end(), {0xF3, 0xE9, 0x10, 0x5E, 0x51}); f.insert(f.end(), m.begin(), m.end()); f.push_back(0x55);
    return nrzFsk(bytesToBits(f), 50);
}
/** ThermoPro TX-7B: FSK NRZ 108 µs, D2 55 2D D4, 9 bytes, the last-byte-first digest (0x98, 0x25). */
static Runs tx7bTx(int id, int ch, double t, int h) {
    const int raw = int(std::lround(t * 10)) + 400;
    std::vector<uint8_t> m = {uint8_t(id), uint8_t((ch - 1) << 4), uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4), uint8_t(h), 0xAA, 0x55, 0xAA};
    m.push_back(wx13::digestLastFirst(m.data(), 8, 0x98, 0x25));
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0xD2, 0x55, 0x2D, 0xD4}; f.insert(f.end(), m.begin(), m.end()); f.insert(f.end(), {0xD2, 0xD2, 0xD2});
    return nrzFsk(bytesToBits(f), 108);
}
/** ThermoPro TP211B: FSK NRZ 105 µs, 55 2D D4, ID 24 · temperature 12 (+500) · AA · the 16-bit check. */
static Runs tp211bTx(uint32_t id, double t) {
    const int raw = int(std::lround(t * 10)) + 500;
    std::vector<uint8_t> m = {uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t(raw >> 8), uint8_t(raw), 0xAA};
    const uint16_t c = wx13::tp211bCheck(m.data(), 6); m.push_back(uint8_t(c >> 8)); m.push_back(uint8_t(c));
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0x55, 0x2D, 0xD4}; f.insert(f.end(), m.begin(), m.end()); f.insert(f.end(), {0xD2, 0xD2, 0xD2});
    return nrzFsk(bytesToBits(f), 105);
}
static uint8_t bcd8(int v) { return uint8_t((v / 10) << 4 | v % 10); }
/** ThermoPro TP28b: FSK NRZ 105 µs, D2 AA 2D D4, six LE BCD temperatures, flags, ID, byte sum. */
static Runs tp28bTx(double t1, double t2, int id) {
    std::vector<uint8_t> m;
    for (double t : {t1, 65.6, 0.0, t2, 65.6, 0.0}) { const int d = int(std::lround(t * 10)); m.push_back(bcd8(d % 100)); m.push_back(bcd8(d / 100)); }
    m.insert(m.end(), {0xA2, 0x90, uint8_t(id >> 8), uint8_t(id)});
    m.push_back(uint8_t(wx::addBytes(m.data(), 16)));
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0xD2, 0xAA, 0x2D, 0xD4}; f.insert(f.end(), m.begin(), m.end()); f.insert(f.end(), {0, 0, 0, 0, 0, 0, 0xAA, 0xAA});
    return nrzFsk(bytesToBits(f), 105);
}
/** ThermoPro TempSpike XR probe: FSK NRZ 104 µs, D2 55 2D D4, 9 bytes, CRC-8 (0x07) ^ 0xDB and its complement. */
static Runs tempSpikeTx(int id, double tin, double tamb) {
    const int a = int(std::lround(tin * 10)) + 500, c = int(std::lround(tamb * 10)) + 500;
    std::vector<uint8_t> m = {uint8_t(id), 0x40, uint8_t(a >> 4), uint8_t((a & 0xF) << 4 | c >> 8), uint8_t(c), 0x00, 0x3C};
    m.push_back(uint8_t(crc8(m.data(), 7, 0x07, 0) ^ 0xDB)); m.push_back(uint8_t(~m[7]));
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0xD2, 0x55, 0x2D, 0xD4}; f.insert(f.end(), m.begin(), m.end()); f.insert(f.end(), {0xAA, 0xAA});
    return nrzFsk(bytesToBits(f), 104);
}
/** WG-PB12V1: OOK PWM 564 / 1476 µs marks, 960 µs gaps: FF · 3 + temperature 12 (+400) · ID · FF · CRC-8 0x31. */
static Runs wgpb12Tx(int id, double t) {
    const int raw = int(std::lround(t * 10)) + 400;
    std::vector<uint8_t> m = {0xFF, uint8_t(0x30 | raw >> 8), uint8_t(raw), uint8_t(id & 0x1F), 0xFF};
    m.push_back(crc8(m.data() + 1, 4, 0x31, 0));
    Tx tx; pwmBits(tx, bytesToBits(m), 564, 1476, 960); return tx.r;
}
/** Thermor A6N-132TX: OOK PPM, 520 µs marks, 1000 / 2000 µs spaces, 32 bits × 11, the ID-specific check. */
static Runs thermorA6nTx(int id, int ch, double t) {
    const int raw = int(std::lround(t * 10));
    uint8_t m[4] = {uint8_t(id << 4 | ch << 2), uint8_t(raw >> 8), uint8_t(raw), 0};
    const int lo = (m[0] & 0xF) + (m[1] & 0xF) + (m[2] & 0xF), carry = lo >> 4, hi = (m[0] >> 4) + (m[1] >> 4) + (m[2] >> 4);
    const int top = id == 4 ? (hi + carry) & 1
                            : (wx::parity8(m[0] & 0xF) ^ wx::parity8(m[1] & 0xF) ^ wx::parity8(m[2])) << 3 | (((2 + (hi & 1)) ^ carry) & 7);
    m[3] = uint8_t(top << 4 | (lo & 0xF));
    return ppmRows(bytesToBits({m[0], m[1], m[2], m[3]}), 520, 1000, 2000, 4000, 11);
}
/** Thermor DG950: 96 sync pulses, then 13 words (a 0 start bit, a byte LSB first), PWM 750 = 1 / 2128 = 0. */
static Runs dg950Tx(int id, double t, int dirNib) {
    const int whole = int(std::floor(t)), tenth = int(std::lround((t - whole) * 10));
    uint8_t m[13];
    m[0] = uint8_t(~id); m[1] = uint8_t(whole + 195); m[10] = uint8_t(tenth + 245); m[3] = uint8_t(m[1] + m[10] + 1);
    m[2] = uint8_t(~0); m[12] = uint8_t(~7);          // no rain
    m[4] = m[5] = uint8_t(0x10 | dirNib);
    m[6] = uint8_t(~20); m[7] = uint8_t(~0); m[8] = uint8_t(~10); m[9] = uint8_t(~(20 + 0 + 10)); m[11] = 0x0F;
    Tx tx;
    for (int k = 0; k < 96; ++k) { tx.mark(1440); tx.space(1440); }
    for (uint8_t v : m) {
        tx.space(4000);
        tx.mark(2128); tx.space(900);
        for (int j = 0; j < 8; ++j) { const double mk = ((v >> j) & 1) ? 750 : 2128; tx.mark(mk); tx.space(900); }
    }
    return tx.r;
}
/** Maverick ET-73: OOK PPM, 240 µs marks, ~1 / ~2 ms spaces, 48 bits × 8, ~4 ms between. */
static Runs et73Tx(int id, double t1, double t2) {
    const int a = int(std::lround(t1 * 10)) & 0xFFF, c = int(std::lround(t2 * 10)) & 0xFFF;
    return ppmRows(bytesToBits({uint8_t(id), uint8_t(a >> 4), uint8_t((a & 0xF) << 4 | c >> 8), uint8_t(c), 0x90, 0xFC}), 240, 970, 1970, 4000, 8);
}
/** ThermoPro TX-2C: the Prologue's 36 bits and 9 zero bits, OOK PPM 452 µs marks, 1958 / 3825 µs spaces. */
static Runs tx2cTx(int id, int ch, double t, int h) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    Bits w = bitsOf(uint64_t(0x9) << 32 | uint64_t(id) << 24 | uint64_t(ch - 1) << 20 | uint64_t(raw) << 8 | uint64_t(h), 36);
    w.resize(45, 0);
    return ppmRows(w, 452, 1958, 3825, 8550, 8);
}
/** AOK / Holman WS5029 PCM: FSK NRZ 100 µs, AA × 6, 98 F3 A5, 13 bytes with the XOR digest, three copies. */
static Runs aokPcmTx(uint16_t id, double t, int h, int rain, int wind, int dir) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    std::vector<uint8_t> m = {uint8_t(id >> 8), uint8_t(id), uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4 | h >> 4), uint8_t((h & 0xF) << 4 | rain >> 8),
                              uint8_t(rain), uint8_t(wind), uint8_t(dir << 4), 0, 0, 0, 0};
    m.push_back(wx14::aokDigest(uint8_t(wx::xorBytes(m.data(), 12))));
    Tx tx;
    for (int k = 0; k < 3; ++k) {   // the copies 1.5 ms apart, the carrier off between (Sig::fskOffOverUs)
        std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0x98, 0xF3, 0xA5}; f.insert(f.end(), m.begin(), m.end()); f.insert(f.end(), {0x0D, 0x55});
        for (int d : nrzFsk(bytesToBits(f), 100)) tx.add(d);
        tx.space(1500);
    }
    return tx.r;
}
/** Holman WS5029 PWM: FSK, a bit = 488 µs (1) or 976 µs (0) of one tone, the other tone to a 1464 µs period; 96 bits
 *  inverted, three times. */
static Runs holmanPwmTx(int id, double t, int h, int rain, int wind, int dir) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    std::vector<uint8_t> m = {0xAA, 0xA5, 0x98, uint8_t(id), uint8_t(raw >> 8), uint8_t(raw), uint8_t(h), uint8_t(rain >> 4),
                              uint8_t((rain & 0xF) << 4 | wind >> 4), uint8_t((wind & 0xF) << 4 | dir), 0, 0};
    m[10] = wx14::holmanCheck(m.data(), 10);
    Tx tx;
    for (int k = 0; k < 3; ++k) {
        for (uint8_t x : bytesToBits(m)) { const double hi = x ? 976 : 488; tx.mark(hi); tx.space(1464 - hi); }   // inverted on air
        tx.space(3000);
    }
    return tx.r;
}
/** TS-FT002: OOK PPM 500 µs marks, 464 / 948 µs spaces, 9 bytes LSB first, two packets 1.9 ms apart. */
static Runs tsft002Tx(int id, int depth, double t) {
    const int traw = int(std::lround(t * 10)) + 400;
    std::vector<uint8_t> m = {0xFA, uint8_t(id), 0x11, uint8_t(depth >> 4), uint8_t(depth & 0xF), uint8_t(traw & 0xF), uint8_t(traw >> 4), 0};
    for (auto& v : m) v = wx::rev8(v);
    m.push_back(uint8_t(wx::xorBytes(m.data(), 8)));
    Tx tx;
    for (int k = 0; k < 2; ++k) { for (uint8_t x : bytesToBits(m)) { tx.mark(500); tx.space(x ? 948 : 464); } tx.mark(500); tx.space(1876); }
    return tx.r;
}
/** Emos TTX201: OOK Manchester 500 µs halves, 17-bit zero preamble, 8 packets of 54 bits 1.5 ms apart. */
static Runs ttx201Tx(int id, int ch, double t) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    Tx tx;
    manchesterTx(tx, Bits(17, 0), 500, 0);
    for (int x = 0; x < 8; ++x) {
        std::vector<uint8_t> m = {0, uint8_t(id), uint8_t(ch - 1), uint8_t(x << 4 | raw >> 8), uint8_t(raw), 0x14};
        m[0] = uint8_t(wx::addNibbles(m.data() + 1, 5) & 0x3F);
        Bits w = bitsOf(0, 2); const Bits d = bytesToBits(m); w.insert(w.end(), d.begin(), d.end()); for (int k = 0; k < 4; ++k) w.push_back(1);
        manchesterTx(tx, w, 500, 0);
        tx.space(1500);
    }
    return tx.r;
}
/** Hyundai WS SENZOR: OOK PPM 224 µs marks, 1032 / 1992 µs spaces, 24 bits × 23, 4 ms apart. */
static Runs wsSenzorTx(int id, int ch, double t) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    return ppmRows(bytesToBits({uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4 | 0x08 | (ch - 1)), uint8_t(id)}), 224, 1032, 1992, 4016, 23);
}
/** Springfield PreciseTemp: the Prologue's line code (500 µs marks, 2 / 4 ms spaces), 37 bits with the nibble XOR. */
static Runs springfieldTx(int id, int ch, double t, int moist10) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    uint8_t m[5] = {uint8_t(id), uint8_t((ch - 1) << 4 | raw >> 8), uint8_t(raw), uint8_t(moist10 << 4), 0};
    unsigned x = wx::xorBytes(m, 4); x = (x >> 4) ^ (x & 0xF); m[3] = uint8_t(m[3] | x);
    Bits w = bytesToBits({m[0], m[1], m[2], m[3], m[4]}); w.resize(37);
    return ppmRows(w, 500, 2000, 4000, 9000, 6);
}
/** inFactory T/H: OOK PPM 500 µs marks, 2 / 4 ms spaces, 40 bits × 6 between 8 ms / 16 ms syncs; CRC-4 with the
 *  channel in its place, the humidity units nibble XORed in. */
static Runs infactoryTx(int id, int ch, double tF, int hum) {
    const int raw = int(std::lround(tF * 10)) + 900;
    uint8_t m[5] = {uint8_t(id), 0, uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4 | hum / 10), uint8_t((hum % 10) << 4 | ch)};
    uint8_t c[4] = {m[0], uint8_t(m[4] << 4), m[2], m[3]};
    m[1] = uint8_t((wx::crc4(c, 4, 0x3, 0) ^ (m[4] >> 4)) << 4);
    Tx tx;
    for (int k = 0; k < 6; ++k) {
        for (int j = 0; j < 4; ++j) { tx.mark(1000); tx.space(1000); }
        tx.mark(500); tx.space(8000);
        for (uint8_t x : bytesToBits({m[0], m[1], m[2], m[3], m[4]})) { tx.mark(500); tx.space(x ? 4000 : 2000); }
        tx.mark(500); tx.space(16000);
    }
    return tx.r;
}
/** Esun EN2053: OOK PPM 436 µs marks, 1024 / 2000 µs, 40 bits × 9, the sum-and-parity check. */
static Runs esunTx(int p1F, int p2F) {
    uint8_t m[5] = {0xC0, uint8_t(p1F >> 4), uint8_t((p1F & 0xF) << 4 | p2F >> 8), uint8_t(p2F), 0};
    unsigned c = (m[0] + m[1] + m[2] + m[3]) & 7;
    for (int k = 0; k < 4; ++k) c |= unsigned(1 ^ wx::parity8(m[k])) << (4 + k);
    m[4] = uint8_t(c);
    return ppmRows(bytesToBits({m[0], m[1], m[2], m[3], m[4]}), 436, 1024, 2000, 3952, 9);
}
/** EN2058: FSK NRZ 100 µs, 15 ones + 15 zeros, AA×5 CA CA, ID, four temperatures (+900, °F × 10), AA, check. */
static Runs en2058Tx(uint32_t id, double t1F, double t2F) {
    std::vector<uint8_t> m = {uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id)};
    for (double t : {t1F, t2F, 112.0, 173.0}) { const int r = int(std::lround(t * 10)) + 900; m.push_back(uint8_t(r >> 8)); m.push_back(uint8_t(r)); }
    m.push_back(0xAA); m.push_back(uint8_t(0x56 + wx::addBytes(m.data(), 11)));
    Bits w(15, 1); w.resize(30, 0);
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xCA, 0xCA}; f.insert(f.end(), m.begin(), m.end());
    for (int k = 0; k < 18; ++k) f.push_back(uint8_t(k));
    const Bits fb = bytesToBits(f); w.insert(w.end(), fb.begin(), fb.end());
    return nrzFsk(w, 100);
}
/** TFA Marbella: FSK NRZ 105 µs, AA 2D D4, serial · flags · temperature 12 (+400) · A · AA · reflected digest. */
static Runs marbellaTx(uint32_t serial, double t) {
    const int raw = int(std::lround(t * 10)) + 400;
    std::vector<uint8_t> m = {uint8_t(serial >> 16), uint8_t(serial >> 8), uint8_t(serial), 0x0A, uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4 | 0xA), 0xAA};
    m.push_back(wx::lfsrDigest8Refl(m.data(), 7, 0x31, 0x31));
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0x2D, 0xD4}; f.insert(f.end(), m.begin(), m.end()); f.push_back(0xAA);
    return nrzFsk(bytesToBits(f), 105);
}
/** Emax W6 T/H sensor (subtype 1, °F): FSK NRZ 90 µs, AA AA CA CA 54, 32 bytes, byte sum. */
static Runs emaxTx(int ch, int id, double tF, int hum) {
    const int raw = int(std::lround(tF * 10)) + 900;
    std::vector<uint8_t> m(32, 0xAA);
    m[1] = uint8_t(0xA0 | ch); m[2] = uint8_t(id >> 4); m[3] = uint8_t((id & 0xF) << 4 | 0x1);
    m[4] = uint8_t(0xA0 | raw >> 8); m[5] = uint8_t((raw & 0xF0) | 0xA); m[6] = uint8_t(0xA0 | (raw & 0xF)); m[7] = uint8_t(hum);
    m[31] = uint8_t(wx::addBytes(m.data(), 31));
    std::vector<uint8_t> f = {0xFF, 0xFF, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xCA, 0xCA, 0x54}; f.insert(f.end(), m.begin(), m.end()); f.insert(f.end(), {0xAA, 0x00});
    return nrzFsk(bytesToBits(f), 90);
}
static Runs eurochronTx(int id, double t, int h) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    Bits w = bytesToBits({uint8_t(id), 0x00, uint8_t(h), uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4)}); w.resize(36);
    return ppmRows(w, 500, 1016, 2024, 8000, 6);
}
static Runs baldrTx(int id, int ch, double t, int h) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    return ppmRows(bytesToBits({uint8_t(id), uint8_t(0x80 | (ch - 1) << 4 | raw >> 8), uint8_t(raw), uint8_t(0xF0 | h >> 4), uint8_t((h & 0xF) << 4), 0, 0, uint8_t(id ^ 0x5A)}),
                   500, 1000, 2000, 4000, 8);
}
static Runs missilTx(int id, double t) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    return ppmRows(bytesToBits({uint8_t(id), 0x00, uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4 | 0x3), uint8_t(0x6F)}), 500, 975, 1950, 4000, 9);
}
/** EFTH-800 as a strong close unit sends it: every mark ~190 µs longer, the period kept. */
static Runs efth800StretchedTx(int id, double t, int h) {
    const int raw = int(std::lround(t * 10)) & 0x3FF;
    std::vector<uint8_t> by = {uint8_t(0x10 | (id >> 8)), uint8_t(id), uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4), uint8_t((h / 10) << 4 | (h % 10))};
    by.push_back(crc8(by.data(), 5, 0x31, 0));
    return pwmRows(bytesToBits(by), 650, 440, 730, 2, 880, 4, 4900);
}
/** Rubicson 48942 pool: PWM at 720 µs, 480 = 1 / 240 = 0, four 730 µs syncs, 41 bits twice. */
static Runs rubicsonPoolTx(int ch, int id, double t) {
    const int raw = int(std::lround(t * 10)) + 1024;
    std::vector<uint8_t> m = {uint8_t((ch - 1) << 4 | id >> 6), uint8_t((id & 0x3F) << 2 | 2), uint8_t(raw >> 4), uint8_t((raw & 0xF) << 4)};
    m.push_back(crc8(m.data(), 4, 0x31, 0));
    Bits w = bytesToBits(m); w.push_back(0);
    return pwmRows(w, 480, 240, 720, 2, 730, 4, 4900);
}
/** Ecowitt WN34 / WN38 and WH52: the Fine Offset FSK line (58.5 µs, AA… 2D D4), CRC-8 + sum. */
static Runs wn38Tx(uint32_t id, double t) {
    const int raw = int(std::lround(t * 10)) & 0xFFF;
    std::vector<uint8_t> by = {0x38, uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t(0x40 | raw >> 8), uint8_t(raw), 0x41};
    by.push_back(crc8(by.data(), 7, 0x31, 0)); by.push_back(uint8_t(wx::addBytes(by.data(), 8)));
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0x2D, 0xD4}; f.insert(f.end(), by.begin(), by.end()); f.push_back(0x20);
    return nrzFsk(bytesToBits(f), 58.5);
}
static Runs wh52Tx(uint32_t id, double t, int moist) {
    const int raw = int(std::lround((t + 40) * 10));
    std::vector<uint8_t> by(24, 0x11);
    by[0] = 0xA2; by[1] = uint8_t(id >> 16); by[2] = uint8_t(id >> 8); by[3] = uint8_t(id); by[4] = uint8_t(raw >> 8); by[5] = uint8_t(raw);
    by[6] = uint8_t(moist); by[8] = 0x00; by[9] = 0x0A; by[10] = 0xB0; by[20] = 79;
    by[22] = crc8(by.data(), 22, 0x31, 0); by[23] = uint8_t(wx::addBytes(by.data(), 23));
    std::vector<uint8_t> f = {0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0x2D, 0xD4}; f.insert(f.end(), by.begin(), by.end()); f.push_back(0x55);
    return nrzFsk(bytesToBits(f), 58.5);
}
/** Bresser 3CH V0: OOK PPM 475 µs marks, 990 / 1980 µs, 52 bits × 8 ~4 ms apart. */
static Runs bresser3chV0Tx(int id, int ch, double t, int h) {
    const int raw = int(std::lround(t * 10)) & 0xFFF, fl = (ch & 1) << 3 | (ch >> 1) << 2;
    Bits w = bytesToBits({uint8_t(id), uint8_t(fl << 4 | raw >> 8), uint8_t(raw), uint8_t(0xF0 | h >> 4), uint8_t((h & 0xF) << 4), 0, 0}); w.resize(52);
    return ppmRows(w, 475, 990, 1980, 3975, 8);
}

static const Reading* findModel(const std::vector<Reading>& v, const std::string& modelPart) {
    for (const auto& r : v) if (r.model.find(modelPart) != std::string::npos) return &r;
    return nullptr;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
/** ★ --write-clip <out.u8> <radio centre Hz> <rate>: a few seconds of rtl_tcp u8 IQ holding an Oregon THGR810, a WH1080,
 *  a TPMS (twice, so it confirms) and a fixed-code remote at known 433 MHz frequencies — the replay for
 *  scripts/test-server-ism.mjs (fake-rtl-tcp.mjs --ism). */
static int writeClip(const char* out, double centre, double rate) {
    std::vector<Sig> s;
    Sig a{oregonV3(withChecksum(oregonNibbles("F824" "2" "6B" "0" "481" "0" "26" "0"), 17))}; a.offHz = 433.92e6 - centre; a.startS = 0.3; s.push_back(a);
    Sig b{wh1080("a1820d5a0306004e08d3")}; b.offHz = 433.85e6 - centre; b.startS = 0.9; s.push_back(b);
    Sig c{schraderGG4Tx(0x1223344, 88, 18)}; c.offHz = 433.95e6 - centre; c.startS = 1.5; s.push_back(c);
    Sig c2 = c; c2.startS = 2.1; s.push_back(c2);
    Sig d{fixedCodeTx(0xA5C3E8)}; d.offHz = 434.00e6 - centre; d.startS = 2.6; s.push_back(d);
    const auto x = synth(s, rate, 3.4, 0.02, 77);
    FILE* f = std::fopen(out, "wb");
    if (!f) return 1;
    std::vector<uint8_t> u(x.size() * 2);
    for (size_t i = 0; i < x.size(); ++i) {
        u[2 * i]     = uint8_t(std::max(0.0f, std::min(255.0f, std::round(x[i].real() * 127.5f + 127.5f))));
        u[2 * i + 1] = uint8_t(std::max(0.0f, std::min(255.0f, std::round(x[i].imag() * 127.5f + 127.5f))));
    }
    std::fwrite(u.data(), 1, u.size(), f);
    std::fclose(f);
    printf("wrote %zu samples (%.1f s) centred on %.3f MHz\n", x.size(), x.size() / rate, centre / 1e6);
    return 0;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  ★ V12 2026-11-11: THE HOME FAMILIES (vibe_ism_meters.h, vibe_ism_security.h, vibe_ism_remotes.h) — each ENCODED FROM
//  ITS FRAME FACTS (as cited above each decoder), modulated into noisy IQ, through the real front end and the decoders.
//  The encoders build bits from the facts; they share no code path with the decoders but the CRC routines.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
static std::string factOf(const Reading& r, const char* k) { for (const auto& kv : r.facts) if (kv.first == k) return kv.second; return ""; }
static Bits hb(uint64_t v, int n) { Bits o; for (int i = n - 1; i >= 0; --i) o.push_back((v >> i) & 1); return o; }
static void append(Bits& a, const Bits& b) { a.insert(a.end(), b.begin(), b.end()); }
static Bits manch01(const Bits& d) { Bits o; for (uint8_t x : d) { o.push_back(x ? 0 : 1); o.push_back(x ? 1 : 0); } return o; }   // 01 = 1
struct HomeCase { const char* name; Sig s; const char* model; const char* fact; const char* want; bool secret; };
static void homeRun(std::vector<HomeCase>& cs, double rate = 2.4e6) {
    for (auto& c : cs) {
        if (c.s.offHz == 0) c.s.offHz = 120e3;
        std::vector<Burst> bs;
        const auto got = runFront(synth({c.s}, rate, 1.2, 0.02, 7), rate, &bs);
        const Reading* r = findModel(got, c.model);
        if (!r && std::getenv("ISM_HOME_DIAG"))
            for (const auto& b : bs) { printf("     burst %.3f s %+.0f Hz dev %.0f ook %zu fsk %zu:", b.tSec, b.offHz + b.carrierHz, b.fskDevHz, b.ook.size(), b.fsk.size());
                                       for (size_t i = 0; i < b.fsk.size() && i < 80; ++i) printf(" %d", b.fsk[i]); printf("\n");
                                       if (const char* us = std::getenv("ISM_HOME_DIAG_US")) for (const Bits& row : kit::nrzRowsAny(b, std::atof(us), 160, 16)) { printf("      "); for (auto x : row) printf("%d", x); printf("\n"); } }
        CHECK(r != nullptr, "%s: not decoded (%zu readings%s%s)", c.name, got.size(), got.empty() ? "" : ", first: ", got.empty() ? "" : got[0].model.c_str());
        if (!r) continue;
        if (c.fact) CHECK(factOf(*r, c.fact) == c.want, "%s: %s = %s, want %s", c.name, c.fact, factOf(*r, c.fact).c_str(), c.want);
        CHECK(r->secret == c.secret && (!c.secret || r->pubId.empty()), "%s: secret %d, pubId '%s'", c.name, r->secret, r->pubId.c_str());
        printf("   %-26s → %s\n", c.name, readable(*r, 1).c_str());
    }
}
/** NRZ chips → runs with the edges at their true times (Tx rounds each chip to a whole µs: 57 chips of 20.3 µs would
 *  come out a chip short). */
static Runs fskNrz(const Bits& chips, double us) {
    Runs r; long prev = 0;
    for (size_t i = 0; i < chips.size(); ++i) {
        if (i + 1 < chips.size() && chips[i + 1] == chips[i]) continue;
        const long edge = std::lround(double(i + 1) * us);
        const int d = int(edge - prev); prev = edge;
        r.push_back(chips[i] ? d : -d);
    }
    return r;
}
static void testHome() {
    printf(" home families (meters, alarm sensors, remotes)\n");
    std::vector<HomeCase> cs;
    // Watchman Sonic: 1 ms chips, 111000, 64 Manchester bits (01 = 1), the last chip twice more
    {
        std::vector<uint8_t> by = {0x28, 0xC7, 0x4E, 0x0F, 0x80, uint8_t(17 << 2 | 0), 92};
        by.push_back(kit::crc8r(by.data(), 7, 0x31, 0));
        Bits c = hb(0x55, 8); append(c, hb(0x38, 6)); append(c, manch01(bytesToBits(by)));
        const uint8_t last = by[7] & 1; c.push_back(last); c.push_back(last); append(c, hb(last ? 0 : 0xFF, 8));
        Sig s{fskNrz(c, 1000)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({"oil: Watchman Sonic", s, "Watchman Sonic", "depth_cm", "92", false});
    }
    // Apollo Smart: 500 µs chips, …5558, 64 Manchester bits, CRC-8 reflected over all 8 = 0
    {
        std::vector<uint8_t> by = {0x12, 0x5D, 0x82, 0xAB, 0x46, 0xB0, 48};
        by.push_back(kit::crc8r(by.data(), 7, 0x31, 0));
        Bits c = hb(0x5555, 16); append(c, hb(0x5558, 16)); append(c, manch01(bytesToBits(by))); append(c, hb(0xF0, 8));
        Sig s{fskNrz(c, 500)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({"oil: Apollo Smart", s, "Apollo Ultrasonic Smart", "depth_cm", "48", false});
    }
    // Apollo Standard: 500 µs chips, 0x555D (last two chips = the first pair), 32 Manchester bits, ends in a violation
    {
        std::vector<uint8_t> by = {0x60, 0xFB, 0x00, 135};
        Bits m = manch01(bytesToBits(by));
        Bits c = hb(0x5555, 16); append(c, hb((by[0] & 0x80 ? 0x555D : 0x5562) >> 2, 14)); append(c, m);   // its last 2 chips = the 1st pair
        const uint8_t l = m.back(); for (int i = 0; i < 4; ++i) c.push_back(l); append(c, hb(l ? 0 : 0xFF, 8));
        Tx tx; for (int rep = 0; rep < 2; ++rep) { for (uint8_t x : c) { if (x) tx.mark(500); else tx.space(500); } tx.space(20000); }
        Sig s{tx.r}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({"oil: Apollo Standard", s, "Apollo Ultrasonic / Tekelek", "depth_cm", "135", false});
    }
    // Watchman Sonic Advanced: 500 µs NRZ, AA… 2D D4, length 0E, model 0401, serial, … CRC-16 0x8005 init 0
    {
        std::vector<uint8_t> by = {0x0E, 0x04, 0x01, 0x00, 0x25, 0x9E, 0x98, 0x4F + 0x10, 0xAA, 0x60, 0x28, 0x01, 0x05, 0x03, 0x00};
        const uint16_t c16 = crc16(by.data(), 15, 0x8005, 0); by.push_back(uint8_t(c16 >> 8)); by.push_back(uint8_t(c16));
        Bits c = hb(0xAAAAAAAAAAull, 40); append(c, hb(0x2DD4, 16)); append(c, bytesToBits(by)); append(c, hb(0, 8));
        Sig s{fskNrz(c, 500)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({"oil: Watchman Advanced", s, "Watchman Sonic Advanced", "depth_cm", "40", false});
    }
    // emonTx: JeeLib RF12 — AA AA AA 2D, group D2, header (node 8), length 26, 13 LE words, CRC-16/IBM LE, AA
    {
        std::vector<uint8_t> by = {0xD2, 0x08, 26};
        const int w[13] = {7, 0, 0, 0, 23665, 3000, 3000, 3000, 3000, 3000, 3000, 1, 0};
        for (int v : w) { by.push_back(uint8_t(v)); by.push_back(uint8_t(v >> 8)); }
        const uint16_t c16 = kit::crc16r(by.data(), by.size(), 0xA001, 0xFFFF); by.push_back(uint8_t(c16)); by.push_back(uint8_t(c16 >> 8));
        Bits c = hb(0xAAAAAA, 24); append(c, hb(0x2D, 8)); append(c, bytesToBits(by)); append(c, hb(0xAA, 8));
        Sig s{fskNrz(c, 2e6 / (49230 + 49261))}; s.fsk = true; s.devHz = 45e3;
        cs.push_back({"emonTx", s, "emonTx", "ct1", "7", false});
    }
    // Efergy e2 classic: FSK PWM, 500 µs sync, 64 µs mark = 1, 136 µs = 0, 200 µs a bit; bytes sum check
    {
        std::vector<uint8_t> by = {0x00, 0x34, 0xEA, 0x40, 0x09, 0xEB, 0x03};
        by.push_back(uint8_t(kit::sumBytes(by.data(), 7)));
        Tx tx; for (int i = 0; i < 16; ++i) { tx.mark(64); tx.space(60); }
        tx.space(1000); tx.mark(500); tx.space(150);
        for (uint8_t x : bytesToBits(by)) { tx.mark(x ? 64 : 136); tx.space(x ? 136 : 64); }
        tx.space(2000);
        Sig s{tx.r}; s.fsk = true; s.devHz = 40e3;
        cs.push_back({"Efergy e2 classic", s, "e2 classic", "id", "59956", false});
    }
    // Current Cost EnviR: 55 55 55 55 2D D4, Manchester 10 = 1; a counter packet (gas, 4321 pulses)
    {
        Bits c = hb(0x55555555ull, 32); append(c, hb(0x2DD4, 16));
        for (uint8_t x : bytesToBits(hexBytes("404D0003000010E1"))) { c.push_back(x); c.push_back(!x); }
        append(c, hb(0x55, 8));
        Sig s{fskNrz(c, 1e6 / 3918.0)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({"Current Cost counter", s, "EnviR impulse counter", "power0", "4321", false});
    }
    // Interlogix contact: PPM, ~120 µs marks, 122 µs gap = 0, 244 µs = 1; 12 zeros + a 1, then LSB-first fields
    {
        Bits d;
        auto lsb = [&](uint32_t v, int n) { for (int i = 0; i < n; ++i) d.push_back((v >> i) & 1); };
        lsb(0x7106D, 20); lsb(0xA, 4);                    // sensor ID, then device type A (contact), each LSB first
        lsb(0, 3); d.push_back(0); d.push_back(1); d.push_back(1); lsb(0, 9);   // trigger 0, battery OK, F1 latch + level set, the rest clear
        // patent bit 55 = even parity over the odd bits 15–55 (the start bit 15 is a 1), bit 56 = odd parity over 16–56
        int odd = 1, even = 0; for (size_t i = 0; i < 39; ++i) (i & 1 ? odd : even) ^= d[i];
        d.push_back(uint8_t(odd ^ 0)); d.push_back(uint8_t(even ^ 1));   // index 39 makes the odd set even with the start bit; 40 makes the even set odd
        d.push_back(0);                                   // bit 57, programmable
        int ones = 1; for (size_t i = 0; i < 39; ++i) ones += d[i];
        d.push_back(0); d.push_back(1); for (int i = 0; i < 3; ++i) d.push_back((ones >> i) & 1); d.push_back(0);   // 58 … 63
        Bits all = hb(0x0001, 12 + 1); append(all, d);
        Tx tx; tx.mark(976);
        for (uint8_t x : all) { tx.space(x ? 244 : 122); tx.mark(122); }
        tx.space(20000);
        cs.push_back({"Interlogix contact", Sig{tx.r}, "contact", "device", "\"contact\"", true});
    }
    // Honeywell 5800: OOK Manchester 136 µs chips, raw preamble 55 55 56, then 01 = 1 pairs: ch 8 · id · event · CRC-16 0x8005
    {
        std::vector<uint8_t> by = {0x8A, 0xA9, 0x9B, 0x80};
        const uint16_t c16 = crc16(by.data(), 4, 0x8005, 0); by.push_back(uint8_t(c16 >> 8)); by.push_back(uint8_t(c16));
        Bits c = hb(0x5555, 16); append(c, hb(0x555556, 24)); append(c, manch01(bytesToBits(by))); append(c, hb(0, 4));
        Tx tx; for (int rep = 0; rep < 3; ++rep) { for (uint8_t x : c) { if (x) tx.mark(136); else tx.space(136); } tx.space(8000); }
        cs.push_back({"Honeywell 5800 contact", Sig{tx.r}, "5800 series", "open", "1", true});
    }
    // DSC: RZ, 500 µs bits, a 250 µs pulse in a 1's second half; 4 sync 1s, a 1 before every 8 further bits; CRC
    {
        uint8_t by[5] = {0x81, 0x24, 0xBD, 0xC8, 0};
        for (int c = 0; c < 256; ++c) { by[4] = uint8_t(c); if (kit::crc8r(by, 5, 0xF5, 0x3D) == 0) break; }
        Bits d = hb(0xF, 4);
        for (int k = 0; k < 4; ++k) { append(d, hb(by[k], 8)); d.push_back(1); }
        append(d, hb(by[4], 8));                 // the 1 before the CRC, then the CRC: 48 bits
        const Bits& frame = d;
        Tx tx; tx.mark(2500);
        for (uint8_t x : frame) { if (x) { tx.space(250); tx.mark(250); } else tx.space(500); }
        tx.space(20000);
        cs.push_back({"DSC contact", Sig{tx.r}, "sensor", "status", "129", true});
    }
    // Generic 433.3 MHz motion: 8 copies of a 20-bit code, alternating 888/1332 and 1332/1784 µs marks, 920/472 µs gaps
    {
        const uint32_t code = 0x800A2;
        Tx tx; tx.mark(9000);
        for (int p = 0; p < 8; ++p) {
            const double m1 = p & 1 ? 1332 : 888, m0 = p & 1 ? 1784 : 1332;
            tx.space(p ? 1672 : 1672);
            for (int i = 19; i >= 0; --i) { const bool one = (code >> i) & 1; if (i != 19) tx.space(one ? 920 : 472); tx.mark(one ? m1 : m0); }
        }
        tx.space(5000);
        cs.push_back({"Generic motion sensor", Sig{tx.r}, "motion sensor", nullptr, nullptr, true});
    }
    // LightwaveRF: 250 µs pulses; the line 1 + 10 × (1 + symbol) as short (1) / long (1 then 0) gaps; 6 repeats
    {
        static const uint8_t symb[16] = {0xF6, 0xEE, 0xED, 0xEB, 0xDE, 0xDD, 0xDB, 0xBE, 0xBD, 0xBB, 0xB7, 0x7E, 0x7D, 0x7B, 0x77, 0x6F};
        const int nib[10] = {0, 0, 2, 1, 0xF, 0x2, 0xF, 0x3, 0xD, 0x5};   // param 00, sub-unit 2, on, ID F2F3D5
        Bits line; line.push_back(1);
        for (int k = 0; k < 10; ++k) { line.push_back(1); append(line, hb(symb[nib[k]], 8)); }
        line.push_back(1);
        Tx tx;
        for (int rep = 0; rep < 6; ++rep) {
            for (size_t i = 0; i < line.size(); ) {          // each 1 is a pulse; a 0 after it lengthens its gap
                if (!line[i]) { ++i; continue; }
                tx.mark(250);
                const bool z = i + 1 < line.size() && !line[i + 1];
                if (i + 1 < line.size()) tx.space(z ? 1250 : 250);
                i += z ? 2 : 1;
            }
            tx.space(10000);
        }
        cs.push_back({"LightwaveRF switch", Sig{tx.r}, "switch", "subunit", "2", true});
    }
    // Nexa / KlikAanKlikUit self-learning: T 270 µs; sync gap 10T; each data bit as two PPM bits (1 → 1 0, 0 → 0 1)
    {
        Bits d = hb(0x129ACDE, 26); d.push_back(0); d.push_back(1); append(d, hb(0x3, 4));   // group 0, on, unit bits
        Tx tx;
        for (int rep = 0; rep < 6; ++rep) {
            tx.mark(270); tx.space(2650);
            for (uint8_t x : d) { tx.mark(270); tx.space(x ? 1300 : 270); tx.mark(270); tx.space(x ? 270 : 1300); }
            tx.mark(270); tx.space(10000);
        }
        cs.push_back({"Nexa self-learning", Sig{tx.r}, "self-learning", "state", "\"ON\"", true});
    }
    // X10 RF: 9 ms + 4.5 ms sync, 562 µs marks, a long gap reads 1 here; house B (0111), unit 1, on; 5 copies
    {
        const uint8_t b0 = 0x70, b2 = 0x00;
        std::vector<uint8_t> by = {b0, uint8_t(~b0), b2, uint8_t(~b2)};
        Tx tx;
        for (int rep = 0; rep < 5; ++rep) { tx.mark(9000); tx.space(4500); for (uint8_t x : bytesToBits(by)) { tx.mark(562); tx.space(x ? 1687 : 562); } tx.mark(562); tx.space(40000); }
        cs.push_back({"X10 remote", Sig{tx.r}, "remote", "channel", "\"B\"", true});
    }
    // GE Color Effects: 52 µs FSK chips; 1100 ×5, FF 00, then 10 = 0 / 1100 = 1: 00 · ID 6 · command 8 · 0; 3 repeats
    {
        Bits d = hb(0, 2); append(d, hb(63, 6)); append(d, hb(0x5A, 8)); d.push_back(0);
        Bits c;
        for (int rep = 0; rep < 3; ++rep) {
            for (int i = 0; i < 5; ++i) append(c, hb(0xC, 4));
            append(c, hb(0xFF00, 16));
            for (uint8_t x : d) append(c, x ? hb(0xC, 4) : hb(0x2, 2));
            append(c, hb(0, 20));
        }
        Sig s{fskNrz(c, 52)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({"GE Color Effects remote", s, "Color Effects", "command", "\"change\"", true});
    }
    // ERT SCM: OOK Manchester, 30.5 µs chips; preamble 0x1F2A60 (21 bits), the rest, BCH 0x6F63 over bytes 2–11
    {
        std::vector<uint8_t> by = {0xF9, 0x53, 0x02 | 0x01, uint8_t(12 << 2), 0x08, 0x95, 0x18, 0x41, 0x0C, 0x0C, 0, 0};
        by[2] = (by[2] & ~0x07) | 0x02;   // ID's high bits, 0b01 → 1 << 24 here
        for (uint32_t c = 0; c < 65536; ++c) { by[10] = uint8_t(c >> 8); by[11] = uint8_t(c); if (crc16(by.data() + 2, 10, 0x6F63, 0) == 0) break; }
        Bits d = bytesToBits(by);
        Bits c; for (uint8_t x : d) { c.push_back(x ? 1 : 0); c.push_back(x ? 0 : 1); }   // 10 = 1
        Tx tx; for (uint8_t x : c) { if (x) tx.mark(30.52); else tx.space(30.52); }
        Sig s{fskNrz(c, 30.52)}; s.runs.erase(s.runs.begin(), s.runs.begin() + (s.runs[0] < 0 ? 1 : 0));
        cs.push_back({"ERT SCM meter", s, "SCM", "type", "12", false});
    }
    // Somfy RTS: 604 µs symbols; sync 4×(2416 on, 2416 off)…, a 4.8 ms soft sync, 604 off, 56 Manchester bits (01 = 1)
    {
        uint8_t pl[7] = {0xA7, 0x40, 0x00, 0x09, 0xAB, 0xC4, 0x37};   // seed, Down (4) + checksum nibble, counter 9, address
        uint8_t x = 0; for (int i = 0; i < 7; ++i) x ^= pl[i];
        pl[1] |= uint8_t((x & 0xF) ^ (x >> 4));
        uint8_t sc[7]; sc[0] = pl[0]; for (int i = 1; i < 7; ++i) sc[i] = uint8_t(pl[i] ^ sc[i - 1]);
        Tx tx;
        for (int rep = 0; rep < 3; ++rep) {
            for (int k = 0; k < (rep ? 7 : 2); ++k) { tx.mark(2416); tx.space(2416); }
            tx.mark(4832); tx.space(604);
            for (int i = 0; i < 56; ++i) { const bool one = (sc[i / 8] >> (7 - i % 8)) & 1; if (one) { tx.space(604); tx.mark(604); } else { tx.mark(604); tx.space(604); } }
            tx.space(30400);
        }
        cs.push_back({"Somfy RTS remote", Sig{tx.r}, "RTS remote", "control", "\"Down (4)\"", true});
    }
    // Clemsa: PWM 385 / 2695 µs marks, inverted (a long mark is a 1), 18 bits, 4 copies 10 ms apart
    {
        const uint32_t w = 0x0CE2C | 0x1;
        Tx tx;
        for (int rep = 0; rep < 4; ++rep) { for (int i = 17; i >= 0; --i) { const bool one = (w >> i) & 1; tx.mark(one ? 2695 : 385); tx.space(one ? 385 : 2695); } tx.space(10000); }
        cs.push_back({"Clemsa gate remote", Sig{tx.r}, "gate remote", "button", "1", true});
    }
    // Continental KR5V2X: FSK Manchester 100 µs halves (01 = 1), …f0f06, ID · · button · · sequence · code · XOR = 0
    {
        std::vector<uint8_t> by = {0x2A, 0x79, 0x17, 0x80, 0x00, 0x30, 0x00, 0xD4, 0x85, 0xB9, 0x00, 0x57, 0xD2, 0};
        by[13] = kit::xorBytes(by.data(), 13);
        Bits d = hb(0xFFFFF0F06ull, 36); append(d, bytesToBits(by)); append(d, hb(0, 4));
        Sig s{fskNrz(manch01(d), 100)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({"Continental car key", s, "Key fob", "button", "3", true});
    }
    // Chrysler: PWM TE 350 µs (a short mark = 1, then the whole word inverted), two packets 49 + 48 bits, bytes reflected
    {
        uint8_t by[6] = {0x40, 0xE8, 0xCA, 0x2E, 0x40, 0};
        by[5] = uint8_t(kit::sumBytes(by, 5));
        Bits w; for (uint8_t v : by) { const uint8_t r = kit::rev8(v); for (int i = 7; i >= 0; --i) w.push_back(!((r >> i) & 1)); }
        Tx tx;
        for (int p = 0; p < 2; ++p) {
            Bits pk = w; if (p == 0) pk.push_back(1);
            for (uint8_t x : pk) { tx.mark(x ? 350 : 700); tx.space(x ? 700 : 350); }
            tx.space(12000);
        }
        cs.push_back({"Chrysler car key", Sig{tx.r}, "Key fob", "button_code", "4", true});
    }
    // RadioHead ASK: 500 µs NRZ; 0101… then 0xB38 LSB first, bytes as two 4-to-6 symbols LSB first, CRC-16 (~CCITT LSB)
    {
        static const uint8_t k6[16] = {0x0D, 0x0E, 0x13, 0x15, 0x16, 0x19, 0x1A, 0x1C, 0x23, 0x25, 0x26, 0x29, 0x2A, 0x2C, 0x32, 0x34};
        std::vector<uint8_t> p = {12, 0xFF, 0x07, 0x00, 0x00, 'h', 'e', 'l', 'l', 'o'};
        const uint16_t c = uint16_t(~kit::crc16r(p.data(), p.size(), 0x8408, 0xFFFF)); p.push_back(uint8_t(c)); p.push_back(uint8_t(c >> 8));
        Bits d = hb(0x555555, 24); append(d, hb(0x5551CD, 24));
        for (uint8_t v : p) for (int half = 0; half < 2; ++half) { const uint8_t sym = k6[half ? (v & 0xF) : (v >> 4)]; for (int i = 0; i < 6; ++i) d.push_back((sym >> i) & 1); }
        append(d, hb(0, 8));
        Tx tx; for (uint8_t x : d) { if (x) tx.mark(500); else tx.space(500); }
        cs.push_back({"RadioHead ASK packet", Sig{tx.r}, "ASK packet", "sender", "7", false});
    }
    // X10 security: X10 RF line, 41 bits: ID · its top nibble · low nibble XOR · code · ¬code · ID 2 · even parity
    {
        const uint8_t id = 0x5A, code = 0x0C;   // motion
        std::vector<uint8_t> by = {id, uint8_t(id ^ 0x0F), code, uint8_t(~code), 0x3C};
        Bits w = bytesToBits(by); int par = 0; for (uint8_t x : w) par ^= x; w.push_back(uint8_t(par));
        Tx tx; for (int rep = 0; rep < 3; ++rep) { tx.mark(9000); tx.space(4500); for (uint8_t x : w) { tx.mark(562); tx.space(x ? 1687 : 562); } tx.mark(562); tx.space(20000); }
        cs.push_back({"X10 motion sensor", Sig{tx.r}, "security sensor", "status", "\"0c\"", true});
    }
    homeRun(cs);
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  ★ V12 2026-11-12: THE SECOND HOME PASS (vibe_ism_meters2.h, vibe_ism_homeauto.h) — each family ENCODED FROM ITS FRAME
//  FACTS (as cited above each decoder), through the real front end at the band it transmits in (bandPlausible holds).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
struct Home2Case { const char* name; Sig s; double centreHz; const char* model; const char* fact; const char* want; bool secret; };
static void home2Run(std::vector<Home2Case>& cs, double rate = 2.4e6) {
    for (auto& c : cs) {
        if (c.s.offHz == 0) c.s.offHz = 120e3;
        std::vector<Burst> bs;
        const auto got = runFront(synth({c.s}, rate, 1.2, 0.02, 7), rate, &bs, 0, c.centreHz);
        const Reading* r = findModel(got, c.model);
        CHECK(r != nullptr, "%s: not decoded (%zu readings%s%s, %zu bursts)", c.name, got.size(), got.empty() ? "" : ", first: ",
              got.empty() ? "" : got[0].model.c_str(), bs.size());
        if (!r) continue;
        if (c.fact) CHECK(factOf(*r, c.fact) == c.want, "%s: %s = %s, want %s", c.name, c.fact, factOf(*r, c.fact).c_str(), c.want);
        CHECK(r->secret == c.secret && (!c.secret || r->pubId.empty()), "%s: secret %d, pubId '%s'", c.name, r->secret, r->pubId.c_str());
        printf("   %-26s → %s\n", c.name, readable(*r, 1).c_str());
    }
}
/** Oregon v3-rate OOK Manchester (bit 1 = on then off) of a preamble of ones and the nibbles LSB first — NO sync nibble
 *  (the OWL CM180 / CM130 send none). */
static Runs owlTx(const std::vector<int>& nb) {
    Bits b(24, 1);
    for (int n : nb) for (int i = 0; i < 4; ++i) b.push_back((n >> i) & 1);
    for (int i = 0; i < 8; ++i) b.push_back(0);
    Tx tx; manchesterTx(tx, b, 488.28, 138); return tx.r;
}
static void testHome2() {
    printf(" home families, second pass (meters, home automation)\n");
    std::vector<Home2Case> cs;
    // IKEA Sparsnäs: 868 FSK NRZ 26 µs, AA AA AA AA D2 01, 20 bytes, bytes 5–17 XOR a key from (ID − 0x5D38E8CB), CRC-16 0x8005
    {
        const uint32_t id = 617633, k = id - 0x5D38E8CBu;
        const uint8_t key[5] = {uint8_t(k >> 24), uint8_t(k), uint8_t(k >> 8), 0x47, uint8_t(k >> 16)};
        const uint8_t plain[13] = {uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0x05, 0x5F, 0x04, 0x86,
                                   0x00, 0x36, 0x97, 0xDC, 100};
        std::vector<uint8_t> by = {0x11, uint8_t(id), 0x07, 0x07, 0x0E};
        for (int i = 0; i < 13; ++i) by.push_back(plain[i] ^ key[i % 5]);
        const uint16_t c16 = crc16(by.data(), 18, 0x8005, 0xFFFF); by.push_back(uint8_t(c16 >> 8)); by.push_back(uint8_t(c16));
        Bits c = hb(0xAAAAAAAAull, 32); append(c, hb(0xD201, 16)); append(c, bytesToBits(by)); append(c, hb(0xAA, 8));
        Sig s{fskNrz(c, 26.04)}; s.fsk = true; s.devHz = 20e3;
        cs.push_back({"IKEA Sparsnäs", s, 868.0e6, "Sparsn", "effect", "1158", false});
    }
    // OWL CM180: no sync; nibbles 2 6 · sequence 0 · ID 3 nibbles · battery · power 3 nibbles · lifetime 12 · Oregon sum
    {
        std::vector<int> nb = {2, 6, 0, 8, 3, 3, 0, 0x7, 0x7, 0x1};   // ID 0x3380, power (0x0177 << 4) = 6000 × 1.00625
        const uint64_t ws = 560822400ull;                           // 155.784 kWh in watt-seconds
        for (int i = 0; i < 12; ++i) nb.push_back(int((ws >> (4 * i)) & 0xF));
        nb.push_back(0);
        int sum = 0; for (size_t i = 1; i < nb.size(); ++i) sum += nb[i];
        nb.push_back(sum & 0xF); nb.push_back((sum >> 4) & 0xF);
        Sig s{owlTx(nb)};
        cs.push_back({"OWL CM180", s, 433.92e6, "CM180", "id", "13184", false});
    }
    // OWL CM130: no sync; 6 0 first; nibble-swapped bytes: ID byte 2, LE16 power ÷ 16, LE32 lifetime; CRC-8 0x07 over 1–10
    {
        uint8_t m[12] = {0x06, 0x00, 133, 45, 0, 0, 0x00, 0x06, 0, 0, 0, 0};   // 45 × 16 = 720 W; 0x600 / 8192 kWh
        uint8_t by[12];
        for (int k = 0; k < 12; ++k) by[k] = uint8_t(m[k] << 4 | m[k] >> 4);
        const uint8_t c8 = crc8(by + 1, 10, 0x07, 0); by[11] = uint8_t(c8 << 4 | c8 >> 4);
        std::vector<int> nb; for (int k = 0; k < 12; ++k) { nb.push_back(by[k] >> 4); nb.push_back(by[k] & 0xF); }
        Sig s{owlTx(nb)};
        cs.push_back({"OWL CM130", s, 433.92e6, "CM130", "id", "133", false});
    }
    // Voltcraft EC3k: 41 bytes (CRC-16 0x8408 reflected, init FFFF, complemented, LE) → HDLC (7E, stuffing, LSB first)
    //   → scrambled x^17 + x^12 + 1 → NRZI (no change = 1), FSK 50 µs
    {
        uint8_t pk[41] = {0};
        auto putNib = [&](int at, int n, uint64_t v) { for (int i = n - 1; i >= 0; --i, v >>= 4) { const int k = at + i; pk[k / 2] |= uint8_t((v & 0xF) << ((k & 1) ? 0 : 4)); } };
        putNib(1, 4, 0x5623); putNib(5, 4, 0x1234); putNib(13, 4, 0x0F00); putNib(24, 7, 66751200); putNib(31, 4, 655); putNib(35, 4, 4921);
        putNib(59, 3, 0x11); putNib(71, 3, 0x07); putNib(74, 2, 1); putNib(76, 1, 8);
        const uint16_t c = uint16_t(~kit::crc16r(pk, 39, 0x8408, 0xFFFF)); pk[39] = uint8_t(c); pk[40] = uint8_t(c >> 8);
        Bits h = hb(0x7E7E, 16); int ones = 0;
        for (int i = 0; i < 41; ++i) for (int k = 0; k < 8; ++k) {
            const uint8_t x = (pk[i] >> k) & 1; h.push_back(x);
            if (x) { if (++ones == 5) { h.push_back(0); ones = 0; } } else ones = 0;
        }
        append(h, hb(0x7E7E, 16));
        Bits t(h.size()); for (size_t i = 0; i < h.size(); ++i) t[i] = uint8_t(h[i] ^ (i >= 12 ? t[i - 12] : 0) ^ (i >= 17 ? t[i - 17] : 0));
        Bits raw = hb(0xAAAAAAAA, 32); uint8_t lv = 0;
        for (uint8_t x : t) { if (!x) lv ^= 1; raw.push_back(lv); }
        append(raw, hb(0xAAAA, 16));
        Sig s{fskNrz(raw, 50)}; s.fsk = true; s.devHz = 20e3;
        cs.push_back({"Voltcraft EC3k", s, 868.3e6, "EnergyCount", "peak_watts", "492.100", false});
    }
    // ESIC EMT7110: 868 FSK NRZ 104.4 µs, AA AA 2D D4, 12 bytes summing to 0; the two packets 14 ms apart
    {
        std::vector<uint8_t> by = {0x25, 0x6A, 0x5C, 0x87, 0x40 | 0x03, 0x20, 0x03, 0x41, 203, 0x01, 0x2C};
        by.push_back(uint8_t(-int(kit::sumBytes(by.data(), 11))));
        Bits c = hb(0xAAAAAA, 24); append(c, hb(0x2DD4, 16)); append(c, bytesToBits(by)); append(c, hb(0x00, 4));
        Runs one = fskNrz(c, 104.4), two = one; two.push_back(-14000); two.insert(two.end(), one.begin(), one.end());
        Sig s{two}; s.fsk = true; s.devHz = 40e3;
        cs.push_back({"ESIC EMT7110", s, 868.28e6, "EMT7110", "voltage_V", "229.500", false});
    }
    // ADLM FPRF: a 50 ms wake-up, then 3 frames: 3 ms start mark + 40 PWM bits of 2 ms (500 µs mark = 1, 1500 = 0)
    {
        const uint64_t w = 0x40ull << 33 | 0x62DCull << 17 | uint64_t(7) << 9 | uint64_t(10) << 5;   // ID 62DC, zone 7, comfort
        Tx tx; tx.mark(50000); tx.space(9900);
        for (int rep = 0; rep < 3; ++rep) {
            tx.mark(3000);
            for (int i = 39; i >= 0; --i) { const bool one = (w >> i) & 1; tx.space(one ? 1500 : 500); tx.mark(one ? 500 : 1500); }
            tx.space(5000);
        }
        Sig s{tx.r};
        cs.push_back({"ADLM FPRF heater", s, 433.92e6, "heater programmer", "mode", "\"COMFORT\"", true});
    }
    // Insteon (915): 109.6 µs chips; per byte "11" + Manchester (01 = 1) of a 5-bit index (31, 30 …) and the byte, LSB first
    {
        std::vector<uint8_t> by = {0x45, 0x80, 0x25, 0x13, 0x9B, 0xFF, 0x2A, 0x11, 0x01};
        uint8_t r = 0; for (int i = 0; i < 9; ++i) { r ^= by[size_t(i)]; r ^= uint8_t(((r ^ (r << 1)) & 0x0F) << 4); }
        by.push_back(r);
        Bits c = hb(0xAAAAAAAA, 32);
        for (size_t i = 0; i < by.size(); ++i) {
            c.push_back(1); c.push_back(1);
            Bits d; const int idx = i == 0 ? 31 : int(by.size() - 1 - i);
            for (int k = 0; k < 5; ++k) d.push_back((idx >> k) & 1);
            for (int k = 0; k < 8; ++k) d.push_back((by[i] >> k) & 1);
            append(c, manch01(d));
        }
        append(c, hb(0xAA, 8));
        Sig s{fskNrz(c, 109.6)}; s.fsk = true; s.devHz = 40e3;
        cs.push_back({"Insteon switch", s, 915.0e6, "", "msg_type", "2", true});
    }
    // Danfoss CFR: FSK NRZ 100 µs, AA…, 21 nibbles as 6-bit codes (E 0 2 · ID · count · switch · temp · set · CRC-16 0x1021)
    {
        static const uint8_t code[16] = {0x25, 0x29, 0x32, 0x0E, 0x13, 0x2A, 0x1A, 0x26, 0x34, 0x19, 0x15, 0x31, 0x2C, 0x0B, 0x0D, 0x16};
        uint8_t by[10] = {0x02, 0x11, 0x1E, 0x38, 0xDA, 0x1A, 0xF1, 0x05, 0, 0};   // ID 0x111E, night, 26.852 °C, 5.941 °C
        const uint16_t c = crc16(by, 8, 0x1021, 0); by[8] = uint8_t(c >> 8); by[9] = uint8_t(c);
        Bits w = hb(0xAAAAAAAAAAAAAAAAull, 64); append(w, hb(0xAAAAAAAAAAAAAAAAull, 64));
        append(w, hb(code[0xE], 6));
        for (int k = 0; k < 10; ++k) { append(w, hb(code[by[k] >> 4], 6)); append(w, hb(code[by[k] & 0xF], 6)); }
        append(w, hb(0xAA, 8));
        Sig s{fskNrz(w, 100)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({"Danfoss CFR", s, 433.92e6, "CFR thermostat", "switch", "\"NIGHT\"", false});
    }
    // Watts WFHT-RF: OOK, 6 ms sync mark, 54 PWM bits (600 µs mark = 1, 260 µs = 0), fields LSB first, byte-sum check; twice
    {
        auto lsb = [](uint32_t v, int n) { Bits o; for (int i = 0; i < n; ++i) o.push_back((v >> i) & 1); return o; };
        const int id = 28082, fl = 0, t = 262, sp = 221;
        const int sum = (id & 0xFF) + (id >> 8) + fl + (t & 0xFF) + (t >> 8) + (sp & 0xFF) + (sp >> 8);
        Bits w = hb(0xA5, 8); append(w, lsb(id, 16)); append(w, lsb(fl, 4)); append(w, lsb(t, 9)); append(w, lsb(sp, 9)); append(w, lsb(sum & 0xFF, 8));
        Tx tx;
        for (int rep = 0; rep < 2; ++rep) { tx.mark(6000); for (uint8_t x : w) { tx.space(x ? 230 : 570); tx.mark(x ? 640 : 300); } tx.space(23000); }
        Sig s{tx.r};
        cs.push_back({"Watts WFHT-RF", s, 433.92e6, "WFHT-RF thermostat", "setpoint_C", "22.100", false});
    }
    // Watts WFHT-LCD-RF: OOK Manchester 461 µs chips, 2A AA AA AA D3 91 D3 91, 16 bytes, CRC-8 0xE6 (^BE ^ byte 12), CRC-16 0x8005
    {
        std::vector<uint8_t> by = {0x0D, 0xFF, 0xFF, 0xFE, 0x03, 0x34, 0x9E, 0x48, 0x01, 0x04, 0x00, 0xB0, 0x00};
        by.push_back(uint8_t(crc8(by.data(), 12, 0xE6, 0) ^ 0xBE ^ by[12]));
        const uint16_t c = crc16(by.data(), 14, 0x8005, 0xFFFF); by.push_back(uint8_t(c >> 8)); by.push_back(uint8_t(c));
        Bits w = hb(0x2AAAAAAAull, 32); append(w, hb(0xD391D391ull, 32)); append(w, bytesToBits(by));
        Tx tx; manchesterTx(tx, w, 460.8, 0); tx.space(5000);
        Sig s{tx.r};
        cs.push_back({"Watts WFHT-LCD-RF", s, 433.92e6, "WFHT-LCD-RF", "pairing", "\"true\"", false});
    }
    // Watts Vision: 868 FSK 26 µs, AA D3 91 D3 91, LEN 14, src, C6, dest, records, CRC-16/MODBUS LE, CRC-16 0x8005 BE
    {
        std::vector<uint8_t> by = {0x14, 0xD0, 0x90, 0x4D, 0x89, 0xC6, 0xD0, 0x37, 0x46, 0x55, 0x03, 0x07, 0xDF, 0x00, 0x11, 0x08, 0x00, 0x3B, 0x00};
        const uint16_t m = kit::crc16r(by.data() + 1, by.size() - 1, 0xA001, 0xFFFF); by.push_back(uint8_t(m)); by.push_back(uint8_t(m >> 8));
        const uint16_t c = crc16(by.data(), by.size(), 0x8005, 0xFFFF); by.push_back(uint8_t(c >> 8)); by.push_back(uint8_t(c));
        Bits w = hb(0xAAAAAAAA, 32); append(w, hb(0xD391D391ull, 32)); append(w, bytesToBits(by)); append(w, hb(0xAA, 8));
        Sig s{fskNrz(w, 26.04)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({"Watts Vision", s, 868.3e6, "Vision central", "slot", "7", false});
    }
    // Honeywell evohome: 868 FSK 26 µs; UART bytes (0, 8 LSB first, 1): 55 FF 00, 33 55 53, Manchester message, 35, 55 55
    {
        std::vector<uint8_t> m = {0x14, 0x32, 0x55, 0xC1, 0x00, 0x08, 0x02, 0x00, 0x64};   // relay demand 50 %
        m.push_back(uint8_t(-int(kit::sumBytes(m.data(), m.size()))));
        std::vector<uint8_t> u = {0x55, 0xFF, 0x00, 0x33, 0x55, 0x53};
        Bits mb; for (uint8_t v : m) for (int q = 7; q >= 0; --q) { const uint8_t x = (v >> q) & 1; mb.push_back(x ? 0 : 1); mb.push_back(x); }
        for (size_t k = 0; k < mb.size(); k += 8) u.push_back(uint8_t(bitsAt(mb, k, 8)));
        u.push_back(0x35); u.push_back(0x55); u.push_back(0x55);
        Bits w = hb(0x5555, 16);
        for (uint8_t v : u) { w.push_back(0); for (int q = 0; q < 8; ++q) w.push_back((v >> q) & 1); w.push_back(1); }
        Sig s{fskNrz(w, 26.04)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({"Honeywell evohome", s, 868.3e6, "evohome", "percent", "50.000", false});
    }
    // Funkbus: OOK, 4 ms mark, biphase-mark 48 bits (0 = one 1 ms run, 1 = two 500 µs), fields LSB first, then even parity
    // over bits 0–43 and the check nibble — the clean-room spec's rule (docs/v12/CLEAN-ISM.md): fold bits 0–42 by position
    // mod 4 (x3 ≡ 0, x2 ≡ 1, x1 ≡ 2, x0 ≡ 3) and send x3⊕x1, x3, x2⊕x0, x0
    {
        auto lsb = [](Bits& w, uint32_t v, int n) { for (int i = 0; i < n; ++i) w.push_back((v >> i) & 1); };
        Bits w; lsb(w, 4, 4); lsb(w, 3, 4); lsb(w, 403414, 20); lsb(w, 0, 2); lsb(w, 0, 1); lsb(w, 0, 2); lsb(w, 4, 3); lsb(w, 3, 2); lsb(w, 0, 1);
        lsb(w, 3, 2); lsb(w, 0, 1); lsb(w, 0, 1);
        int par = 0, x[4] = {0, 0, 0, 0};
        for (int i = 0; i < 43; ++i) { par ^= w[size_t(i)]; x[3 - (i & 3)] ^= w[size_t(i)]; }
        w.push_back(uint8_t(par));
        for (int v : {x[3] ^ x[1], x[3], x[2] ^ x[0], x[0]}) w.push_back(uint8_t(v));
        Tx tx;
        for (int rep = 0; rep < 2; ++rep) {
            tx.mark(4000); bool lv = false;
            for (uint8_t bit : w) { if (bit) { if (lv) tx.mark(500); else tx.space(500); lv = !lv; if (lv) tx.mark(500); else tx.space(500); lv = !lv; }
                                    else { if (lv) tx.mark(1000); else tx.space(1000); lv = !lv; } }
            tx.space(20000);
        }
        Sig s{tx.r};
        cs.push_back({"Funkbus remote", s, 433.42e6, "", "action", "3", true});
    }
    // Feron: OOK PWM (750 µs mark = 1, 350 = 0), ID 16 · command · ~command, a 500/500 end, repeated
    {
        Bits w = hb(0xC0DE, 16); append(w, hb(0x86, 8)); append(w, hb(0x79, 8));
        Tx tx; for (int rep = 0; rep < 3; ++rep) { for (uint8_t x : w) { tx.mark(x ? 750 : 350); tx.space(x ? 350 : 750); } tx.space(150); tx.mark(500); tx.space(4500); }
        Sig s{tx.r};
        cs.push_back({"Feron light remote", s, 433.92e6, "LED light", "command", "134", true});
    }
    // Power Smart: OOK Manchester 225 µs (1 = mark then gap), FD · K C D · D K · Y · AA · inverted · W (Y = ~W − 1), ×8
    {
        const int btn = 2, ch = 5, d = 0x5A; const uint8_t y = 0x3C;
        const uint16_t kcdk = uint16_t(((btn >> 1) & 1) << 15 | ch << 9 | d << 1 | (btn & 1));
        std::vector<uint8_t> by = {0xFD, uint8_t(kcdk >> 8), uint8_t(kcdk), y, 0xAA, uint8_t(~(kcdk >> 8)), uint8_t(~kcdk), uint8_t(~(y + 1))};
        Bits w; for (int rep = 0; rep < 8; ++rep) append(w, bytesToBits(by));
        Tx tx; manchesterTx(tx, w, 225, 0); tx.space(3000);
        Sig s{tx.r};
        cs.push_back({"Power Smart blind remote", s, 433.92e6, "blind remote", "channel", "5", true});
    }
    // Martec MPLCD: OOK PWM (320 µs mark = 1, 676 = 0), 22 bits 1000 · ch · dimmer 7 · fan 2 · 0 · nibble-sum check; repeated
    {
        Bits w = hb(0x8, 4); append(w, hb(0xE, 4)); append(w, hb(25, 7)); append(w, hb(2, 2)); w.push_back(0);
        const auto by = kit::packBits(w, 1, 17);
        const int sum = ((by[0] >> 4) + (by[0] & 0xF) + (by[1] >> 4) + (by[1] & 0xF)) & 0xF;
        append(w, hb(uint32_t(sum), 4));
        Tx tx; for (int rep = 0; rep < 3; ++rep) { for (uint8_t x : w) { tx.mark(x ? 320 : 676); tx.space(x ? 750 : 400); } tx.space(9500); }
        Sig s{tx.r};
        cs.push_back({"Martec fan remote", s, 433.92e6, "fan remote", "speed", "\"medium\"", true});
    }
    // RFXMeter: OOK, 9 ms mark, 4.5 ms gap, 48 PPM bits (0.5 ms mark; 0.5 ms gap = 0, 1.5 ms = 1); address, ~address-hi, counter, type+check
    {
        std::vector<uint8_t> by = {0x01, 0xF1, 0xCE, 0xD8, 0x19, 0x00};
        unsigned ns = 0; for (uint8_t x : by) ns += (x >> 4) + (x & 0xF);
        by[5] |= uint8_t((0xF - (ns & 0xF)) & 0xF);
        Tx tx; for (int rep = 0; rep < 3; ++rep) { tx.mark(9000); tx.space(4200); for (uint8_t x : bytesToBits(by)) { tx.mark(540); tx.space(x ? 1590 : 530); } tx.mark(540); tx.space(38000); }
        Sig s{tx.r};
        cs.push_back({"RFXMeter", s, 433.92e6, "RFXMeter", "msg_value", "1691352", false});
    }
    // Revolt NC-5462: OOK, 10 ms sync, 104 PWM bits (320 µs mark = 1, 180 = 0, 160 µs gaps), byte-sum; twice
    {
        std::vector<uint8_t> by = {0x02, 0x21, 233, 0x00, 0x1F, 50, 0x02, 0x8E, 90, 0x77, 0xF9};
        by.push_back(uint8_t(kit::sumBytes(by.data(), 11))); by.push_back(0x00);
        Tx tx; for (int rep = 0; rep < 2; ++rep) { tx.mark(10000); tx.space(280); for (uint8_t x : bytesToBits(by)) { tx.mark(x ? 320 : 180); tx.space(165); } tx.mark(180); tx.space(30000); }
        Sig s{tx.r};
        cs.push_back({"Revolt NC-5462", s, 433.92e6, "NC-5462", "voltage_V", "233", false});
    }
    // FSL scoreboard: FSK 528 µs chips, 38 alternating, then 10 × (111 · 32 Manchester bits 01 = 1 · 0 · 000)
    {
        const uint32_t v = 0x3E2F1200u;   // field 14, blank hundreds, 20
        Bits c; for (int i = 0; i < 38; ++i) c.push_back(uint8_t((i & 1) ? 0 : 1));
        for (int k = 0; k < 10; ++k) { c.push_back(1); c.push_back(1); c.push_back(1); Bits d = hb(v, 32); d.push_back(0); append(c, manch01(d)); append(c, hb(0, 3)); }
        Sig s{fskNrz(c, 528)}; s.fsk = true; s.devHz = 25e3;
        cs.push_back({"FSL scoreboard", s, 433.95e6, "scoreboard", "value", "20", false});
    }
    home2Run(cs);
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  ★ V12 2026-11-12: THE SECOND SECURITY / REMOTES PASS (vibe_ism_security2.h, vibe_ism_fobs.h) — each family ENCODED
//  FROM ITS FRAME FACTS, through the real front end at the band it sends on, then through the Tracker twice: the JSON
//  must name the make and NEVER carry the sender's code / ID / serial (hex upper and lower, decimal).
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
struct SecCase { HomeCase h; double centre; std::vector<std::string> banned; const char* line; };
static std::vector<std::string> spellings(uint64_t v) {
    char a[32], b[32], c[32];
    std::snprintf(a, sizeof a, "%llX", (unsigned long long)v); std::snprintf(b, sizeof b, "%llx", (unsigned long long)v);
    std::snprintf(c, sizeof c, "%llu", (unsigned long long)v);
    return {a, b, c};
}
static void secRun(std::vector<SecCase>& cs, double rate = 2.4e6) {
    for (auto& sc : cs) {
        HomeCase& c = sc.h;
        if (c.s.offHz == 0) c.s.offHz = 120e3;
        FrontEnd fe(rate); fe.setDcGuardHz(15e3);
        std::vector<Reading> got;
        auto on = [&](const Burst& b) { Service::decodeBurst(b, sc.centre, got); };
        const auto x = synth({c.s}, rate, 1.2, 0.02, 7);
        for (size_t i = 0; i < x.size(); i += 16384) fe.feed(x.data() + i, std::min<size_t>(16384, x.size() - i), on);
        fe.flush(on);
        const Reading* r = findModel(got, c.model);
        CHECK(r != nullptr, "%s: not decoded (%zu readings%s%s)", c.name, got.size(), got.empty() ? "" : ", first: ", got.empty() ? "" : got[0].model.c_str());
        if (!r) continue;
        if (c.fact) CHECK(factOf(*r, c.fact) == c.want, "%s: %s = %s, want %s", c.name, c.fact, factOf(*r, c.fact).c_str(), c.want);
        CHECK(r->secret == c.secret && (!c.secret || r->pubId.empty()), "%s: secret %d, pubId '%s'", c.name, r->secret, r->pubId.c_str());
        Tracker tr; tr.accept(*r, 10.0); tr.accept(*r, 11.0);
        const std::string j = tr.json(12.0);
        for (const auto& bnd : sc.banned) CHECK(j.find(bnd) == std::string::npos, "%s: the JSON carries the code (%s)", c.name, bnd.c_str());
        CHECK(j.find("\"id\"") == std::string::npos, "%s: an id field on a secret kind", c.name);
        if (sc.line) CHECK(j.find(sc.line) != std::string::npos, "%s: the line lacks '%s': %s", c.name, sc.line, j.substr(0, 300).c_str());
        printf("   %-26s → %s\n", c.name, readable(*r, 1).c_str());
    }
}
static void dmcTx2(Tx& tx, const Bits& d, double half, bool startLevel) {   // differential Manchester, 1 = no mid change
    bool lv = startLevel;
    for (uint8_t x : d) {
        if (lv) tx.mark(half); else tx.space(half);
        if (!x) lv = !lv;
        if (lv) tx.mark(half); else tx.space(half);
        lv = !lv;
    }
}
static void testSec2() {
    printf(" second security / remotes pass (alarm sensors, smoke, doorbells, car fobs, gates)\n");
    std::vector<SecCase> cs;
    // Vivint door/window: OOK Manchester 135 µs halves, FFFE, type 7A · counter · status · TXID · packed 12-bit CRC 0x8050
    {
        const uint32_t id = 0x0137BEDA;
        std::vector<uint8_t> by = {0x7A, 0x00, 0x42, 0x10, uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), 0x40, 0};
        const uint16_t c = crc16(by.data(), 9, 0x8050, 0) >> 4; by[8] = uint8_t(0x40 | (c >> 8)); by[9] = uint8_t(c);
        Bits d = hb(0xFFFE, 16); append(d, bytesToBits(by));
        Tx tx; for (int rep = 0; rep < 3; ++rep) { manchesterTx(tx, d, 135, 0); tx.space(20000); }
        Sig s{tx.r};
        cs.push_back({{"Vivint door / window", s, "door / window", "event_type", "122", true}, 345e6, spellings(id), "Vivint"});
    }
    // Ford (EU) car key: 250 µs mark, 500/500 pairs, 250 µs mark, 3.5 ms sync, 80 DMC bits at 250 µs halves; resent 100 ms on
    {
        const uint64_t hi = 0x03E001E4E0ull, lo = 0x9052973960ull;
        Bits d = hb(hi, 40); append(d, hb(lo, 40));
        Tx tx;
        for (int rep = 0; rep < 3; ++rep) {
            tx.mark(250); for (int k = 0; k < 4; ++k) { tx.space(500); tx.mark(500); } tx.space(500); tx.mark(250); tx.space(3500);
            dmcTx2(tx, d, 250, true); tx.space(60000);
        }
        cs.push_back({{"Ford car key", Sig{tx.r}, "Key fob", nullptr, nullptr, true}, 433.92e6, {"03E001E4E0", "03e001e4e0", "9052973960"}, "Ford"});
    }
    // GM ABO1502T: OOK PPM, ~230 µs marks, a 270 µs gap = 0, 470 µs = 1; a run of 1s (wake-up), then FF · byte · button
    //   byte (nibbles sum to 0 mod 16) · ID 32 · sequence 24 · rolling 24 · byte sum of bytes 1–13 = 0
    {
        std::vector<uint8_t> by = {0xFF, 0x4B, 0xF1, 0xDB, 0x3B, 0x73, 0xEA, 0x00, 0x00, 0x0C, 0x82, 0x10, 0x31, 0};
        by[13] = uint8_t(0x100 - (kit::sumBytes(by.data() + 1, 12) & 0xFF));
        Bits d(60, 1); append(d, bytesToBits(by));
        Tx tx; for (uint8_t x : d) { tx.mark(230); tx.space(x ? 470 : 270); } tx.mark(230); tx.space(30000);
        cs.push_back({{"GM car key", Sig{tx.r}, "Key fob", "button_code", "1", true}, 315e6, {"DB3B73EA", "db3b73ea", "3678106602"}, "unlock"});
    }
    // Code Alarm FRDPC2002: OOK Manchester 550 µs halves, a bit = its first half, the first half-bit implied (not sent);
    //   60 bits: 19 zero bits · button 4 · rolling 36 · a final bit; resent 90 ms on
    {
        Bits d(19, 0); append(d, hb(0x6, 4)); append(d, hb(0x57E65FD7Cull, 36)); d.push_back(0);
        Bits c; for (uint8_t x : d) { c.push_back(x); c.push_back(!x); }
        c.erase(c.begin());
        Tx tx; for (int rep = 0; rep < 2; ++rep) { tx.space(1000); for (uint8_t x : c) { if (x) tx.mark(550); else tx.space(550); } tx.space(90000); }
        cs.push_back({{"Code Alarm car key", Sig{tx.r}, "Key fob", "button_code", "6", true}, 433.92e6, {"57E65FD7C", "57e65fd7c"}, "lock"});
    }
    // Astrostart 2000: OOK PPM, 125 µs marks, 280 µs gap = 0, 480 µs = 1; button · ¬button · ID 32 · nibble sum 4; ×3
    {
        const uint32_t id = 0x3410DE88;
        std::vector<uint8_t> by = {0x2B, uint8_t(~0x2B), 0x34, 0x10, 0xDE, 0x88, 0};
        int ck = 0; for (int i = 2; i < 6; ++i) ck = (ck + (by[size_t(i)] >> 4) + by[size_t(i)]) & 0xF;
        by[6] = uint8_t(ck << 4);
        Bits d = bytesToBits(by); d.resize(52);
        Tx tx; for (int rep = 0; rep < 3; ++rep) { for (uint8_t x : d) { tx.mark(125); tx.space(x ? 480 : 280); } tx.mark(125); tx.space(300000); }
        cs.push_back({{"Astrostart remote starter", Sig{tx.r}, "Astrostart", "button_code", "43", true}, 372.4e6, spellings(id), "Astroflex"});
    }
    // Compustar 1WG3R: OOK PWM, a 740 µs mark = 1, 1110 µs = 0 (gaps as long as the marks), a 1480 µs mark between words;
    //   ID 16 · 111 · ¬button · button
    {
        Bits d = hb(0x9EB4, 16); append(d, hb(7, 3)); append(d, hb(0xF8, 8)); append(d, hb(0x07, 8));
        Tx tx; for (int rep = 0; rep < 6; ++rep) { for (int k = 0; k < 3; ++k) { tx.mark(1480); tx.space(1480); } for (uint8_t x : d) { tx.mark(x ? 740 : 1110); tx.space(x ? 740 : 1110); } }
        tx.space(20000);
        cs.push_back({{"Compustar car key", Sig{tx.r}, "Key fob", "button_code", "7", true}, 433.92e6, spellings(0x9EB4), "Compustar"});
    }
    // Audiovox PRO-OE3B: OOK PWM, 450 µs mark = 1, 900 µs = 0 (1330 µs a bit); ID 16 · 110b1b1b · 1, all inverted
    {
        Bits d = hb(uint16_t(~0x2EA9), 16); append(d, hb(0x54, 8)); d.push_back(0);
        Tx tx; for (int rep = 0; rep < 4; ++rep) { for (uint8_t x : d) { tx.mark(x ? 450 : 900); tx.space(x ? 880 : 430); } tx.space(15000); }
        cs.push_back({{"Audiovox car key", Sig{tx.r}, "Key fob", "button_str", "\"Lock\"", true}, 303e6, spellings(0x2EA9), "lock"});
    }
    // MIC 6SC2: OOK Manchester 250 µs halves, a bit = its first half, the first half-bit a GAP; 55 54 · rolling 32 ·
    //   button byte (reflected; low nibble) · sequence 16 · a byte · XOR of bytes 2–10 = 0; each frame its own burst
    {
        std::vector<uint8_t> by = {0x55, 0x54, 0x03, 0x37, 0x69, 0x2D, kit::rev8(0x01), 0x46, 0x84, 0x00, 0};
        by[10] = kit::xorBytes(by.data() + 2, 8);
        Bits c; for (uint8_t x : bytesToBits(by)) { c.push_back(x); c.push_back(!x); }
        Tx tx; for (int rep = 0; rep < 3; ++rep) { tx.space(2000); for (uint8_t x : c) { if (x) tx.mark(250); else tx.space(250); } tx.space(120000); }
        cs.push_back({{"MIC 6SC2 car key", Sig{tx.r}, "Key fob", "button_code", "1", true}, 315e6, {"0337692D", "0337692d", "B496ECC0", "b496ecc0"}, "unlock"});
    }
    // Honda (EU) car key: FSK, the tone held 250 µs = 1, 500 µs = 0 (and as long apart); byte 0 FF, byte 38 FF, device
    //   44–45, byte 46 = AC (lock); 390 bits; no check
    {
        std::vector<uint8_t> by(49, 0x5A); by[0] = 0xFF; by[38] = 0xFF; by[44] = 0xDB; by[45] = 0x5A; by[46] = 0xAC;
        Bits d = bytesToBits(by); d.resize(390);
        Tx tx; for (size_t i = 0; i < d.size(); ++i) { const double w = d[i] ? 250 : 500; tx.mark(w); tx.space(w); }
        Sig s{tx.r}; s.fsk = true; s.devHz = 40e3;
        cs.push_back({{"Honda car key", s, "Key fob", "code", "\"lock\"", true}, 433.92e6, {"DB5A", "db5a", "56154"}, "lock"});
    }
    // Security+ 2.0: OOK Manchester 250 µs halves (10 = 0); raw AA AA 95 + 01, then 00/01 (the half) · 00 · order·invert
    //   (0x29: parts in order, none inverted) · 30 bits interleaved p2 p1 p0 from the last; fixed = button 8 · ID 32
    {
        const uint64_t fixed = uint64_t(16) << 32 | 0x74C58200u;
        Tx tx;
        for (int rep = 0; rep < 2; ++rep) {
            for (int h = 0; h < 2; ++h) {
                const uint32_t f20 = uint32_t(h == 0 ? fixed >> 20 : fixed & 0xFFFFF);
                const uint32_t p0 = f20 >> 10, p1 = f20 & 0x3FF, p2 = 0;
                uint32_t x = 0; for (int i = 0; i < 10; ++i) x |= ((p2 >> i) & 1) << (3 * i) | ((p1 >> i) & 1) << (3 * i + 1) | ((p0 >> i) & 1) << (3 * i + 2);
                Bits d = {0, uint8_t(h), 0, 0}; append(d, hb(0x29, 8)); append(d, hb(x, 30));
                Bits c = hb(0xAAAA95, 24); c.push_back(0); c.push_back(1);
                for (uint8_t v : d) { c.push_back(!v); c.push_back(v); }
                for (uint8_t v : c) { if (v) tx.mark(250); else tx.space(250); }
                tx.space(5000);
            }
            tx.space(200000);
        }
        cs.push_back({{"Security+ 2.0 garage key", Sig{tx.r}, "garage remote", "button_id", "16", true}, 315e6, spellings(0x74C58200), "Security+"});
    }
    // Chamberlain DIP (7 switches, 1010101): 1 ms slots — an opening 1 ms high, then low·high symbols of 4 ms: 0 = 1+3,
    //   1 = 2+2, stop = 3+1 ms; 7 switches = D×6 S S D S; resent after a 36 ms gap
    {
        const int sym[10] = {1, 0, 1, 0, 1, 0, 2, 2, 1, 2};
        Tx tx; tx.space(40000);
        for (int rep = 0; rep < 3; ++rep) { tx.mark(1000); for (int v : sym) { tx.space(1000.0 * (v + 1)); tx.mark(1000.0 * (3 - v)); } tx.space(36000); }
        cs.push_back({{"Chamberlain DIP garage key", Sig{tx.r}, "DIP-switch garage remote", "bits", "7", true}, 390e6, {"1010101", "85"}, "Chamberlain"});
    }
    // Microchip HCS362, both modes: 12 TE pulses (TE 200 µs), then PWM (3 TE gap; 1 TE mark = 1, 2 TE = 0, 3 TE a bit) or
    //   Manchester (4 TE gap, start 1, a bit = its first half); 69 bits LSB first: hop 32 · serial 28 · S3 S0 S1 S2 · VLOW
    //   · 2-bit CRC (Eq. 3-1) · queue 2
    for (int mode = 0; mode < 2; ++mode) {
        const uint32_t hop = 0x875C5D67, serial = 0x0109C11;
        Bits d;
        for (int j = 0; j < 32; ++j) d.push_back((hop >> j) & 1);
        for (int j = 0; j < 28; ++j) d.push_back((serial >> j) & 1);
        d.push_back(0); d.push_back(1); d.push_back(1); d.push_back(0);   // S3 S0 S1 S2: buttons 1+2 = 3
        d.push_back(0);                                                   // VLOW
        int crc = 0; for (int j = 0; j < 65; ++j) { const int c = ((crc >> 1) ^ d[size_t(j)]) & 1; crc = c | (((c ^ crc) << 1) & 2); }
        d.push_back(uint8_t(crc >> 1)); d.push_back(uint8_t(crc & 1)); d.push_back(0); d.push_back(0);
        const double T = 200;
        Tx tx;
        for (int rep = 0; rep < 2; ++rep) {
            for (int k = 0; k < 12; ++k) { tx.mark(T); if (k < 11) tx.space(T); }
            if (mode == 0) { tx.space(3 * T); for (uint8_t x : d) { tx.mark(x ? T : 2 * T); tx.space(x ? 2 * T : T); } }
            else { tx.space(4 * T); tx.mark(T); tx.space(T); for (uint8_t x : d) { if (x) { tx.mark(T); tx.space(T); } else { tx.space(T); tx.mark(T); } } tx.mark(2 * T); }
            tx.space(100000);
        }
        cs.push_back({{mode ? "HCS362 key (Manchester)" : "HCS362 key (PWM)", Sig{tx.r}, "Key fob / remote", "button", "3", true}, 868.3e6,
                      {"0109C11", "109c11", "1088529", "875C5D67", "875c5d67"}, "Microchip HCS362"});
    }
    // 2GIG KEY2E: OOK Manchester 136 µs chips, raw 55 55 56, then (01 = 1) 32 enciphered · 25 · 16 enciphered · CRC-16
    //   0x8005 init 0x4C57 over the 7 bytes
    {
        std::vector<uint8_t> by = {0x00, 0x9A, 0xA0, 0x48, 0x25, 0x0E, 0x25, 0, 0};
        const uint16_t c = crc16(by.data(), 7, 0x8005, 0x4C57); by[7] = uint8_t(c >> 8); by[8] = uint8_t(c);
        Bits ch = hb(0x5555555556ull, 40); append(ch, manch01(bytesToBits(by)));
        Tx tx; for (int rep = 0; rep < 2; ++rep) { for (uint8_t x : ch) { if (x) tx.mark(136); else tx.space(136); } tx.space(100000); }
        cs.push_back({{"2GIG KEY2E key", Sig{tx.r}, "KEY2E (encrypted)", nullptr, nullptr, true}, 345e6, {"009AA048", "009aa048", "9AA048"}, "2GIG"});
    }
    // Alps FWB1U545: FSK "zero-bit" Manchester, 500 µs halves, a bit = its first half; 76 bits: 55 · ID · button ·
    //   its copy · sequence · nibble; frames apart by a 2 ms stretch of the space tone
    {
        std::vector<uint8_t> by = {0x55, 0x48, 0x17, 0xE6, 0x1E, 0xE5, 0xE5, 0x87, 0xE4, 0x30};
        Bits d = bytesToBits(by); d.resize(76);
        Tx tx;
        for (int rep = 0; rep < 3; ++rep) { tx.space(2000); for (uint8_t x : d) { if (x) { tx.mark(500); tx.space(500); } else { tx.space(500); tx.mark(500); } } }
        tx.space(2000);
        Sig s{tx.r}; s.fsk = true; s.devHz = 32e3;
        cs.push_back({{"Alps car key", s, "Key fob", "button_code", "14", true}, 433.92e6, spellings(0x4817E61E), "lock"});
    }
    // DirecTV RC66RX: FSK 600 µs symbols; sync 000 1111111111 00, then 1 symbol = 0, 2 = 1 between transitions: 0x10 ·
    //   ID 20 · button 8 · the low nibble of the nine nibbles' sum
    {
        const uint32_t id = 123456; const int bt = 0x30;
        std::vector<uint8_t> by = {0x10, uint8_t(id >> 12), uint8_t(id >> 4), uint8_t((id & 0xF) << 4 | bt >> 4), uint8_t((bt & 0xF) << 4)};
        int sum = 0; for (int q = 0; q < 9; ++q) sum += (by[size_t(q / 2)] >> (q & 1 ? 0 : 4)) & 0xF;
        by[4] |= uint8_t(sum & 0xF);
        Tx tx; tx.space(1800); tx.mark(6000); tx.space(1200);
        bool lv = true;
        for (uint8_t x : bytesToBits(by)) { const double w = x ? 1200 : 600; if (lv) tx.mark(w); else tx.space(w); lv = !lv; }
        if (lv) tx.mark(600); else tx.space(600);
        tx.space(1800); tx.mark(600); tx.space(3000);
        Sig s{tx.r}; s.fsk = true; s.devHz = 50e3;
        cs.push_back({{"DirecTV remote", s, "RC66RX", "button_id", "48", true}, 433.92e6, {"123456", "1E240", "1e240"}, "DirecTV"});
    }
    // Dish UHF 6.3: OOK PPM, 400 µs marks, 1692 µs gap = 0, 2812 µs = 1; a start mark + 6 ms, 16 bits BBBBBB10 101x1xxx
    {
        const uint16_t w = uint16_t(0x0B << 10 | 0x2 << 8 | 0xA8 | 0x5);
        Tx tx;
        for (int rep = 0; rep < 7; ++rep) { tx.mark(400); tx.space(6000); for (int i = 15; i >= 0; --i) { tx.mark(400); tx.space((w >> i) & 1 ? 2812 : 1692); } tx.mark(400); tx.space(6000); }
        cs.push_back({{"Dish TV remote", Sig{tx.r}, "UHF remote 6.3", nullptr, nullptr, true}, 384e6, {}, "Dish Network"});
    }
    // Microchip HCS361, VPWM ("PIWM, direct coding"): TE 200 µs marks with 2 TE gaps, a 10 TE header gap, then every run
    //   a bit (1 TE = 1, 2 TE = 0), 67 bits LSB first: hop 32 · serial 28 · S3 S0 S1 S2 · VLOW · 2-bit CRC
    {
        const uint32_t hop = 0x6225C0F8, serial = 0x24DDB57;
        Bits d;
        for (int j = 0; j < 32; ++j) d.push_back((hop >> j) & 1);
        for (int j = 0; j < 28; ++j) d.push_back((serial >> j) & 1);
        d.push_back(1); d.push_back(0); d.push_back(1); d.push_back(0);   // S3 S0 S1 S2 → button 2 + 8 = 10
        d.push_back(1);                                                   // VLOW
        int crc = 0; for (int j = 0; j < 65; ++j) { const int c = ((crc >> 1) ^ d[size_t(j)]) & 1; crc = c | (((c ^ crc) << 1) & 2); }
        d.push_back(uint8_t(crc >> 1)); d.push_back(uint8_t(crc & 1));
        const double T = 200;
        Tx tx;
        for (int rep = 0; rep < 2; ++rep) {
            for (int k = 0; k < 12; ++k) { tx.mark(T); tx.space(k < 11 ? 2 * T : 10 * T); }
            for (size_t j = 0; j < d.size(); ++j) { const double w = d[j] ? T : 2 * T; if (j % 2 == 0) tx.mark(w); else tx.space(w); }
            tx.space(26000);
        }
        cs.push_back({{"HCS361 key (VPWM)", Sig{tx.r}, "Key fob / remote", "button", "10", true}, 315e6, {"24DDB57", "24ddb57", "6225C0F8", "6225c0f8", "38657879"}, "Microchip HCS361"});
    }
    // GangQi: OOK PWM, 1200 µs mark = 1, 500 µs = 0 (period 1700); serial 16 · D · button · 0xC8 − the bytes · 00; ×4
    {
        std::vector<uint8_t> by = {0x1A, 0x2B, 0xDD, 0};
        by[3] = uint8_t(0xC8 - by[0] - by[1] - by[2]);
        Bits d = bytesToBits(by); d.push_back(0); d.push_back(0);
        Tx tx; for (int rep = 0; rep < 4; ++rep) { for (uint8_t x : d) { tx.mark(x ? 1200 : 500); tx.space(x ? 500 : 1200); } tx.space(2200); }
        tx.space(20000);
        cs.push_back({{"GangQi alarm remote", Sig{tx.r}, "alarm remote", "button", "13", true}, 433.92e6, spellings(0x1A2B), "arm"});
    }
    // Hollarm: OOK PPM, 200 µs marks, 1000 µs gap = 0, 1600 µs = 1; serial 24 · 4 · button · sum · 00 (the last bit lost)
    {
        std::vector<uint8_t> by = {0xC0, 0xFF, 0xEE, 0x08, 0};
        by[4] = uint8_t(by[0] + by[1] + by[2] + by[3]);
        Bits d = bytesToBits(by); d.push_back(0); d.push_back(0);
        Tx tx; for (int rep = 0; rep < 4; ++rep) { for (size_t j = 0; j < d.size(); ++j) { tx.mark(200); tx.space(j + 1 == d.size() ? 2400 : d[j] ? 1600 : 1000); } }
        tx.space(20000);
        cs.push_back({{"Hollarm alarm remote", Sig{tx.r}, "alarm remote", "button", "8", true}, 433.92e6, spellings(0xC0FFEE), "ring"});
    }
    // King Gates Stylo 4k: 12 × 400/400 µs, 2.2 ms, an 800 µs start, 89 bits (1 = 400 gap + 1100 mark, 0 = 1100 + 400),
    //   LSB first: serial low 16 · 1 · button 4 · serial high 16 · 16 zeros · hop 32 · 4 zeros; sent twice
    {
        const uint32_t serial = 0x1A2B3C4D, hop = 0xCC92D33D; const int bt = 0xE;
        Bits d;
        for (int j = 0; j < 16; ++j) d.push_back((serial >> j) & 1);
        d.push_back(1);
        for (int j = 0; j < 4; ++j) d.push_back((bt >> j) & 1);
        for (int j = 0; j < 16; ++j) d.push_back((serial >> (16 + j)) & 1);
        for (int j = 0; j < 16; ++j) d.push_back(0);
        for (int j = 0; j < 32; ++j) d.push_back((hop >> j) & 1);
        for (int j = 0; j < 4; ++j) d.push_back(0);
        Tx tx;
        for (int rep = 0; rep < 2; ++rep) {
            tx.space(9500); for (int k = 0; k < 12; ++k) { tx.mark(400); tx.space(k < 11 ? 400 : 2200); }
            tx.mark(800); for (uint8_t x : d) { tx.space(x ? 400 : 1100); tx.mark(x ? 1100 : 400); }
        }
        tx.space(20000);
        cs.push_back({{"King Gates gate remote", Sig{tx.r}, "Stylo 4k", "button", "14", true}, 433.92e6,
                      {"1A2B3C4D", "1a2b3c4d", "439041101", "CC92D33D", "cc92d33d"}, "King Gates"});
    }
    // iDo gate remote: 4.5 ms mark + 4.5 ms gap, 48 bits on 450 µs marks (450 µs gap = 1, 1450 = 0), LSB first: serial 20
    //   · button 4 · hop 24 (new each message); three messages back to back
    {
        const uint32_t serial = 0xFEDCB; const int bt = 8;
        Tx tx;
        for (int rep = 0; rep < 3; ++rep) {
            const uint32_t hop = 0x4B6EA0 + uint32_t(rep) * 0x1357;
            Bits d; for (int j = 0; j < 20; ++j) d.push_back((serial >> j) & 1); for (int j = 0; j < 4; ++j) d.push_back((bt >> j) & 1);
            for (int j = 0; j < 24; ++j) d.push_back((hop >> j) & 1);
            tx.mark(4500); tx.space(4500); for (uint8_t x : d) { tx.mark(450); tx.space(x ? 450 : 1450); }
        }
        tx.mark(4500); tx.space(20000);
        cs.push_back({{"iDo gate remote", Sig{tx.r}, "gate remote", "button", "8", true}, 433.92e6, {"FEDCB", "fedcb", "1043915", "4B6EA0", "4b6ea0"}, "iDo"});
    }
    // Visonic PowerCode: OOK PWM 400 µs mark = 1, 800 µs = 0 (1200 µs a bit); start 1 · ID 24 · status · XOR nibble; ×6
    {
        std::vector<uint8_t> m = {0x6F, 0x47, 0x70, 0x4C, 0};
        const uint8_t x = kit::xorBytes(m.data(), 4); m[4] = uint8_t(((x >> 4) ^ (x & 0xF)) << 4);
        Bits d(1, 1); Bits mb = bytesToBits(m); mb.resize(36); append(d, mb);
        Tx tx; for (int rep = 0; rep < 6; ++rep) { for (uint8_t v : d) { tx.mark(v ? 400 : 800); tx.space(v ? 800 : 400); } tx.space(4000); }
        cs.push_back({{"Visonic PowerCode contact", Sig{tx.r}, "PowerCode sensor", "alarm", "1", true}, 433.92e6, spellings(0x6F4770), "alarm"});
    }
    // HT680 remote: OOK PWM ~260 µs mark = 1, ~660 µs = 0; 10101, then 18 tri-state pins (11 = 1, 00 = 0, 10 = open)
    {
        const char* tri = "1ZZZZZ01ZZZ01Z1ZZZ";
        Bits d = hb(0x15, 5);
        for (const char* p = tri; *p; ++p) { const int v = *p == '1' ? 3 : *p == '0' ? 0 : 2; d.push_back(uint8_t(v >> 1)); d.push_back(uint8_t(v & 1)); }
        Tx tx; for (int rep = 0; rep < 3; ++rep) { for (uint8_t v : d) { tx.mark(v ? 260 : 660); tx.space(v ? 840 : 440); } tx.space(12000); }
        cs.push_back({{"HT680 remote", Sig{tx.r}, "HT680", "buttons", "\"2+3\"", true}, 433.92e6, {"961082", "EAA3A", "eaa3a"}, "HT680 remote"});
    }
    // SimpliSafe contact (the first-pass decoder, polarity fixed 2026-11-12): PIWM — every run a bit, ~500 µs = 0, ~1000 µs
    //   = 1; 1000/1000 preamble, a 2 ms gap + 2 ms mark before each copy; 33 A0 · 88 · ID 5 bytes · seq · state · seq+state,
    //   bytes LSB first
    {
        const uint8_t idc[5] = {'1', 'J', 'V', '7', 'T'};
        std::vector<uint8_t> by = {0x33, 0xA0, 0x88};
        for (uint8_t c : idc) by.push_back(kit::rev8(c));
        by.push_back(kit::rev8(197)); by.push_back(kit::rev8(1)); by.push_back(kit::rev8(198));
        Bits d = bytesToBits(by); d.resize(92, 1);
        Tx tx; for (int k = 0; k < 20; ++k) { tx.mark(1000); tx.space(1000); }
        for (int rep = 0; rep < 2; ++rep) { tx.space(2000); tx.mark(2000); for (size_t j = 0; j < d.size(); ++j) { const double w = d[j] ? 1000 : 500; if (j % 2 == 0) tx.space(w); else tx.mark(w); } }
        tx.space(25000);
        cs.push_back({{"SimpliSafe contact", Sig{tx.r}, "sensor", "state", "1", true}, 433.92e6, {"1JV7T"}, "open"});
    }
    // Cavius door sensor: FSK NRZ 415 µs; AA AA AA D3 15 27 · counter · ID 6 · 25 (open) · CRC-8 0x07 over the 8 bytes
    {
        std::vector<uint8_t> by = {0xFE, 0xDC, 0x3C, 0xE3, 0x12, 0x65, 0x33, 0x25, 0};
        by[8] = crc8(by.data(), 8, 0x07, 0);
        Bits d = hb(0xAAAAAAD31527ull, 48); append(d, bytesToBits(by)); append(d, hb(0xAA, 8));
        Sig s{fskNrz(d, 415)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({{"Cavius door sensor", s, "door sensor", "state", "\"open\"", true}, 868.68e6, {"DC3CE3126533", "dc3ce3126533"}, "open"});
    }
    // Cavius smoke alarm: FSK 206 µs; AA… "Cavi", then Manchester (01 = 1): net ID 4 · message · ¬message · CRC-8 (Maxim,
    //   reflected 0x31) over the 6 · sender ID 4; message 0x20 = ALARM
    {
        std::vector<uint8_t> by = {0x00, 0x04, 0x1F, 0xDF, 0x20, 0xDF, 0, 0x00, 0x04, 0x1F, 0xDF};
        by[6] = kit::crc8r(by.data(), 6, 0x31, 0);
        Bits d = hb(0xAAAAAAAA, 32); append(d, hb(0x43617669, 32)); append(d, manch01(bytesToBits(by))); append(d, hb(0xAA, 8));
        Sig s{fskNrz(d, 206)}; s.fsk = true; s.devHz = 30e3;
        cs.push_back({{"Cavius smoke alarm", s, "smoke / heat / water", "message", "32", true}, 869.67e6, spellings(0x00041FDF), "ALARM"});
    }
    // KeyFinder tag: OOK PWM, 400 µs mark = 1, 1300 µs = 0; 28 bits: ID 20 · button 4 · 4; repeated in the burst
    {
        const uint32_t w = 0xC0FFE4F;
        Tx tx; for (int rep = 0; rep < 6; ++rep) { for (int i = 27; i >= 0; --i) { const bool one = (w >> i) & 1; tx.mark(one ? 400 : 1300); tx.space(one ? 1300 : 400); } tx.space(5000); }
        cs.push_back({{"KeyFinder tag", Sig{tx.r}, "key finder", "button", "4", true}, 433.92e6, {"C0FFE", "c0ffe", "790526"}, "KeyFinder"});
    }
    // Roger gate remote: OOK PWM 450 / 1000 µs, inverted (a long mark = 1), 28 bits led by a 1; ONE word a burst, 100 ms
    //   apart — shown via the Tracker's confirm
    {
        const uint32_t w = 0x8F2A1C3;
        Tx tx; for (int rep = 0; rep < 3; ++rep) { for (int i = 27; i >= 0; --i) { const bool one = (w >> i) & 1; tx.mark(one ? 1000 : 500); tx.space(one ? 500 : 1000); } tx.space(100000); }
        cs.push_back({{"Roger gate remote", Sig{tx.r}, "gate remote", "button", "1", true}, 433.92e6, {"8F2A", "8f2a"}, "Roger"});
    }
    // Revers RB2: OOK zero-bit Manchester 250 µs (a bit = its first half, the first half-bit idle); a preamble, then the
    //   32-bit word (ID 22 · 10) and 32 ones, seven times
    {
        const uint32_t w = 0xEAF37A00;
        Bits d = hb(0x803FFFFFFFC0ull, 42); d.erase(d.begin(), d.begin() + 0);
        for (int k = 0; k < 7; ++k) { append(d, hb(w, 32)); if (k < 6) append(d, hb(0xFFFFFFFF, 32)); }
        Bits c; for (uint8_t x : d) { c.push_back(x); c.push_back(!x); }
        Tx tx; tx.space(2000); for (size_t j = 1; j < c.size(); ++j) { if (c[j]) tx.mark(250); else tx.space(250); } tx.space(20000);
        cs.push_back({{"Revers RB2 remote", Sig{tx.r}, "RB2 remote", nullptr, nullptr, true}, 433.92e6, spellings(0x3ABCDE), "Revers"});
    }
    secRun(cs);
    // Chamberlain CWPIRC (HELD out of the decoder order — see decodeSecurity2 — but checked): FSK NRZ 25 µs, 55… 2D D4,
    //   00 + half, 01 + half (Security+ 2.0 half-words), CRC-16/XMODEM over the 14 bytes; fixed bit 5 = battery low
    {
        const uint64_t fixed = 0xD8200B1400ull | 0x20;   // battery low
        std::vector<uint8_t> by(14, 0);
        for (int h = 0; h < 2; ++h) {
            const uint32_t f20 = uint32_t(h == 0 ? fixed >> 20 : fixed & 0xFFFFF);
            const uint32_t p0 = f20 >> 10, p1 = f20 & 0x3FF;
            uint64_t x = 0; for (int i = 0; i < 10; ++i) x |= uint64_t(((p1 >> i) & 1) << (3 * i + 1) | ((p0 >> i) & 1) << (3 * i + 2));
            const uint64_t h40 = uint64_t(0x29) << 30 | x;
            by[size_t(6 * h)] = uint8_t(h);
            for (int k = 0; k < 5; ++k) by[size_t(6 * h + 1 + k)] = uint8_t(h40 >> (32 - 8 * k));
        }
        const uint16_t c = crc16(by.data(), 12, 0x1021, 0); by[12] = uint8_t(c >> 8); by[13] = uint8_t(c);
        Bits d = hb(0x5555555555ull, 40); append(d, hb(0x2DD4, 16)); append(d, bytesToBits(by)); append(d, hb(0x55, 8));
        Burst b; b.fsk = fskNrz(d, 25); b.ook = {int(d.size() * 25)};
        std::vector<Reading> o; cwpirc::decode(b, o);
        CHECK(o.size() == 1 && o[0].secret && o[0].battOk == 0 && o[0].model == "CWPIRC motion sensor", "CWPIRC: %s", o.empty() ? "nothing" : readable(o[0], 1).c_str());
        CHECK(!o.empty() && (o[0].secretId & 0xFFFFFFFFFFull) == 0xD8200B1400ull, "CWPIRC: the fixed ID (less the battery bit) keys the row");
    }
}

/** ★ THE CLEAN-ROOM ISM REWRITE (2026-12-02, docs/v12/CLEAN-ISM.md): the facts-only specification's own worked examples,
 *  straight into the parsers — the keyed LFSR digests' vectors, the four evohome messages (every reading kind the Pi 500
 *  logs), the published Bresser 7-in-1 frame (no recording exists), Watts Vision status reports, the Esun check, the
 *  Funkbus check nibble. */
static void testCleanIsm() {
    printf("\n── clean-room ISM rewrite: the spec's worked examples ──\n");
    /* ★★ THE PI 500's 433 MHz SUSPECTS (12-02, 15:50–16:24 UTC, ~7 °C): "Renault · 85 PSI · -21 °C" ×11, "Audi pressure
     *  alert · 28 PSI · 112 °C", "Schrader RDC3 · 62 PSI · -33 °C", "Auriol HG02832 · 51.2 °C". A sweep of 1500 random
     *  Hyundai/Kia VDO frames had 4 also read as Renault (e.g. 659 kPa / -19 °C: the head of the longer frame passed
     *  Renault's CRC-8), and 1500 BMW Gen5 frames had 3 also read as the 8-byte Audi alert — the pre-rewrite build the
     *  same (black box). These exact frames must now be their own make only. */
    {
        auto runAt250 = [](const Runs& r, bool fsk, uint32_t seed) {
            Sig s{r}; s.fsk = fsk; s.devHz = 38e3; s.offHz = 60e3; s.startS = 0.1;   // the detector learns the noise first
            return runFront(synth({s}, 250e3, 0.25, 0.02, seed), 250e3);
        };
        for (int pass = 0; pass < 2; ++pass) {
            std::mt19937 rng(12345);
            const std::vector<int> hit = pass == 0 ? std::vector<int>{33, 370, 747, 1135} : std::vector<int>{68, 454, 1066};
            for (int k = 0, h = 0; k <= hit.back(); ++k) {
                const uint32_t id = rng(); const int p = 120 + int(rng() % 100), t = int(rng() % 40) - 5;
                Runs r;
                if (pass == 0) r = hyundaiVdoTx(id, p, t);
                else {
                    const uint8_t s7 = uint8_t(rng()), s8 = uint8_t(rng()), s9 = uint8_t(rng());
                    std::vector<uint8_t> by = { 0x03, uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id), uint8_t(p / 2), uint8_t(t + 52), s7, s8, s9 };
                    by.push_back(crc8(by.data(), 10, 0x2F, 0xAA));
                    std::string c = "1010 1010 1010 1010 1010 1010 0101 1001"; mcChips(c, bytesToBits(by), true); r = chipsToRuns(c + "0", 25);
                }
                if (k != hit[size_t(h)]) continue;
                ++h;
                const auto got = runAt250(r, true, uint32_t(k + 1));
                const char* want = pass == 0 ? "Hyundai / Kia" : "BMW Gen4/Gen5";
                bool mine = false, other = false;
                for (const auto& o : got) { if (o.model.find(want) != std::string::npos) mine = true; else other = true; }
                CHECK(mine && !other, "%s frame %d: read as its own make only (%zu readings%s%s)", want, k, got.size(),
                      got.empty() ? "" : ", e.g. ", got.empty() ? "" : got.back().model.c_str());
            }
        }
        /* ★★ THE ALL-FAMILY SWEEP (12-02): every TPMS family's random frames through the whole decoder chain. Before the
         *  fixes: 25 % of Schrader EG53MA4 frames read as an Interlogix "smoke" sensor (and ~20 % of GM aftermarket / Gear
         *  Hive), 13 % of truck frames as an Abarth, 1 % of Jansite TY02S as an Abarth, 0.7 % of Airpuxem as a Hyundai.
         *  Each must now stay under 4 % read as another make (the residue is ~1 %), and be read as itself. */
        {
            struct Sw { const char* name; bool fsk; const char* model; std::function<Runs(std::mt19937&)> tx; };
            auto U = [](std::mt19937& g, int lo, int hi) { return lo + int(g() % unsigned(hi - lo + 1)); };
            const std::vector<Sw> sw = {
                {"EG53MA4", false, "EG53MA4", [&](std::mt19937& g) { return eg53Tx(g() & 0xFFFFFF, U(g, 70, 100), U(g, 40, 100)); }},
                {"GM aftermarket", false, "GM aftermarket", [&](std::mt19937& g) { return gmTx((uint64_t(g()) << 8 | (g() & 0xFF)) & 0xFFFFFFFFFFull, U(g, 60, 100), U(g, 0, 40)); }},
                {"Gear Hive", false, "Gear Hive", [&](std::mt19937& g) { return gearHiveTx(g() & 0xFFFFFF, 3, U(g, 10, 30), U(g, 0, 40)); }},
                {"TyreGuard", false, "TyreGuard", [&](std::mt19937& g) { return tyreGuardTx(g() & 0xFFFFFFF, U(g, 200, 260), U(g, 0, 40)); }},
                {"Truck", true, "Truck", [&](std::mt19937& g) { return truckTx(g(), U(g, 600, 900), U(g, 0, 40)); }},
                {"Jansite TY02S", true, "TY02S", [&](std::mt19937& g) { return jansiteTx(g() & 0xFFFFFFF, U(g, 40, 70), U(g, 0, 40)); }},
                {"Airpuxem", true, "Airpuxem", [&](std::mt19937& g) { return airpuxemTx(g(), U(g, 200, 260), U(g, 0, 40)); }},
            };
            for (size_t i = 0; i < sw.size(); ++i) {
                std::mt19937 g(1000 + unsigned(i)); int own = 0, other = 0; const int N = 300;
                for (int k = 0; k < N; ++k) {
                    const auto got = runAt250(sw[i].tx(g), sw[i].fsk, uint32_t(k + 7));
                    bool mine = false; for (const auto& o : got) { if (o.model.find(sw[i].model) != std::string::npos) mine = true; else ++other; }
                    own += mine;
                }
                // ≤ 4 %: the residue is 1 % (EG53MA4 / GM aftermarket → an Interlogix 2-bit-parity frame), listed in CLEAN-ISM.md
                CHECK(other * 25 <= N && own * 100 >= N * 96, "sweep %s: %d/%d read as itself, %d as another make", sw[i].name, own, N, other);
            }
        }
        // ★★ a car's tyre reads 0–6 bar and −40…+125 °C: a Renault frame saying 675 kPa, or a BMW one saying 140 °C, is refused
        CHECK(!findModel(runAt250(renaultTx(0x87F293, 900, 7), true, 12), "Renault"), "Renault at 675 kPa (6.75 bar) is refused");
        CHECK(!findModel(runAt250(bmwTx(0x23E136A1, 92, 127), true, 13), "BMW"), "BMW at 127 °C (past a sensor's 125) is refused");
        CHECK(findModel(runAt250(truckTx(0x0581B281, 790, 30), true, 14), "Truck"), "a truck sensor at 790 kPa is still read");
        // a Renault frame with more Manchester after it is the head of something longer: not a Renault
        {
            std::vector<uint8_t> by = { 0xD1, 0x26, 37, 0x93, 0xF2, 0x87, 0xFF, 0xFF };
            by.push_back(crc8(by.data(), 8, 0x07, 0)); by.push_back(0x5A); by.push_back(0xC3);
            const auto got = runAt250(vdoTx(bytesToBits(by)), true, 5);
            CHECK(!findModel(got, "Renault"), "a Renault head followed by two more bytes is not a Renault");
        }
        // the 8-byte alert is Audi's (brand 0x88) and nobody else's
        {
            std::vector<uint8_t> by = { 0x03, 0x12, 0x34, 0x56, 0x78, 90, 7 + 52 };
            for (int k = 0; k < 256; ++k) { by.push_back(uint8_t(k)); if (crc8(by.data(), 8, 0x2F, 0xAA) == 0) break; by.pop_back(); }
            std::string c = "1010 1010 1010 1010 1010 1010 0101 1001"; mcChips(c, bytesToBits(by), true);
            CHECK(!findModel(runAt250(chipsToRuns(c + "0", 25), true, 6), "Audi"), "an 8-byte alert from brand 0x03 is not an Audi alert");
            by[0] = 0x88; by.pop_back();
            for (int k = 0; k < 256; ++k) { by.push_back(uint8_t(k)); if (crc8(by.data(), 8, 0x2F, 0xAA) == 0) break; by.pop_back(); }
            c = "1010 1010 1010 1010 1010 1010 0101 1001"; mcChips(c, bytesToBits(by), true);
            const auto got = runAt250(chipsToRuns(c + "0", 25), true, 7);
            const Reading* r = findModel(got, "Audi pressure alert");
            CHECK(r && approx(r->kpa, 220.5, 0.01) && approx(r->tempC, 7, 1e-9), "Audi alert 32 PSI / 7 °C round trip");
        }
        // plausible values (32 PSI, 7 °C) round trip: Renault, RDC3
        { const Reading* r = nullptr; auto g = runAt250(renaultTx(0x87F293, 294, 7), true, 8); r = findModel(g, "Renault");
          CHECK(r && approx(r->kpa, 220.5, 0.01) && approx(r->tempC, 7, 1e-9), "Renault 32 PSI / 7 °C round trip"); }
        { Sig s{repeatRuns(motoTx(0x420B3D, 441, 7), 2, 8000)}; s.offHz = 60e3;
          const auto g = runFront(synth({s}, 250e3, 0.2, 0.02, 9), 250e3); const Reading* r = findModel(g, "RDC3");
          CHECK(r && approx(r->kpa, 220.5, 0.01) && approx(r->tempC, 7, 1e-9), "RDC3 32 PSI / 7 °C round trip"); }
        // RDC3: a frame whose CRC passes but without the six fixed ones is refused
        { std::vector<uint8_t> by = { 0x3C, 0x10, 0x82, 0xF5, 0xB9, 57 }; by.push_back(crc8(by.data(), 6, 0x07, 0xE0));
          Bits d(12, 1); Bits bb = bytesToBits(by); d.insert(d.end(), bb.begin(), bb.end());
          std::string c = "0101 01"; mcChips(c, d, false);
          Sig s{repeatRuns(chipsToRuns(c + "10", 122), 2, 8000)}; s.offHz = 60e3;
          CHECK(!findModel(runFront(synth({s}, 250e3, 0.2, 0.02, 10), 250e3), "RDC3"), "RDC3 without its six fixed ones is refused"); }
        // HG02832: an 8-bit check — listed only once heard twice alike
        { Tx tx; for (int q = 0; q < 4; ++q) { tx.mark(864); tx.space(844); }
          std::vector<uint8_t> by = { 0x5A, 64, 0x00, 70 }; const uint8_t x = uint8_t(by[0] ^ by[1] ^ by[2] ^ by[3]); by.push_back(crc8(&x, 1, 0x31, 0x53));
          for (uint8_t b : bytesToBits(by)) { tx.mark(b ? 612 : 252); tx.space(b ? 232 : 600); }
          tx.space(20000);
          Sig s{tx.r}; s.offHz = 60e3;
          const auto g = runFront(synth({s}, 250e3, 0.1, 0.02, 11), 250e3); const Reading* r = findModel(g, "HG02832");
          CHECK(r && r->confirm && approx(r->tempC, 7, 1e-9) && approx(r->hum, 64, 1e-9), "HG02832 7 °C / 64 %% round trip, confirm set"); }
    }
    /* ★★ KEYS DETECTED (Stuart 12-02): one row per remote, and the row says which of its buttons have been heard */
    {
        Tracker tr;
        auto press = [&](const char* make, const char* model, uint64_t fam, uint64_t id, const char* kind, const char* btn, double t, Heard* h) {
            Reading r = remoteReading(kind, make, model, fam, id); r.button = btn; return tr.accept(r, t, h); };
        Heard h1, h2, h3;
        press("Ansonic", "gate remote", 0x307, 0x3C0, "doorbell", "1", 10, &h1);
        press("Ansonic", "gate remote", 0x307, 0x3C0, "doorbell", "2", 20, &h2);
        press("Ansonic", "gate remote", 0x307, 0x3C0, "doorbell", "1", 30, &h3);
        CHECK(tr.size() == 1, "two buttons of one remote are one row (%zu)", tr.size());
        CHECK(h1.line.find("detected") == std::string::npos, "one button heard: no summary (%s)", h1.line.c_str());
        CHECK(h2.line.find("button 2 \xc2\xb7 key 1 \xc2\xb7 key 2 detected") != std::string::npos, "second button: \"%s\"", h2.line.c_str());
        CHECK(h3.line.find("button 1 \xc2\xb7 key 1 \xc2\xb7 key 2 detected") != std::string::npos, "the latest press stays the reading: \"%s\"", h3.line.c_str());
        CHECK(h1.name == h3.name, "the nickname stays with the remote (%s / %s)", h1.name.c_str(), h3.name.c_str());
        CHECK(tr.json(31).find("key 1 \xc2\xb7 key 2 detected") != std::string::npos, "the ISM list's line carries it");
        Heard f1, f2;
        press("Honda", "Key fob", 0x2A0, 0x1234, "keyfob", "lock", 40, &f1);
        press("Honda", "Key fob", 0x2A0, 0x1234, "keyfob", "unlock", 50, &f2);
        CHECK(f2.line.find("button unlock \xc2\xb7 lock \xc2\xb7 unlock detected") != std::string::npos, "named buttons keep their names: \"%s\"", f2.line.c_str());
        // past the row's 15-minute life the remote comes back with its keys remembered, as its nickname is
        Heard g;
        press("Ansonic", "gate remote", 0x307, 0x3C0, "doorbell", "3", 2000, &g);
        CHECK(g.line.find("key 1 \xc2\xb7 key 2 \xc2\xb7 key 3 detected") != std::string::npos && g.name == h1.name, "keys and nickname outlive the row: \"%s\"", g.line.c_str());
    }
    // keyed LFSR digests (the weather kit's helpers; every caller's corpus folder is unchanged on the bench)
    const std::vector<std::vector<uint8_t>> msgs = {{0x80}, {0x01}, {0x12, 0x34, 0x56}, {0xA1, 0xB2, 0xC3, 0xD4}};
    const uint16_t w16[4] = {0xBA95, 0x6DD8, 0xE9AF, 0x110B};
    const uint8_t r98[4] = {0xF1, 0x9B, 0x76, 0xD9}, r83[4] = {0xEC, 0x29, 0x9D, 0xEF}, l31[4] = {0x23, 0xF4, 0x76, 0x8C}, l51[4] = {0xA2, 0x04, 0x2F, 0x15};
    for (size_t i = 0; i < msgs.size(); ++i) {
        const auto& m = msgs[i];
        CHECK(wx::lfsrDigest16(m.data(), m.size(), 0x8810, 0xBA95) == w16[i], "digest16 vector %zu", i);
        CHECK(wx::lfsrDigest8(m.data(), m.size(), 0x98, 0xF1) == r98[i], "digest8 0x98/F1 vector %zu", i);
        CHECK(wx::lfsrDigest8(m.data(), m.size(), 0x83, 0xEC) == r83[i], "digest8 0x83/EC vector %zu", i);
        CHECK(wx::lfsrDigest8Refl(m.data(), m.size(), 0x31, 0xF4) == l31[i], "reversed digest8 0x31/F4 vector %zu", i);
        CHECK(wx::lfsrDigest8Refl(m.data(), m.size(), 0x51, 0x04) == l51[i], "reversed digest8 0x51/04 vector %zu", i);
    }
    { const auto g = hexBytes("188002C318FA8FFB2768118481FFF0");
      CHECK(wx::lfsrDigest16(g.data(), 15, 0x8810, 0x5412) == 0x5EAA, "the Bresser 6-in-1 corpus frame's digest"); }
    // evohome: the spec's four messages → the readings the Pi 500 shows
    struct Evo { const char* hex; const char* line; const char* id; };
    const Evo evo[] = {
        {"143255C10008020000" "9A", "heat demand 0 %", "3255C1"},
        {"183624023624023EF00300" "00FF00", "relay 0 %", "362402"},
        {"143255C1230903017EFF" "F7", "zone 1 set not set", "3255C1"},
        {"1828AD9A884DD33150020" "0C688", "zone 0 heat demand 99 %", "28AD9A"},
    };
    for (const auto& e : evo) {
        std::vector<Reading> o;
        CHECK(ramses::message(hexBytes(e.hex), o) && o.size() == 1, "evohome %s decodes", e.hex);
        if (o.size() == 1) {
            CHECK(o[0].extra == e.line, "evohome %s: \"%s\", want \"%s\"", e.hex, o[0].extra.c_str(), e.line);
            CHECK(o[0].pubId == e.id, "evohome %s: sender %s, want %s", e.hex, o[0].pubId.c_str(), e.id);
            // ★★ the row key is the pre-rewrite build's (hex, 12-02); the TT:NNNNNN form rides along as a fact
            if (std::string(e.id) == "3255C1") CHECK(factOf(o[0], "device") == "\"12:153025\"", "evohome %s: device fact %s", e.hex, factOf(o[0], "device").c_str());
        }
    }
    { std::vector<Reading> o;   // 3EF1 (the public pages call its payload unknown): named by its number, as before
      std::vector<uint8_t> m = hexBytes("183624023624023EF1070000DC00DC00FF"); m.push_back(uint8_t(-int(kit::sumBytes(m.data(), m.size()))));
      o.clear(); CHECK(ramses::message(m, o) && o.size() == 1 && o[0].extra == "command 3EF1", "3EF1 → \"command 3EF1\" (%s)", o.empty() ? "-" : o[0].extra.c_str());
      std::vector<uint8_t> z = hexBytes("143255C123090301076C"); z.push_back(uint8_t(-int(kit::sumBytes(z.data(), z.size()))));
      o.clear(); CHECK(ramses::message(z, o) && o.size() == 1 && o[0].extra == "zone 1 set 19.0 \xc2\xb0" "C", "2309 19.00 °C → \"zone 1 set 19.0 °C\" (%s)", o.empty() ? "-" : o[0].extra.c_str());
      std::vector<uint8_t> h = hexBytes("1828AD9A884DD3315002000E"); h.push_back(uint8_t(-int(kit::sumBytes(h.data(), h.size()))));
      o.clear(); CHECK(ramses::message(h, o) && o.size() == 1 && o[0].extra == "zone 0 heat demand 7 %", "3150 raw 14 → \"zone 0 heat demand 7 %%\" (%s)", o.empty() ? "-" : o[0].extra.c_str());
      std::vector<uint8_t> r = hexBytes("143255C1000802FCC8"); r.push_back(uint8_t(-int(kit::sumBytes(r.data(), r.size()))));
      o.clear(); CHECK(ramses::message(r, o) && o.size() == 1 && o[0].extra == "heat demand 100 %", "0008 C8 → \"heat demand 100 %%\" (%s)", o.empty() ? "-" : o[0].extra.c_str());
      std::vector<uint8_t> ot = hexBytes("18284E3F284E3F3EF006002A100A0000"); ot.push_back(uint8_t(-int(kit::sumBytes(ot.data(), ot.size()))));
      o.clear(); CHECK(ramses::message(ot, o) && o.size() == 1 && o[0].extra.rfind("boiler modulation 42 %", 0) == 0, "OpenTherm 3EF0 in whole percent (%s)", o.empty() ? "-" : o[0].extra.c_str()); }
    /* ★★ REGRESSION 12-02 (b101-ism-evohome): after the clean-room rewrite went live on the Pi 500 (13:41 UTC) its
     *  controller's call for heat every 10 min — "heat demand 16–18 %" for months — read "relay 18 %", and 133 heat-demand
     *  readings a day became 0. The rewrite had named 0008 "relay"; the public 0008 page ("Relay Heat Demand") calls it the
     *  controller's call for heat to the boiler relay, and the build before the rewrite showed it as "heat demand" (black
     *  box: these same bytes, modulated, into both builds). A relay's own state (3EF0, the 868.290 unit's 100 % / 0 %)
     *  stays "relay". Message bytes as the Pi 500's kit sends them (IDs from the public pages' examples, not Stuart's). */
    struct Evo2 { const char* hex; const char* line; };
    const Evo2 pi500[] = {
        {"1806368E06368E000802FC24", "heat demand 18 %"},            // I 01:145038 → itself, 0008 boiler domain, 36/2
        {"1806368E06368E0008020022", "heat demand 17 %"},            // 0008 zone 0
        {"143029F40008020000", "heat demand 0 %"},                  // a thermostat's own 0008 (the 868.297 unit's "0 %")
        {"3C06368E3587A2000802F9C8", "heat demand 100 %"},          // header 3C, two IDs
        {"183587A23587A23EF00300C8FF", "relay 100 %"},              // the BDR91's own state: stays "relay"
        {"143587A23EF0030000FF", "relay 0 %"},
        {"1810DAFB06368E3150020124", "zone 1 heat demand 18 %"},     // a TRV's 3150 names its zone (as before the rewrite)
        {"1806368E06368E315002FC7E", "boiler heat demand 63 %"},
    };
    for (const auto& e : pi500) {
        std::vector<uint8_t> m = hexBytes(e.hex); m.push_back(uint8_t(-int(kit::sumBytes(m.data(), m.size()))));
        std::vector<Reading> o;
        CHECK(ramses::message(m, o) && o.size() == 1 && o[0].extra == e.line, "evohome %s → \"%s\" (got \"%s\")", e.hex, e.line,
              o.empty() ? "-" : o[0].extra.c_str());
    }
    // …and the same through the real front end: the controller's 0008, modulated at 868.3 MHz on the 868 band's channel
    for (const auto& e : {pi500[0], pi500[4]}) {
        std::vector<uint8_t> m = hexBytes(e.hex); m.push_back(uint8_t(-int(kit::sumBytes(m.data(), m.size()))));
        std::vector<uint8_t> u = {0x55, 0x55, 0x55, 0x55, 0xFF, 0x00, 0x33, 0x55, 0x53};
        Bits mb; for (uint8_t v : m) for (int q = 7; q >= 0; --q) { const uint8_t x = (v >> q) & 1; mb.push_back(x ? 0 : 1); mb.push_back(x); }
        for (size_t k = 0; k < mb.size(); k += 8) u.push_back(uint8_t(bitsAt(mb, k, 8)));
        u.push_back(0x35); u.push_back(0x55); u.push_back(0x55);
        Bits w;
        for (uint8_t v : u) { w.push_back(0); for (int q = 0; q < 8; ++q) w.push_back((v >> q) & 1); w.push_back(1); }
        Sig s{fskNrz(w, 26.04)}; s.fsk = true; s.devHz = 35e3; s.offHz = -300e3;
        const auto got = runFront(synth({s}, 2.4e6, 0.6, 0.02, 11), 2.4e6, nullptr, 500e3, 868.6e6);
        const Reading* r = findModel(got, "evohome");
        CHECK(r && r->extra == e.line, "evohome over the air %s → \"%s\" (got \"%s\")", e.hex, e.line, r ? r->extra.c_str() : "nothing");
    }
    // Bresser 7-in-1: the published 3-in-1 Professional frame (received bytes after 2D D4)
    { std::vector<Reading> o;
      const bool ok = wx10::bresserfsk::seven(hexBytes("A6B2BF4B55AAC8555555AA3E8F3EABCA33555555555555" "55AA"), o);
      CHECK(ok && o.size() == 1, "the published 7-in-1 family frame decodes");
      if (o.size() == 1) {
          CHECK(o[0].model == "3-in-1 Professional" && o[0].pubId == "15E1", "7-in-1: %s %s", o[0].model.c_str(), o[0].pubId.c_str());
          CHECK(approx(o[0].tempC, 1.6, 0.01) && approx(o[0].hum, 99, 0.01) && approx(o[0].rainMm, 942.5, 0.01), "7-in-1: %.1f °C %.0f %% %.1f mm", o[0].tempC, o[0].hum, o[0].rainMm);
      } }
    // Watts Vision status reports (both CRCs) — codes_test.txt in the corpus, checked by the spec writer
    { std::vector<Reading> o;
      CHECK(wattsvis::packet(hexBytes("22D0374654C6D0904D898D0011018A0284034B02BFCC000000008E0A24934C0000310D98A4"), o) && o.size() == 1, "Watts status 1");
      if (o.size() == 1) CHECK(approx(o[0].tempC, (70.3 - 32) / 1.8, 0.01) && o[0].extra.find("eco") != std::string::npos, "Watts status 1: %.2f °C, %s", o[0].tempC, o[0].extra.c_str());
      o.clear();
      CHECK(wattsvis::packet(hexBytes("22D0374655C6D0904D898D0010088A02CC004B02CFCC000000008E0A24934C00007492FAF3"), o) && o.size() == 1, "Watts status 2");
      if (o.size() == 1) CHECK(approx(o[0].tempC, (71.9 - 32) / 1.8, 0.01) && o[0].extra.find("comfort") != std::string::npos, "Watts status 2: %.2f °C, %s", o[0].tempC, o[0].extra.c_str());
      o.clear();
      CHECK(!wattsvis::packet(hexBytes("22D0374655C6D0904D898D0010088A02CC004B02CFCC000000008E0A24934C00007492FAF4"), o), "Watts: a bad CRC B is refused"); }
    // Esun EN2053 check byte (codes_test.txt) and its probe values
    for (const char* h : {"C0FD605451", "C0FD6053D0", "C0FD6056D3", "C0FD605855", "C0FD605754", "C0049FD651", "C0048FD611"})
        CHECK(wx15::esunCheck(hexBytes(h)), "Esun check %s", h);
    CHECK(!wx15::esunCheck(hexBytes("C0049FD650")), "Esun: a wrong check byte is refused");
    // Funkbus: the spec's frames pass the parity + check nibble; one flipped bit does not
    for (const char* h : {"2C6BE4601D97", "2C6BE4601DC5", "2C6BE4601DFD"}) {
        const Bits b = bytesToBits(hexBytes(h));
        CHECK(instafunk::checks(b), "Funkbus check %s", h);
        Bits bad = b; bad[20] ^= 1;
        CHECK(!instafunk::checks(bad), "Funkbus %s with a bit flipped is refused", h);
    }
}

int main(int argc, char** argv) {
    if (argc == 5 && std::string(argv[1]) == "--write-clip") return writeClip(argv[2], std::atof(argv[3]), std::atof(argv[4]));
    printf("test-ism — the V12 ISM decoder\n");

    // 1. Published worked examples, straight into the field parsers
    {
        printf(" worked examples\n");
        Reading r;
        // Oregon doc p13: THGR122NX "1D20485C480882835" → ch 3, rolling 85, battery low, −8.4 °C, 28 %, checksum 0x53
        CHECK(oregon::parse(oregonNibbles("1D20485C480882835"), true, r), "Oregon example 1 rejected");
        CHECK(approx(r.tempC, -8.4, 1e-9) && approx(r.hum, 28, 0) && r.channel == 3 && r.battOk == 0 && r.pubId == "85",
              "Oregon example 1 fields: %.1f %.0f ch%d batt%d id %s", r.tempC, r.hum, r.channel, r.battOk, r.pubId.c_str());
        r = Reading();
        CHECK(oregon::parse(oregonNibbles("1D2016B1091073A14"), true, r), "Oregon example 2 rejected");
        CHECK(approx(r.tempC, 19.0, 1e-9) && approx(r.hum, 37, 0) && r.channel == 1 && r.battOk == 1, "Oregon example 2 fields");
        CHECK(!oregon::parse(oregonNibbles("1D2016B1091073A15"), true, r), "Oregon: a bad checksum accepted");
        // WH1080 (Sangeelee) — three messages, CRC-8 0x31 over bytes 0–8
        r = Reading();
        CHECK(fineoffset::wh1080Fields(hexBytes("a1820d5a030600 4e08d3"), false, r), "WH1080 example 1 rejected");
        CHECK(approx(r.tempC, 12.5, 1e-9) && r.hum == 90 && approx(r.windKmh, 3 * 0.34 * 3.6, 1e-9) && approx(r.gustKmh, 6 * 0.34 * 3.6, 1e-9)
              && approx(r.rainMm, 23.4, 1e-9) && approx(r.windDir, 180, 0), "WH1080 example 1 fields %.1f %.0f %.2f %.1f %.0f", r.tempC, r.hum, r.windKmh, r.rainMm, r.windDir);
        r = Reading(); CHECK(fineoffset::wh1080Fields(hexBytes("a1820d59020500 4e0a07"), false, r) && approx(r.tempC, 12.5, 1e-9) && r.hum == 89
                             && approx(r.windDir, 225, 0), "WH1080 example 2");
        r = Reading(); CHECK(fineoffset::wh1080Fields(hexBytes("a1820e5d020400 4e0686"), false, r) && approx(r.tempC, 12.6, 1e-9), "WH1080 example 3");
        // WH1080 V2 FSK (sevenwatt) — 3.9 °C, 71 %
        r = Reading(); CHECK(fineoffset::wh1080Fields(hexBytes("a4f0274700 0003c60cfe"), true, r) && approx(r.tempC, 3.9, 1e-9) && r.hum == 71
                             && r.pubId == "4F", "WH1080 FSK example %.1f %.0f %s", r.tempC, r.hum, r.pubId.c_str());
        // Acurite 592 family (rayshobby part 2): 34 % / ~21 °C, 35 % / ~24 °C, 16 % / ~36 °C — sum checksum ours
        {
            const char* ex[3] = {"9302442209BEC2", "930244A309D85D", "930244900AD74A"};
            const double t[3] = {21.4, 24.0, 36.7}; const int h[3] = {34, 35, 16};
            for (int i = 0; i < 3; ++i) {
                Burst b; b.ook = acuritePwm(hexBytes(ex[i]));
                std::vector<Reading> o; acurite::decodePwm(b, o);
                CHECK(o.size() == 1 && approx(o[0].tempC, t[i], 1e-9) && o[0].hum == h[i], "Acurite 592 example %d", i + 1);
            }
        }
        // Acurite 00899 rain (part 3): 0, 1, 13 tips
        {
            const char* ex[3] = {"72F8F0000000005A", "72F8F000000081DB", "72F8F00000008DE7"};
            const char* want[3] = {"0 bucket tips", "1 bucket tip", "13 bucket tips"};
            for (int i = 0; i < 3; ++i) {
                Burst b; b.ook = acuritePwm(hexBytes(ex[i]));
                std::vector<Reading> o; acurite::decodePwm(b, o);
                CHECK(o.size() == 1 && o[0].extra == want[i], "Acurite 899 example %d: %s", i + 1, o.empty() ? "nothing" : o[0].extra.c_str());
            }
        }
        // Acurite 00782 (part 1): 31.8 °C, −0.5 °C
        {
            Burst b; b.ook = acurite782("8B813E3D"); std::vector<Reading> o; acurite::decode782(b, o);
            CHECK(o.size() == 1 && approx(o[0].tempC, 31.8, 1e-9), "Acurite 782 31.8");
            Burst c; c.ook = acurite782("8B8FFB17"); o.clear(); acurite::decode782(c, o);
            CHECK(o.size() == 1 && approx(o[0].tempC, -0.5, 1e-9), "Acurite 782 -0.5");
        }
        // Porsche 987 TPMS: the two worked frames in rtl_433's tpms_porsche.c notes (facts: raw chips → 23d7ad23 623b bb02
        // f05f and 23d7ad23 603b bb02 1d37) — sent here in the other FSK polarity, which the decoder must also read
        {
            const char* ex[2] = {"333333354ab32d334b2d4ab2cab54cb34cb2aab4cd552ccd8", "333333354ab32d334b2d4ab2caaab34cb34d554aacd2b2cd8"};
            const int praw[2] = {0x62, 0x60};
            for (int i = 0; i < 2; ++i) {
                std::string c; for (const char* h = ex[i]; *h; ++h) { const int v = *h <= '9' ? *h - '0' : *h - 'a' + 10; for (int k = 3; k >= 0; --k) c += char('0' + ((v >> k) & 1)); }
                c.resize(193);
                Burst b; b.fsk = chipsToRuns(c, 52); b.ook = {int(193 * 52)};
                std::vector<Reading> o; tyre::decode(b, o);
                CHECK(o.size() == 1 && o[0].model == "Porsche 987" && approx(o[0].kpa, praw[i] * 2.5 - 100, 1e-9) && approx(o[0].tempC, 0x3b - 40, 0),
                      "Porsche 987 worked frame %d: %s", i + 1, o.empty() ? "nothing" : readable(o[0], 1).c_str());
            }
        }
        // Current Cost (Kelly wiki): address 63B, 390 W
        {
            Burst b; b.fsk = currentCostTx("063B818600000000"); std::vector<Reading> o; currentcost::decode(b, o);
            CHECK(o.size() == 1 && o[0].pubId == "63B" && approx(o[0].watts, 390, 0), "Current Cost example: %s %.0f",
                  o.empty() ? "-" : o[0].pubId.c_str(), o.empty() ? 0.0 : o[0].watts);
        }
    }

    // 2. End to end: each family encoded, modulated into IQ at 2.4 MS/s, +120 kHz off the capture centre
    struct Case { const char* name; Sig s; const char* model; double temp; };
    std::vector<Case> cases;
    cases.push_back({"Oregon v3 THGR810", {oregonV3(withChecksum(oregonNibbles("F824" "2" "6B" "0" "481" "0" "26" "0"), 17))}, "THGR810", 18.4});
    cases.push_back({"Oregon v2.1 THGR122NX", {oregonV21(withChecksum(oregonNibbles("1D20" "4" "85" "0" "480" "8" "82" "8"), 17))}, "THGR122NX", -8.4});
    cases.push_back({"WH1080", {wh1080("a1820d5a0306004e08d3")}, "WH1080", 12.5});
    cases.push_back({"WH2", {wh2(0x1A5, 21.3, 55)}, "WH2", 21.3});
    cases.push_back({"Nexus", {nexusTx(0x5C, 2, -3.7, 56, true)}, "temperature/humidity", -3.7});
    { Sig s{lacrosseTx(0x2B, 20.2, 61, false)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"LaCrosse TX29", s, "IT+", 20.2}); }
    cases.push_back({"Acurite 592", {acuritePwm(hexBytes("9302442209BEC2"))}, "592TX", 21.4});
    cases.push_back({"Acurite 782", {acurite782("8B813E3D")}, "00782", 31.8});
    { Sig s{currentCostTx("063B818600000000")}; s.fsk = true; s.devHz = 30e3; cases.push_back({"Current Cost", s, "transmitter", NAN}); }
    cases.push_back({"KeeLoq", {keeloqTx(0xDEADBEEF, 0x0ABCDEF, 0x2, false)}, "Key fob", NAN});
    cases.push_back({"EV1527", {fixedCodeTx(0xA5C3E8)}, "Doorbell", NAN});
    cases.push_back({"TPMS Schrader GG4", {schraderGG4Tx(0x1223344, 88, 18)}, "Schrader", 18});
    { Sig s{porscheTx(0x55667788, 0x80, 21)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"TPMS Porsche 987", s, "Porsche 987", 21}); }
    // ★ the weather pass (2026-11-11): one frame per new family, built from its frame facts
    cases.push_back({"Oregon SL109H", {sl109hTx(2, 21.8, 65, 0xC5)}, "SL109H", 21.8});
    { Sig s{fofskWh24(11.8, 78)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"Fine Offset WH24", s, "WH24", 11.8}); }
    cases.push_back({"Fine Offset WH1050", {wh1050Tx(0.3, 72)}, "WH1050", 0.3});
    cases.push_back({"La Crosse TX141TH-Bv2", {tx141thTx(0x5A, 22.4, 48)}, "TX141TH", 22.4});
    cases.push_back({"AcuRite 609TXC", {th609Tx(0x5E, -9.5, 41)}, "609TXC", -9.5});
    cases.push_back({"S3318P family", {s3318Tx(0x53, 1, 55.5, 74)}, "S3318P", (55.5 - 32) / 1.8});
    cases.push_back({"Digitech XC-0324", {xc0324Tx(0xA2, 10.3, 41)}, "XC-0324", 10.3});
    cases.push_back({"Hideki TS04", {hidekiTx(1, 18.6, 52)}, "TS04", 18.6});
    cases.push_back({"Globaltronics GT-WT-03", {gtwt03Tx(0x17, 26.1, 48)}, "GT-WT-03", 26.1});
    cases.push_back({"Cotech 36-7959", {cotechTx(0x68, 54.2, 63)}, "36-7959", (54.2 - 32) / 1.8});
    cases.push_back({"WS 7000-22/25", {ws7000Tx(-3.4, 57)}, "WS 7000", -3.4});
    cases.push_back({"Ambient F007TH", {f007Tx(0x2B, 2, 71.6, 39)}, "F007TH", (71.6 - 32) / 1.8});
    cases.push_back({"ThermoPro TP11", {tp11Tx(0xDB4, 21.4)}, "TP11", 21.4});
    cases.push_back({"Rubicson", {rubicsonTx(0x8C, -2.7)}, "temperature", -2.7});
    { Sig s{bresser6Tx(3.8, 96)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"Bresser 6-in-1", s, "6-in-1", 3.8}); }
    cases.push_back({"Eurochron EFTH-800", {efth800Tx(0xE5A, 19.7, 44)}, "EFTH-800", 19.7});
    cases.push_back({"WT450", {wt450Tx(3, 2, 20.25, 51)}, "WT450", 20.25});
    // ★ weather pass 2 (2026-11-12)
    { Sig s{ltvTh3Tx(0x13EFB7, 18.2, 49)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"La Crosse LTV-TH3", s, "LTV-TH3", 18.2}); }
    { Sig s{gardenSoilTx(0x470005B5, 66.0, 47)}; s.fsk = true; s.devHz = 36e3; cases.push_back({"Bresser garden soil", s, "soil sensor", (66.0 - 32) / 1.8}); }
    { Sig s{tx7bTx(0x25, 3, 27.5, 18)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"ThermoPro TX-7B", s, "TX-7B", 27.5}); }
    { Sig s{tp211bTx(0x011ED6, 22.9)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"ThermoPro TP211B", s, "TP211B", 22.9}); }
    { Sig s{tp28bTx(22.5, 77.5, 0x6D70)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"ThermoPro TP28b", s, "TP28b", 22.5}); }
    { Sig s{tempSpikeTx(0x8A, 32.5, 32.7)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"ThermoPro TempSpike XR", s, "TempSpike", 32.5}); }
    cases.push_back({"WG-PB12V1", {wgpb12Tx(8, 25.6)}, "PB12V1", 25.6});
    cases.push_back({"Thermor A6N-132TX", {thermorA6nTx(3, 3, 38.3)}, "A6N-132TX", 38.3});
    cases.push_back({"Thermor DG950", {dg950Tx(145, 20.7, 3)}, "DG950", 20.7});
    cases.push_back({"Maverick ET-73", {et73Tx(0x68, 0.0, 26.7)}, "ET-73", 0.0});
    cases.push_back({"ThermoPro TX-2C", {tx2cTx(0x45, 2, 21.3, 72)}, "TX-2C", 21.3});
    { Sig s{aokPcmTx(0xD201, 16.0, 48, 1, 1, 8)}; s.fsk = true; s.devHz = 40e3; s.fskOffOverUs = 1200; cases.push_back({"Holman WS5029 (PCM)", s, "WS5029 / AOK", 16.0}); }
    { Sig s{holmanPwmTx(0x4C, 22.3, 35, 23, 3, 13)}; s.fsk = true; s.devHz = 25e3; cases.push_back({"Holman WS5029 (PWM)", s, "WS5029 station", 22.3}); }
    cases.push_back({"TS-FT002", {tsft002Tx(0xB6, 100, 21.4)}, "tank level", 21.4});
    cases.push_back({"Emos TTX201", {ttx201Tx(0xC2, 1, 26.4)}, "TTX201", 26.4});
    cases.push_back({"Hyundai WS SENZOR", {wsSenzorTx(0x8A, 1, -0.1)}, "WS SENZOR", -0.1});
    cases.push_back({"Springfield", {springfieldTx(0xD4, 1, 20.6, 8)}, "PreciseTemp", 20.6});
    cases.push_back({"Esun EN2053", {esunTx(73, 259)}, "EN2053", (73 - 32) / 1.8});
    { Sig s{en2058Tx(0x5441EC, 259.0, 87.0)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"EN2058", s, "four-probe", (259.0 - 32) / 1.8}); }
    { Sig s{marbellaTx(0x683F16, 22.8)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"TFA Marbella", s, "Marbella", 22.8}); }
    { Sig s{emaxTx(1, 0xE41, 72.3, 57)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"Emax W6 T/H", s, "W6-family", (72.3 - 32) / 1.8}); }
    cases.push_back({"Eurochron T/H", {eurochronTx(0x23, -13.3, 43)}, "T/H", -13.3});
    cases.push_back({"Baldr E0666TH", {baldrTx(0x9C, 3, 28.2, 45)}, "E0666TH", 28.2});
    cases.push_back({"Missil ML0757", {missilTx(0x2C, 23.1)}, "ML0757", 23.1});
    cases.push_back({"EFTH-800 (stretched)", {efth800StretchedTx(0x6F4, -18.2, 35)}, "EFTH-800", -18.2});
    cases.push_back({"Rubicson 48942 pool", {rubicsonPoolTx(1, 0x1AE, 26.6)}, "48942", 26.6});
    cases.push_back({"Bresser 3CH (V0)", {bresser3chV0Tx(0x5A, 2, -7.3, 88)}, "3CH (V0)", -7.3});
    { Sig s{wn38Tx(0x002885, 24.5)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"Ecowitt WN38", s, "WN38", 24.5}); }
    { Sig s{wh52Tx(0x0058AC, 20.4, 44)}; s.fsk = true; s.devHz = 40e3; cases.push_back({"Ecowitt WH52", s, "WH52", 20.4}); }
    {   // ★ weather pass 2: the checks restated from the notes, held to the notes' own worked frames
        const uint8_t a[] = {0x01, 0x1E, 0xD6, 0x03, 0x6C, 0xAA}, c[] = {0x01, 0x1E, 0xD6, 0x02, 0xFA, 0xAA};
        CHECK(wx13::tp211bCheck(a, 6) == 0x14FF && wx13::tp211bCheck(c, 6) == 0xC41E, "TP211B check on the notes' frames");
        const uint8_t d[] = {0xE8, 0x00, 0x29, 0x30, 0x17, 0xAA, 0x55, 0xAA}, e[] = {0x25, 0x20, 0x2C, 0xA0, 0x0D, 0xAA, 0x55, 0xAA};
        CHECK(wx13::digestLastFirst(d, 8, 0x98, 0x25) == 0x83 && wx13::digestLastFirst(e, 8, 0x98, 0x25) == 0xBB, "TX-7B digest on the notes' frames");
    }
    {   // ★ inFactory (held out of decodeOne — see vibe_ism_weather15.h): its decoder on a burst built from its facts
        Burst bb; bb.ook = infactoryTx(0x0F, 1, 69.0, 73);
        std::vector<Reading> got;
        CHECK(wx15::infactory(bb, got) && !got.empty() && approx(got[0].tempC, (69.0 - 32) / 1.8, 0.06) && got[0].hum == 73 && got[0].channel == 1,
              "inFactory T/H from its frame facts (%zu readings)", got.size());
        const uint8_t notes[5] = {0x0F, 0x30, 0x5C, 0xE7, 0x61};   // the notes' worked frame: its CRC-4 holds
        uint8_t c[4] = {notes[0], uint8_t((notes[1] & 0x0F) | (notes[4] & 0x0F) << 4), notes[2], notes[3]};
        CHECK(uint8_t(wx::crc4(c, 4, 0x3, 0) ^ (notes[4] >> 4)) == (notes[1] >> 4), "inFactory CRC-4 on the notes' frame");
    }
    printf(" end to end at 2.4 MS/s, +120 kHz, 20 dB-ish SNR\n");
    for (auto& c : cases) {
        c.s.offHz = 120e3;
        const auto x = synth({c.s}, 2.4e6, 0.05 + std::abs(c.s.runs.size() ? 0 : 0) + 0.9, 0.02, 1);
        std::vector<Burst> bs;
        const auto got = runFront(x, 2.4e6, &bs);
        const Reading* r = findModel(got, c.model);
        CHECK(r != nullptr, "%s: not decoded (%zu bursts, %zu readings%s%s)", c.name, bs.size(), got.size(), got.empty() ? "" : " — ", got.empty() ? "" : (got[0].make + " " + got[0].model).c_str());
        if (r && c.temp == c.temp) CHECK(approx(r->tempC, c.temp, 0.051), "%s: %.2f °C, want %.2f", c.name, r->tempC, c.temp);
        if (r) {
            CHECK(approx(r->freqHz, 433.92e6 + 120e3, 12e3), "%s: frequency %.0f", c.name, r->freqHz);
            printf("   %-22s → %s\n", c.name, readable(*r, 1).c_str());
        }
    }
    /* ★★ V12 wM-Bus (2026-10-26): the 868 band's burst channel is ~500 kS/s now (FrontEnd::setChanRate) and the slicer's
     *  smoothing is in µs — every family must slice through it exactly as it does at 250 k. All of them, not only the
     *  868 ones: the slicer is the same code. */
    printf(" end to end through the 868 band's ~500 kS/s channel\n");
    for (auto& c : cases) {
        const auto x = synth({c.s}, 2.4e6, 0.95, 0.02, 1);
        const auto got = runFront(x, 2.4e6, nullptr, 500e3);
        const Reading* r = findModel(got, c.model);
        CHECK(r != nullptr, "%s: not decoded through the 480 kS/s channel (%zu readings)", c.name, got.size());
        if (r && c.temp == c.temp) CHECK(approx(r->tempC, c.temp, 0.051), "%s (480 k): %.2f °C, want %.2f", c.name, r->tempC, c.temp);
    }
    /* ★ V12 2026-11-11: EVERY TPMS MAKE end to end — an encoder per family from its frame facts, modulated into IQ at
     *  2.4 MS/s +120 kHz, through the real front end and every decoder: the right make, the values, the strength of its
     *  check (confirm only for the weak ones), secret, and NO other make claiming it. */
    printf(" TPMS makes end to end\n");
    {
        struct T { const char* name; Runs runs; bool fsk; double chipUs; const char* model; double kpa, tC; bool weak; };
        const std::vector<T> ts = {
            {"Schrader GG4", schraderGG4Tx(0x0ABCDEF, 92, 21), false, 120, "Schrader", 230, 21, false},
            {"Porsche 987", porscheTx(0x1234ABCD, 0x84, 19), true, 52, "Porsche 987", 0x84 * 2.5 - 100, 19, false},
            {"Toyota PMV-C210", toyotaC210Tx(0x0D5AEE3, 165, 69), true, 52, "PMV-C210", (165 * 0.25 - 7) * 6.894757, 29, false},
            {"Toyota PMV-107J", pmv107jTx(0x79E15A0, 0x18, 130, 64), true, 100, "PMV-107J", (130 - 40) * 2.48, 24, false},
            {"Renault", renaultTx(0x87F293, 270, 25), true, 52, "Renault", 270 * 0.75, 25, false},
            {"Hyundai VDO", hyundaiVdoTx(0x9A1B2C3D, 170, 22), true, 52, "Hyundai / Kia", 170 / 5.0 * 6.894757, 22, false},
            {"EGQ Q85", egqQ85Tx(0x0C0FFEE1, 80, 27), true, 52, "Q85", 240, 27, false},
            {"Elantra 2012", elantraTx(0x5A5A1234, 230, 26), true, 52, "Elantra", 230, 26, false},
            {"Schrader EG53MA4", eg53Tx(0x2EAAF9, 88, 77), false, 123, "EG53MA4", 220, 25, true},
            {"Schrader SMD3MA4", smd3Tx(0x3F0650, 7, 164), false, 120, "SMD3MA4", NAN, NAN, true},
            {"Steelmate", steelmateTx(0x1A4E, 83, 25), true, 50, "Steelmate", 83 * 3.125, 25, true},
            {"Jansite Solar", jansiteSolarTx(0x4C2A11, 140, 21), true, 51, "Jansite Solar", 140 * 1.6, 21, false},
            {"Jansite TY02S", jansiteTx(0x55ADE73, 52, 22), true, 52, "TY02S", 52 * 1.7, 22, true},
            {"Nissan (FSK)", smd3Tx(0x6C253C, 5, 4 * (26 + 3)), true, 120, "Nissan", 26 * 6.894757, NAN, true},
            {"GM aftermarket", gmTx(0x787847C1A7ull, 80, 27), false, 120, "GM aftermarket", 220, 27, true},
            {"Honda TRW", hondaTx(0x8D3F6D67, 160, 20), true, 50, "Honda (TRW)", 160 * 0.2 * 6.894757, 20, false},
            {"Gear Hive", gearHiveTx(0x2B4EA1, 3, 18, 33), false, 104, "Gear Hive", 18 * 6.25, 33, true},
            {"SmarTire (pressure)", smartireTx(17489, 0, 92), false, 167, "SmarTire", 92 * 2.5, NAN, true},
            {"SmarTire (temperature)", smartireTx(17489, 1, 24), false, 167, "SmarTire", NAN, 24, true},
            {"EezTire E618", eezTx(0x54E328, 136, 23), false, 50, "EezTire", 340, 23, true},
            {"Sefis M3", sefisTx(4, 0x0C00, 0x48), true, 52, "Sefis", ((1 << 13 | 0x0C00) - 0x0E00) / 102.4, 14 + ((0x48 + 0x00) & 0x0F), false},
            {"Mercedes Sprinter", sprinterTx(0x247E80B6, 179, 22), true, 25, "Sprinter", 179 / 2.75 * 6.894757, 22, false},
            {"BMW Gen5 (Huf)", bmwTx(0x23E136A1, 92, 10), true, 25, "BMW Gen4/Gen5", 92 * 2.45, 10, false},
            {"BMW Gen3", bmwG3Tx(0x1C50F175, 133, 29), true, 52, "BMW Gen3", (133 - 43) * 2.5, 29, false},
            {"AVE", aveTx(0x0A1B2C3D, 95, 19), true, 100, "AVE", 95 * 2.352, 19, false},
            {"Airpuxem", airpuxemTx(0x3344AA55, 240, 21), true, 52, "Airpuxem", 240, 21, false},
            {"TyreGuard 400", tyreGuardTx(0x6B20D21, 232, 7), false, 100, "TyreGuard", 232, 7, false},
            {"Schrader RDC3 moto", motoTx(0x420B3D, 0x2DC, 33), false, 122, "RDC3", 0x2DC * 0.5, 33, false},
            {"TRW Chrysler", trwTx(0x3E52852E, 83, 25), false, 52, "TRW (Chrysler", 83 * 0.4 * 6.894757, 25, false},
            {"Kia Rio III", kiaTx(0x1A2B3C4D, 165, 30), true, 50, "Kia Rio", 165 / 5.0 * 6.894757, 30, true},
            {"Abarth 124", abarthTx(0x0BADCAFE, 160, 23), true, 52, "Abarth 124", 160 * 1.38, 23, true},
            {"Citroen / Jeep", citroenTx(0x7E57AB1E, 170, 24), true, 52, "PSA / Jeep", NAN, 24, true},
            {"Renault 0435R", renault0435RTx(0xA1B2C3, 170, 18), true, 52, "0435R", 170 / 0.75, 18, true},
            {"Ford", fordTx(0x45BB320F, 134, 15), true, 52, "Ford", 134 * 0.25 * 6.894757, 15, true},
            {"Truck", truckTx(0x0581B281, 790, 30), true, 52, "Truck", 790, 30, true},
        };
        for (const T& t : ts) {
            Sig s{repeatRuns(t.runs, 2, 4000)}; s.fsk = t.fsk; s.devHz = 38e3; s.offHz = 120e3;
            std::vector<Burst> bs;
            const auto got = runFront(synth({s}, 2.4e6, 0.6, 0.02, 21), 2.4e6, &bs);
            const Reading* r = findModel(got, t.model);
            CHECK(r != nullptr, "TPMS %s: not decoded (%zu bursts, %zu readings%s%s)", t.name, bs.size(), got.size(),
                  got.empty() ? "" : ": ", got.empty() ? "" : got[0].model.c_str());
            if (!r) continue;
            CHECK(r->kind == "tpms" && r->secret && r->secretId != 0 && r->pubId.empty(), "TPMS %s: secret", t.name);
            CHECK(r->confirm == t.weak, "TPMS %s: confirm %d, want %d (the check's strength)", t.name, int(r->confirm), int(t.weak));
            if (t.kpa == t.kpa) CHECK(approx(r->kpa, t.kpa, 0.01), "TPMS %s: %.2f kPa, want %.2f", t.name, r->kpa, t.kpa);
            else CHECK(r->kpa != r->kpa, "TPMS %s: a pressure where the frame has none or its scale is not known", t.name);
            if (t.tC == t.tC) CHECK(approx(r->tempC, t.tC, 1e-9), "TPMS %s: %.1f °C, want %.1f", t.name, r->tempC, t.tC);
            else CHECK(r->tempC != r->tempC, "TPMS %s: a temperature the frame does not carry", t.name);
            for (const auto& o : got) CHECK(o.kind == "tpms" && o.model == r->model, "TPMS %s: also read as %s %s", t.name, o.kind.c_str(), o.model.c_str());
            printf("   %-18s → %s%s\n", t.name, readable(*r, 1).c_str(), r->confirm ? "  (confirm twice)" : "");
        }
        // ★ ONE FRAME OR TWO (Tracker::accept): a strongly checked make is listed from its first frame; a weakly checked
        //   one only once heard twice alike — and a weak frame heard once takes no nickname (no holes in "TPMS #n")
        {
            std::vector<Reading> v;
            Burst s; s.ook = schraderGG4Tx(0x1111111, 90, 20); tyre::decode(s, v);
            Burst w; w.fsk = fordTx(0x22222222, 130, 15); w.ook = {int(200 * 52)}; tyre::decode(w, v);
            Burst w2; w2.fsk = fordTx(0x33333333, 128, 16); w2.ook = {int(200 * 52)}; tyre::decode(w2, v);
            CHECK(v.size() == 3 && !v[0].confirm && v[1].confirm && v[2].confirm, "confirm setup: %zu readings", v.size());
            if (v.size() == 3) {
                Tracker tr;
                CHECK(tr.accept(v[0], 1.0) && tr.size() == 1, "a strong TPMS frame is listed at once");
                CHECK(!tr.accept(v[2], 2.0) && tr.size() == 1, "a weak TPMS frame heard once is not listed");
                CHECK(!tr.accept(v[1], 3.0) && tr.size() == 1, "nor another");
                CHECK(tr.accept(v[1], 4.0) && tr.size() == 2, "the weak one heard twice alike is listed");
                const std::string j = tr.json(4.0);
                CHECK(j.find("TPMS #2 \xc2\xb7 Ford") != std::string::npos && j.find("TPMS #3") == std::string::npos,
                      "the confirmed weak one is TPMS #2 (the unconfirmed one took no number): %s", j.substr(0, 300).c_str());
            }
        }
        // ★ three frames 11 ms apart in ONE burst, the carrier off between them (the EGQ Q85 on the corpus): the front end's
        //   gated discriminator must still hand the decoders FSK
        {
            Sig s{repeatRuns(egqQ85Tx(0x0C0FFEE1, 80, 27), 3, 11000)}; s.fsk = true; s.devHz = 38e3; s.offHz = -90e3; s.fskOffOverUs = 5000;
            std::vector<Burst> bs;
            const auto got = runFront(synth({s}, 2.4e6, 0.5, 0.02, 22), 2.4e6, &bs);
            CHECK(bs.size() == 1 && !bs[0].fsk.empty(), "Q85 x3 in one burst: %zu bursts, fsk %s", bs.size(), bs.empty() || bs[0].fsk.empty() ? "none" : "yes");
            CHECK(findModel(got, "Q85") != nullptr, "Q85 x3 in one burst: not decoded");
        }
        // and no TPMS from any other family's bursts
        for (auto& c : cases) {
            if (std::string(c.name).rfind("TPMS", 0) == 0) continue;
            const auto got = runFront(synth({c.s}, 2.4e6, 0.95, 0.02, 1), 2.4e6);
            for (const auto& o : got) CHECK(o.kind != "tpms", "%s read as a tyre: %s", c.name, o.model.c_str());
        }
    }
    // the TPMS values exactly — and a CRC-checked make is trusted from ONE frame (no confirm flag)
    {
        Sig s{schraderGG4Tx(0x1223344, 88, 18)}; s.offHz = -60e3;
        const auto got = runFront(synth({s}, 2.4e6, 1.0, 0.02, 2), 2.4e6);
        const Reading* r = findModel(got, "Schrader");
        CHECK(r && approx(r->kpa, 220, 1e-9) && !r->confirm && r->secret && r->pubId.empty(), "TPMS Schrader: 220 kPa, one frame, secret");
        Sig q{porscheTx(0x55667788, 0x80, 21)}; q.fsk = true; q.devHz = 40e3; q.offHz = 75e3;
        const auto g2 = runFront(synth({q}, 2.4e6, 1.0, 0.02, 3), 2.4e6);
        const Reading* p = findModel(g2, "Porsche 987");
        CHECK(p && approx(p->kpa, 0x80 * 2.5 - 100, 1e-9) && approx(p->tempC, 21, 0), "TPMS Porsche 987: %.1f kPa", p ? p->kpa : -1.0);
    }

    // 3. Drift: ±150 kHz around the band centre, and the capture rates the radios run (Oregon v3, the slowest-edged)
    printf(" drift and capture rates\n");
    {
        const Runs o = oregonV3(withChecksum(oregonNibbles("F824" "1" "22" "0" "571" "0" "45" "0"), 17));
        int ok = 0, n = 0;
        for (double off = -150e3; off <= 150e3; off += 25e3) {
            if (std::fabs(off) < 20e3) continue;
            Sig s{o}; s.offHz = off; ++n;
            if (findModel(runFront(synth({s}, 2.4e6, 0.5, 0.02, uint32_t(off + 1e6)), 2.4e6), "THGR810")) ++ok;
        }
        CHECK(ok == n, "drift: %d of %d offsets decoded", ok, n);
        printf("   drift −150…+150 kHz: %d/%d\n", ok, n);
        const double rates[] = {1.024e6, 2.048e6, 2.4e6, 2.56e6, 3.0e6, 6.0e6, 10.0e6};
        for (double rt : rates) {
            Sig s{wh1080("a1820d5a0306004e08d3")}; s.offHz = std::min(150e3, rt * 0.3);
            const bool got = findModel(runFront(synth({s}, rt, 0.5, 0.02, 7), rt), "WH1080") != nullptr;
            Sig s2{o}; s2.offHz = -std::min(150e3, rt * 0.3);
            const bool got2 = findModel(runFront(synth({s2}, rt, 0.5, 0.02, 8), rt), "THGR810") != nullptr;
            CHECK(got && got2, "rate %.3f MS/s: WH1080 %d, Oregon %d", rt / 1e6, got, got2);
        }
    }

    // 4. SNR: Oregon v3 and WH1080 at falling signal levels (noise σ 0.02 per component)
    printf(" sensitivity\n");
    {
        const Runs o = oregonV3(withChecksum(oregonNibbles("F824" "1" "22" "0" "571" "0" "45" "0"), 17));
        for (double amp : {0.1, 0.03, 0.015, 0.008, 0.005}) {
            int ok = 0;
            for (int k = 0; k < 6; ++k) { Sig s{o}; s.offHz = 90e3; s.amp = amp; if (findModel(runFront(synth({s}, 2.4e6, 0.4, 0.02, uint32_t(100 + k)), 2.4e6), "THGR810")) ++ok; }
            // ★ SNR in the 250 kHz channel: amp² / (2σ² × 250k / 2.4M)
            const double snr = 10 * std::log10(amp * amp / (2 * 0.02 * 0.02 * 250e3 / 2.4e6));
            printf("   Oregon amp %.3f (channel SNR %+.1f dB): %d/6\n", amp, snr, ok);
            if (amp >= 0.015) CHECK(ok == 6, "Oregon at amp %.3f: %d/6", amp, ok);
        }
    }

    // 5. Several transmitters at once, at different frequencies
    {
        Sig a{oregonV3(withChecksum(oregonNibbles("F824" "3" "11" "0" "052" "8" "90" "0"), 17))}; a.offHz = -200e3;
        Sig b{wh1080("a1820d5a0306004e08d3")}; b.offHz = 60e3; b.startS = 0.08;
        Sig c{fixedCodeTx(0x123458)}; c.offHz = 300e3; c.startS = 0.06;
        const auto got = runFront(synth({a, b, c}, 2.4e6, 0.8, 0.02, 9), 2.4e6);
        CHECK(findModel(got, "THGR810") && findModel(got, "WH1080") && findModel(got, "Doorbell"), "three at once: %zu readings", got.size());
        const Reading* ao = findModel(got, "THGR810");
        CHECK(ao && approx(ao->tempC, -25.0, 1e-9), "three at once: Oregon −25.0 °C");
    }

    /* 5b. ★ THE FRONT END'S OPENING AND WIDE FSK (2026-11-12, docs/v12/ISM-DECODER.md §front end). A burst on the air
     *  from the FIRST sample — inside the detector's 64-frame floor seed (~20 ms at 2.4 MS/s, ~65 ms at 250 kS/s) — used
     *  to be learnt as floor and never found; now the seed is the median of those frames and they are looked back over. */
    printf(" front end: a burst from the first sample, wide-deviation FSK\n");
    {
        Sig a{schraderGG4Tx(0x1223344, 88, 18)}; a.offHz = -60e3; a.startS = 0.0;
        const auto g1 = runFront(synth({a}, 2.4e6, 0.3, 0.02, 41), 2.4e6);
        CHECK(findModel(g1, "Schrader") != nullptr, "a Schrader frame from sample 0 (inside the floor seed) at 2.4 MS/s: not decoded");
        Sig b{schraderGG4Tx(0x1223344, 88, 18)}; b.offHz = 40e3; b.startS = 0.004;
        const auto g2 = runFront(synth({b}, 2.4e6, 0.3, 0.02, 42), 2.4e6);
        CHECK(findModel(g2, "Schrader") != nullptr, "a Schrader frame 4 ms in (inside the floor seed): not decoded");
        /* a 250 kS/s capture (the corpus' rate): the window is 65 ms; a WH2 (~100 ms) 40 ms in. ★ A burst filling over HALF
         *  the window is still learnt as floor (the seed is a median — see Detector::kSeedQ): not tested, not claimed. */
        Sig c{wh2(0x1A5, 21.3, 55)}; c.offHz = 30e3; c.startS = 0.040; c.amp = 0.3;
        const auto g3 = runFront(synth({c}, 250e3, 0.4, 0.02, 43), 250e3);
        const Reading* r3 = findModel(g3, "WH2");
        CHECK(r3 && approx(r3->tempC, 21.3, 0.051), "a WH2 40 ms in (inside the floor seed) at 250 kS/s: %s", r3 ? "wrong value" : "not decoded");
        // and the seed must not invent bursts: noise that starts with a strong burst, then 3 s of nothing
        std::vector<Burst> bs;
        const auto g4 = runFront(synth({a}, 2.4e6, 3.0, 0.02, 44), 2.4e6, &bs);
        CHECK(bs.size() == 1 && g4.size() >= 1, "a burst at sample 0 then noise: %zu bursts (want 1), %zu readings", bs.size(), g4.size());
        /* a steady spur on the air from sample 0 is FLOOR (the seed's busy-stretch rule leaves a still bin alone), so it
         *  opens nothing — and a Schrader beside it, 40 ms in, is still read */
        Sig cw; cw.runs = {2000000}; cw.offHz = 170e3; cw.startS = 0.0; cw.amp = 0.5;
        Sig sc{schraderGG4Tx(0x1223344, 88, 18)}; sc.offHz = -150e3; sc.startS = 0.6;
        std::vector<Burst> b5;
        const auto g5 = runFront(synth({cw, sc}, 2.4e6, 1.5, 0.02, 48), 2.4e6, &b5);
        CHECK(b5.size() == 1 && findModel(g5, "Schrader"), "a spur from sample 0: %zu bursts (want 1, the Schrader), Schrader %s",
              b5.size(), findModel(g5, "Schrader") ? "read" : "lost");
    }
    {
        /* wide deviation: a Toyota PMV-C210 at ±75 kHz (the old captures the detector split into two silent tones) and an
         *  emonTx (RFM12) at ±90 kHz — one channel at the tones' midpoint, mixed wide; and narrow FSK unchanged */
        Sig t{repeatRuns(toyotaC210Tx(0x0D5AEE3, 165, 69), 2, 4000)}; t.fsk = true; t.devHz = 75e3; t.offHz = 120e3;
        std::vector<Burst> bs;
        const auto g1 = runFront(synth({t}, 2.4e6, 0.5, 0.02, 45), 2.4e6, &bs);
        CHECK(findModel(g1, "PMV-C210") != nullptr, "Toyota PMV-C210 at ±75 kHz: not decoded (%zu bursts)", bs.size());
        CHECK(bs.size() == 1 && bs[0].fskDevHz > 55e3, "Toyota at ±75 kHz: %zu bursts, deviation %.0f Hz (want one burst, ~75 kHz)",
              bs.size(), bs.empty() ? 0.0 : double(bs[0].fskDevHz));
        std::vector<uint8_t> by = {0xD2, 0x08, 26};
        const int w[13] = {7, 0, 0, 0, 23665, 3000, 3000, 3000, 3000, 3000, 3000, 1, 0};
        for (int v : w) { by.push_back(uint8_t(v)); by.push_back(uint8_t(v >> 8)); }
        const uint16_t c16 = kit::crc16r(by.data(), by.size(), 0xA001, 0xFFFF); by.push_back(uint8_t(c16)); by.push_back(uint8_t(c16 >> 8));
        Bits c = hb(0xAAAAAA, 24); append(c, hb(0x2D, 8)); append(c, bytesToBits(by)); append(c, hb(0xAA, 8));
        Sig e{fskNrz(c, 2e6 / (49230 + 49261))}; e.fsk = true; e.devHz = 90e3; e.offHz = 150e3;
        const auto g2 = runFront(synth({e}, 2.4e6, 0.3, 0.02, 46), 2.4e6);
        CHECK(findModel(g2, "emonTx") != nullptr, "emonTx at ±90 kHz: not decoded");
        Sig n{repeatRuns(toyotaC210Tx(0x0D5AEE3, 165, 69), 2, 4000)}; n.fsk = true; n.devHz = 20e3; n.offHz = -120e3;
        CHECK(findModel(runFront(synth({n}, 2.4e6, 0.5, 0.02, 47), 2.4e6), "PMV-C210") != nullptr, "Toyota at ±20 kHz: not decoded");
    }

    // 6. Pure noise: nothing — 20 s at 2.4 MS/s, two seeds; and a CW carrier that never stops
    printf(" false positives\n");
    {
        size_t total = 0, bursts = 0;
        for (uint32_t seed : {11u, 12u}) {
            std::vector<Burst> bs;
            total += runFront(synth({}, 2.4e6, 10.0, 0.02, seed), 2.4e6, &bs).size();
            bursts += bs.size();
        }
        CHECK(total == 0, "pure noise decoded %zu readings", total);
        printf("   20 s of noise: %zu bursts detected, %zu readings\n", bursts, total);
        Sig cw; cw.runs = {3000000}; cw.offHz = 170e3; cw.startS = 0.01;
        CHECK(runFront(synth({cw}, 2.4e6, 3.5, 0.02, 13), 2.4e6).empty(), "a CW carrier decoded as something");
    }

    // 7. PRIVACY: the JSON never carries a TPMS ID, a fob's serial or hop code, or a fixed code
    // ★ SUSPECTED KEY FOBS (FobWatch) — modelled on Stuart's car key as recorded 2026-10-25 (FSK ±42.7 kHz, Manchester
    //   200 µs half-bits after an alternating preamble, 68 ms frames, three 161 ms apart). Never a protocol: the shape.
    // ★ FALSE DECODES SEEN ON THE PI 500's 868 BAND (2026-10-25) — each must now be refused
    printf(" false decodes refused\n");
    {
        Reading r; r.make = "AcuRite"; r.kind = "weather";
        CHECK(!bandPlausible(r, 868.3e6) && bandPlausible(r, 433.92e6), "band: AcuRite refused at 868, kept at 433.92");
        Reading t; t.kind = "tpms"; Reading lc; lc.make = "La Crosse"; lc.kind = "weather";
        CHECK(!bandPlausible(t, 868.95e6) && bandPlausible(lc, 868.3e6), "band: TPMS refused at 868, La Crosse kept there");
        CHECK(!bandPlausible(t, 915.0e6) && bandPlausible(t, 314.98e6) && bandPlausible(t, 433.92e6) && bandPlausible(t, 434.1e6),
              "band: TPMS at 315 and 433-434 only (refused at 915)");
        // the rain gauge: ONE good frame is no longer enough (three repeats are sent; two must agree)
        std::vector<uint8_t> by = hexBytes("A2 30 01 00 00 01 0B 00");     // 139 tips
        for (int i = 3; i < 7; ++i) if (!evenParityOk(by[size_t(i)])) by[size_t(i)] ^= 0x80;
        unsigned sum = 0; for (int i = 0; i < 7; ++i) sum += by[size_t(i)]; by[7] = uint8_t(sum);
        Tx one; one.space(2250); for (int i = 0; i < 4; ++i) { one.mark(600); one.space(600); }
        for (uint8_t x : bytesToBits(by)) { if (x) { one.mark(400); one.space(225); } else { one.mark(250); one.space(400); } }
        one.space(2250);
        Burst b1; b1.ook = one.r; std::vector<Reading> o1; acurite::decodePwm(b1, o1);
        CHECK(o1.empty(), "rain gauge: a single frame decoded (%zu)", o1.size());
        Burst b3; b3.ook = acuritePwm(by); std::vector<Reading> o3; acurite::decodePwm(b3, o3);
        CHECK(o3.size() == 1 && o3[0].model == "00899 rain gauge", "rain gauge: three repeats still decode (%zu)", o3.size());
        // an impossible tip count (here > 100 000) is refused even when repeated
        std::vector<uint8_t> big = hexBytes("A2 30 01 FF FF FF FF 00");
        for (int i = 3; i < 7; ++i) if (!evenParityOk(big[size_t(i)])) big[size_t(i)] ^= 0x80;
        sum = 0; for (int i = 0; i < 7; ++i) sum += big[size_t(i)]; big[7] = uint8_t(sum);
        Burst bb; bb.ook = acuritePwm(big); std::vector<Reading> ob; acurite::decodePwm(bb, ob);
        CHECK(ob.empty(), "rain gauge: an impossible tip count decoded (%s)", ob.empty() ? "" : ob[0].extra.c_str());
    }

    printf(" suspected key fobs\n");
    {
        // one frame: 16 bits of preamble (1010…), then a fixed made-up payload, Manchester, 200 µs halves = 2.5 kbit/s
        auto keyFrame = []() {
            Bits b; for (int i = 0; i < 16; ++i) b.push_back(i & 1);
            const Bits p = bytesToBits(hexBytes("3C 96 A5 0F E1 72 5B C8 19 D4 6E 0B 93 A7 2D F0 58"));
            b.insert(b.end(), p.begin(), p.end());
            Tx tx; manchesterTx(tx, b, 200, 0); return tx.r;
        };
        const Runs fr = keyFrame();
        // END TO END: three frames through the real front end at 2.4 MS/s → bursts the decoders refuse, FobWatch counts ONE press
        {
            std::vector<Sig> sigs;
            for (int k = 0; k < 3; ++k) { Sig s; s.runs = fr; s.fsk = true; s.devHz = 42.7e3; s.offHz = 214e3; s.amp = 0.3; s.startS = 0.05 + 0.161 * k; sigs.push_back(s); }
            std::vector<Burst> bs;
            const auto x = synth(sigs, 2.4e6, 0.7, 0.01, 77);
            const auto dec = runFront(x, 2.4e6, &bs);
            CHECK(dec.empty(), "fob: a protocol decoder claimed the key (%zu)", dec.size());
            double T = 0, len = 0; size_t cand = 0;
            for (const Burst& b : bs) if (FobWatch::candidate(b, T, len)) ++cand;
            CHECK(cand >= 3, "fob: %zu of %zu bursts look like a key frame (T %.0f µs, %.1f ms)", cand, bs.size(), T, len);
            FobWatch fw; int presses = 0; Reading got;
            for (const Burst& b : bs) { Reading r; if (fw.offer(b, 433.92e6, r)) { ++presses; got = r; } }
            CHECK(presses == 1, "fob: three frames are %d presses, want 1", presses);
            CHECK(got.kind == "suspectfob" && got.secret && approx(got.freqHz, 433.92e6 + 214e3, 10e3), "fob: the reading (%s, %.0f Hz)",
                  got.kind.c_str(), got.freqHz);
            Tracker tr; tr.accept(got, 1.0);
            const std::string j = tr.json(1.0);
            CHECK(j.find("Suspected key fob #1 \xc2\xb7 button press") != std::string::npos && j.find("\"kind\":\"suspectfob\"") != std::string::npos,
                  "fob: the line %s", j.c_str());
            CHECK(j.find("\"id\"") == std::string::npos && j.find("3C96") == std::string::npos, "fob: an id or bits in the JSON");
        }
        // THE RULES, on bursts made directly (seconds of timing without seconds of IQ)
        auto frame = [&](double t, double offHz, double lvl = -10) {
            Burst b; b.tSec = t; b.offHz = offHz; b.fsk = fr; b.fskDevHz = 42.7e3; b.levelDb = float(lvl); b.noiseDb = -45; return b;
        };
        auto count = [&](const std::vector<Burst>& v, FobWatch& fw) { int n = 0; for (const Burst& b : v) { Reading r; if (fw.offer(b, 433.92e6, r)) ++n; } return n; };
        {
            FobWatch fw; std::vector<Burst> v;
            for (int k = 0; k < 6; ++k) v.push_back(frame(1.0 + 1.2 * k, 360e3));          // a sensor: one frame every 1.2 s
            CHECK(count(v, fw) == 0, "fob: single frames every 1.2 s counted as presses");
        }
        {
            FobWatch fw; std::vector<Burst> v;
            for (int k = 0; k < 12; ++k) v.push_back(frame(1.0 + 0.161 * k, 214e3));        // a held button
            CHECK(count(v, fw) == 1, "fob: a held button is not one press");
        }
        {
            FobWatch fw; std::vector<Burst> v;
            for (double t0 : {1.0, 2.3}) for (int k = 0; k < 3; ++k) v.push_back(frame(t0 + 0.161 * k, 214e3));   // 1.3 s apart
            CHECK(count(v, fw) == 2, "fob: two presses 1.3 s apart are not two");
        }
        {
            FobWatch fw; std::vector<Burst> v;                                              // overload images ±120 kHz
            for (int k = 0; k < 3; ++k) { v.push_back(frame(1.0 + 0.161 * k, 214e3)); v.push_back(frame(1.001 + 0.161 * k, 94e3, -12)); v.push_back(frame(1.002 + 0.161 * k, 334e3, -12)); }
            CHECK(count(v, fw) == 1, "fob: a press and its images are not one press");
        }
        {
            FobWatch fw; std::vector<Burst> v;                                              // presses on a 10 s timer = a sensor
            for (int p = 0; p < 5; ++p) for (int k = 0; k < 2; ++k) v.push_back(frame(1.0 + 10.0 * p + 0.161 * k, 500e3));
            const int n = count(v, fw);
            CHECK(n == 3, "fob: a 10 s timer gave %d presses before it was recognised, want 3", n);
            CHECK(fw.takePeriodic().size() == 1, "fob: the timer was not reported");
        }
        {
            FobWatch fw; Burst b = frame(1.0, 214e3); b.fsk.clear();                         // OOK: never
            Burst b2 = b; b2.tSec = 1.161;
            CHECK(count({b, b2}, fw) == 0, "fob: OOK bursts counted");
            Burst w = frame(2.0, 214e3, -38); Burst w2 = frame(2.161, 214e3, -38);          // 7 dB over the noise: too weak to call
            CHECK(count({w, w2}, fw) == 0, "fob: a 7 dB burst counted");
        }
    }

    printf(" privacy\n");
    {
        Tracker tr;
        std::vector<Reading> v;
        Burst kb; kb.ook = keeloqTx(0xDEADBEEF, 0x0ABCDEF, 0x3, true); keeloq::decode(kb, v);
        Burst fb; fb.ook = fixedCodeTx(0xA5C3E8); fixedcode::decode(fb, v);
        Burst tb; tb.ook = schraderGG4Tx(0x1223344, 88, 18); tyre::decode(tb, v);
        Burst tb2; tb2.ook = schraderGG4Tx(0x9AABBCC, 92, 20); tyre::decode(tb2, v);
        CHECK(v.size() == 4, "privacy setup: %zu readings", v.size());
        for (int pass = 0; pass < 2; ++pass) for (const auto& r : v) tr.accept(r, 10.0 + pass);
        const std::string j = tr.json(12.0);
        const char* banned[] = {"DEADBEEF", "deadbeef", "ABCDEF", "abcdef", "A5C3E", "a5c3e", "1223344", "9AABBCC", "9aabbcc",
                                "3735928559", "11259375", "10863592", "19018564", "162184140"};
        for (const char* s : banned) CHECK(j.find(s) == std::string::npos, "privacy: the JSON carries %s", s);
        CHECK(j.find("TPMS #1") != std::string::npos && j.find("TPMS #2") != std::string::npos, "privacy: two cars, two nicknames");
        CHECK(j.find("Key fob #1") != std::string::npos && j.find("button 1+2") != std::string::npos && j.find("battery low") != std::string::npos,
              "privacy: the fob line");
        CHECK(j.find("Doorbell / remote #1") != std::string::npos, "privacy: the remote line");
        CHECK(j.find("\"id\"") == std::string::npos, "privacy: an id field on a secret kind");
        printf("   %s\n", j.substr(0, 400).c_str());
        // the same car again → the same nickname; a NEW server (new salt) numbers afresh but never shows the ID either
        Tracker tr2;
        tr2.accept(v[3], 1); tr2.accept(v[3], 2);
        CHECK(tr2.json(3).find("TPMS #1") != std::string::npos, "privacy: numbering is per server");
        // a weather sensor DOES carry its channel and short ID
        Tracker tw; Reading w; w.kind = "weather"; w.make = "Oregon Scientific"; w.model = "THGR810"; w.channel = 2; w.pubId = "6B";
        w.tempC = 18.4; w.hum = 62; tw.accept(w, 1);
        const std::string wj = tw.json(1);
        CHECK(wj.find("Oregon Scientific THGR810 \xc2\xb7 18.4 \xc2\xb0" "C \xc2\xb7 62 % RH \xc2\xb7 ch 2") != std::string::npos, "the weather line: %s", wj.c_str());
        CHECK(wj.find("\"id\":\"6B\"") != std::string::npos, "the weather ID");
    }

    // 8. Repeats fold; units
    {
        Tracker tr; Reading w; w.kind = "weather"; w.make = "Fine Offset"; w.model = "WH2"; w.pubId = "1A5"; w.tempC = 21.3; w.hum = 55;
        tr.accept(w, 1.0); tr.accept(w, 1.5); tr.accept(w, 2.0);
        CHECK(tr.size() == 1 && tr.json(2).find("\"count\":1") != std::string::npos, "repeats fold into one heard");
        tr.accept(w, 60.0);
        CHECK(tr.json(60).find("\"count\":2") != std::string::npos, "a minute later counts again");
        Reading t; t.kind = "tpms"; t.secret = true; t.make = "Schrader"; t.model = "Schrader"; t.kpa = 220; t.tempC = 18;
        CHECK(readable(t, 2).find("32 PSI") != std::string::npos, "PSI by default: %s", readable(t, 2).c_str());
        Units kp; kp.pressure = 1; CHECK(readable(t, 2, kp).find("220 kPa") != std::string::npos, "kPa");
        Units br; br.pressure = 2; CHECK(readable(t, 2, br).find("2.20 bar") != std::string::npos, "bar");
        Reading a; a.kind = "weather"; a.make = "Fine Offset"; a.model = "WH1080"; a.windKmh = 14; a.windDir = 225; a.rainMm = 2.3; a.tempC = 11.2;
        CHECK(readable(a, 0) == "Fine Offset WH1080 \xc2\xb7 11.2 \xc2\xb0" "C \xc2\xb7 wind 14 km/h SW \xc2\xb7 rain 2.3 mm", "the wind line: %s", readable(a, 0).c_str());
        Units mph; mph.mph = true; CHECK(readable(a, 0, mph).find("wind 9 mph SW") != std::string::npos, "mph");
        // ★ 2026-11-12: rain SINCE LISTENING — the gauge's own figure is its total since new batteries (2754.3 mm)
        Tracker tg; Reading g = a; g.rainMm = 2754.3;
        tg.accept(g, 1.0);
        CHECK(tg.json(1).find("rain 0.0 mm since listening") != std::string::npos && tg.json(1).find("\"rain\":2754.3") != std::string::npos,
              "rain since listening starts at 0, the total still sent: %s", tg.json(1).c_str());
        g.rainMm = 2755.2; tg.accept(g, 70.0);
        CHECK(tg.json(70).find("rain 0.9 mm since listening") != std::string::npos && tg.json(70).find("\"rainNew\":0.9") != std::string::npos,
              "0.9 mm more has fallen: %s", tg.json(70).c_str());
        g.rainMm = 0.3; tg.accept(g, 140.0);
        CHECK(tg.json(140).find("rain 0.0 mm since listening") != std::string::npos, "a total that went DOWN (new batteries) starts again, never negative");
    }

    // 9. Bands: landing by location, reachability
    {
        auto all = [](const Band&) { return true; };
        CHECK(std::string(landingBand(52.2, -0.9, all)->id) == "433", "UK lands on 433.92");
        // ★ V12 2026-11-12: the Americas, Australia and Asia land on their MESH band
        CHECK(std::string(landingBand(40.7, -74.0, all)->id) == "907", "US (New York) lands on 907 (Meshtastic US LongFast)");
        CHECK(std::string(landingBand(-22.62, -48.63, all)->id) == "923", "Brazil (Kiko, GG33if) lands on 923 (MeshCore Brasil)");
        CHECK(std::string(landingBand(-33.87, 151.21, all)->id) == "920", "Australia (Sydney) lands on 920 (Meshtastic ANZ)");
        CHECK(std::string(landingBand(-36.85, 174.76, all)->id) == "920", "New Zealand (Auckland) lands on 920");
        CHECK(std::string(landingBand(35.68, 139.69, all)->id) == "923", "Japan (Tokyo) lands on 923 (AS923, Meshtastic JP)");
        CHECK(std::string(landingBand(25.03, 121.56, all)->id) == "923", "Taiwan lands on 923");
        // ★ beta72: China and India land on their own blocks (CN470 / IN865), not 433.92
        CHECK(std::string(landingBand(39.9, 116.4, all)->id) == "479", "mainland China (Beijing) is not AS923: 479 (CN470)");
        CHECK(std::string(landingBand(31.23, 121.47, all)->id) == "479", "Shanghai (121.5° E) is China too");
        CHECK(std::string(landingBand(37.57, 126.98, all)->id) == "923", "Seoul stays AS923: 923");
        CHECK(std::string(landingBand(28.61, 77.21, all)->id) == "865", "India (Delhi) lands on 865 (IN865)");
        CHECK(std::string(landingBand(19.08, 72.88, all)->id) == "865", "India (Mumbai) lands on 865");
        CHECK(std::string(landingBand(24.86, 67.0, all)->id) == "433", "Karachi (outside the India box) stays 433.92");
        auto noCn = [](const Band& b) { return std::string(b.id) != "479"; };
        CHECK(std::string(landingBand(39.9, 116.4, noCn)->id) == "433", "China on a radio without 479 falls to 433.92");
        CHECK(std::string(landingBand(NAN, NAN, all)->id) == "433", "no position lands on 433.92");
        CHECK(regionAt(9.93, -84.08) == Region::NorthAmerica && regionAt(-34.6, -58.4) == Region::SouthAmerica
              && regionAt(52.2, -0.9) == Region::Other && regionAt(NAN, 1) == Region::Unknown, "regions: Costa Rica, Buenos Aires, UK, none");
        auto noMesh = [](const Band& b) { return std::string(b.id) == "315" || std::string(b.id) == "915"; };
        CHECK(std::string(landingBand(40.7, -74.0, noMesh)->id) == "315", "US without the mesh bands → 315");
        auto only433 = [](const Band& b) { return std::string(b.id) == "433"; };
        CHECK(std::string(landingBand(-22.62, -48.63, only433)->id) == "433", "a radio reaching only 433 still lands, anywhere");
        // ★ the step order is frequency order, ≤ 64 bands (every client's bound since beta72; it was 8), names ≤ 40 characters
        double lastHz = 0; bool ordered = true, shortNames = true;
        for (const auto& b : bands()) { ordered = ordered && b.centreHz > lastHz; lastHz = b.centreHz; shortNames = shortNames && std::strlen(b.name) <= 40; }
        CHECK(ordered && bands().size() <= 64 && bands().size() >= 17 && shortNames, "%zu bands in frequency order, names short enough for every client", bands().size());
        CHECK(exactAllowed(*bandById("923"), 923.125e6) && exactAllowed(*bandById("907"), 902.0e6) && !exactAllowed(*bandById("923"), 929e6)
              && !exactAllowed(*bandById("907"), 900e6) && exactAllowed(*bandById("910"), 912.0e6) && exactAllowed(*bandById("920"), 915.0e6)
              && !exactAllowed(*bandById("920"), 914.9e6) && !exactAllowed(*bandById("923"), 914.0e6) && exactAllowed(*bandById("923"), 928.0e6),
              "exactAllowed: 906/910/915 take 902–928 MHz, 920/923 take 915–928 (Brazil, AU/NZ, AS923), nothing outside");
        CHECK(std::string(bandById("923")->name) == "923 MHz ISM (MeshCore BR/AU, AS923)", "923's readout: %s", bandById("923")->name);
        {   // ★ beta72 (Stuart 11-13): every band names where it is used — the BANDS list's second line
            bool reg = true; for (const auto& b : bands()) reg = reg && b.region && *b.region && std::strlen(b.region) <= 48 && !std::strchr(b.region, '"');
            CHECK(reg, "every band has a region (≤ 48 characters, JSON-safe) for the BANDS list");
        }
        // ★ beta72: the eight beta71 bands are untouched (on-air tested; background profiles name them)
        CHECK(bandById("315")->centreHz == 315.00e6 && bandById("433")->centreHz == 433.92e6 && bandById("868")->centreHz == 868.60e6
              && bandById("907")->centreHz == 906.60e6 && bandById("910")->centreHz == 910.40e6 && bandById("915")->centreHz == 915.00e6
              && bandById("920")->centreHz == 920.65e6 && bandById("923")->centreHz == 923.30e6, "beta71's eight bands keep their centres");
        CHECK(exactAllowed(*bandById("479"), 470e6) && !exactAllowed(*bandById("479"), 469.9e6) && exactAllowed(*bandById("865"), 864.875e6)
              && exactAllowed(*bandById("904"), 903.9e6) && !exactAllowed(*bandById("904"), 901.9e6), "exactAllowed: the world blocks' allocations");
        auto none = [](const Band&) { return false; };
        CHECK(landingBand(52.2, -0.9, none) == nullptr, "an HF+ (no band) has no landing");
    }

    // 10. CPU: the front end over 10 s of a busy 433 band at 2.4 MS/s
    {
        std::vector<Sig> sigs;
        for (int k = 0; k < 10; ++k) { Sig s{k % 2 ? wh1080("a1820d5a0306004e08d3") : oregonV3(withChecksum(oregonNibbles("F824" "1" "22" "0" "571" "0" "45" "0"), 17))};
                                       s.offHz = -330e3 + 60e3 * k; s.startS = 0.3 + k * 0.9; sigs.push_back(s); }   // ★ none at DC (the guard)
        const auto x = synth(sigs, 2.4e6, 10.0, 0.02, 21);
        const auto t0 = std::chrono::steady_clock::now();
        std::vector<Burst> bs;
        const auto got = runFront(x, 2.4e6, &bs);
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        printf(" CPU: 10 s of capture at 2.4 MS/s (10 bursts) in %.3f s = %.1f %% of one core on this machine; %zu decoded\n",
               sec, sec * 10.0, got.size());
        CHECK(got.size() >= 10, "CPU run decoded %zu of 10", got.size());   // ★ a burst may decode twice (a repeat): the tracker folds it
    }

    // 11. ★ THE SERVICE'S THREADS (2026-10-31, the Pi 2 split): detector, mixer and slicer each on their own thread give
    //     the very bursts the inline front end gives — same times, frequencies, run lists and readings
    {
        std::vector<Sig> sigs;
        for (int k = 0; k < 10; ++k) { Sig s{k % 2 ? wh1080("a1820d5a0306004e08d3") : oregonV3(withChecksum(oregonNibbles("F824" "1" "22" "0" "571" "0" "45" "0"), 17))};
                                       s.offHz = -330e3 + 60e3 * k; s.startS = 0.3 + k * 0.9; sigs.push_back(s); }
        const auto x = synth(sigs, 2.4e6, 10.0, 0.02, 21);
        const Band* b433 = bandById("433");
        auto key = [](const Burst& b, const std::vector<Reading>& r) {
            char k[96]; std::snprintf(k, sizeof k, "%.6f %.1f %.2f %zu %zu|", b.tSec, b.offHz, double(b.levelDb), b.ook.size(), b.fsk.size());
            std::string s = k; for (int d : b.ook) s += std::to_string(d) + ","; for (const auto& x : r) s += "|" + readable(x, 0); return s;
        };
        // inline, limited to the band as the service limits it
        std::vector<std::string> want;
        {
            FrontEnd fe(2.4e6); fe.setDcGuardHz(15e3);
            const double mid = b433->centreHz - 433.92e6, half = b433->needHz + 40e3;
            fe.setUsableHz(mid - half, mid + half);
            auto on = [&](const Burst& b) { std::vector<Reading> r; Service::decodeBurst(b, 433.92e6, r); want.push_back(key(b, r)); };
            for (size_t i = 0; i < x.size(); i += 76800) fe.feed(x.data() + i, std::min<size_t>(76800, x.size() - i), on);
            fe.flush(on);
        }
        std::vector<std::string> got;
        std::mutex gm;
        {
            Service sv;
            sv.setLossless(true);
            sv.setLora(false, 0);
            sv.setTap([&](const Burst& b, const std::vector<Reading>& r) { std::lock_guard<std::mutex> g(gm); got.push_back(key(b, r)); });
            sv.start(*b433, 433.92e6, 2.4e6);
            for (size_t i = 0; i < x.size(); i += 76800) sv.feed(x.data() + i, std::min<size_t>(76800, x.size() - i));
            sv.endOfStream();
            for (int w = 0; w < 3000 && !sv.idle(); ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            CHECK(sv.idle(), "the service drained");
            CHECK(sv.droppedBlocks() == 0, "lossless: nothing dropped (%llu)", (unsigned long long)sv.droppedBlocks());
            const std::string rep = sv.report();
            CHECK(rep.find("\"drops\":[0,0,0]") != std::string::npos, "the report says what each stage dropped");
            sv.stop();
        }
        CHECK(!want.empty() && got == want, "threads = inline: %zu bursts against %zu, identical", got.size(), want.size());
        printf(" threads: %zu bursts through vibe-ism / vibe-ism2 / vibe-ism3, identical to inline\n", got.size());

        // 12. ★ A DROPPED BLOCK BEFORE THE MIXER: the channels open across the hole are abandoned (never stitched over
        //     it), the mixer counts the gap, and every burst wholly after it is exactly what it would have been
        Detector det(2.4e6); det.setDcGuardHz(15e3);
        struct Job { uint64_t start; size_t off, n; std::vector<ChanEvent> ev; };
        std::vector<Job> jobs;
        for (size_t i = 0; i < x.size(); i += 76800) {
            Job j; j.start = det.total(); j.off = i; j.n = std::min<size_t>(76800, x.size() - i);
            det.feed(x.data() + i, j.n, j.ev, nullptr); jobs.push_back(std::move(j));
        }
        auto runMix = [&](size_t skip, uint64_t* gaps) {
            ChanMixer mx(2.4e6);
            std::vector<std::pair<double, size_t>> out;   // (start time, samples)
            for (size_t k = 0; k < jobs.size(); ++k) {
                if (k == skip) continue;
                mx.feed(x.data() + jobs[k].off, jobs[k].n, jobs[k].start, jobs[k].ev.data(), jobs[k].ev.size(),
                        [&](RawBurst&& r) { out.push_back({r.tSec, r.bb.size()}); });
            }
            if (gaps) *gaps = mx.gaps();
            return out;
        };
        const auto all = runMix(size_t(-1), nullptr);
        // the block holding the 4th burst's start (0.3 + 3 × 0.9 = 3.0 s)
        const size_t skip = size_t(3.0 * 2.4e6) / 76800;
        uint64_t gaps = 0;
        const auto holed = runMix(skip, &gaps);
        const double holeA = double(jobs[skip].start) / 2.4e6, holeB = holeA + 76800 / 2.4e6;
        size_t after = 0, afterSame = 0, inHole = 0;
        for (const auto& r : holed) if (r.first < holeB && r.first + double(r.second) / 250e3 > holeA) ++inHole;
        for (const auto& r : all) if (r.first >= holeB) { ++after; for (const auto& h : holed) if (h == r) { ++afterSame; break; } }
        CHECK(gaps == 1, "the mixer counted the hole (%llu)", (unsigned long long)gaps);
        CHECK(inHole == 0, "no channel was stitched across the hole (%zu)", inHole);
        CHECK(after > 0 && afterSame == after, "every burst after the hole unchanged (%zu of %zu)", afterSame, after);
        CHECK(holed.size() < all.size(), "the burst across the hole was abandoned (%zu → %zu)", all.size(), holed.size());
    }

    // 13. ★ HOGS ARE HELD, AND NO SENSOR IS LOST FOR IT (2026-10-31). Two wandering emitters (a carrier swept ±30 kHz at
    //     0.7 Hz and keyed on and off at random — what Stuart's Pi 500 capture holds near 433.27 and 434.82, and the floor
    //     cannot absorb because it moves between bins) for the whole 10 s, with sensors far from them, one standing 20 dB
    //     over a hog inside its hold, and one about as strong as a hog beside it. With the hold, the 1.6 s channels stop
    //     churning; everything decoded without the hold is decoded with it.
    printf(" carriers and spurs held\n");
    {
        auto wander = [](std::vector<cf>& x, double rate, double offHz, double amp, uint32_t seed) {
            std::mt19937 g(seed);
            std::uniform_real_distribution<double> onS(0.002, 0.015), offS(0.001, 0.010);
            double ph = 0; bool st = true; size_t next = size_t(onS(g) * rate);
            for (size_t i = 0; i < x.size(); ++i) {
                if (i >= next) { st = !st; next = i + size_t((st ? onS(g) : offS(g)) * rate); }
                const double f = offHz + 30e3 * std::sin(2 * M_PI * 0.7 * double(i) / rate);
                ph = std::fmod(ph + 2 * M_PI * f / rate, 2 * M_PI);
                if (st) x[i] += cf(float(amp * std::cos(ph)), float(amp * std::sin(ph)));
            }
        };
        const auto oreg = oregonV3(withChecksum(oregonNibbles("F824" "1" "22" "0" "571" "0" "45" "0"), 17));
        const auto wh = wh1080("a1820d5a0306004e08d3");
        std::vector<Sig> sigs;
        const double farHz[6] = {-300e3, -150e3, 100e3, 250e3, -380e3, 180e3};
        for (int k = 0; k < 6; ++k) { Sig sg{k % 2 ? wh : oreg}; sg.offHz = farHz[k]; sg.startS = 1.0 + 1.3 * k; sigs.push_back(sg); }
        Sig nearStrong{wh}; nearStrong.offHz = -590e3; nearStrong.startS = 5.2; sigs.push_back(nearStrong);           // 20 dB over the hog
        Sig nearWeak{oreg}; nearWeak.offHz = -560e3; nearWeak.startS = 7.4; nearWeak.amp = 0.04; sigs.push_back(nearWeak); // about the hog's level
        auto x = synth(sigs, 2.4e6, 10.0, 0.02, 31);
        wander(x, 2.4e6, -650e3, 0.03, 41);
        wander(x, 2.4e6, 500e3, 0.03, 42);
        struct Out { std::multiset<std::string> lines; uint64_t longs = 0, held = 0; size_t bursts = 0; bool nearStrong = false;
                     std::vector<std::string> around; };   // ★ the decoded bursts near the strong sensor, for the failure message
        auto run = [&](bool hold) {
            Out o;
            FrontEnd fe(2.4e6); fe.setDcGuardHz(15e3); fe.setHoldHogs(hold);
            auto on = [&](const Burst& b) {
                ++o.bursts;
                std::vector<Reading> r; Service::decodeBurst(b, 433.92e6, r);
                for (const auto& x : r) { o.lines.insert(readable(x, 0)); if (std::fabs(b.offHz - nearStrong.offHz) < FrontEnd::kMatchHz && b.tSec > 5.0 && b.tSec < 5.6) o.nearStrong = true; }
                // ★ kMatchHz, not tighter: a strong burst's first detection group can sit off its carrier (32-bit NEON put
                //   this one's channel at -483 kHz for a -590 kHz sensor — still its own channel, 160 kHz from the hog's)
                if (!r.empty() && b.tSec > 3.0 && b.tSec < 6.0) {
                    char d[200]; std::snprintf(d, sizeof d, "%.3f s %+.1f kHz: %s", b.tSec, b.offHz / 1e3, readable(r[0], 0).c_str()); o.around.push_back(d);
                }
            };
            for (size_t i = 0; i < x.size(); i += 76800) fe.feed(x.data() + i, std::min<size_t>(76800, x.size() - i), on);
            fe.flush(on);
            o.longs = fe.longCloses(); o.held = fe.heldHits();
            return o;
        };
        const Out off = run(false), on = run(true);
        size_t kept = 0;
        for (const auto& l : off.lines) kept += on.lines.count(l) ? 1 : 0;
        printf("   10 s, two wandering emitters: 1.6 s channels %llu → %llu, detections held %llu, bursts %zu → %zu, readings %zu → %zu\n",
               (unsigned long long)off.longs, (unsigned long long)on.longs, (unsigned long long)on.held, off.bursts, on.bursts,
               off.lines.size(), on.lines.size());
        CHECK(off.longs >= 8, "without the hold the emitters churn 1.6 s channels (%llu)", (unsigned long long)off.longs);
        CHECK(on.longs <= 4 && on.held > 0, "with it they are held: %llu 1.6 s channels, %llu detections held", (unsigned long long)on.longs, (unsigned long long)on.held);
        CHECK(kept == off.lines.size(), "every reading without the hold is there with it (%zu of %zu)", kept, off.lines.size());
        CHECK(on.nearStrong, "a sensor 20 dB over a held hog, inside its hold, still decodes");
        if (!on.nearStrong) for (const auto& d : on.around) printf("     decoded near it: %s\n", d.c_str());
        CHECK(on.lines.size() >= 6, "the six sensors away from the emitters decode (%zu readings)", on.lines.size());
    }

    testHome();
    testHome2();
    testSec2();
    testCleanIsm();
    printf("%s: %d checks, %d failed\n", fails ? "FAILED" : "ok", checks, fails);
    return fails ? 1 : 0;
}
