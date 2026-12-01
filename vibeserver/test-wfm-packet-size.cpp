// test-wfm-packet-size.cpp — a strong stereo station must decode the SAME however the radio hands its samples over.
//
// ★★★ THE FAULT (b101, Stuart, weeks): on the Lenovo's RSP1A, Heart 96.6 — carrier ~60 dB over the noise — had muddy,
//     "MP2-like" stereo and a noisy RDS constellation (87 % scatter, 4 % RDS errors, the stereo blend closing the L-R
//     corner to ~13 kHz), while the Pi's RTL V4 on the same aerial read 16 % scatter, 0 % errors, blend bypassed. Mono
//     clean, faint stations fine, the MPX S/N meter ~32 dB on both.
// ★★★ THE CAUSE WAS NOT THE RADIO, THE RATE OR THE DDC. The channel IQ out of the decimation cascade is bit-identical
//     whatever the call size (iq_replay ... chan.cf32 at VIBE_REPLAY_BLK=65536 and 504). It was the CALL SIZE: an RTL hands
//     the pipeline 32 ms a call (rtlBufLenForRate); an SDRplay RSP one USB packet — 336-1344 samples — and the shim feeds
//     each straight in (enqueueIqInt16). The multipath meter and the MPX noise meter took one RMS PER CALL and smoothed
//     it with a fast attack and a slow release, so on a few dozen channel samples a call they became peak detectors and
//     read HIGH: "multipath" engaged CEQ (and, with its dwell counted in calls, flapped it — each flip a reset of a blind
//     equaliser mid-composite: pilot sagging, RDS scattered) and IMS pulled the L-R corner in. Fixed by measuring per
//     window of TIME (MultipathMeter / MpxNoiseMeter windowSec, kRefBlockSec) and dwelling in time.
// ★★ MEASURED BEFORE THE FIX (this file against the old meters): the RTL-sized reference read multipath 0.052 with CEQ
//    off; 3 MS/s at 336-sample calls read 0.081 with CEQ ON for the whole run — the fault, synthetically. After: 0.056, off.
// ★★ SO THE ASSERTION IS RELATIVE: the RSP's packet sizes at the RSP's rates must read what an RTL-sized call reads —
//    the multipath figure, CEQ's state (and no flapping), the L-R corner, the pilot, the S/N the blend steers by, the
//    RDS errors and scatter. Plus the absolute sanity of a clean strong local: CEQ never engages, the corner stays wide,
//    RDS decodes. With strong NEIGHBOURS in the capture (the RSP sees the whole FM band at 8 MS/s).
//
// Synthetic, silent (nothing is played), ~1 min on the M5. Run: VIBE_TESTS=test-wfm-packet-size scripts/run-tests.sh

#include "../android/app/src/main/cpp/vibedsp/vibedsp.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using vibedsp::RxPipeline;
using vibedsp::RdsDecoder;
using vibedsp::cf32;

static int failures = 0;
static void ok(bool cond, const std::string& what) {
    if (cond) { std::printf("   ok   %s\n", what.c_str()); return; }
    ++failures;
    std::printf("   FAIL %s\n", what.c_str());
}

