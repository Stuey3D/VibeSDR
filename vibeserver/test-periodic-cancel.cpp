// test-periodic-cancel.cpp — b101 THE OTH-RADAR CANCELLER (android/app/src/main/cpp/vibe_periodic_cancel.h) on a decoder's
// copy of the tap (Stuart 12-03: Boston WEFAX 6340.5 kHz under a 40 Hz radar).
//
//   test-periodic-cancel           the synthetic checks (silent; pass / fail):
//     • a chirped radar at a FRACTIONAL period (39.95 Hz at 12 kS/s = 300.375 samples) with a constant phase advance and a
//       slowly wandering shape, over a fax-like FM signal and noise: engages within seconds, takes the radar ≥ 13 dB down (the residual counted with the past periods' fax + noise the template carries),
//       keeps the fax (the residual's error against fax + noise);
//     • drift: the period sliding 0.1 sample over a minute — followed, still ≥ 10 dB;
//     • on / off / on: engages, releases after the radar stops, re-engages;
//     • NO RADAR (noise, fax, a steady carrier, a DC offset): never engages, and every block comes back BIT-IDENTICAL;
//     • the same after release: bit-identical again;
//     • through a DecoderHost: "wefax" gets it (its decoder_note sent), "fsk" does not; the tap is the only thing changed;
//     • CPU: µs per second of IQ, idle and engaged.
//   test-periodic-cancel --capture FILE.cu8 OUTDIR [START_S END_S]
//     the real Boston capture (~/VibeSDR-test-audio/wefax-6340-radar/wefax_6336000_48000.cu8, 48 kS/s centred 6336 kHz, the
//     fax at 6340.5 kHz, USB dial 6338.6 kHz) through the server's own per-listener RxPipeline and its decoder tap into two
//     real DecoderHost "wefax" — the canceller on (the shipping path) and off (forced) — writing OUTDIR/{off,on}.pgm (every
//     line the decoders drew), the decoders' own log lines (start / phasing), and the tap's 40 Hz periodic share and power
//     before / after (the canceller's input and output, measured as the prototype's measure.cpp did).
//     PC_CENTRE=6338600 for the 12-13 capture (boston_dial6338600_48000_20261213-0258.cu8: dial at DC).
//   test-periodic-cancel --weak
//     a synthetic radar 12 dB under the fax up to level with it (two sweeps): when it engages, and the error against fax +
//     noise before / after. 12-13: radars under the fax that the |R| / kEngageDb tests leave alone are ALSO refused by the
//     tones test (the template's own noise in the tones outweighs the little radar there) — the guards agree.
// ★ Silent: nothing is played.
#include "vibe_decoder_host.h"
#include "vibe_bgdecode.h"
#include "vibe_airm_auto.h"
#include "vibe_periodic_cancel_bench.h"
#include "vibe_periodic_cancel.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
using cf = std::complex<float>;
static int fails = 0;
// ★ the suite runs twice: CAUSAL (zero latency) and CENTRED (±W periods, a fixed kCentreSec latency) — gC
static bool gC = false;
// ★★★ the fax sits on a USB dial at DC (1500–2300 Hz) — the signal's band, as DecoderHost / the background slices set it
static bool gBand = true;
static void mk(PeriodicCanceller& p) { p.setCentred(gC); p.setEnabled(true); if (gBand) p.signalBandUsb(0); }
/** The output delayed by D compared with the input: equal, bit for bit, over [a, b) output samples? */
static bool sameDelayed(const std::vector<cf>& y, const std::vector<cf>& x, size_t D, size_t a, size_t b) {
    if (a < D) a = D;
    return b <= a || std::memcmp(y.data() + a, x.data() + a - D, sizeof(cf) * (b - a)) == 0;
}
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static std::string f1(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }
static std::string f3(double v) { char b[32]; std::snprintf(b, sizeof b, "%.3f", v); return b; }

// ── the synthetic scene ──────────────────────────────────────────────────────────────────────────────────────────────
struct Scene {
    double rate = 12000;
    double periodAt0 = 300.375, periodAt1 = 300.375;   // samples, linear over the run (drift)
    double radarDb = 6;          // radar power relative to the fax's
    double noiseDb = -15;        // noise relative to the fax's
    double phaseAdv = -0.373;    // rad per period
    bool fax = true, carrier = false, dc = false;
    bool tones = false;          // the WEFAX start tone (300 Hz black/white, 5–15 s) and stop tone (450 Hz, 25–30 s)
    // ★★★ a CHART'S DASHED RULES (RX888 12-04: Pinneberg / Northwood "radar" just under 100 Hz): every line (1809 px, 0.5 s)
    //     a dashed rule of this pitch (px; 0 = none) — on 'dashMark' px of each pitch, the rest white — on the rows
    //     dashFrom ≤ (line mod dashEvery) < dashTo; the other rows the random picture
    double dashPitch = 0, dashMark = 0; int dashEvery = 1, dashFrom = 0, dashTo = 1;
    double halftonePitch = 0;    // …and a fine halftone (alternate px blocks of this pitch) on the rows that are not dashed
    // the path: a second ray (multipath — what turns real HF's FM into AM: Northwood 4610 12-04) τ samples later, gain a
    double mpDelay = 0, mpGain = 0, mpPhase = 1.1;
    double chirpSec = 0.009;     // the radar's sweep (≤ 0.4 of its period)
    double sweepLo = -2800, sweepHi = 2800;   // …from / to (Hz from the dial)
    std::vector<std::pair<double, double>> radarOn{ { 0, 1e9 } };   // seconds
    double secs = 30;
    unsigned seed = 7;
};
struct Synth { std::vector<cf> x, radar, rest; };   // x = radar + rest (fax + noise + …)
static Synth makeScene(const Scene& s) {
    Synth o;
    const size_t N = (size_t)(s.secs * s.rate);
    o.x.resize(N); o.radar.resize(N); o.rest.resize(N);
    std::mt19937 rng(s.seed); std::normal_distribution<double> g(0, 1); std::uniform_real_distribution<double> u(0, 1);
    const double faxA = 0.1, radA = faxA * std::pow(10, s.radarDb / 20), nA = faxA * std::pow(10, s.noiseDb / 20) / std::sqrt(2.0);
    // the fax: FM 1500–2300 Hz (USB tap: +f), pixels at 120 lpm × 1809 = 3618 px/s, a random-walk picture
    double fph = 0, pix = 0.5; int pixLeft = 0;
    std::vector<cf> faxHist; faxHist.reserve(N);
    // the radar: within each period a 9 ms chirp −2.8 → +2.8 kHz (plus a weaker second sweep), shape wandering slowly
    double kAbs = 0, tInPer = 0;   // period count, position in the period (samples)
    for (size_t n = 0; n < N; ++n) {
        const double t = n / s.rate, P = s.periodAt0 + (s.periodAt1 - s.periodAt0) * (double)n / (double)N;
        bool on = false; for (auto& w : s.radarOn) if (t >= w.first && t < w.second) on = true;
        cf r(0, 0);
        if (on) {
            const double tau = tInPer / s.rate, T = std::min(s.chirpSec, 0.4 * P / s.rate);
            if (tau < T) {
                const double wander = 1.0 + 0.002 * std::sin(2 * M_PI * t / 7.3);   // the sweep's rate wanders slowly (real: |R| 0.94 at 10 periods)
                const double f0 = s.sweepLo, k = (s.sweepHi - s.sweepLo) / T * wander;
                const double ph = 2 * M_PI * (f0 * tau + 0.5 * k * tau * tau) + s.phaseAdv * kAbs;
                const double env = std::sin(M_PI * tau / T);
                const double amp = radA * 2.0 * env * (1.0 + 0.2 * std::sin(2 * M_PI * t / 11.0));
                r = cf((float)(amp * std::cos(ph)), (float)(amp * std::sin(ph)));
                const double ph2 = 2 * M_PI * (1500 * tau - 0.3 * k * tau * tau) + s.phaseAdv * kAbs + 1.0;
                r += cf((float)(0.4 * amp * std::cos(ph2)), (float)(0.4 * amp * std::sin(ph2)));
            }
        }
        tInPer += 1.0;
        if (tInPer >= P) { tInPer -= P; kAbs += 1; }
        cf rest(0, 0);
        if (s.fax) {
            if (--pixLeft <= 0) { pixLeft = (int)(s.rate / 3618.0) + (u(rng) < std::fmod(s.rate / 3618.0, 1.0) ? 1 : 0); pix += 0.35 * (u(rng) - 0.5); pix = std::min(1.0, std::max(0.0, pix)); if (u(rng) < 0.02) pix = u(rng) < 0.5 ? 0 : 1; }
            double grey = pix;
            if (s.dashPitch > 0 || s.halftonePitch > 0) {   // the chart: which px of which line (120 lpm, 1809 px a line)
                const double px = std::fmod(t * 3618.0, 1809.0); const int line = (int)(t * 2.0);
                const int m = ((line % s.dashEvery) + s.dashEvery) % s.dashEvery;
                if (s.dashPitch > 0 && m >= s.dashFrom && m < s.dashTo) grey = std::fmod(px, s.dashPitch) < s.dashMark ? 0.0 : 1.0;
                else if (s.halftonePitch > 0) grey = std::fmod(px, 2 * s.halftonePitch) < s.halftonePitch ? 0.2 : 0.8;
            }
            if (s.tones && t >= 5 && t < 15) grey = std::fmod(t * 300.0, 1.0) < 0.5 ? 0.0 : 1.0;
            if (s.tones && t >= 25 && t < 30) grey = std::fmod(t * 450.0, 1.0) < 0.5 ? 0.0 : 1.0;
            fph += 2 * M_PI * (1500 + 800 * grey) / s.rate; if (fph > M_PI) fph -= 2 * M_PI;
            const cf fx((float)(faxA * std::cos(fph)), (float)(faxA * std::sin(fph)));
            faxHist.push_back(fx);
            rest += fx;
            if (s.mpGain > 0 && faxHist.size() > (size_t)s.mpDelay)
                rest += faxHist[faxHist.size() - 1 - (size_t)s.mpDelay] * cf((float)(s.mpGain * std::cos(s.mpPhase)), (float)(s.mpGain * std::sin(s.mpPhase)));
        }
        if (s.carrier) { const double p = 2 * M_PI * 1000.0 * t; rest += cf((float)(0.3 * std::cos(p)), (float)(0.3 * std::sin(p))); }
        if (s.dc) rest += cf(0.05f, -0.03f);
        rest += cf((float)(nA * g(rng)), (float)(nA * g(rng)));
        o.radar[n] = r; o.rest[n] = rest; o.x[n] = r + rest;
    }
    return o;
}
static double powr(const cf* a, size_t n) { double p = 0; for (size_t i = 0; i < n; ++i) p += std::norm(a[i]); return p / std::max<size_t>(1, n); }

