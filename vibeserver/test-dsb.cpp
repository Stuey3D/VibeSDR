// ★★★ V12 b101 DSB — vibedsp SyncAm Det::DSB (amsync.cpp): double sideband with the carrier recovered FROM THE SIDEBANDS
//     (a squaring / Costas loop), for when the carrier is weak, damaged, selectively faded or absent (Stuart 12-02).
//     Synthetic signals with KNOWN programme, so every figure is measured against truth.
//
//   1. CARRIER-FREE LOCK (DSB-SC): tones and speech-like programme, offsets 0 … ±200 Hz — locked, offset read right,
//      lock time reported.
//   2. NOISE: DSB-SC at 0 … 30 dB SNR (programme power / noise in 10 kHz) — SINAD, and lock held where it matters.
//      Noise alone must NEVER read as locked (no false lock).
//   3. 180° AMBIGUITY is harmless: SINAD is sign-blind, and the output correlates ±1 with the programme.
//   4. DAMAGED CARRIER: AM with the carrier gone (−∞), 30 dB down, and selectively faded (a two-path notch sweeping
//      through it) — DSB vs SAM vs AM. DSB must hold lock and beat SAM where SAM has nothing to lock to.
//   5. NO WORSE ON CLEAN AM: a normal AM signal — DSB within 1 dB of SAM.
//   6. FADE THROUGH: the whole signal faded 30 dB for 1.5 s — no frequency jump, back at full SINAD after.
//   7. LOST LOCK KEEPS DEMODULATING: the signal disappears for 4 s (search), returns — audio never muted, the
//      frequency held at the last good value.
//   8. COST per listener (% of one core in real time), SIMD path; -DVIBE_FORCE_SCALAR for the scalar figure.
//
// ★ SILENT: every signal is generated and measured in memory, never played.
#include "vibedsp/vibedsp.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <random>
#include <string>
#include <vector>

using namespace vibedsp;
using Det = SyncAm::Det;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
static double cpuNow() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static const double FS = 24000.0;           // the AM family's channel (2 × a 10 kHz width's band top, ≥ 12 k)
static const int    WIN = 16384;            // analysis window (0.68 s)

struct Prog {
    std::vector<int> bins; std::vector<double> amp, ph;
    explicit Prog(double maxHz = 4200.0, int nTones = 16, unsigned seed = 7, double total = 0.6) {
        std::mt19937 r(seed); std::uniform_real_distribution<double> u(0, 2 * M_PI);
        const double binHz = FS / WIN;
        for (int k = 0; k < nTones; ++k) {
            const double f = 220.0 * std::pow(maxHz / 220.0, k / (double)(nTones - 1));
            int b = (int)std::lround(f / binHz);
            if (!bins.empty() && b <= bins.back() + 12) b = bins.back() + 13;
            bins.push_back(b); amp.push_back(total / nTones * 1.6); ph.push_back(u(r));
        }
    }
    double at(long n) const {
        double s = 0;
        for (size_t k = 0; k < bins.size(); ++k) s += amp[k] * std::cos(2 * M_PI * bins[k] * (double)n / WIN + ph[k]);
        return s;
    }
};
static double sinadDb(const float* x, const Prog& p, double hiHz = 4500.0) {
    static ComplexFFT fft(WIN);
    static std::vector<cf32> in(WIN), out(WIN);
    double mean = 0; for (int i = 0; i < WIN; ++i) mean += x[i]; mean /= WIN;
    for (int i = 0; i < WIN; ++i) in[i] = cf32((float)((x[i] - mean) * (0.5 - 0.5 * std::cos(2 * M_PI * i / WIN))), 0.0f);
    fft.forward(in.data(), out.data());
    const double binHz = FS / WIN;
    std::vector<char> tone(WIN / 2, 0);
    for (int b : p.bins) for (int d = -3; d <= 3; ++d) if (b + d > 0 && b + d < WIN / 2) tone[b + d] = 1;
    double sp = 0, np = 0;
    for (int b = (int)(150 / binHz); b < (int)(hiHz / binHz) && b < WIN / 2; ++b) (tone[b] ? sp : np) += std::norm(out[b]);
    return 10 * std::log10((sp + 1e-30) / (np + 1e-30));
}
struct Stat { double worst, median; };
static Stat sinadStats(const std::vector<float>& y, const Prog& p, double from = 3.0, double to = 1e9) {
    std::vector<double> v;
    for (size_t i = (size_t)(from * FS); i + WIN <= y.size() && i < (size_t)(to * FS); i += WIN / 4) v.push_back(sinadDb(y.data() + i, p));
    std::sort(v.begin(), v.end());
    return { v.empty() ? 0 : v.front(), v.empty() ? 0 : v[v.size() / 2] };
}