namespace {

constexpr double kFb = 1187.5, kPilotHz = 19000.0;
constexpr double kEchoAmp = 0.15;   // ★ multipath ~0.05 at an RTL's call size — just under IMS's 0.06 (see Gen)

uint32_t encodeBlock(uint16_t data, int off) {
    return ((uint32_t)data << 10) | (uint16_t)(RdsDecoder::checkword(data) ^ RdsDecoder::OFFSET[off]);
}

/** Shaped biphase RDS (IEC 62106 cos shaping), PS "VIBETEST" + pseudo-random RadioText, one period, unit peak —
 *  the same construction as test-mpx-measure's RdsWave. */
struct RdsWave {
    static constexpr int kSpb = 64;
    std::vector<double> s;
    RdsWave() {
        const double fs = kFb * kSpb;
        std::vector<int> bits;
        auto group = [&](uint16_t b2, uint16_t c, uint16_t d) {
            const uint32_t blk[4] = { encodeBlock(0xC0DE, 0), encodeBlock(b2, 1), encodeBlock(c, 2), encodeBlock(d, 4) };
            for (int b = 0; b < 4; ++b) for (int k = 25; k >= 0; --k) bits.push_back((blk[b] >> k) & 1);
        };
        const char* PS = "VIBETEST";
        for (int a = 0; a < 4; ++a) group((uint16_t)a, 0x1234, (uint16_t)(((uint8_t)PS[a * 2] << 8) | (uint8_t)PS[a * 2 + 1]));
        uint32_t lcg = 777u;
        auto ch = [&]() { lcg = lcg * 1103515245u + 12345u; return (uint8_t)(0x20 + ((lcg >> 16) % 95)); };
        for (int seg = 0; seg < 16; ++seg) {
            const uint8_t a = ch(), b = ch(), c = ch(), d = ch();
            group((uint16_t)((2u << 12) | (uint16_t)seg), (uint16_t)((a << 8) | b), (uint16_t)((c << 8) | d));
        }
        std::vector<int> m; int prev = 0;
        for (int rep = 0; rep < 2; ++rep) for (int b : bits) { prev ^= b; m.push_back(prev); }
        if (m[bits.size() - 1] == m.back()) m.resize(bits.size());
        // the shaping taps (numerical integration of Ht(f) = cos(pi f / 4 fb), |f| <= 2 fb), +-4 bits
        const int half = 4 * kSpb;
        std::vector<double> h(2 * half + 1);
        for (int n = -half; n <= half; ++n) {
            double acc = 0.0; const int NF = 400; const double df = 2.0 * kFb / NF;
            for (int k = 0; k <= NF; ++k) {
                const double f = k * df, w = (k == 0 || k == NF) ? 0.5 : 1.0;
                acc += w * std::cos(M_PI * f / (4.0 * kFb)) * std::cos(2.0 * M_PI * f * n / fs) * df;
            }
            h[(size_t)(n + half)] = 2.0 * acc;
        }
        std::vector<double> p(kSpb + h.size() - 1, 0.0);
        for (int i = 0; i < kSpb; ++i) { const double sym = i < kSpb / 2 ? 1.0 : -1.0; for (size_t k = 0; k < h.size(); ++k) p[i + k] += sym * h[k]; }
        const long N = (long)m.size() * kSpb;
        s.assign((size_t)N, 0.0);
        for (size_t b = 0; b < m.size(); ++b)
            for (size_t k = 0; k < p.size(); ++k) s[(size_t)(((long)b * kSpb + (long)k) % N)] += (m[b] ? 1.0 : -1.0) * p[k];
        double pk = 0.0; for (double v : s) pk = std::max(pk, std::fabs(v));
        for (double& v : s) v /= pk;
    }
    double at(double tBits) const {
        const double x = std::fmod(tBits * kSpb, (double)s.size());
        const long i0 = (long)x; const double a = x - (double)i0;
        return s[(size_t)i0] + a * (s[(size_t)((i0 + 1) % (long)s.size())] - s[(size_t)i0]);
    }
};
const RdsWave& rds() { static RdsWave w; return w; }

/** A strong broadcast at DC (the RSP tunes it there: zero-IF, no offset) with programme that swings the deviation to
 *  ~75 kHz, pilot 6.75 kHz, RDS 3 kHz; two strong FM neighbours; white noise ~60 dB under the carrier in 200 kHz. */
struct Gen {
    double fs; long n = 0; double ph = 0.0, phN1 = 0.0, phN2 = 0.0;
    std::mt19937 rng{3}; std::normal_distribution<double> g{0.0, 1.0};
    double noiseSd;
    // ★ A small static reflection (y = x + a·e^{j1.1}·x[t − 3 µs]) — every rooftop has one. It puts the multipath figure a
    //   little under IMS's 0.06, where a meter that reads HIGH on small calls tips over and an honest one does not.
    double echoAmp = kEchoAmp; std::vector<cf32> hist; int hi = 0;
    /* ★★ DENSE = a processed broadcast (Heart): 24 tones a channel, 60 Hz-15 kHz, random phases, ~Gaussian, scaled so
     *  the composite peaks at 75 kHz, as an Optimod-style chain keeps it. The tone programme above reaches
     *  full deviation only now and then; this one lives at the channel's edge, which is where the channel filter's own
     *  skirt puts dips into the envelope (the false multipath of b101 — see wideMp_ in vibedsp.h). */
    bool dense = false;
    double tf[2][24] = {}, tp[2][24] = {};
    explicit Gen(double rate, bool dns = false, double echo = kEchoAmp) : fs(rate), echoAmp(echo), dense(dns) {
        std::mt19937 r{17}; std::uniform_real_distribution<double> u(0.0, 1.0);
        for (int c = 0; c < 2; ++c) for (int k = 0; k < 24; ++k) { tf[c][k] = 60.0 * std::pow(250.0, u(r)); tp[c][k] = 2 * M_PI * u(r); }
        // carrier amplitude 0.3; noise power in 200 kHz 60 dB below the carrier's: per-sample variance over fs
        const double pc = 0.3 * 0.3, pn200 = pc * 1e-6;
        noiseSd = std::sqrt(pn200 * (fs / 200000.0) * 0.5);
    }
    void fill(std::vector<cf32>& out, int cnt) {
        out.resize((size_t)cnt);
        const RdsWave& W = rds();
        for (int i = 0; i < cnt; ++i, ++n) {
            const double t = (double)n / fs, wp = 2 * M_PI * kPilotHz * t;
            // a busy programme: several tones in each channel, different left and right, treble in L-R
            const double L = 0.30 * std::sin(2 * M_PI * 400.0 * t) + 0.20 * std::sin(2 * M_PI * 2300.0 * t)
                           + 0.15 * std::sin(2 * M_PI * 7100.0 * t) + 0.12 * std::sin(2 * M_PI * 11000.0 * t);
            const double R = 0.30 * std::sin(2 * M_PI * 1300.0 * t) + 0.20 * std::sin(2 * M_PI * 3700.0 * t)
                           + 0.15 * std::sin(2 * M_PI * 5300.0 * t) + 0.12 * std::sin(2 * M_PI * 13100.0 * t);
            double Ld = L, Rd = R;
            if (dense) {
                Ld = 0.0; Rd = 0.0;
                for (int k = 0; k < 24; ++k) { Ld += std::sin(2 * M_PI * tf[0][k] * t + tp[0][k]); Rd += std::sin(2 * M_PI * tf[1][k] * t + tp[1][k]); }
                Ld *= 0.095; Rd *= 0.095;   // rms ~0.33 a channel: peaks at full deviation, as a processed station
                                            // (no clipper here — its harmonics would land in the pilot gap and RDS)
            }
            const double mpx = 0.9 * 0.5 * ((Ld + Rd) + (Ld - Rd) * std::cos(2 * wp))
                             + (6.75 / 75.0) * std::cos(wp) + (3.0 / 75.0) * W.at(t * kFb) * std::cos(3 * wp);
            ph += 2 * M_PI * 75000.0 * mpx / fs;
            if (ph > M_PI) ph -= 2 * M_PI; else if (ph < -M_PI) ph += 2 * M_PI;
            // neighbours: +400 kHz at +6 dB, -1.2 MHz at +10 dB (inside the capture at 3 and 8 MS/s; the 2.4 MS/s
            // reference holds the first), each a 1 kHz tone at 60 kHz deviation
            phN1 += 2 * M_PI * (400000.0 + 60000.0 * std::sin(2 * M_PI * 1000.0 * t)) / fs;
            phN2 += 2 * M_PI * (-1200000.0 + 60000.0 * std::sin(2 * M_PI * 700.0 * t)) / fs;
            phN1 = std::remainder(phN1, 2 * M_PI); phN2 = std::remainder(phN2, 2 * M_PI);
            double re = 0.3 * std::cos(ph), im = 0.3 * std::sin(ph);
            if (echoAmp > 0.0) {
                const int D = std::max(1, (int)std::lround(3e-6 * fs));
                if ((int)hist.size() != D) { hist.assign((size_t)D, cf32(0.0f, 0.0f)); hi = 0; }
                const cf32 old = hist[(size_t)hi];
                hist[(size_t)hi] = cf32((float)re, (float)im); hi = (hi + 1) % D;
                const double c = std::cos(1.1) * echoAmp, sn = std::sin(1.1) * echoAmp;
                re += c * old.real() - sn * old.imag();
                im += sn * old.real() + c * old.imag();
            }
            re += 0.6 * std::cos(phN1); im += 0.6 * std::sin(phN1);
            if (fs / 2 > 1300000.0) { re += 0.95 * std::cos(phN2); im += 0.95 * std::sin(phN2); }
            re += noiseSd * g(rng); im += noiseSd * g(rng);
            out[(size_t)i] = cf32((float)re, (float)im);
        }
    }
};

struct Cap {
    int ber = -1; int groups = 0; float scatter = -1;
    static float scatterOf(const float* xy, int n) {   // the web panel's constellationVerdict, on the wire's ×100 bytes
        double sx = 0, sy = 0;
        for (int i = 0; i < n; ++i) { const double a = std::atan2(xy[2 * i + 1], xy[2 * i]), r2 = xy[2 * i] * xy[2 * i] + xy[2 * i + 1] * xy[2 * i + 1];
                                      sx += r2 * std::cos(2 * a); sy += r2 * std::sin(2 * a); }
        const double rot = (sx || sy) ? -0.5 * std::atan2(sy, sx) : 0, cr = std::cos(rot), sr = std::sin(rot);
        std::vector<double> rx; double sa = 0, sy2 = 0;
        for (int i = 0; i < n; ++i) {
            const double x0 = std::max(-127.0, std::min(127.0, (double)std::lrint(xy[2 * i] * 100.0)));
            const double y0 = std::max(-127.0, std::min(127.0, (double)std::lrint(xy[2 * i + 1] * 100.0)));
            if (x0 * x0 + y0 * y0 < 1) continue;
            const double x = x0 * cr - y0 * sr, y = x0 * sr + y0 * cr;
            rx.push_back(x); sa += std::fabs(x); sy2 += y * y;
        }
        if (rx.size() < 8) return -1;
        const double m = sa / rx.size(); double e2 = 0; for (double x : rx) e2 += (std::fabs(x) - m) * (std::fabs(x) - m);
        return (float)(100.0 * std::sqrt((sy2 + e2) / rx.size()) / m);
    }
    static void onExt(void* c, const RxPipeline::Callbacks::RdsExt& x) {
        auto* p = (Cap*)c; p->groups = x.groupTotal;
        if (x.constXY && x.nPts > 0) p->scatter = scatterOf(x.constXY, x.nPts);
    }
    static void onBer(void* c, int pct) { ((Cap*)c)->ber = pct; }
    static void onAudio(void*, const float*, int, int, int) {}   // ★ silent
    static void onPs(void*, uint16_t, const char*) {}
};

struct Result {
    double mp = 0, mpCorr = 0, snr = 0, pilotKHz = 0, lmrMin = 1e9, lmrAvg = 0, ber = 0, scatter = 0;
    int ceqFlips = 0, ceqOnReads = 0, reads = 0, groups = 0;
};

/** `seconds` of the station at `fs`, fed `callSamples` per feed() — an RTL's 32 ms or an RSP's USB packet. Read every
 *  50 ms of signal after `settle` seconds. */
Result run(double fs, int callSamples, double seconds = 7.0, double settle = 3.0, bool dense = false, double echo = kEchoAmp) {
    Cap cap; RxPipeline rx; RxPipeline::Callbacks cb{};
    cb.ctx = &cap; cb.audio = &Cap::onAudio; cb.rdsPs = &Cap::onPs; cb.rdsExt = &Cap::onExt; cb.rdsBer = &Cap::onBer;
    rx.setMeasureThread(false);
    rx.start(fs, 1024, 10.0, 48000, cb);
    rx.setDeemphasis(50e-6);
    rx.setTune(0.0, RxPipeline::Mode::WFM, 200000.0);
    Gen gen(fs, dense, echo);
    Result r; std::vector<cf32> buf;
    const long total = (long)(fs * seconds), readEvery = (long)(fs * 0.05);
    long sinceRead = 0; bool lastCeq = false, haveLast = false;
    double scSum = 0; int scN = 0;
    for (long done = 0; done < total; ) {
        const int cnt = (int)std::min<long>(callSamples, total - done);
        gen.fill(buf, cnt);
        rx.feed(buf.data(), cnt);
        done += cnt; sinceRead += cnt;
        if (sinceRead < readEvery || done < (long)(fs * settle)) continue;
        sinceRead = 0;
        const bool ceq = rx.ceqEngaged();
        if (haveLast && ceq != lastCeq) ++r.ceqFlips;
        lastCeq = ceq; haveLast = true;
        r.reads++; r.ceqOnReads += ceq ? 1 : 0;
        r.mp += rx.multipathRaw(); r.mpCorr += rx.multipathDepth(); r.snr += rx.blendSnrDb();
        r.pilotKHz += std::fabs(rx.pilotLockAmp()) * 75.0;
        r.lmrAvg += rx.lmrHiCutHz(); r.lmrMin = std::min(r.lmrMin, (double)rx.lmrHiCutHz());
        r.ber += std::max(0, cap.ber);
        if (cap.scatter >= 0) { scSum += cap.scatter; ++scN; }
    }
    rx.stop();
    if (r.reads) { r.mp /= r.reads; r.mpCorr /= r.reads; r.snr /= r.reads; r.pilotKHz /= r.reads; r.lmrAvg /= r.reads; r.ber /= r.reads; }
    r.scatter = scN ? scSum / scN : -1; r.groups = cap.groups;
    return r;
}

void print(const char* label, const Result& r) {
    std::printf("   %-26s multipath %.3f (corr %.3f)  S/N %.1f dB  pilot %.2f kHz  L-R corner avg %5.0f min %5.0f Hz  "
                "CEQ on %d/%d flips %d  RDS BER %.1f %%  scatter %.0f %%  groups %d\n",
                label, r.mp, r.mpCorr, r.snr, r.pilotKHz, r.lmrAvg, r.lmrMin, r.ceqOnReads, r.reads, r.ceqFlips, r.ber, r.scatter, r.groups);
}

}  // namespace

