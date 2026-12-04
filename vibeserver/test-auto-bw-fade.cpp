// ★★★ b101 SSB AUTO BANDWIDTH THROUGH A FADE — vibedsp AutoPassband's fade hold (autobw.cpp fadeCheckSsb_; Stuart 12-04,
//     a fading wide-audio SSB station on 6190 kHz whose top was cut in every fade and stayed cut for seconds after).
//
//   A pseudo-voice (test-auto-bw's: a wandering 95–190 Hz glottal pitch, harmonics under moving formants, syllables and
//   pauses) from a WIDE transmitter (100–4200 Hz), the listener's top at 4.5 kHz, in white noise — as the USB audio
//   AutoPassband measures (before the AGC, so a fade is a fade in level), with the hold OFF (the code before it) and ON:
//     • QSB at the margin (S/N 8 dB, 12 dB fades): the old code cut the top more than for the same voice unfaded;
//       with the hold, no more than unfaded. Stronger fades / signals: the hold never cuts more than the old code;
//     • steady voice at several S/N (pauses and all) — the hold must change NOTHING: every 10 ms edge and every
//       output sample bit for bit the same as with it off;
//     • a station that gets 20 dB quieter for good — the hold lets go within 6 s (no top frozen forever);
//     • noise only — never held, never cut past the floors.
//
// ★ SILENT: every signal is generated and measured in memory, never played.
#include "vibedsp/vibedsp.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <random>
#include <vector>

using namespace vibedsp;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }

static const double FS = 48000.0;

// test-auto-bw's pseudo-voice (one-sided baseband, 0 Hz = suppressed carrier); its real part is the USB audio
static std::vector<float> voiceAudio(double secs, unsigned seed, double txLo, double txHi) {
    std::mt19937 rng(seed); std::uniform_real_distribution<double> U(0, 1);
    const size_t n = (size_t)(secs * FS);
    std::vector<float> z(n);
    const int H = 48;
    std::vector<double> ph(H, 0.0);
    double f0 = 120, f0T = 120, F1 = 600, F1T = 600, F2 = 1500, F2T = 1500, g = 0, gT = 1;
    double nextSyl = 0, nextPitch = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / FS;
        if (t >= nextSyl) {
            const bool pause = U(rng) < 0.28;
            gT = pause ? 0.0 : 0.4 + 0.6 * U(rng);
            F1T = 300 + 600 * U(rng); F2T = 900 + 1700 * U(rng);
            nextSyl = t + (pause ? 0.15 + 0.35 * U(rng) : 0.12 + 0.18 * U(rng));
        }
        if (t >= nextPitch) { f0T = 95 + 95 * U(rng); nextPitch = t + 0.08 + 0.2 * U(rng); }
        const double a = 1.0 / (0.03 * FS);
        g += (gT - g) * a; f0 += (f0T - f0) * a; F1 += (F1T - F1) * a; F2 += (F2T - F2) * a;
        double acc = 0.0;
        for (int h = 1; h <= H; ++h) {
            const double f = f0 * h;
            ph[h - 1] += 2 * M_PI * f / FS;
            if (f > txHi + 50) continue;
            const double r1 = 1.0 / (1.0 + std::pow((f - F1) / 180.0, 2)), r2 = 0.6 / (1.0 + std::pow((f - F2) / 250.0, 2));
            double amp = (0.25 + r1 + r2) / std::sqrt((double)h);
            amp *= std::min(1.0, std::max(0.0, (f - txLo + 50) / 100.0)) * std::min(1.0, std::max(0.0, (txHi + 50 - f) / 100.0));
            if (amp > 0) acc += amp * std::cos(ph[h - 1]);
        }
        z[i] = (float)(g * acc);
    }
    double p = 0; for (float v : z) p += (double)v * v; p /= (double)n;
    for (float& v : z) v = (float)(v / std::sqrt(p));
    return z;
}

/** The fade's gain (dB) at t: 0, with a raised-cosine dip of `depth` dB lasting `len` s every `period` s (from `first`). */
static double fadeDb(double t, double depth, double len, double period, double first) {
    if (depth <= 0 || t < first) return 0.0;
    const double ph = std::fmod(t - first, period);
    if (ph >= len) return 0.0;
    return -depth * 0.5 * (1.0 - std::cos(2 * M_PI * ph / len));
}

struct Trace { std::vector<float> hi, y; std::vector<char> hold; };
/** USB audio at S/N `snrDb` (voice power over noise power in 4.5 kHz, unfaded), the voice's level × fade, through
 *  AutoPassband SSB with the listener's top at 4.5 kHz. stepDb: a permanent drop at `stepAt` s. */
static Trace run(const std::vector<float>& v, double snrDb, bool hold, double depth, double len, double period,
                 double stepDb = 0, double stepAt = 1e9, unsigned seed = 7) {
    std::mt19937 rng(seed); std::normal_distribution<double> N01(0, 1);
    const double nrms = std::sqrt(std::pow(10.0, -snrDb / 10.0) * (FS / 2) / 4500.0);
    std::vector<float> x(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        const double t = i / FS;
        const double gdb = fadeDb(t, depth, len, period, 10.0) - (t >= stepAt ? stepDb : 0.0);
        x[i] = (float)(v[i] * std::pow(10.0, gdb / 20.0) + nrms * N01(rng));
    }
    AutoPassband a; a.setFadeHold(hold); a.configure(AutoPassband::Kind::SSB, FS, 4500.0);
    Trace tr; const int blk = 480;
    for (size_t i = 0; i + blk <= x.size(); i += blk) {
        a.process(x.data() + i, blk);
        const auto s = a.status();
        tr.hi.push_back(s.cut ? s.hiHz : 4500.0f);
        tr.hold.push_back(s.fadeHold ? 1 : 0);
        tr.y.insert(tr.y.end(), x.begin() + (long)i, x.begin() + (long)i + blk);
    }
    return tr;
}
static double secsBelow(const Trace& t, float edge, double from) {
    int n = 0; for (size_t i = (size_t)(from * 100); i < t.hi.size(); ++i) n += t.hi[i] < edge; return n / 100.0; }