struct RunOut { size_t D = 0; std::vector<cf> y; std::vector<int> stateAt; std::vector<double> dbAt; double engagedAt = -1; double cpuSecs = 0; bool anyWriteWhenIdle = false; };
static double cpuNow() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static RunOut runPc(PeriodicCanceller& pc, const std::vector<cf>& x, double rate, int blk) {
    RunOut o; o.y = x;
    for (size_t i = 0; i < x.size(); i += (size_t)blk) {
        const int n = (int)std::min<size_t>((size_t)blk, x.size() - i);
        std::vector<cf> before(o.y.begin() + (long)i, o.y.begin() + (long)i + n);
        const double c0 = cpuNow();
        const bool ch = pc.process(o.y.data() + i, n, rate);
        o.cpuSecs += cpuNow() - c0;
        if (!gC && !ch && std::memcmp(before.data(), o.y.data() + i, sizeof(cf) * (size_t)n) != 0) o.anyWriteWhenIdle = true;
        o.D = (size_t)pc.latencySamples();
        if (pc.engaged() && o.engagedAt < 0) o.engagedAt = (double)(i + n) / rate;
        o.stateAt.push_back((int)pc.info().state);
        o.dbAt.push_back(pc.info().radarDb);
    }
    return o;
}
/** The radar's residual (output − everything that is not radar) relative to the radar, over [t0, t1) s. */
static double residualDb(const RunOut& r, const Synth& s, double rate, double t0, double t1) {
    const size_t a = (size_t)(t0 * rate), b = std::min(s.x.size() - r.D, (size_t)(t1 * rate));
    double res = 0, rad = 0;
    for (size_t i = a; i < b; ++i) { res += std::norm(r.y[i + r.D < s.x.size() ? i + r.D : i] - s.rest[i]); rad += std::norm(s.radar[i]); }
    return 10 * std::log10(res / std::max(rad, 1e-30));
}
static double restKeptDb(const RunOut& r, const Synth& s, double rate, double t0, double t1) {   // the error against fax+noise, rel. fax+noise
    const size_t a = (size_t)(t0 * rate), b = std::min(s.x.size() - r.D, (size_t)(t1 * rate));
    double e = 0, p = 0;
    for (size_t i = a; i < b; ++i) { e += std::norm(r.y[i + r.D < s.x.size() ? i + r.D : i] - s.rest[i]); p += std::norm(s.rest[i]); }
    return 10 * std::log10(e / std::max(p, 1e-30));
}

static void fractionalRadar() {
    std::printf("── a chirped radar at a fractional period (39.950 Hz at 12 kS/s = 300.375 samples) over a fax and noise\n");
    Scene sc; sc.secs = 30;
    const Synth s = makeScene(sc);
    PeriodicCanceller pc; mk(pc);
    const RunOut r = runPc(pc, s.x, sc.rate, 240);
    const auto in = pc.info();
    ok(r.engagedAt > 0 && r.engagedAt < 8, "engaged after " + f1(r.engagedAt) + " s (< 8)");
    ok(std::fabs(in.periodSamples - 300.375) < 0.01, "period found " + f3(in.periodSamples) + " samples (truth 300.375, ±0.01)");
    const double res = residualDb(r, s, sc.rate, 15, 30);
    ok(res < -13, "the radar's residual " + f1(res) + " dB (≤ −13; it includes the past periods' fax + noise the template carries) over 15–30 s");
    const double kept = restKeptDb(r, s, sc.rate, 15, 30);
    const double before = 10 * std::log10(powr(s.radar.data() + (size_t)(15 * sc.rate), (size_t)(15 * sc.rate)) / powr(s.rest.data() + (size_t)(15 * sc.rate), (size_t)(15 * sc.rate)));
    ok(kept < -8, "fax + noise kept: the output's error against them " + f1(kept) + " dB (was +" + f1(before) + " dB of radar)");
    ok(!pc.note().empty() && pc.note().find("radar 40 Hz") == 0, "the note: \"" + pc.note() + "\"");
    ok(in.radarDb > 12, "the note's dB (periodic power before / after) " + f1(in.radarDb) + " (> 12)");
    ok(!r.anyWriteWhenIdle, "a block reported unchanged was not written");
}

static void integerPeriod48k() {
    std::printf("── the Boston shape: exactly 1200 samples at 48 kS/s\n");
    Scene sc; sc.rate = 48000; sc.periodAt0 = sc.periodAt1 = 1200; sc.secs = 20;
    const Synth s = makeScene(sc);
    PeriodicCanceller pc; mk(pc);
    const RunOut r = runPc(pc, s.x, sc.rate, 960);
    ok(r.engagedAt > 0 && std::fabs(pc.info().periodSamples - 1200) < 0.03, "engaged, period " + f3(pc.info().periodSamples) + " (1200 ±0.03)");
    const double res = residualDb(r, s, sc.rate, 10, 20);
    ok(res < -13, "the radar's residual " + f1(res) + " dB (≤ −13)");
}

static void drift() {
    std::printf("── drift: the period sliding 300.30 → 300.40 samples over 60 s\n");
    Scene sc; sc.periodAt0 = 300.30; sc.periodAt1 = 300.40; sc.secs = 60;
    const Synth s = makeScene(sc);
    PeriodicCanceller pc; mk(pc);
    const RunOut r = runPc(pc, s.x, sc.rate, 240);
    bool stayed = true;
    for (size_t k = 0; k < r.stateAt.size(); ++k) if ((double)(k + 1) * 240 / sc.rate > 10 && r.stateAt[k] != PeriodicCanceller::Engaged) stayed = false;
    ok(stayed, "engaged throughout after 10 s");
    const double res = residualDb(r, s, sc.rate, 50, 60);
    ok(res < -10, "the radar's residual at the end " + f1(res) + " dB (≤ −10); period now " + f3(pc.info().periodSamples) + " (truth ~300.39)");
}

static void onOff() {
    std::printf("── on 0–20 s, off 20–110 s, on 110–140 s (released only after the 60 s hold)\n");
    Scene sc; sc.secs = 140; sc.radarOn = { { 0, 20 }, { 110, 140 } };
    const Synth s = makeScene(sc);
    PeriodicCanceller pc; mk(pc);
    const int blk = 240;
    RunOut r; r.y = s.x;
    double eng1 = -1, rel = -1, eng2 = -1; bool identicalOff = true;
    for (size_t i = 0; i < s.x.size(); i += blk) {
        const int n = (int)std::min<size_t>(blk, s.x.size() - i);
        const bool ch = pc.process(r.y.data() + i, n, sc.rate);
        const double t = (double)(i + n) / sc.rate;
        if (pc.engaged() && eng1 < 0) eng1 = t;
        if (eng1 > 0 && rel < 0 && t > 20 && !pc.engaged()) rel = t;
        if (rel > 0 && eng2 < 0 && t > 110 && pc.engaged()) eng2 = t;
        // once released and ramped out (from 2 s after the release to the radar's return) every block is the input, bit for bit
        r.D = (size_t)pc.latencySamples();
        if (rel > 0 && t > rel + 1 && t < 110) { if ((!gC && ch) || !sameDelayed(r.y, s.x, r.D, i, i + (size_t)n)) identicalOff = false; }
    }
    ok(eng1 > 0 && eng1 < 8, "engaged at " + f1(eng1) + " s");
    ok(rel > 60 && rel < 75, "released at " + f1(rel) + " s (radar off at 20 s; held 60 s from engaging, then 5 misses)");
    ok(identicalOff, "released: every block BIT-IDENTICAL to the input");
    ok(eng2 > 110 && eng2 < 118, "re-engaged at " + f1(eng2) + " s (radar back at 110 s)");
    ok(residualDb(r, s, sc.rate, 125, 140) < -13, "…and the radar is down again (" + f1(residualDb(r, s, sc.rate, 125, 140)) + " dB)");
}