int main() {
    // ★ The reference: an RTL at 2.4 MS/s, 32 ms a call (rtlBufLenForRate).
    const Result ref = run(2400000.0, (int)(2400000.0 * 0.032));
    print("RTL 2.4 MS/s, 32 ms calls", ref);
    ok(ref.groups > 20, "the reference decodes RDS groups");
    ok(ref.ceqOnReads == 0, "a clean strong local does not engage CEQ (reference)");
    ok(ref.lmrMin >= 14000.0, "the reference keeps the L-R corner wide (>= 14 kHz)");

    struct Case { double fs; int call; const char* label; };
    const Case cases[] = {
        { 8000000.0, 1344, "RSP 8 MS/s, 1344-sample calls" },
        { 8000000.0,  336, "RSP 8 MS/s, 336-sample calls" },
        { 3000000.0, 1344, "RSP 3 MS/s, 1344-sample calls" },
        { 3000000.0,  336, "RSP 3 MS/s, 336-sample calls" },
        { 2400000.0,  336, "2.4 MS/s, 336-sample calls" },
    };
    for (const Case& c : cases) {
        const Result r = run(c.fs, c.call);
        print(c.label, r);
        const std::string L = std::string(c.label) + ": ";
        ok(std::fabs(r.mp - ref.mp) < 0.25 * ref.mp + 0.01, L + "the multipath meter reads what the RTL-sized call reads");
        ok(r.ceqOnReads == 0 && r.ceqFlips == 0, L + "CEQ stays off and never flaps on a clean strong local");
        ok(r.lmrMin >= 14000.0, L + "the L-R corner stays wide (>= 14 kHz) — no blend on a clean station");
        ok(std::fabs(r.snr - ref.snr) < 1.5, L + "the blend's S/N reads within 1.5 dB of the reference");
        ok(std::fabs(r.pilotKHz - ref.pilotKHz) < 0.15, L + "the pilot reads within 0.15 kHz of the reference");
        ok(r.groups > 20 && r.ber <= ref.ber + 2.0, L + "RDS decodes with no more errors than the reference (+2 %)");
        ok(r.scatter >= 0 && r.scatter <= ref.scatter + 8.0, L + "RDS constellation scatter within 8 points of the reference");
    }
    /* ★★★ b101 rx33 (Stuart 22:04): a CLEAN strong station must keep its full L-R. Heart read "multipath 2.6 % ·
     *  clean · IMS blending L-R to 14.7k": the instrument called it clean while the listener's meter, reading the
     *  channel filter's output, saw the filter's own skirt as multipath and IMS took the corner in. A dense,
     *  processed programme at full deviation, no reflection: IMS must not act, on an RTL or an RSP. */
    std::printf("-- dense processed programme at 75 kHz, no reflection (IMS must leave L-R alone) --\n");
    for (const Case& c : { Case{ 2400000.0, 76800, "RTL 2.4 MS/s, 32 ms calls" }, Case{ 8000000.0, 1344, "RSP 8 MS/s, 1344-sample calls" },
                           Case{ 3000000.0, 336, "RSP 3 MS/s, 336-sample calls" } }) {
        const Result r = run(c.fs, c.call, 7.0, 3.0, /*dense=*/true, /*echo=*/0.0);
        print(c.label, r);
        const std::string L = std::string("dense, ") + c.label + ": ";
        ok(r.mpCorr < 0.06, L + "the listener's multipath stays under IMS's 0.06 on a clean station");
        ok(r.lmrMin >= 14900.0, L + "full L-R — IMS does not blend a clean station");
        ok(r.ceqOnReads == 0, L + "CEQ stays off");
    }
    std::printf(failures ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", failures);
    return failures ? 1 : 0;
}
