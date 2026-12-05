// test-loudness-leveller — ★★ b102 the AM family's programme loudness leveller (vibedsp/loudness_leveller.h). SILENT, synthetic.
//
// The object alone (48 kHz audio, the "programme" = speech-like band noise with syllables and pauses, or a bass-heavy one):
//   1. A quiet station is brought UP and a loud one DOWN to the same level (within 1 dB of the target), bounded.
//   2. NEVER PUMPS: inside a programme with pauses (40 % silence) the gain's spread is < 0.25 dB once settled; silence
//      alone moves nothing.
//   3. FADES: the carrier 10 dB down for 4 s while the audio swings → the gain does not move one step in the fade.
//   4. A NEW STATION converges in a few seconds (≤ 6 s within 1 dB); the same level step WITHOUT a retune (programme
//      change) moves at ≤ 0.5 dB/s.
//   5. HISS: no boost on a poor SNR (≤ kBoostSnrLo); a cut is always allowed.
//   6. Two identical ears level exactly as mono (the same gain, both ears).
//   7. A decoder's hold: bit-identical.
//   8. K + 150 Hz: a bass-only programme reads well under a mid-band one of the same power.
// The real RxPipeline (synthetic AM IQ):
//   9. AM family (SAM): two stations at different modulation depths end closer together with it than without.
//  10. NFM RAW (data): bit-identical. SSB: an empty channel is never lifted; a talker is levelled and HELD between overs.
//      NFM voice: squelch-open noise (no carrier) is never levelled.
//  11. The NR's input-gain readout carries the leveller's gain (audioGainDb = AGC + leveller).
//  12. CPU per listener.
#include "vibedsp/vibedsp.h"
#include "vibedsp/loudness_leveller.h"

#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <vector>

using namespace vibedsp;
using LL = LoudnessLeveller;
using M = RxPipeline::Mode;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
static const int FS = 48000;

// speech-like programme: band noise (one-pole 300 Hz HP + 3 kHz LP), 4 Hz syllables, a pause fraction; amp = RMS scale
static std::vector<float> programme(double secs, double amp, unsigned seed, double pauseFrac = 0.0, bool bass = false) {
    const size_t n = (size_t)(secs * FS);
    std::vector<float> x(n);
    std::mt19937 rng(seed); std::normal_distribution<double> g(0.0, 1.0); std::uniform_real_distribution<double> u(0, 1);
    double hp = 0, lp = 0, prev = 0, lp2 = 0;
    const double aHp = std::exp(-2 * M_PI * 300.0 / FS), aLp = 1 - std::exp(-2 * M_PI * (bass ? 150.0 : 3000.0) / FS);
    bool on = true; size_t seg = 0;
    for (size_t i = 0; i < n; ++i) {
        if (i >= seg) { on = u(rng) >= pauseFrac; seg = i + (size_t)(FS * (0.3 + 0.7 * u(rng))); }
        const double w = g(rng);
        double y;
        if (bass) { lp += aLp * (w - lp); lp2 += aLp * (lp - lp2); y = lp2 * 6.0; }
        else { hp = aHp * (hp + w - prev); prev = w; lp += aLp * (hp - lp); y = lp * 2.0; }
        const double syl = 0.6 + 0.4 * std::sin(2 * M_PI * 4.0 * i / FS);
        x[i] = (float)(amp * y * syl * (on ? 1.0 : 0.0));
    }
    return x;
}
struct Trace { std::vector<float> g, lev; std::vector<int> held, fast; };
// run in 10 ms blocks; carrier dB and SNR per block from callbacks
template <class Car>
static Trace run(LL& lv, std::vector<float>& x, float snr, Car car, std::vector<float>* r = nullptr) {
    Trace t;
    for (size_t i = 0; i < x.size(); i += 480) {
        const int m = (int)std::min<size_t>(480, x.size() - i);
        lv.setCarrierDb(car(i / (double)FS)); lv.setSnrDb(snr);
        lv.process(x.data() + i, r ? r->data() + i : nullptr, m);
        t.g.push_back(lv.gainDb()); t.lev.push_back(lv.levelLufs()); t.held.push_back(lv.held()); t.fast.push_back(lv.fast());
    }
    return t;
}
static float steadyCar(double) { return -10.0f; }
static double sd(const std::vector<float>& v, size_t a, size_t b) {
    double s = 0, s2 = 0; int n = 0; for (size_t i = a; i < b && i < v.size(); ++i) { s += v[i]; s2 += (double)v[i] * v[i]; ++n; }
    const double m = s / std::max(1, n); return std::sqrt(std::max(0.0, s2 / std::max(1, n) - m * m));
}