/** ★★ NO FLAPPING (RX888 12-04, Wiluna VMW 5755.0, 9.375 Hz: 7 engage / release cycles in 40 min): a radar that dwells
 *  30 s and pauses 8 s, for five minutes — engaged once and kept. */
static void noFlapping() {
    std::printf("── a radar dwelling 30 s on, 8 s off, for five minutes: engaged once, never blinking\n");
    Scene sc; sc.secs = 300; sc.radarOn.clear();
    for (double t = 0; t < 300; t += 38) sc.radarOn.push_back({ t, t + 30 });
    const Synth s = makeScene(sc);
    PeriodicCanceller pc; mk(pc);
    std::vector<cf> y = s.x; int engages = 0, releases = 0; bool was = false;
    for (size_t i = 0; i < y.size(); i += 240) {
        pc.process(y.data() + i, (int)std::min<size_t>(240, y.size() - i), sc.rate);
        const bool now = pc.engaged();
        if (now && !was) ++engages; if (!now && was) ++releases; was = now;
    }
    ok(engages == 1 && releases == 0, "engaged " + std::to_string(engages) + " time(s), released " + std::to_string(releases) + " time(s) (1 / 0)");
}

static void noRadarBitIdentical() {
    std::printf("── NO radar: noise, the fax, a steady carrier, a DC offset — never engages, BIT-IDENTICAL\n");
    struct C { const char* what; bool fax, carrier, dc; double noiseDb; bool tones; } cs[] = {
        { "noise only", false, false, false, 0, false }, { "fax + noise", true, false, false, -15, false },
        { "fax + a strong steady carrier", true, true, false, -15, false }, { "a carrier + DC + noise", false, true, true, -5, false },
        // ★★★ Northwood 12-04: the START tone (300 Hz) read as a 100 Hz radar and was taken off — never again
        { "fax with its START (300 Hz) and STOP (450 Hz) tones", true, false, false, -15, true } };
    for (const auto& c : cs) {
        Scene sc; sc.secs = 40; sc.radarOn.clear(); sc.fax = c.fax; sc.carrier = c.carrier; sc.dc = c.dc; sc.noiseDb = c.noiseDb; sc.tones = c.tones;
        const Synth s = makeScene(sc);
        PeriodicCanceller pc; mk(pc);
        std::vector<cf> y = s.x; bool everChanged = false, everEngaged = false, everCand = false;
        for (size_t i = 0; i < y.size(); i += 333) {   // odd block size on purpose
            const int n = (int)std::min<size_t>(333, y.size() - i);
            everChanged |= pc.process(y.data() + i, n, sc.rate);
            everEngaged |= pc.engaged();
            everCand |= pc.info().state == PeriodicCanceller::Candidate;
        }
        const bool same = sameDelayed(y, s.x, (size_t)pc.latencySamples(), 0, y.size()) && (!gC || std::all_of(y.begin(), y.begin() + pc.latencySamples(), [](cf v) { return v == cf(0, 0); }));
        if (gC) everChanged = false;   // centred: every block holds the delayed output — the check is `same`
        const std::string head = gC ? ": never engaged, output = the input delayed " + std::to_string(pc.latencySamples()) + " samples, bit-identical" : ": never engaged, output bit-identical";
        ok(!everEngaged && !everChanged && same, std::string(c.what) + head + " (last |R| " + f3(pc.info().rho) +
           ", contrast " + f3(pc.info().contrast) + (everCand ? ", was a candidate" : "") + ")");
    }
    { // disabled: nothing at all
        Scene sc; sc.secs = 10;
        const Synth s = makeScene(sc);
        PeriodicCanceller pc;   // never enabled
        std::vector<cf> y = s.x; bool ch = false;
        for (size_t i = 0; i < y.size(); i += 240) ch |= pc.process(y.data() + i, (int)std::min<size_t>(240, y.size() - i), sc.rate);
        ok(!ch && std::memcmp(y.data(), s.x.data(), sizeof(cf) * y.size()) == 0, "disabled, WITH a radar: bit-identical");
    }
}

static void weakRadarStaysOff() {
    std::printf("── a radar 12 dB under the fax (a small periodic share): left alone\n");
    Scene sc; sc.secs = 30; sc.radarDb = -12;
    const Synth s = makeScene(sc);
    PeriodicCanceller pc; mk(pc);
    std::vector<cf> y = s.x; bool ch = false;
    bool eng = false;
    for (size_t i = 0; i < y.size(); i += 240) { ch |= pc.process(y.data() + i, (int)std::min<size_t>(240, y.size() - i), sc.rate); eng |= pc.engaged(); }
    ok(!eng && (gC ? sameDelayed(y, s.x, (size_t)pc.latencySamples(), 0, y.size()) : !ch), "not engaged, untouched (|R| " + f3(pc.info().rho) + ")");
}

/** ★★★ A CHART'S DASHED RULES ARE NO RADAR (RX888 12-04: the canceller engaged just under 100 Hz on Pinneberg 7880 / 13882.5
 *  and Northwood 4610 — following WEFAX stations about — and smeared the dashed header rules and arrows it "removed"). A
 *  dashed rule of 30–45 px repeats every 8–12 ms (80–120 Hz), the fax's FM with it: periodic IQ with no radar at all.
 *  Dashes, dots and a halftone, on every row and on a header's few rows, clean and through a two-ray path (multipath: what
 *  turns real HF's FM into AM, so the ENVELOPE repeats too) — never engaged, never even written. */
static void dashedCharts() {
    std::printf("── a chart's DASHED RULES (80–120 Hz in the fax's FM), no radar: never engaged, bit-identical\n");
    struct C { const char* what; double pitch, mark; int every, from, to; double halftone; };
    const C cs[] = {
        { "dashes 30.2 px (120 Hz) every row", 30.15, 15, 1, 0, 1, 0 },
        { "dashes 36.5 px (99 Hz) every row", 36.55, 18, 1, 0, 1, 0 },
        { "dashes 37 px (98 Hz) every row", 36.92, 18, 1, 0, 1, 0 },
        { "dashes 40.2 px (90 Hz) every row", 40.2, 20, 1, 0, 1, 0 },
        { "dashes 45.2 px (80 Hz) every row", 45.2, 22, 1, 0, 1, 0 },
        { "dots 37 px (4 px marks, 98 Hz) every row", 36.92, 4, 1, 0, 1, 0 },
        { "a header: dashes 37 px on 4 rows of 10, a halftone between", 36.92, 18, 10, 0, 4, 3 },
        { "a header: dots 40 px on 3 rows of 6, the picture between", 40.2, 6, 6, 0, 3, 0 },
        // ★★★ b104 a MERIDIAN GRID at 20 a line = 40.000 Hz, exactly 20 × the line rate (Boston NMF 6340.5 12-13 22:15: engaged
        //     4 times at "40.000 Hz", IQ power −14…−20 dB, and the engaged rows carried columns of ticks the released ones did not)
        { "meridians 90.45 px (40 Hz, 3 px lines) every row", 90.45, 3, 1, 0, 1, 0 },
        { "meridians 90.45 px (40 Hz, 6 px lines) every row", 90.45, 6, 1, 0, 1, 0 },
        { "meridians 90.45 px (40 Hz, 3 px) on 1 row of 2, the picture between", 90.45, 3, 2, 0, 1, 0 } };
    int n = 0, cleanNoBand = 0, cleanNoBandOk = 0;
    for (const auto& c : cs)
        for (int mp = 0; mp < 2; ++mp)
            for (double nz : { -23.0, -6.6, -5.0 }) {
                Scene sc; sc.secs = 40; sc.radarOn.clear(); sc.noiseDb = nz; sc.seed = 11 + (unsigned)n;
                sc.dashPitch = c.pitch; sc.dashMark = c.mark; sc.dashEvery = c.every; sc.dashFrom = c.from; sc.dashTo = c.to; sc.halftonePitch = c.halftone;
                if (mp) { sc.mpDelay = 12; sc.mpGain = 0.7; }   // 1 ms, −3 dB: frequency-selective, the envelope follows the picture
                const Synth s = makeScene(sc);
                for (int band = 1; band >= 0; --band) {
                    gBand = band == 1;
                    PeriodicCanceller pc; mk(pc);
                    std::vector<cf> y = s.x; bool everEngaged = false, everCand = false, ch = false; double maxEnv = 0, maxOut = 0, maxRho = 0;
                    int lastChecks = 0;
                    for (size_t i = 0; i < y.size(); i += 240) {
                        const int k = (int)std::min<size_t>(240, y.size() - i);
                        ch |= pc.process(y.data() + i, k, sc.rate);
                        const auto in = pc.info();
                        everEngaged |= pc.engaged(); everCand |= in.state == PeriodicCanceller::Candidate;
                        if (in.checks != lastChecks && in.lastP > 0) { maxRho = std::max(maxRho, in.rho); maxEnv = std::max(maxEnv, in.env); maxOut = std::max(maxOut, in.out); }
                        lastChecks = in.checks;
                    }
                    const bool same = gC ? sameDelayed(y, s.x, (size_t)pc.latencySamples(), 0, y.size()) : !ch;
                    const std::string what = std::string(c.what) + (mp ? ", MULTIPATH" : "") + ", SNR " + f1(-nz) + " dB";
                    if (band) {
                        ok(!everEngaged && same, what + ": never engaged, untouched (max |R| " + f3(maxRho) + ", envelope " + f3(maxEnv) +
                           ", outside the fax " + f3(maxOut) + (everCand ? "; was a candidate" : "") + ")");
                    } else {
                        // the envelope alone (no band set): enough on a clean path; through multipath it is not — why the band
                        std::printf("        (no band, the envelope alone: %s)\n", everEngaged ? "ENGAGED" : "never engaged");
                        if (!mp) { ++cleanNoBand; cleanNoBandOk += !everEngaged; }
                    }
                }
                gBand = true;
                ++n;
            }
    ok(cleanNoBandOk == cleanNoBand, "the envelope alone (no band) keeps every clean-path chart: " + std::to_string(cleanNoBandOk) + " / " + std::to_string(cleanNoBand));
}