/** The channel: carrier c(t)·C + programme m(t), a two-path fade, noise (SNR = programme power / noise in 10 kHz). */
struct Sig {
    double secs = 8.0, offHz = 0.0, carrier = 1.0, snrDb = 40.0;
    double rho = 0.0, tauMs = 0.0, fadeHz = 0.0;          // two-path selective fade
    bool speech = false;                                   // syllabic speech-like programme instead of tones
    double gapFrom = -1, gapTo = -1, gapDb = 300;          // whole-signal fade/gap
    double carrierFadeDb = 0.0;                            // the carrier alone, attenuated (a "damaged carrier")
    unsigned seed = 11;
};
static std::vector<cf32> make(const Prog& p, const Sig& s, std::vector<double>* mOut = nullptr) {
    const long n = (long)(s.secs * FS);
    std::vector<cf32> z((size_t)n);
    std::mt19937 r(s.seed); std::normal_distribution<double> g(0, 1);
    std::vector<double> m((size_t)n);
    if (s.speech) {
        // band-limited noise (300–3000 Hz) gated by a 4 Hz syllable envelope: speech-like, no line anywhere
        double a1 = 0, a2 = 0, h1 = 0; const double lp = 1 - std::exp(-2 * M_PI * 3000.0 / FS), hp = 1 - std::exp(-2 * M_PI * 300.0 / FS);
        for (long i = 0; i < n; ++i) {
            a1 += lp * (g(r) - a1); a2 += lp * (a1 - a2); h1 += hp * (a2 - h1);
            const double env = std::max(0.0, std::sin(2 * M_PI * 4.0 * i / FS + 0.3 * std::sin(2 * M_PI * 0.7 * i / FS)));
            m[i] = (a2 - h1) * env * 2.6;
        }
    } else for (long i = 0; i < n; ++i) m[i] = p.at(i);
    double pm = 0; for (double v : m) pm += v * v; pm /= n;
    const double nAmp = std::sqrt(pm * std::pow(10.0, -s.snrDb / 10.0) * (FS / 10000.0) * 0.5);
    const int dly = (int)std::lround(s.tauMs * 1e-3 * FS);
    const double cA = s.carrier * std::pow(10.0, -s.carrierFadeDb / 20.0);
    for (long i = 0; i < n; ++i) {
        const double t = i / FS;
        cf32 a((float)(cA + m[i]), 0.0f);
        if (s.rho > 0.0) {
            const long j = i - dly; const double mj = j >= 0 ? m[j] : 0.0;
            const double th = 2 * M_PI * s.fadeHz * t + M_PI * 0.37;
            a += cf32((float)(s.rho * (cA + mj) * std::cos(th)), (float)(s.rho * (cA + mj) * std::sin(th)));
        }
        if (t >= s.gapFrom && t < s.gapTo) a *= (float)std::pow(10.0, -s.gapDb / 20.0);
        const double ph = 2 * M_PI * s.offHz * t + 0.9;
        cf32 v = a * cf32((float)std::cos(ph), (float)std::sin(ph));
        v += cf32((float)(nAmp * g(r)), (float)(nAmp * g(r)));
        z[i] = v * 0.01f;
    }
    if (mOut) *mOut = m;
    return z;
}