// ── the pipeline: synthetic AM at the carrier offset FC, modulation depth m, speech-like programme ──
static const double PFS = 48000.0, FC = 5000.0;
static std::vector<cf32> amIq(const std::vector<float>& prog, double m, double carrier, double noise, unsigned seed) {
    std::mt19937 rng(seed); std::normal_distribution<double> g(0.0, noise);
    std::vector<cf32> iq(prog.size());
    for (size_t i = 0; i < prog.size(); ++i) {
        const double a = carrier * (1.0 + m * std::max(-1.0f, std::min(1.0f, prog[i])));
        const std::complex<double> v = a * std::polar(1.0, 2 * M_PI * FC * i / PFS) + std::complex<double>(g(rng), g(rng));
        iq[i] = cf32((float)v.real(), (float)v.imag());
    }
    return iq;
}
// SSB: the programme as an upper sideband at FC (the DSB product, the receiver's USB filter keeps the upper half)
static std::vector<cf32> ssbIq(const std::vector<float>& prog, double noise, unsigned seed) {
    std::mt19937 rng(seed); std::normal_distribution<double> g(0.0, noise);
    std::vector<cf32> iq(prog.size());
    for (size_t i = 0; i < prog.size(); ++i) {
        const std::complex<double> v = 0.05 * prog[i] * std::polar(1.0, 2 * M_PI * FC * i / PFS) + std::complex<double>(g(rng), g(rng));
        iq[i] = cf32((float)v.real(), (float)v.imag());
    }
    return iq;
}
struct PRun { std::vector<float> y; std::vector<float> lev, agc, lufs; double cpu = 0; };
static PRun pipe(const std::vector<cf32>& iq, M mode, double off, double bw, bool levOn, bool hold = false, bool nfmVoice = true) {
    PRun r;
    struct Ctx { PRun* r; RxPipeline* p; } ctx{ &r, nullptr };
    RxPipeline::Callbacks cb; cb.ctx = &ctx;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* k = (Ctx*)c;
        for (int i = 0; i < frames * ch; ++i) k->r->y.push_back(pcm[i]);
        k->r->lev.push_back(k->p->levellerGainDb()); k->r->agc.push_back(k->p->audioGainDb()); k->r->lufs.push_back(k->p->levellerLufs());
    };
    RxPipeline p; p.setMeasureThread(false); ctx.p = &p;
    p.setLoudnessLevellerBench(!levOn);
    p.setHissEaseHold(hold);
    p.setNfmVoice(nfmVoice);
    p.start(PFS, 1024, 20.0, 48000, cb);
    p.setTune(off, mode, bw);
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < iq.size(); i += 960) p.feed(iq.data() + i, (int)std::min<size_t>(960, iq.size() - i));
    r.cpu = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    p.stop();
    return r;
}
static double rmsDb(const std::vector<float>& y, size_t a) {
    double e = 0; size_t n = 0; for (size_t i = a; i < y.size(); ++i) { e += (double)y[i] * y[i]; ++n; }
    return 10 * std::log10(e / std::max<size_t>(1, n) + 1e-30);
}