/** …and a REAL radar over those same charts (40 / 50 / 98 Hz, clean and multipath, +6 dB over the fax): engaged, the fax's
 *  error falls — exactly as before the 12-04 envelope / band tests (the same figures, scenario for scenario, with the
 *  pre-12-04 detector). A radar at the fax's own level (0 dB) is reported, not required: the shadow's kEngageDb rule leaves
 *  it alone, as it always has. (99 Hz and above at 12 kS/s is the search range's edge — never a period, detect_'s rule.) */
static void radarOverDashes() {
    std::printf("── a radar over a dashed chart (the dashes at 90 Hz): engaged, the error falls\n");
    for (double hz : { 40.0, 50.0, 98.0 })
        for (int mp = 0; mp < 2; ++mp)
            for (double rdb : { 6.0, 0.0 }) {
                Scene sc; sc.secs = 40; sc.radarDb = rdb; sc.noiseDb = -20;
                sc.periodAt0 = sc.periodAt1 = sc.rate / hz + 0.375;
                sc.dashPitch = 40.2; sc.dashMark = 20; sc.dashEvery = 4; sc.dashFrom = 0; sc.dashTo = 2;
                if (mp) { sc.mpDelay = 12; sc.mpGain = 0.7; }
                const Synth s = makeScene(sc);
                PeriodicCanceller pc; mk(pc);
                const RunOut r = runPc(pc, s.x, sc.rate, 240);
                const double t0 = 20, t1 = 40;
                const double before = 10 * std::log10(powr(s.radar.data() + (size_t)(t0 * sc.rate), (size_t)((t1 - t0) * sc.rate)) /
                                                      powr(s.rest.data() + (size_t)(t0 * sc.rate), (size_t)((t1 - t0) * sc.rate)));
                const double kept = restKeptDb(r, s, sc.rate, t0, t1);
                const auto in = pc.info();
                if (rdb < 3) { std::printf("        radar %.0f Hz at 0 dB%s: %s (error %.1f → %.1f dB)\n", hz, mp ? ", multipath" : "",
                                           r.engagedAt > 0 ? "engaged" : "left alone (kEngageDb)", before, kept); continue; }
                ok(r.engagedAt > 0 && pc.engaged() && kept < before - 1,
                   "radar " + f1(hz) + " Hz at " + (rdb >= 0 ? "+" : "") + f1(rdb) + " dB" + (mp ? ", MULTIPATH" : "") + ": engaged at " + f1(r.engagedAt) +
                   " s (" + f3(in.hz) + " Hz, envelope " + f3(in.env) + "), the fax's error " + f1(before) + " → " + f1(kept) + " dB");
            }
}

/** ★★★ THE CHAIN'S OWN RHYTHM (RX888 12-04: 9.375 Hz "radar" on seven unrelated background stations, absent from the same
 *  radio's listener IQ — one background slice block). A fax whose every 1280-sample block (12 kS/s: 9.375 Hz) starts with the
 *  same 20 ms ringing burst (a boundary transient: broadband, in the envelope — every other test passes it), fed in those blocks: with setBlockRhythm(1280) never engaged; a 40 Hz radar
 *  under the same blocks still engages. */
static void blockRhythm() {
    std::printf("── the chain's block rhythm (9.375 Hz at 12 kS/s): never a radar\n");
    const int B = 1280;
    for (int radar = 0; radar < 2; ++radar) {
        Scene sc; sc.secs = 40; sc.noiseDb = -20; if (!radar) sc.radarOn.clear();
        Synth s = makeScene(sc);
        for (size_t i = 0; i < s.x.size(); ++i) {   // the glitch at every block's start
            const size_t k = i % B;
            if (k < 240) {   // a fixed 20 ms ringing burst (the boundary's transient, as broadband as a radar's sweep)
                const float a = 0.4f * std::exp(-(float)k / 80.0f);
                const cf g = std::polar(a, (float)(2 * M_PI * (-2500.0 + 10.0 * k) * k / 12000.0));
                s.x[i] += g; s.rest[i] += g;
            }
        }
        for (int hint = 0; hint < 2; ++hint) {
            PeriodicCanceller pc; mk(pc); if (hint) pc.setBlockRhythm(B);
            std::vector<cf> y = s.x; bool eng = false;
            for (size_t i = 0; i < y.size(); i += B) { pc.process(y.data() + i, (int)std::min<size_t>(B, y.size() - i), sc.rate); eng |= pc.engaged(); }
            const auto in = pc.info();
            if (!radar && hint) ok(!eng, "glitch every block, told the block length: never engaged (last |R| " + f3(in.rho) + ", envelope " + f3(in.env) + ")");
            else if (!radar) std::printf("        (not told the block length: %s at %.3f Hz)\n", eng ? "ENGAGED" : "never engaged", in.hz);
            else if (hint) ok(eng && std::fabs(in.hz - 39.95) < 0.05, "a 40 Hz radar under the same blocks, told the block length: engaged (" + f3(in.hz) + " Hz)");
        }
    }
}

/** ★★★ A STANAG 4285 MODEM BESIDE THE FAX IS NO RADAR (RX888 12-04, "9.375 Hz" on XSQ 8412.5, NMG, NOJ, RBW, VCO …; the IQ
 *  recorded 15:36 at 8410.6 kHz: a 2400 Bd PSK at 8408.6–8411.2 kHz, its frame 256 symbols = 106.667 ms, |R| 0.44 there
 *  and 0.006 in the fax's tones). Modelled: 8-PSK at 2400 Bd, raised-cosine (α 0.35), the 80-symbol preamble and 3 × 16
 *  probes the same every frame (half the frame — |R| ≈ 0.5), the data random; centred 700 Hz below the dial (the live
 *  geometry), +6 / +12 dB over the fax and with no fax at all. Never engaged; without the tones test (setToneBand off) it
 *  engages at 9.375 Hz exactly as the live finds did — the scene is the live one. A radar over the fax still engages. */