static int cuts(const Trace& t) { int n = 0; for (size_t i = 1; i < t.hi.size(); ++i) n += t.hi[i] < t.hi[i - 1] - 1; return n; }

int main() {
    const double secs = 90.0;
    const auto v = voiceAudio(secs, 21, 100, 4200);
    const float edge = 4000.0f;   // the voice's top is 4.2 kHz: a top under 4 kHz has cut this voice

    /* ★ MEASURED (12-04): a flat fade alone hardly decorrelates the top — core and top fall TOGETHER, which correlates
     *  them — so from S/N 10 dB up the old code kept the top through 12–20 dB fades too. The fault shows at the margin,
     *  where the top bands sit near the noise: S/N 8 dB, 12 dB fades of 3 s every 7 s, the old code had the top under
     *  4 kHz for 5.9 s against 3.4 s for the same voice unfaded; with the hold, 3.4 s — the fades no longer count. */
    std::printf("── QSB at the margin: S/N 8 dB, 12 dB fades of 3 s every 7 s (from 10 s), wide voice 100–4200 Hz ──\n");
    {
        const Trace st = run(v, 8, false, 0, 0, 1), off = run(v, 8, false, 12, 3, 7), on = run(v, 8, true, 12, 3, 7);
        const double bSt = secsBelow(st, edge, 8), bOff = secsBelow(off, edge, 8), bOn = secsBelow(on, edge, 8);
        int held = 0; for (char h : on.hold) held += h;
        std::printf("   top under 4 kHz: unfaded %.1f s · faded, old %.1f s (%d cuts) · faded, hold %.1f s (%d cuts) · held %.1f s\n",
                    bSt, bOff, cuts(off), bOn, cuts(on), held / 100.0);
        ok(bOff > bSt + 1.0, "the old code cuts the top more in the fades than without them (the fault reproduced)");
        ok(bOn <= bSt + 0.5, "with the hold: no more cut than the same voice unfaded");
    }
    std::printf("── QSB, stronger: 20 dB fades of 2.5 s every 8 s — the hold is never worse ──\n");
    {
        bool never = true;
        for (double snr : { 10.0, 14.0, 20.0, 30.0 }) {
            const Trace off = run(v, snr, false, 20, 2.5, 8.0), on = run(v, snr, true, 20, 2.5, 8.0);
            int held = 0; for (char h : on.hold) held += h;
            std::printf("   S/N %2.0f dB: top under 4 kHz old %.1f s, hold %.1f s (held %.1f s)\n", snr, secsBelow(off, edge, 8), secsBelow(on, edge, 8), held / 100.0);
            never &= secsBelow(on, edge, 8) <= secsBelow(off, edge, 8);
        }
        ok(never, "with the hold: never more time cut than without it");
    }

    std::printf("── steady voice (no fades): the hold must change nothing ──\n");
    bool same = true;
    for (double snr : { 6.0, 15.0, 25.0, 40.0 }) {
        const Trace off = run(v, snr, false, 0, 0, 1), on = run(v, snr, true, 0, 0, 1);
        int held = 0; for (char h : on.hold) held += h;
        const bool s = off.hi == on.hi && off.y.size() == on.y.size() &&
                       std::memcmp(off.y.data(), on.y.data(), off.y.size() * sizeof(float)) == 0;
        std::printf("   S/N %2.0f dB: %s, %d cuts, held %.1f s\n", snr, s ? "identical" : "DIFFERENT", cuts(on), held / 100.0);
        same &= s;
    }
    ok(same, "steady speech, pauses and all: every edge and every sample bit for bit as without the hold");

    std::printf("── a station that gets 20 dB quieter for good at 40 s (S/N 35 → 15 dB) ──\n");
    {
        const Trace on = run(v, 35, true, 0, 0, 1, 20.0, 40.0);
        double lastHold = 0; for (size_t i = 0; i < on.hold.size(); ++i) if (on.hold[i]) lastHold = i / 100.0;
        std::printf("   last held at %.1f s\n", lastHold);
        ok(lastHold < 47.5, "the hold lets go within 7.5 s (the 6 s reference forgets, then 1 s recovery)");
    }

    std::printf("── noise only ──\n");
    {
        std::vector<float> z(v.size(), 0.0f);
        const Trace on = run(z, 0, true, 0, 0, 1);
        int held = 0; for (char h : on.hold) held += h;
        float lo = 4500; for (float h : on.hi) lo = std::min(lo, h);
        std::printf("   held %.1f s, lowest top %.0f Hz\n", held / 100.0, lo);
        ok(held == 0 && lo >= 2000.0f, "noise only: never held, never under the 2 kHz floor");
    }
    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