int main() {
    std::printf("test-loudness-leveller (target %.0f, %.0f %% of the gap, ±%.0f dB, τ %.0f s, slew %.1f dB/s)\n",
                LL::kTargetLufs, 100 * LL::kFraction, LL::kBoundDb, LL::kTauS, LL::kSlewDbS);
    // 1. quiet up, loud down, bounded
    {
        LL a, b, c;
        auto q = programme(40, 0.06, 1, 0.2), l = programme(40, 0.2, 2, 0.2), huge = programme(40, 2.0, 3, 0.2);
        const Trace ta = run(a, q, 50, steadyCar), tb = run(b, l, 50, steadyCar), tc = run(c, huge, 50, steadyCar);
        const float outA = ta.lev.back() + ta.g.back(), outB = tb.lev.back() + tb.g.back();
        std::printf("   quiet: level %.1f gain %+.2f → %.1f | loud: level %.1f gain %+.2f → %.1f | huge: gain %+.2f\n",
                    ta.lev.back(), ta.g.back(), outA, tb.lev.back(), tb.g.back(), outB, tc.g.back());
        const float wantA = std::min(LL::kBoundDb, LL::kFraction * (LL::kTargetLufs - ta.lev.back()));
        const float wantB = std::max(-LL::kBoundDb, LL::kFraction * (LL::kTargetLufs - tb.lev.back()));
        ok(ta.g.back() > 1.0f && tb.g.back() < -0.5f, "1. the quiet station is brought up, the loud one down");
        ok(std::fabs(ta.g.back() - wantA) < 0.6f && std::fabs(tb.g.back() - wantB) < 0.6f, "1. each by its share of the gap (GENTLE: part of the way)");
        ok(std::fabs(outA - outB) < std::fabs(ta.lev.back() - tb.lev.back()) - 2.0f && std::fabs(outA - outB) > 1.0f,
           "1. the gap between them narrows, and some of it remains");
        ok(tc.g.back() >= -LL::kBoundDb - 1e-3f && tc.g.back() < -LL::kBoundDb + 0.1f, "1. bounded (a huge station: the full bound, no more)");
    }
    // 2. never pumps: 40 % pauses, then 10 s of silence
    {
        LL a;
        auto x = programme(60, 0.1, 4, 0.4);
        for (size_t i = 50 * FS; i < x.size(); ++i) x[i] = 0.0f;
        const Trace t = run(a, x, 50, steadyCar);
        const double s = sd(t.g, 1500, 5000);   // 15…50 s (10 ms blocks)
        float mv = 0; for (size_t i = 5000; i < t.g.size(); ++i) mv = std::max(mv, std::fabs(t.g[i] - t.g[4999]));
        std::printf("   programme with 40 %% pauses: gain sd %.3f dB (15–50 s); silence moved it %.3f dB\n", s, mv);
        ok(s < 0.25, "2. no pumping (gain sd < 0.25 dB inside a programme with pauses)");
        ok(mv < 1e-6f, "2. silence moves nothing");
    }
    // 3. fades: carrier −10 dB for 20–24 s, and the audio (as the AGC lifts the noise) 6 dB louder meanwhile
    {
        LL a;
        auto x = programme(40, 0.05, 5, 0.1);
        for (size_t i = 20 * FS; i < 24 * FS; ++i) x[i] *= 2.0f;
        const Trace t = run(a, x, 50, [](double s) { return s >= 20.0 && s < 24.0 ? -20.0f : -10.0f; });
        float mv = 0; int held = 0;
        for (size_t i = 2001; i < 2500; ++i) { mv = std::max(mv, std::fabs(t.g[i] - t.g[2000])); held += t.held[i]; }
        std::printf("   fade (20–24 s): gain moved %.3f dB, held %d of 499 blocks\n", mv, held);
        ok(mv < 1e-6f, "3. the gain holds through the fade and for its tail");
    }
    // 4. a new station converges fast; a programme change without retune moves slowly
    {
        LL a, b;
        auto x = programme(60, 0.2, 6, 0.1);
        for (size_t i = 30 * FS; i < x.size(); ++i) x[i] *= 0.3f;   // −10.5 dB at 30 s
        auto y = x;
        Trace ta, tb;
        {   // with newStation at 30 s
            std::vector<float> h1(x.begin(), x.begin() + 30 * FS), h2(x.begin() + 30 * FS, x.end());
            ta = run(a, h1, 50, steadyCar); a.newStation(); Trace t2 = run(a, h2, 50, steadyCar);
            ta.g.insert(ta.g.end(), t2.g.begin(), t2.g.end());
        }
        tb = run(b, y, 50, steadyCar);
        const float fin = ta.g.back();
        size_t arr = ta.g.size(); for (size_t i = ta.g.size(); i-- > 3000;) { if (std::fabs(ta.g[i] - fin) > 1.0f) break; arr = i; }
        float maxRate = 0; for (size_t i = 3100; i < tb.g.size(); ++i) maxRate = std::max(maxRate, std::fabs(tb.g[i] - tb.g[i - 100]));
        std::printf("   new station: within 1 dB of %+.2f after %.1f s | no retune: fastest move %.2f dB/s\n", fin, (arr - 3000) * 0.01, maxRate);
        ok((arr - 3000) * 0.01 <= 6.0, "4. a new station arrives within 6 s");
        ok(maxRate <= LL::kSlewDbS + 0.05f, "4. without a retune the gain moves at ≤ kSlewDbS");
    }
    // 5. hiss: no boost at a poor SNR; cut always
    {
        LL a, b;
        auto q = programme(30, 0.02, 7, 0.1), l = programme(30, 0.2, 8, 0.1);
        const Trace ta = run(a, q, 25, steadyCar), tb = run(b, l, 25, steadyCar);
        std::printf("   SNR 25 dB: quiet %+.2f dB, loud %+.2f dB\n", ta.g.back(), tb.g.back());
        ok(ta.g.back() <= 0.0f, "5. no boost on a poor carrier");
        ok(tb.g.back() < -0.5f, "5. a loud station is still pulled down");
    }
    // 6. two identical ears = mono, and one gain on both
    {
        LL a, b;
        auto m = programme(30, 0.02, 9, 0.2), l = m, r = m;
        run(a, m, 50, steadyCar); run(b, l, 50, steadyCar, &r);
        bool same = true; for (size_t i = 0; i < m.size(); ++i) same &= std::fabs(m[i] - l[i]) < 1e-6f && l[i] == r[i];
        ok(same, "6. identical ears level exactly as mono, the same gain on both");
    }
    // 7. hold
    {
        LL a; a.setHold(true);
        auto x = programme(10, 0.02, 10, 0.2), y = x;
        run(a, x, 50, steadyCar);
        ok(x == y, "7. a decoder's hold: bit-identical");
    }
    // 8. K + 150 Hz
    {
        LL a, b;
        auto mid = programme(20, 0.1, 11, 0.0), bass = programme(20, 0.1, 11, 0.0, true);
        double em = 0, eb = 0; for (float v : mid) em += v * v; for (float v : bass) eb += v * v;
        for (float& v : bass) v *= (float)std::sqrt(em / eb);   // the same power
        const Trace tm = run(a, mid, 50, steadyCar), tb = run(b, bass, 50, steadyCar);
        std::printf("   same power: mid-band reads %.1f, bass %.1f\n", tm.lev.back(), tb.lev.back());
        ok(tb.lev.back() < tm.lev.back() - 6.0f, "8. a bass-only programme reads well under a mid-band one of the same power");
    }
    // ── the pipeline ──
    {
        auto prog = programme(30, 0.25, 12, 0.15);
        const auto lo = amIq(prog, 0.3, 0.05, 0.0005, 13), hi = amIq(prog, 0.9, 0.05, 0.0005, 13);
        const PRun l0 = pipe(lo, M::SAM, FC, 9000, false), l1 = pipe(lo, M::SAM, FC, 9000, true);
        const PRun h0 = pipe(hi, M::SAM, FC, 9000, false), h1 = pipe(hi, M::SAM, FC, 9000, true);
        const size_t a = 20 * 48000;
        const double gap0 = rmsDb(h0.y, a) - rmsDb(l0.y, a), gap1 = rmsDb(h1.y, a) - rmsDb(l1.y, a);
        std::printf("   SAM 30 %% vs 90 %% modulation: gap today %.2f dB, with the leveller %.2f dB (gains %+.2f / %+.2f)\n",
                    gap0, gap1, l1.lev.back(), h1.lev.back());
        ok(std::fabs(gap1) < std::fabs(gap0) - 1.0 || std::fabs(gap1) < 1.0, "9. AM family: two stations end closer together");
        bool nrOk = true;
        for (size_t i = 0; i < l1.agc.size() && i < l0.agc.size(); ++i) if (std::fabs((l1.agc[i] - l0.agc[i]) - l1.lev[i]) > 0.05f) { nrOk = false; break; }
        ok(nrOk, "11. the NR's input-gain readout = the AGC's + the leveller's");
        const PRun hh = pipe(lo, M::SAM, FC, 9000, true, true);
        ok(hh.y == l0.y, "7. pipeline: a decoder's hold → bit-identical to the leveller bypassed");
        std::printf("   CPU (SAM, 30 s): bypassed %.1f ms, leveller %.1f ms → +%.3f %% of a core\n", l0.cpu * 1e3, l1.cpu * 1e3, 100 * (l1.cpu - l0.cpu) / 30);
        // 10. NFM RAW (data): bit-identical
        {
            const PRun x0 = pipe(lo, M::NFM, FC, 12500, false, false, false), x1 = pipe(lo, M::NFM, FC, 12500, true, false, false);
            ok(x0.y == x1.y && !x0.y.empty(), "10. NFM RAW (a data decoder's audio): bit-identical with the leveller on or bypassed");
        }
        // 10. SSB: an EMPTY channel (noise only) is never brought up; a quiet talker in pauses is, and held between overs
        {
            std::vector<float> none(30 * 48000, 0.0f);
            const auto empty = ssbIq(none, 0.0005, 21);
            const PRun e1 = pipe(empty, M::SSB_USB, FC, 2700, true);
            float mx = 0; for (float g : e1.lev) mx = std::max(mx, std::fabs(g));
            std::printf("   USB, noise only: the leveller's gain never left %.3f dB\n", mx);
            ok(mx < 1e-6f, "10. USB: an empty channel is not brought up (nor down)");
            auto talk = programme(40, 0.25, 22, 0.35);
            const auto sq = ssbIq(talk, 0.00005, 23);
            const PRun s0 = pipe(sq, M::SSB_USB, FC, 2700, false), s1 = pipe(sq, M::SSB_USB, FC, 2700, true);
            const double d = rmsDb(s1.y, 20 * 48000) - rmsDb(s0.y, 20 * 48000);
            float mv = 0; for (size_t i = s1.lev.size() / 2; i < s1.lev.size(); ++i) mv = std::max(mv, std::fabs(s1.lev[i] - s1.lev[s1.lev.size() / 2]));
            std::printf("   USB, a talker with 35 %% pauses: %+.2f dB (gain %+.2f), the gain's largest move over the last 20 s %.2f dB\n", d, s1.lev.back(), mv);
            const float want = std::max(-LL::kBoundDb, std::min(LL::kBoundDb, LL::kFraction * (LL::kTargetLufs - s1.lufs.back())));
            std::printf("   USB talker: learned %.2f LUFS → gain %+.2f (its share %+.2f)\n", s1.lufs.back(), s1.lev.back(), want);
            ok(std::isfinite(s1.lufs.back()) && std::fabs(s1.lev.back() - want) < 0.6f, "10. USB: a talker is levelled by its share of the gap");
            ok(mv < 0.6f, "10. USB: held between overs (no creep in the pauses)");
        }
        // 10. NFM VOICE: squelch-open noise (no carrier) is never levelled
        {
            std::vector<cf32> noise(20 * 48000); std::mt19937 rng(24); std::normal_distribution<double> g(0.0, 0.05);
            for (auto& v : noise) v = cf32((float)g(rng), (float)g(rng));
            const PRun n1 = pipe(noise, M::NFM, FC, 12500, true);
            float mx = 0; for (float g2 : n1.lev) mx = std::max(mx, std::fabs(g2));
            ok(mx < 1e-6f, "10. NFM voice: no carrier (squelch-open noise) → nothing levelled");
        }
    }
    std::printf("test-loudness-leveller: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