static std::vector<cf> stanag4285(size_t N, double rate, double centreHz, double amp, unsigned seed) {
    const int sps = (int)std::lround(rate / 2400.0);   // 5 at 12 kS/s
    std::mt19937 rng(seed); std::uniform_int_distribution<int> d8(0, 7);
    std::vector<int> fixedSym(256, -1);
    std::mt19937 fr(4285); for (int k = 0; k < 80; ++k) fixedSym[(size_t)k] = (int)(fr() % 8);           // the preamble
    for (int b = 0; b < 3; ++b) for (int k = 0; k < 16; ++k) fixedSym[(size_t)(80 + b * 48 + 32 + k)] = (int)(fr() % 8);   // the 3 probes (80 + 4×32 + 3×16 = 256)
    // raised-cosine pulse, span ±10 symbols, Hann-tapered (a transmitter's clean skirt: −60 dB by 1.8 kHz from its centre)
    const int L = 10 * sps; std::vector<double> h((size_t)(2 * L + 1));
    for (int i = -L; i <= L; ++i) {
        const double t = (double)i / sps, a = 0.35;
        const double sinc = i == 0 ? 1.0 : std::sin(M_PI * t) / (M_PI * t);
        const double den = 1 - 4 * a * a * t * t;
        h[(size_t)(i + L)] = (std::fabs(den) < 1e-6 ? M_PI / 4 * sinc : sinc * std::cos(M_PI * a * t) / den) * (0.5 + 0.5 * std::cos(M_PI * i / (L + 1)));
    }
    const size_t nsym = N / (size_t)sps + 16;
    std::vector<cf> sym(nsym);
    for (size_t k = 0; k < nsym; ++k) { const int f = fixedSym[k % 256]; const int v = f >= 0 ? f : d8(rng); sym[k] = std::polar(1.0f, (float)(2 * M_PI * v / 8)); }
    std::vector<cf> y(N);
    double ph = 0; const double w = 2 * M_PI * centreHz / rate;
    for (size_t n = 0; n < N; ++n) {
        std::complex<double> acc = 0;
        const long k0 = ((long)n - L) / sps, k1 = ((long)n + L) / sps;
        for (long k = std::max(0L, k0); k <= k1 && k < (long)nsym; ++k) {
            const long i = (long)n - k * sps;
            if (i >= -L && i <= L) acc += std::complex<double>(sym[(size_t)k]) * h[(size_t)(i + L)];
        }
        y[n] = cf((float)(amp * (acc * std::polar(1.0, ph)).real()), (float)(amp * (acc * std::polar(1.0, ph)).imag()));
        ph += w; if (ph > M_PI) ph -= 2 * M_PI;
    }
    return y;
}
static void stanagNeighbour() {
    std::printf("── a STANAG 4285 modem (9.375 Hz frames) 700 Hz below the dial, beside the fax: never engaged\n");
    struct C { const char* what; bool fax; double db; } cs[] = { { "+6 dB over the fax", true, 6 }, { "+12 dB over the fax", true, 12 }, { "no fax (an idle frequency)", false, 0 } };
    int n = 0;
    for (const auto& c : cs) {
        Scene sc; sc.secs = 40; sc.radarOn.clear(); sc.fax = c.fax; sc.noiseDb = -20; sc.seed = 41 + (unsigned)n++;
        Synth s = makeScene(sc);
        const double faxA = 0.1;
        const std::vector<cf> st = stanag4285(s.x.size(), sc.rate, -700.0, faxA * std::pow(10, c.db / 20) / 0.75, 9 + (unsigned)n);
        for (size_t i = 0; i < s.x.size(); ++i) { s.x[i] += st[i]; s.rest[i] += st[i]; }
        for (int tones = 1; tones >= 0; --tones) {
            PeriodicCanceller pc; mk(pc); if (!tones) pc.setToneBand(0, 0);
            std::vector<cf> y = s.x; bool eng = false, ch = false; double maxOut = -1, hz = 0;
            int last = 0;
            for (size_t i = 0; i < y.size(); i += 240) {
                ch |= pc.process(y.data() + i, (int)std::min<size_t>(240, y.size() - i), sc.rate);
                const auto in = pc.info();
                if (in.checks != last && in.lastP > 0) { maxOut = std::max(maxOut, in.out); hz = sc.rate / in.lastP; }
                last = in.checks;
                eng |= pc.engaged();
            }
            const auto in = pc.info();
            const bool same = gC ? sameDelayed(y, s.x, (size_t)pc.latencySamples(), 0, y.size()) : !ch;
            if (tones) ok(!eng && same, std::string(c.what) + ": never engaged, untouched (found " + f3(hz) + " Hz, outside the fax " + f3(maxOut)
                          + "; refused " + std::to_string(in.refused) + "×, the shadow would take " + f1(in.tonesDb) + " dB off the tones, < "
                          + f1(PeriodicCanceller::kEngageTonesDb) + ")");
            else if (c.db < 10 && c.fax) std::printf("        (the tones test off: %s)\n", eng ? "ENGAGED" : "never engaged — the shadow's kEngageDb");
            else ok(eng && std::fabs(in.hz - 9.375) < 0.01, std::string("  control, the tones test off: ENGAGED at ") + f3(in.hz) + " Hz — the live finds, reproduced");
        }
    }
}

/** ★★★ THE BACKGROUND SLICE PATH IS CLEAN (RX888 12-04: was the 9.375 Hz ours?). The RX888's geometry — 32.4 MS/s, its
 *  shared bank's 32768-point FFT blocks into bg::BgRunner (feedBlock), a WEFAX-stations VFO on Guangzhou 8412.5 kHz: a
 *  64-bin slice at 63 281.25 S/s, 48 samples a block — with a pure tone at the fax's carrier. The slice as the canceller
 *  receives it (faxSliceTapForTest): no sideband at k·9.375 Hz nor at the block rate (1318.36 Hz) above −60 dBc. */