struct Rx {
    bool env; SyncAm s; AmDemod a; Agc agc; bool useAgc;
    Rx(Det d, bool agcOn = false, bool autoBw = false) : env(false), useAgc(agcOn) {
        s.configure(d, FS, 5000.0); s.setAutoBw(autoBw); agc.configure(FS); agc.reset(); agc.setMaxGain(4.0f);
    }
    explicit Rx(bool agcOn) : env(true), useAgc(agcOn) { agc.configure(FS); agc.reset(); }
    void run(const cf32* z, float* out, int n) { if (env) a.process(z, out, n); else s.process(z, out, nullptr, n); if (useAgc) agc.process(out, n); }
};
struct Trace { double lockAt = -1; int lockLosses = 0; double maxJumpHz = 0; std::vector<float> lockedAt; };
static std::vector<float> demod(Rx& rx, const std::vector<cf32>& z, Trace* tr = nullptr) {
    std::vector<float> out(z.size());
    const int blk = 480;    // 20 ms
    bool was = false;
    for (size_t i = 0; i < z.size(); i += blk) {
        const int k = (int)std::min<size_t>(blk, z.size() - i);
        rx.run(z.data() + i, out.data() + i, k);
        if (tr && !rx.env) {
            const auto st = rx.s.status();
            if (st.locked && tr->lockAt < 0) tr->lockAt = (i + k) / FS;
            if (was && !st.locked) ++tr->lockLosses;
            was = st.locked;
            tr->lockedAt.push_back(st.locked ? st.offsetHz : NAN);
        }
    }
    return out;
}

int main(int argc, char** argv) {
    const bool quick = argc > 1 && std::string(argv[1]) == "--quick";
    const Prog p;
    std::printf("── 1. carrier-free lock (DSB-SC) ──\n");
    for (bool speech : { false, true }) {
        for (double off : { 0.0, 13.0, -50.0, 50.0, -120.0, 200.0 }) {
            Sig s; s.carrier = 0.0; s.offHz = off; s.snrDb = 25.0; s.speech = speech; s.secs = 6.0;
            auto z = make(p, s);
            Rx rx(Det::DSB); Trace tr;
            demod(rx, z, &tr);
            const auto st = rx.s.status();
            char b[200]; std::snprintf(b, sizeof b, "%s offset %+5.0f Hz: locked at %.2f s, reads %+7.2f Hz, lockQ %.2f, losses %d",
                                       speech ? "speech" : "tones ", off, tr.lockAt, st.offsetHz, st.lockQ, tr.lockLosses);
            ok(tr.lockAt > 0 && tr.lockAt < 1.5 && st.locked && std::fabs(st.offsetHz - off) < 1.0 && tr.lockLosses == 0, b);
        }
    }

    std::printf("── 2. noise (DSB-SC, 12 Hz off; SNR = programme / noise in 10 kHz) ──\n");
    for (double snr : { 30.0, 20.0, 10.0, 6.0, 3.0, 0.0, -3.0 }) {
        Sig s; s.carrier = 0.0; s.offHz = 12.0; s.snrDb = snr; s.secs = 10.0;
        auto z = make(p, s);
        Rx dsb(Det::DSB); Trace tr;
        const auto y = demod(dsb, z, &tr);
        const Stat st = sinadStats(y, p);
        // the ideal coherent detector on the same signal: the programme's SNR in the 4.5 kHz audio band, both sidebands
        char b[200]; std::snprintf(b, sizeof b, "SNR %4.0f dB: SINAD median %5.1f / worst %5.1f dB, locked at %.2f s, losses %d",
                                   snr, st.median, st.worst, tr.lockAt, tr.lockLosses);
        const bool need = snr >= 6.0;
        ok(!need || (tr.lockAt > 0 && tr.lockLosses == 0 && st.median > snr - 2.0), b);
    }
    {
        Sig s; s.carrier = 0.0; s.snrDb = -300.0; s.secs = 20.0;    // the programme scaled to nothing: noise alone
        Prog none(4200.0, 16, 7, 1e-9);
        auto z = make(none, s);
        // re-scale noise to a sensible level (make() set it from a vanishing programme)
        float mx = 0; for (auto& v : z) mx = std::max(mx, std::abs(v));
        for (auto& v : z) v *= 0.01f / mx * 3.0f;
        Rx dsb(Det::DSB); Trace tr;
        demod(dsb, z, &tr);
        int lockedBlocks = 0; for (float f : tr.lockedAt) if (!std::isnan(f)) ++lockedBlocks;
        char b[160]; std::snprintf(b, sizeof b, "noise alone, 20 s: locked %d of %zu blocks (must be 0)", lockedBlocks, tr.lockedAt.size());
        ok(lockedBlocks == 0, b);
    }

    std::printf("── 3. the 180° ambiguity ──\n");
    {
        int pos = 0, neg = 0; double worst = 1e9;
        for (unsigned seed = 1; seed <= 8; ++seed) {
            Sig s; s.carrier = 0.0; s.offHz = 7.0 * seed - 30.0; s.snrDb = 30.0; s.secs = 4.0; s.seed = seed;
            std::vector<double> m;
            // a different start phase each time: the loop lands on one of the two answers
            auto z = make(p, s, &m);
            const cf32 rot(std::cos(0.8 * seed), std::sin(0.8 * seed));
            for (auto& v : z) v *= rot;
            Rx dsb(Det::DSB);
            const auto y = demod(dsb, z);
            const Stat st = sinadStats(y, p, 2.0);
            worst = std::min(worst, st.median);
            // correlation with the programme over the last 1.5 s (the detector's delay is a few samples: search ±64)
            double best = 0;
            for (int d = 0; d < 64; ++d) {
                double xy = 0, xx = 0, yy = 0;
                for (size_t i = (size_t)(2.5 * FS); i + d < y.size(); ++i) { xy += m[i] * y[i + d]; xx += m[i] * m[i]; yy += (double)y[i + d] * y[i + d]; }
                const double c = xy / std::sqrt(xx * yy + 1e-30);
                if (std::fabs(c) > std::fabs(best)) best = c;
            }
            (best > 0 ? pos : neg)++;
            if (std::fabs(best) < 0.95) { char b[120]; std::snprintf(b, sizeof b, "seed %u: |correlation| %.3f", seed, best); ok(false, b); }
        }
        char b[160]; std::snprintf(b, sizeof b, "8 start phases: %d upright, %d inverted — every one |corr| ≥ 0.95, SINAD ≥ %.1f dB", pos, neg, worst);
        ok(worst > 25.0, b);
    }

    std::printf("── 4. damaged carrier (DSB vs SAM vs AM, SINAD median / worst, through the AGC) ──\n");
    struct Case { const char* name; double carrierFadeDb, rho, tau, fadeHz, snr; bool dsbMustWin; };
    const Case cases[] = {
        { "carrier removed (DSB-SC-like AM)",        300.0, 0.0,  0.0, 0.0,  25.0, true  },
        { "carrier 30 dB down",                       30.0, 0.0,  0.0, 0.0,  25.0, true  },
        { "carrier 20 dB down, 20 dB SNR",            20.0, 0.0,  0.0, 0.0,  20.0, false },
        { "selective fade rho 0.97, 0.3 ms",           0.0, 0.97, 0.3, 0.25, 30.0, false },
        { "carrier 25 dB down + fade rho 0.9 1 ms",   25.0, 0.90, 1.0, 0.25, 25.0, true  },
    };
    for (const Case& c : cases) {
        if (quick && &c != &cases[0]) break;
        Sig s; s.carrierFadeDb = c.carrierFadeDb; s.rho = c.rho; s.tauMs = c.tau; s.fadeHz = c.fadeHz; s.snrDb = c.snr;
        s.offHz = 31.0; s.secs = 16.0;
        auto z = make(p, s);
        Rx dsb(Det::DSB, true), sam(Det::SAM, true), am(true);
        Trace td; const auto yd = demod(dsb, z, &td); const auto ys = demod(sam, z); const auto ya = demod(am, z);
        const Stat d = sinadStats(yd, p), sm = sinadStats(ys, p), a = sinadStats(ya, p);
        char b[260]; std::snprintf(b, sizeof b, "%-40s DSB %5.1f/%5.1f  SAM %5.1f/%5.1f  AM %5.1f/%5.1f  (DSB losses %d)",
                                   c.name, d.median, d.worst, sm.median, sm.worst, a.median, a.worst, td.lockLosses);
        // ★ "win" = the WORST second: SAM's failure is the moment its carrier is gone, not the average
        ok(td.lockLosses == 0 && d.median > sm.median - 2.0 && (!c.dsbMustWin || d.worst > sm.worst + 6.0), b);
    }

    std::printf("── 5. clean AM: DSB no worse than SAM ──\n");
    {
        Sig s; s.offHz = -22.0; s.snrDb = 35.0; s.secs = 10.0;
        auto z = make(p, s);
        Rx dsb(Det::DSB), sam(Det::SAM);
        const Stat d = sinadStats(demod(dsb, z), p), sm = sinadStats(demod(sam, z), p);
        char b[160]; std::snprintf(b, sizeof b, "DSB %5.1f dB  SAM %5.1f dB (median)", d.median, sm.median);
        ok(d.median > sm.median - 1.0, b);
    }

    std::printf("── 6. fade through (whole signal −30 dB for 1.5 s) ──\n");
    {
        Sig s; s.carrier = 0.0; s.offHz = 40.0; s.snrDb = 30.0; s.secs = 12.0; s.gapFrom = 5.0; s.gapTo = 6.5; s.gapDb = 30.0;
        auto z = make(p, s);
        Rx dsb(Det::DSB, true); Trace tr;
        const auto y = demod(dsb, z, &tr);
        double fmin = 1e9, fmax = -1e9;
        for (size_t k = (size_t)(2.0 * FS / 480); k < tr.lockedAt.size(); ++k) if (!std::isnan(tr.lockedAt[k])) { fmin = std::min<double>(fmin, tr.lockedAt[k]); fmax = std::max<double>(fmax, tr.lockedAt[k]); }
        const Stat after = sinadStats(y, p, 7.5);
        char b[200]; std::snprintf(b, sizeof b, "offset stays %.2f … %.2f Hz, lock losses %d, SINAD after %5.1f dB", fmin, fmax, tr.lockLosses, after.median);
        ok(fmax - fmin < 3.0 && tr.lockLosses == 0 && after.median > 25.0, b);
    }

    std::printf("── 7. lost lock keeps demodulating at the last good frequency ──\n");
    {
        Sig s; s.carrier = 0.0; s.offHz = -65.0; s.snrDb = 30.0; s.secs = 16.0; s.gapFrom = 5.0; s.gapTo = 9.0; s.gapDb = 300.0;
        auto z = make(p, s);
        Rx dsb(Det::DSB, true); Trace tr;
        const auto y = demod(dsb, z, &tr);
        // during the gap the offset readout must stay at the last good value
        const auto st0 = dsb.s.status();
        float during = NAN;
        { Rx r2(Det::DSB); std::vector<cf32> part(z.begin(), z.begin() + (long)(8.5 * FS)); demod(r2, part); during = r2.s.status().offsetHz; }
        // audio level just after the signal returns (no mute): RMS in 9.1–9.6 s against 3–4.5 s
        auto rms = [&](double a, double b) { double e = 0; size_t n = 0; for (size_t i = (size_t)(a * FS); i < (size_t)(b * FS); ++i) { e += (double)y[i] * y[i]; ++n; } return std::sqrt(e / std::max<size_t>(1, n)); };
        const double back = rms(9.1, 9.6) / rms(3.0, 4.5);
        const Stat after = sinadStats(y, p, 9.1, 10.5);
        char b[240]; std::snprintf(b, sizeof b, "held %+.2f Hz through the 4 s gap (now %+.2f), level 0.1 s after return %.2f× (no mute), SINAD 9.1–10.5 s %5.1f dB",
                                   during, st0.offsetHz, back, after.median);
        ok(std::fabs(during + 65.0) < 2.0 && back > 0.3 && after.median > 20.0, b);
    }

    std::printf("── 8. cost per listener (%% of one core, real time) ──\n");
    {
        Sig s; s.carrier = 0.0; s.offHz = 10.0; s.snrDb = 30.0; s.secs = 20.0;
        auto z = make(p, s);
        for (Det d : { Det::DSB, Det::SAM, Det::ENV }) {
            Rx rx(d, false, true);
            std::vector<float> out(z.size());
            const double t0 = cpuNow();
            for (size_t i = 0; i < z.size(); i += 480) rx.run(z.data() + i, out.data() + i, (int)std::min<size_t>(480, z.size() - i));
            const double pct = 100.0 * (cpuNow() - t0) / s.secs;
            std::printf("   %-4s (auto bw on) %.3f %%\n", d == Det::DSB ? "DSB" : d == Det::SAM ? "SAM" : "AM", pct);
            if (d == Det::DSB) ok(pct < 2.0, "DSB costs under 2 % of a core here");
        }
    }
    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