static void sliceClean() {
    std::printf("── the background slice path at the RX888's geometry: a pure tone, no 9.375 Hz / block-rate sidebands\n");
    const double fs = 32.4e6, centre = 16.2e6, carrier = 8412500.0;
    gallery::Store store; char tdir[256]; std::snprintf(tdir, sizeof tdir, "%s/pc-slice-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
    store.setDir(mkdtemp(tdir) ? tdir : "/tmp");
    FileSlots slots("", [] { return 4; });
    bg::BgRunner r; bg::BgRunner::Params p;
    p.sampleRate = fs; p.centreHz = centre; p.fftSize = 32768; p.sharedFront = true; p.slots = &slots; p.store = &store;
    p.profile.centreHz = centre;
    bg::Vfo v; v.hz = 0; v.mode = "usb"; v.dec = "wefax-stations"; v.fax = { 8412500 };
    p.profile.vfos = { v };
    std::mutex m; std::vector<cf> got; double rate = 0; int blk = 0;
    r.faxSliceTapForTest = [&](const std::string&, const vibedsp::cf32* x, int n, double rt) {
        std::lock_guard<std::mutex> g(m); got.insert(got.end(), x, x + n); rate = rt; blk = n; };
    r.start(p);
    vibedsp::Channelizer ch(p.fftSize);
    const size_t want = (size_t)1 << 18;   // slice samples: 4.1 s at 63 281 S/s (0.24 Hz bins)
    std::vector<vibedsp::cf32> buf(1 << 17);
    const std::complex<double> rot = std::polar(1.0, 2 * M_PI * (carrier - centre) / fs);
    std::complex<double> ph = 1.0; long long k = 0;
    for (;;) {
        { std::lock_guard<std::mutex> g(m); if (got.size() >= want + 70000) break; }
        for (auto& x : buf) { x = vibedsp::cf32((float)(0.1 * ph.real()), (float)(0.1 * ph.imag())); ph *= rot; if ((++k & 4095) == 0) ph /= std::abs(ph); }
        ch.feed(buf.data(), (int)buf.size(), [&](const vibedsp::cf32* bins, int nb) { r.feedBlock(bins, nb, ch.blockIndex(), NAN, false); });
        while (r.queuedForTest() > (size_t)(fs * 0.2)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    r.stop();
    std::vector<cf> x; { std::lock_guard<std::mutex> g(m); x.assign(got.end() - (long)want, got.end()); }   // past the start-up
    // ★★★ 12-12 night: 32 bins (31 640.6 S/s, 24 a block) — the 64-bin floor gave 63 281 and hid Boston's radar (16 bins: block rate −55 dBc)
    // ★★★ 12-13 …and the tap is what the CANCELLER sees: the slice halved to 15 820.3 S/s (FaxSub::narrow), 12 a block
    ok(std::fabs(rate - 15820.3125) < 0.01 && blk == 12, "the canceller's input: " + f3(rate) + " S/s, " + std::to_string(blk) + " samples a block (the 31.6 kS/s slice, halved)");
    // a 4-term Blackman–Harris spectrum (sidelobes −92 dB): the carrier, and the worst line at k·9.375 Hz / the block rate
    const size_t N = want;
    std::vector<vibedsp::cf32> in(N), out(N);
    for (size_t i = 0; i < N; ++i) {
        const double a = 2 * M_PI * (double)i / (double)(N - 1);
        const double w = 0.35875 - 0.48829 * std::cos(a) + 0.14128 * std::cos(2 * a) - 0.01168 * std::cos(3 * a);
        in[i] = vibedsp::cf32((float)(x[i].real() * w), (float)(x[i].imag() * w));
    }
    vibedsp::ComplexFFT f(N); f.forward(in.data(), out.data());
    const double df = rate / (double)N;
    auto peakDb = [&](double hz, double halfWidth) {
        double best = 0;
        for (long b = (long)std::floor((hz - halfWidth) / df); b <= (long)std::ceil((hz + halfWidth) / df); ++b)
            best = std::max(best, (double)std::norm(out[(size_t)(((b % (long)N) + (long)N) % (long)N)]));
        return 10 * std::log10(best + 1e-300);
    };
    size_t pk = 0; for (size_t i = 1; i < N; ++i) if (std::norm(out[i]) > std::norm(out[pk])) pk = i;
    const double toneAt = (double)(pk < N / 2 ? (long)pk : (long)pk - (long)N) * df;   // the carrier in the slice's frequencies
    const double c0 = peakDb(toneAt, 2 * df);
    double worst9 = -400, worstB = -400;
    for (int m = 1; m <= 8; ++m) for (int sgn : { -1, 1 }) worst9 = std::max(worst9, peakDb(toneAt + sgn * m * 9.375, 0.6) - c0);
    for (int m = 1; m <= 3; ++m) for (int sgn : { -1, 1 }) worstB = std::max(worstB, peakDb(toneAt + sgn * m * fs / 24576.0, 1.0) - c0);
    ok(worst9 < -60, "the worst line at ±k·9.375 Hz (k 1–8): " + f1(worst9) + " dBc (< −60)");
    ok(worstB < -60, "the worst line at ±k·1318.36 Hz (the block rate, k 1–3): " + f1(worstB) + " dBc (< −60)");
}

static void cpu() {
    std::printf("── CPU (this machine, one thread)\n");
    for (double rate : { 12000.0, 20000.0, 48000.0 }) {
        Scene sc; sc.rate = rate; sc.periodAt0 = sc.periodAt1 = rate / 39.95; sc.secs = 30;
        const Synth s = makeScene(sc);
        PeriodicCanceller a; mk(a);
        const RunOut ra = runPc(a, s.x, rate, (int)(rate / 50));
        Scene sn = sc; sn.radarOn.clear();
        const Synth s2 = makeScene(sn);
        PeriodicCanceller b; mk(b);
        const RunOut rb = runPc(b, s2.x, rate, (int)(rate / 50));
        // engaged share: the last 20 s
        PeriodicCanceller c; mk(c);
        std::vector<cf> y = s.x; double eng = 0; size_t engN = 0;
        for (size_t i = 0; i < y.size(); i += (size_t)(rate / 50)) {
            const int n = (int)std::min<size_t>((size_t)(rate / 50), y.size() - i);
            const double c0 = cpuNow(); c.process(y.data() + i, n, rate); const double d = cpuNow() - c0;
            if (c.engaged()) { eng += d; engN += (size_t)n; }
        }
        std::printf("   %5.0f S/s: idle (no radar) %.3f %% of a core · engaged %.3f %% · whole run with radar %.3f %%\n", rate,
                    100 * rb.cpuSecs / sc.secs, engN ? 100 * eng / ((double)engN / rate) : 0.0, 100 * ra.cpuSecs / sc.secs);
    }
}

// ── the owner option (vibe_airm_auto.h): the benchmark sets the default, the owner's word wins ──
static void airmRule() {
    std::printf("── auto interference removal: the benchmark sets the default, never hides\n");
    using namespace vibe::airm;
    bool need = false;
    ok(vibe::airm::decide(Choice::Auto, "{\"rows\":[{\"id\":\"dec_airm\",\"pct\":0.6}]}", -1, need) && !need, "a Pi 4-class row (0.6 %): on");
    ok(!vibe::airm::decide(Choice::Auto, "{\"rows\":[{\"id\":\"dec_airm\",\"pct\":2.4}]}", -1, need) && !need, "a Pi 2-class row (2.4 %): off");
    ok(vibe::airm::decide(Choice::On, "{\"rows\":[{\"id\":\"dec_airm\",\"pct\":2.4}]}", -1, need), "…the owner's \"wefax+airm\" wins (on)");
    ok(!vibe::airm::decide(Choice::Off, "{\"rows\":[{\"id\":\"dec_airm\",\"pct\":0.6}]}", -1, need), "…the owner's \"wefax-airm\" wins (off)");
    ok(!vibe::airm::decide(Choice::Auto, "{\"rows\":[{\"id\":\"dec_wefax\",\"pct\":3}]}", -1, need) && need, "an older benchmark (no row): off until measured, and measure");
    ok(vibe::airm::decide(Choice::Auto, "", 0.5, need) && !need, "…measured here at 0.5 %: on");
    ok(ownerChoice(true, false) == Choice::On && ownerChoice(false, false) == Choice::Auto, "the owner's tokens");
    const double p = vibe::pcbench::activePct();
    std::printf("   this machine's dec_airm figure: %.4f %% of a core (green below %.1f %%)\n", p, kGreenPct);
    ok(p >= 0, "the benchmark's own scene engages (a figure, not 'never engaged')");
    // the DecoderHost follows the switch
    vibe::DecoderHost::radarAllowed().store(false);
    ok(vibe::DecoderHost::radarCancelFor("wefax") == vibe::DecoderHost::RadarMode::Off, "switched off: no canceller for WEFAX");
    vibe::DecoderHost::radarAllowed().store(true);
    ok(vibe::DecoderHost::radarCancelFor("wefax") == vibe::DecoderHost::RadarMode::Centred, "switched on: WEFAX centred");
}

// ── through a DecoderHost ────────────────────────────────────────────────────────────────────────────────────────────
struct Peer : DecoderPeer {
    std::mutex m; std::vector<std::vector<uint8_t>> bin; std::vector<std::string> txt;
    bool open() const override { return true; }
    void binary(const uint8_t* d, size_t n) override { std::lock_guard<std::mutex> lk(m); bin.emplace_back(d, d + n); }
    void text(const std::string& s) override { std::lock_guard<std::mutex> lk(m); txt.push_back(s); }
    int count(const std::string& needle) { std::lock_guard<std::mutex> lk(m); int n = 0; for (auto& t : txt) n += t.find(needle) != std::string::npos; return n; }
};
static void throughHost() {
    std::printf("── through a DecoderHost (the tap at 12 kS/s, USB)\n");
    Scene sc; sc.secs = 20;
    const Synth s = makeScene(sc);
    for (const char* ext : { "wefax", "fsk" }) {
        DecoderHost::Env e; const double dial = 6338600;
        e.dialHz = [dial] { return dial; }; e.rfOfAudio = [dial](double a) { return dial + a; }; e.modeOf = [] { return std::string("usb"); };
        std::vector<std::string> logs; std::mutex lm;
        e.log = [&](const std::string& l) { std::lock_guard<std::mutex> g(lm); logs.push_back(l); };
        DecoderHost h(e, "s1");
        auto p = std::make_shared<Peer>(); h.addPeer(p);
        const bool wf = !std::strcmp(ext, "wefax");
        h.start(ext, wf ? "{\"lpm\":120,\"carrier\":1900,\"deviation\":400,\"image_width\":1809}" : "{\"center_frequency\":1000,\"shift\":170,\"baud_rate\":45.45}");
        const size_t tb = 240;
        for (size_t i = 0; i < s.x.size(); i += tb) {
            h.feedChannelIq(s.x.data() + i, (int)std::min(tb, s.x.size() - i), sc.rate, true);
            while (h.queuedChannelIqSec() > 0.5) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        for (int w = 0; w < 300 && h.queuedChannelIqSec() > 0; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const auto in = h.radarInfo();
        bool logged = false; { std::lock_guard<std::mutex> g(lm); for (auto& l : logs) if (l.find("radar canceller: engaged") != std::string::npos) logged = true; }
        if (wf) {
            ok(in.state == PeriodicCanceller::Engaged, "wefax: engaged on its copy of the tap (" + f3(in.hz) + " Hz)");
            ok(p->count("\"active\":true,\"note\":\"radar 40 Hz") > 0, "wefax: decoder_note sent (\"" + h.radarNote() + "\")");
            ok(logged, "wefax: the server log says so");
            h.stop();
            ok(p->count("\"type\":\"decoder_note\",\"on\":false") > 0, "stopped: the note taken down");
        } else {
            ok(in.state == PeriodicCanceller::Off && p->count("decoder_note") == 0, "fsk: not opted in — no canceller, no note");
        }
        h.shutdown();
    }
}

// ── the real capture ─────────────────────────────────────────────────────────────────────────────────────────────────
namespace cap {
using M = vibedsp::RxPipeline::Mode;
struct Lane {
    std::string name; bool cancel = true;
    vibedsp::RxPipeline p;
    std::unique_ptr<DecoderHost> h;
    std::shared_ptr<Peer> peer;
    std::vector<std::string> logs; std::mutex lm;
    // the tap as the decoder's host got it, and through a canceller of our own (the same code, for the measurements)
    PeriodicCanceller meas, measC;   // causal and centred, side by side on the same tap
    std::vector<cf> tapIn, tapOut, tapOutC;
    double tapRate = 0;
};
static void decIqCb(void* c, const vibedsp::cf32* x, int n, double rate) {
    auto* L = (Lane*)c;
    if (L->cancel) {
        L->tapRate = rate;
        L->tapIn.insert(L->tapIn.end(), x, x + n);
        std::vector<cf> y(x, x + n);
        L->meas.process(y.data(), n, rate);
        L->tapOut.insert(L->tapOut.end(), y.begin(), y.end());
        std::vector<cf> yc(x, x + n);
        L->measC.process(yc.data(), n, rate);
        L->tapOutC.insert(L->tapOutC.end(), yc.begin(), yc.end());
    }
    L->h->feedChannelIq(reinterpret_cast<const std::complex<float>*>(x), n, rate, true);
}
static void audioCb(void* c, const float* pcm, int frames, int ch, int) {
    auto* L = (Lane*)c; std::vector<float> m((size_t)frames);
    for (int i = 0; i < frames; ++i) m[(size_t)i] = ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i];
    L->h->feed(m.data(), frames, 1, NAN);
}
/** measure.cpp's two figures on a stream: the 40-Hz-periodic share of the envelope's variance (synchronous fold over one
 *  period in 10 s blocks, noise-bias corrected) and the complex |R| at the period. */
static void periodic(const std::vector<cf>& v, double rate, double P, double& share, double& rho, double& pdb) {
    const size_t n = v.size(); const int Pi = (int)std::lround(P);
    std::vector<double> e(n); double me = 0, p = 0;
    for (size_t i = 0; i < n; ++i) { e[i] = std::abs(v[i]); me += e[i]; p += std::norm(v[i]); }
    me /= n; p /= n; pdb = 10 * std::log10(p + 1e-30);
    std::complex<double> r = 0; double pp = 0;
    for (size_t i = 0; i + Pi < n; ++i) { r += std::complex<double>(v[i + Pi]) * std::conj(std::complex<double>(v[i])); pp += std::norm(v[i]); }
    rho = std::abs(r) / pp;
    const size_t BL = (size_t)(rate * 10) / Pi * Pi; double ff = 0; int nb = 0;
    for (size_t s = 0; s + BL <= n; s += BL) {
        std::vector<double> fold((size_t)Pi, 0); double m = 0, var = 0;
        for (size_t i = 0; i < BL; ++i) { fold[i % Pi] += e[s + i]; m += e[s + i]; }
        m /= BL; for (size_t i = 0; i < BL; ++i) var += (e[s + i] - m) * (e[s + i] - m); var /= BL;
        double fv = 0; for (auto& f : fold) { f /= (double)(BL / Pi); fv += (f - m) * (f - m); } fv /= Pi;
        ff += (fv - var / (BL / Pi)) / var; nb++;
        if (std::getenv("PC_BLOCKS")) std::printf("      block %zu: %.1f %%\n", s / (size_t)rate, 100 * (fv - var / (BL / Pi)) / var);
    }
    share = nb ? 100 * ff / nb : 0;
}
static int run(const char* file, const std::string& outDir, double t0, double t1) {
    FILE* f = std::fopen(file, "rb");
    if (!f) { std::printf("   not run — %s is not here\n", file); return 3; }
    const int rate = 48000; const double centre = std::getenv("PC_CENTRE") ? std::atof(std::getenv("PC_CENTRE")) : 6336000, dial = 6340500 - 1900, dialOff = dial - centre;
    const char* msg = "{\"lpm\":120,\"carrier\":1900,\"deviation\":400,\"image_width\":1809,\"use_phasing\":true,\"auto_start\":true,\"auto_stop\":true}";
    std::vector<std::unique_ptr<Lane>> lanes;
    for (const char* nm : { "off", "on" }) {
        auto L = std::make_unique<Lane>(); L->name = nm; L->cancel = !std::strcmp(nm, "on");
        DecoderHost::Env e;
        e.dialHz = [dial] { return dial; }; e.rfOfAudio = [dial](double a) { return dial + a; }; e.modeOf = [] { return std::string("usb"); };
        Lane* lp = L.get();
        e.log = [lp](const std::string& l) { std::lock_guard<std::mutex> g(lp->lm); lp->logs.push_back(l); };
        L->h.reset(new DecoderHost(e, std::string("lane-") + nm));
        L->peer = std::make_shared<Peer>(); L->h->addPeer(L->peer);
        L->h->start("wefax", msg);
        if (!L->cancel) L->h->radarForceOffForTest();
        L->meas.setEnabled(L->cancel);
        L->measC.setCentred(true); L->measC.setEnabled(L->cancel);
        vibedsp::RxPipeline::Callbacks cb{}; cb.ctx = L.get(); cb.audio = audioCb; cb.decIq = decIqCb;
        L->p.setMeasureThread(false);
        L->p.start(rate, 1024, 10.0, 48000, cb);
        L->p.setTune(dialOff, M::SSB_USB, 2700);
        { const auto w = L->h->decoderTap(); L->p.setDecoderTap(w.hz, w.flat); }
        lanes.push_back(std::move(L));
    }
    std::fseek(f, (long)(t0 * rate * 2), SEEK_SET);
    const size_t blk = rate / 50;
    std::vector<unsigned char> raw(blk * 2); std::vector<vibedsp::cf32> z(blk);
    size_t done = 0; const size_t total = (size_t)((t1 - t0) * rate);
    while (done < total) {
        const size_t r = std::fread(raw.data(), 2, std::min(blk, total - done), f);
        if (r == 0) break;
        for (size_t i = 0; i < r; ++i) z[i] = vibedsp::cf32((raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f);
        for (auto& L : lanes) L->p.feed(z.data(), (int)r);
        done += r;
        for (auto& L : lanes) while (L->h->queued() > 48000 || L->h->queuedChannelIqSec() > 0.5) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::fclose(f);
    for (auto& L : lanes) { L->p.stop(); for (int w = 0; w < 500 && (L->h->queued() || L->h->queuedChannelIqSec() > 0); ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const double secs = (double)done / rate;
    std::map<std::string, int> starts, phasings;
    for (auto& L : lanes) {
        // every line drawn, in order (each START begins a fresh chart below the last)
        std::vector<std::vector<uint8_t>> rows; uint32_t width = 1809; int nStart = 0;
        std::map<uint32_t, std::vector<uint8_t>> chart;
        auto flush = [&] { for (auto& kv : chart) rows.push_back(kv.second); chart.clear(); };
        { std::lock_guard<std::mutex> lk(L->peer->m);
          for (auto& fr : L->peer->bin) {
              if (fr.empty()) continue;
              if (fr[0] == 0x02) { flush(); nStart++; if (!rows.empty()) rows.push_back(std::vector<uint8_t>(width, 0)); }
              else if (fr[0] == 0x01 && fr.size() >= 9) {
                  const uint32_t ln = (uint32_t)fr[1] << 24 | (uint32_t)fr[2] << 16 | (uint32_t)fr[3] << 8 | fr[4];
                  const uint32_t w = (uint32_t)fr[5] << 24 | (uint32_t)fr[6] << 16 | (uint32_t)fr[7] << 8 | fr[8];
                  if (w == 0 || fr.size() < 9 + w) continue;
                  width = w; std::vector<uint8_t> row(fr.begin() + 9, fr.begin() + 9 + w); row.resize(1809 > w ? w : w); chart[ln] = row;
              }
          } }
        flush();
        const std::string out = outDir + "/" + L->name + ".pgm";
        if (FILE* o = std::fopen(out.c_str(), "wb")) {
            std::fprintf(o, "P5\n%u %zu\n255\n", width, rows.size());
            for (auto& r : rows) { r.resize(width, 0); std::fwrite(r.data(), 1, width, o); }
            std::fclose(o);
        }
        int phase = 0;
        { std::lock_guard<std::mutex> g(L->lm);
          for (auto& l : L->logs) {
              if (l.find("wefax") != std::string::npos || l.find("radar") != std::string::npos) std::printf("     [%s] %s\n", L->name.c_str(), l.c_str());
              if (l.find("phasing") != std::string::npos || l.find("phased") != std::string::npos) phase++;
          } }
        starts[L->name] = nStart; phasings[L->name] = phase;
        std::printf("   %-3s %zu lines × %u, %d START(s), %d phasing log line(s), decode thread %.2f ms/s\n", L->name.c_str(), rows.size(), width, nStart, phase,
                    (double)L->h->cpuNs() / 1e6 / secs);
        if (L->cancel) {
            const auto in = L->h->radarInfo();
            std::printf("   on: canceller state %d, %.4f Hz, period %.4f samples at %.1f S/s, |R| %.3f, contrast %.3f, IQ power −%.1f dB, note \"%s\"\n",
                        (int)in.state, in.hz, in.periodSamples, L->tapRate, in.rho, in.contrast, in.shadowDb, L->h->radarNote().c_str());
            ok(in.state == PeriodicCanceller::Engaged, "the canceller engaged on the real radar");
            ok(std::fabs(in.hz - 40.0) < 0.01, "…at " + f3(in.hz) + " Hz (the prototype: 40.000)");
            // the tap's periodic share and power, before / after (from 30 s in: the canceller settled)
            const size_t a = (size_t)(30 * L->tapRate);
            if (L->tapIn.size() > a + (size_t)(60 * L->tapRate)) {
                const size_t D = (size_t)L->measC.latencySamples();
                const std::vector<cf> vi(L->tapIn.begin() + (long)a, L->tapIn.end() - (long)D), vo(L->tapOut.begin() + (long)a, L->tapOut.end() - (long)D),
                                      vc(L->tapOutC.begin() + (long)(a + D), L->tapOutC.end());
                const double P = L->tapRate / in.hz;
                double si, ri, pi, so, ro, po, sc, rc, pc2;
                periodic(vi, L->tapRate, P, si, ri, pi); periodic(vo, L->tapRate, P, so, ro, po); periodic(vc, L->tapRate, P, sc, rc, pc2);
                std::printf("   tap (±3.2 kHz) before:          power %.2f dB, |R(P)| %.3f, 40 Hz periodic share %.1f %%\n", pi, ri, si);
                std::printf("   tap after, CAUSAL (0 latency):  power %.2f dB, |R(P)| %.3f, 40 Hz periodic share %.1f %%   (−%.1f dB)\n", po, ro, so, pi - po);
                std::printf("   tap after, CENTRED (%.2f s):    power %.2f dB, |R(P)| %.3f, 40 Hz periodic share %.1f %%   (−%.1f dB)\n", L->measC.latencySec(), pc2, rc, sc, pi - pc2);
                ok(sc < 0.3 * si, "centred: the 40 Hz periodic share " + f1(si) + " % → " + f1(sc) + " %");
                ok(so < 0.3 * si, "the 40 Hz periodic share (whole run, the no-fax gap included) " + f1(si) + " % → " + f1(so) + " %");
                ok(ro < 0.3 * ri, "|R(P)| " + f3(ri) + " → " + f3(ro));
            }
            std::printf("   canceller CPU on the decode thread is inside 'decode thread' above\n");
        }
    }
    ok(starts["on"] >= starts["off"], "START detections: off " + std::to_string(starts["off"]) + ", on " + std::to_string(starts["on"]));
    for (auto& L : lanes) L->h->shutdown();
    return 0;
}
} // namespace cap

// ── the real capture through a BACKGROUND WEFAX VFO (bg::BgRunner: its channeliser, the canceller on the VFO's slice, its
//    demodulator, the WEFAX host with auto start / stop, the gallery) — on and off ──
namespace bgcap {
static int run(const char* file, const std::string& outDir, bool on) {
    FILE* f = std::fopen(file, "rb");
    if (!f) { std::printf("   not run — %s is not here\n", file); return 3; }
    DecoderHost::radarOffForTest().store(!on);
    const std::string dir = outDir + (on ? "/bg-on" : "/bg-off");
    std::string mk = "mkdir -p '" + dir + "'"; if (std::system(mk.c_str()) != 0) return 1;
    gallery::Store store; store.setDir(dir);
    FileSlots slots("", [] { return 4; });
    std::mutex lm;
    bg::BgRunner r; bg::BgRunner::Params p;
    p.sampleRate = 48000; p.centreHz = 6336000; p.fftSize = 8192; p.slots = &slots; p.store = &store;
    p.profile.centreHz = p.centreHz;
    bg::Vfo v; v.mode = "usb"; v.dec = "wefax"; v.hz = 6340500 - 1900;
    p.profile.vfos = { v };
    p.log = [&](const std::string& t) { std::lock_guard<std::mutex> g(lm);
        if (t.find("wefax") != std::string::npos || t.find("radar") != std::string::npos) std::printf("     [bg-%s] %s\n", on ? "on" : "off", t.c_str()); };
    p.wefaxHourSecs = 60;
    const double c0 = cpuNow();
    r.start(p);
    std::vector<unsigned char> raw(16384 * 2); std::vector<vibedsp::cf32> z(16384);
    size_t r0;
    while ((r0 = std::fread(raw.data(), 2, 16384, f)) > 0) {
        for (size_t i = 0; i < r0; ++i) z[i] = vibedsp::cf32((raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f);
        while (r.queuedForTest() > 48000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        r.feedIq(z.data(), (int)r0);
    }
    std::fclose(f);
    while (r.queuedForTest() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::this_thread::sleep_for(std::chrono::milliseconds(3000));
    r.stop();
    std::printf("   bg-%s: gallery %s\n", on ? "on" : "off", store.listJson("wefax", 20).c_str());
    (void)c0;
    DecoderHost::radarOffForTest().store(false);
    return 0;
}
// ★★★ 12-13 --bgst FILE FFT: a WEFAX STATIONS VFO (the background station list) on a 48 kS/s dial-at-DC capture — tonight's
//     Boston (boston_dial6338600_48000_20261213-0258.cu8) — through the real BgRunner. FFT sets the slice: 32 → the whole 48 kS/s
//     as the slice (narrowed to 12 kS/s), 64 → 24 kS/s (→ 12). Prints the radar canceller's engage / release lines and the
//     seconds it was engaged (the slice tap: what the canceller saw, and at what rate).
static int stations(const char* file, int fft, int* engagesOut = nullptr, int* releasesOut = nullptr, double* onOut = nullptr) {
    FILE* f = std::fopen(file, "rb");
    if (!f) { std::printf("   not run — %s is not here\n", file); return 3; }
    double rate = 0, tNow = 0, onAt = -1, onSec = 0; int blk = 0, engages = 0, releases = 0; size_t fed = 0;
    gallery::Store store; char tdir[256]; std::snprintf(tdir, sizeof tdir, "%s/pc-bgst-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
    store.setDir(mkdtemp(tdir) ? tdir : "/tmp");
    FileSlots slots("", [] { return 4; });
    std::mutex lm;
    bg::BgRunner r; bg::BgRunner::Params p;
    p.sampleRate = 48000; p.centreHz = 6338600; p.fftSize = fft; p.slots = &slots; p.store = &store;
    p.profile.centreHz = p.centreHz;
    bg::Vfo v; v.hz = 0; v.mode = "usb"; v.dec = "wefax-stations"; v.fax = { 6340500 };
    p.profile.vfos = { v };
    p.log = [&](const std::string& t) { std::lock_guard<std::mutex> g(lm);
        if (t.find("radar") != std::string::npos || t.find("nterference") != std::string::npos) std::printf("     [bgst %6.1f s] %s\n", tNow, t.c_str());
        if (t.find("engaged on") != std::string::npos && onAt < 0) { onAt = tNow; ++engages; }
        if (t.find("released on") != std::string::npos && onAt >= 0) { onSec += tNow - onAt; onAt = -1; ++releases; } };
    r.faxSliceTapForTest = [&](const std::string&, const vibedsp::cf32*, int n, double rt) { std::lock_guard<std::mutex> g(lm); rate = rt; blk = n; fed += (size_t)n; tNow = fed / rt; };
    r.start(p);
    std::vector<unsigned char> raw(16384 * 2); std::vector<vibedsp::cf32> z(16384);
    size_t r0;
    while ((r0 = std::fread(raw.data(), 2, 16384, f)) > 0) {
        for (size_t i = 0; i < r0; ++i) z[i] = vibedsp::cf32((raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f);
        while (r.queuedForTest() > 48000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        r.feedIq(z.data(), (int)r0);
    }
    std::fclose(f);
    while (r.queuedForTest() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    r.stop();
    if (onAt >= 0) onSec += tNow - onAt;
    std::printf("   bgst fft %d: the canceller saw %.1f S/s, %d a block, %.0f s — ENGAGED %.0f s\n", fft, rate, blk, tNow, onSec);
    if (engagesOut) *engagesOut = engages;
    if (releasesOut) *releasesOut = releases;
    if (onOut) *onOut = onSec;
    return 0;
}
} // namespace bgcap

// ★ --weak: the synthetic radar from 12 dB under the fax up to level with it (centred, the band set): when it engages and
//   whether the output is closer to fax + noise than the input was (the radar's error before, everything's after)
static int weakSweep() {
    gC = true;
    for (int over = 0; over < 2; ++over)
    for (double db : { -12.0, -9.0, -6.0, -4.0, -2.0, 0.0 }) {
        Scene sc; sc.secs = 60; sc.radarDb = db;
        if (over) { sc.sweepLo = 500; sc.sweepHi = 5800; }   // a sweep over the tones and on above the band (Boston's block covers both)
        const Synth s = makeScene(sc);
        PeriodicCanceller pc; mk(pc);
        const RunOut r = runPc(pc, s.x, sc.rate, 240);
        const double before = 10 * std::log10(powr(s.radar.data(), s.radar.size()) / powr(s.rest.data(), s.rest.size()));
        std::printf("   %s radar %+5.1f dB: engaged at %5.1f s, |R| %.2f env %.2f out %.2f shadow %.2f dB; error vs fax+noise %+.1f dB → %+.1f dB (40–60 s)\n",
                    over ? "sweep 0.5–5.8 kHz" : "sweep ±2.8 kHz   ", db, r.engagedAt, pc.info().rho, pc.info().env, pc.info().out, pc.info().shadowDb, before, restKeptDb(r, s, sc.rate, 40, 60));
    }
    return 0;
}

/** ★★ 12-13 Boston 6340.5 02:58 (a radar less coherent sweep to sweep): engaged once and HELD. It released at 102.5 s and
 *  re-engaged at 123.1 s — a check's stray period peak (299.2–299.4 for exactly 300) restarted the template, which then took
 *  nothing off until "not helping" let go. Run only where the capture is (Stuart's Mac). */
static void bostonHolds() {
    const std::string f = std::string(std::getenv("HOME") ? std::getenv("HOME") : "") + "/VibeSDR-test-audio/wefax-6340-radar/boston_dial6338600_48000_20261213-0258.cu8";
    std::printf("── Boston 6340.5 12-13 02:58 (real IQ, a background WEFAX stations VFO): engaged once, held\n");
    if (FILE* t = std::fopen(f.c_str(), "rb")) std::fclose(t); else { std::printf("   not run — %s is not here\n", f.c_str()); return; }
    int e = 0, r = 0; double on = 0;
    bgcap::stations(f.c_str(), 64, &e, &r, &on);
    ok(e == 1 && r == 0 && on > 280, "engaged " + std::to_string(e) + " time(s), released " + std::to_string(r) + ", engaged " + f1(on) + " s of 300 (1 / 0 / > 280; was 2 / 1 / 266)");
}

int main(int argc, char** argv) {
    if (argc >= 2 && std::strcmp(argv[1], "--weak") == 0) return weakSweep();
    if (argc >= 4 && std::strcmp(argv[1], "--bgst") == 0) return bgcap::stations(argv[2], std::atoi(argv[3]));
    if (argc >= 4 && std::strcmp(argv[1], "--bg") == 0) {
        int rc = bgcap::run(argv[2], argv[3], false); if (rc) return rc;
        return bgcap::run(argv[2], argv[3], true);
    }
    if (argc >= 4 && std::strcmp(argv[1], "--capture") == 0) {
        const double t0 = argc > 4 ? std::atof(argv[4]) : 0.0, t1 = argc > 5 ? std::atof(argv[5]) : 900.0;
        const int rc = cap::run(argv[2], argv[3], t0, t1);
        if (rc) return rc;
        std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
        return fails ? 1 : 0;
    }
    for (int pass = 0; pass < 2; ++pass) {
        gC = pass == 1;
        std::printf("\n════ %s ════\n", gC ? "CENTRED (±W periods, fixed latency — WEFAX)" : "CAUSAL (zero latency)");
        fractionalRadar();
        integerPeriod48k();
        drift();
        onOff();
        noFlapping();
        noRadarBitIdentical();
        weakRadarStaysOff();
        dashedCharts();
        radarOverDashes();
        blockRhythm();
        stanagNeighbour();
        cpu();
    }
    gC = false;
    bostonHolds();
    sliceClean();
    throughHost();
    airmRule();
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
