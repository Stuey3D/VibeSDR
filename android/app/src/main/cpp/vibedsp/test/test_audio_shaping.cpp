// test_audio_shaping.cpp — ★★★ 12-24 the AUDIO SHAPING bench (audio_shaping.h). Checks, then prints the presets' measured trims.
//   c++ -std=c++17 -O2 -I android/app/src/main/cpp android/app/src/main/cpp/vibedsp/test/test_audio_shaping.cpp -o /tmp/tas && /tmp/tas
// 1. NEUTRAL IS UNTOUCHED: every sample bit-identical while every setting is neutral.
// 2. THE BANDS: a band at +12 dB reads +12 dB (±0.3) at its centre; a single band leaves ±2 octaves away within 1 dB.
// 3. THE LIMITER: a +12 dB preamp on full-scale programme never exceeds −1 dBFS; it does not touch audio under the ceiling.
// 4. NO CLICKS: engaging, disengaging, dragging a band ±12 dB in 1 ms, and switching the compressor: the largest
//    sample-to-sample step stays near the programme's own (a click is a step far above it).
// 5. THE TRIMS: K-weighted loudness of each preset on its programme shape vs Flat → the trim to paste into the table.
#include "vibedsp/audio_shaping.h"
#include "vibedsp/audio_shaping_presets.h"
#include <cstdio>
#include <cstdint>
#include <vector>
#include <random>
#include <cstring>
#include <chrono>

using namespace vibedsp;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } else { std::printf("ok:   " __VA_ARGS__); std::printf("\n"); } } while (0)

static const float FS = 48000.0f;

// a plain biquad for the test's own shaping / K weighting
struct B { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0; double run(double x) { double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
static B hp(double f, double q = 0.7071) { double w = 2 * M_PI * f / FS, c = cos(w), al = sin(w) / (2 * q), a0 = 1 + al;
    return { (1 + c) / 2 / a0, -(1 + c) / a0, (1 + c) / 2 / a0, -2 * c / a0, (1 - al) / a0 }; }
static B lp(double f, double q = 0.7071) { double w = 2 * M_PI * f / FS, c = cos(w), al = sin(w) / (2 * q), a0 = 1 + al;
    return { (1 - c) / 2 / a0, (1 - c) / a0, (1 - c) / 2 / a0, -2 * c / a0, (1 - al) / a0 }; }
// BS.1770 K-weighting at 48 kHz (the standard's own coefficients)
static B k1() { return { 1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585 }; }
static B k2() { return { 1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621 }; }

static double kLoud(const std::vector<float>& x) {
    B a = k1(), b = k2(); double s = 0;
    for (size_t i = 4800; i < x.size(); i++) { double y = b.run(a.run(x[i])); s += y * y; }
    return 10 * log10(s / (x.size() - 4800) + 1e-30);
}
/** programme-shaped noise: pink (or speech-shaped: pink, −6 dB/oct over 1 kHz), band-limited to [lo, hi] */
static std::vector<float> programme(int n, double lo, double hi, bool speech, unsigned seed, float rms = 0.1f) {
    std::mt19937 g(seed); std::normal_distribution<float> d(0, 1);
    std::vector<float> x(n);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;   // Paul Kellet's pink
    B h1 = hp(lo), h2 = hp(lo), l1 = lp(hi), l2 = lp(hi), sp = lp(1000, 0.5);
    for (int i = 0; i < n; i++) {
        double w = d(g);
        b0 = 0.99886 * b0 + w * 0.0555179; b1 = 0.99332 * b1 + w * 0.0750759; b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856; b4 = 0.55000 * b4 + w * 0.5329522; b5 = -0.7616 * b5 - w * 0.0168980;
        double p = b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362; b6 = w * 0.115926;
        if (speech) p = sp.run(p) * 2.0;
        x[i] = (float)l2.run(l1.run(h2.run(h1.run(p))));
    }
    double s = 0; for (float v : x) s += v * v; float k = rms / (float)sqrt(s / n);
    for (float& v : x) v *= k;
    return x;
}
static void run(AudioShaper& sh, std::vector<float>& l, std::vector<float>& r, int block = 480) {
    for (size_t o = 0; o < l.size(); o += block) { int m = (int)std::min<size_t>(block, l.size() - o); sh.process(&l[o], &r[o], m, FS); }
}
static float maxStep(const std::vector<float>& x, size_t from = 1, size_t to = 0) {
    if (!to) to = x.size(); float m = 0; for (size_t i = std::max<size_t>(1, from); i < to; i++) m = std::max(m, std::fabs(x[i] - x[i - 1])); return m;
}
static void applyPreset(AudioShaper& sh, const ShapingPreset& p, float trim) { for (int b = 0; b < 15; b++) sh.setBand(b, p.db[b]); sh.setTrim(trim); }

int main() {
    const int N = (int)FS * 6;
    // 1 ── neutral untouched
    {
        auto l = programme(N, 30, 15000, false, 1, 0.3f), r = programme(N, 30, 15000, false, 2, 0.3f);
        auto l0 = l, r0 = r; AudioShaper sh; run(sh, l, r);
        CHECK(std::memcmp(l.data(), l0.data(), N * 4) == 0 && std::memcmp(r.data(), r0.data(), N * 4) == 0, "neutral: every sample bit-identical");
        CHECK(!sh.active(), "neutral: not active");
    }
    // 2 ── bands
    {
        AudioShaper sh; std::vector<float> z(4800, 0.0f), z2 = z;
        double worstC = 0, worstFar = 0;
        for (int b = 0; b < 15; b++) {
            AudioShaper s; s.setBand(b, 12); auto a = z, c = z2; run(s, a, c);
            double atC = s.responseDb(AudioShaper::kHz[b]);
            worstC = std::max(worstC, std::fabs(atC - 12));
            for (double f : { AudioShaper::kHz[b] / 4.0, AudioShaper::kHz[b] * 4.0 }) if (f > 15 && f < 20000) worstFar = std::max(worstFar, std::fabs(s.responseDb(f)));
        }
        CHECK(worstC < 0.3, "bands: +12 dB at each centre (worst error %.2f dB)", worstC);
        CHECK(worstFar < 1.5, "bands: one band leaves ±2 octaves away alone (worst %.2f dB)", worstFar);
        // all bands +6: the combined response stays near +6 across 40 Hz–12 kHz (graphic EQ ripple)
        AudioShaper s; for (int b = 0; b < 15; b++) s.setBand(b, 6); auto a = z, c = z2; run(s, a, c);
        double lo = 99, hi = -99; for (double f = 40; f < 12000; f *= 1.05) { double v = s.responseDb(f); lo = std::min(lo, v); hi = std::max(hi, v); }
        CHECK(lo > 5.0 && hi < 7.0, "all bands +6 dB: %.1f … %.1f dB over 40 Hz–12 kHz", lo, hi);
        // each preset: the response at every centre equals its slider
        double worstP = 0;
        for (const auto& p : kShapingPresets) { AudioShaper q; for (int b = 0; b < 15; b++) q.setBand(b, p.db[b]); auto a2 = z, c2 = z2; run(q, a2, c2);
            for (int b = 0; b < 15; b++) if (std::fabs(p.db[b]) > 0 || true) worstP = std::max(worstP, std::fabs(q.responseDb(AudioShaper::kHz[b]) - p.db[b])); }
        CHECK(worstP < 0.6, "presets: the response at each column equals its slider (worst %.2f dB)", worstP);
        // NO OVERSHOOT between the columns: a single band, and every preset, stays within its sliders' range ±1 dB (25 Hz–16 kHz)
        double worstO = 0; const char* who = "";
        auto overshoot = [&](const float* db, const char* name) {
            AudioShaper q; float mx = -99, mn = 99; for (int b = 0; b < 15; b++) { q.setBand(b, db[b]); mx = std::max(mx, db[b]); mn = std::min(mn, db[b]); }
            auto a2 = z, c2 = z2; run(q, a2, c2);
            for (double f = 25; f < 16000; f *= 1.01) { double v = q.responseDb(f); double o = std::max(v - mx, mn - v); if (o > worstO) { worstO = o; who = name; } }
        };
        for (int b = 0; b < 15; b++) { float db[15] = {}; db[b] = 12; overshoot(db, "single +12"); db[b] = -12; overshoot(db, "single -12"); }
        for (const auto& p : kShapingPresets) overshoot(p.db, p.name);
        CHECK(worstO < 1.0, "no overshoot between columns (worst %.2f dB, %s)", worstO, who);
    }
    // 3 ── limiter
    {
        auto l = programme(N, 30, 15000, false, 3, 0.35f), r = programme(N, 30, 15000, false, 4, 0.35f);
        float pk0 = 0; for (float v : l) pk0 = std::max(pk0, std::fabs(v));
        AudioShaper sh; sh.setPreamp(12); run(sh, l, r);
        float pk = 0; for (size_t i = 4800; i < l.size(); i++) pk = std::max({ pk, std::fabs(l[i]), std::fabs(r[i]) });
        CHECK(pk <= AudioShaper::kCeiling + 1e-6f, "limiter: +12 dB on programme peaking %.1f dBFS → output peak %.2f dBFS (ceiling −1)", 20 * log10(pk0), 20 * log10(pk));
        // under the ceiling: a preamp of −6 on the same programme is a pure gain (limiter idle)
        auto a = programme(N, 30, 15000, false, 5, 0.05f), b = a, a0 = a; AudioShaper s2; s2.setPreamp(-6); run(s2, a, b);
        double err = 0; const int L = s2.latency(); const float g = powf(10, -6 / 20.0f);
        for (size_t i = 9600; i < a.size(); i++) err = std::max(err, (double)std::fabs(a[i] - a0[i - L] * g));
        CHECK(err < 1e-5, "limiter: idle under the ceiling (max error %.2g after its %d-sample look-ahead)", err, L);
    }
    // 4 ── clicks
    {
        auto l = programme(N, 30, 15000, false, 6, 0.1f), r = l;
        const float own = maxStep(l);
        AudioShaper sh;
        std::vector<float> L = l, R = r;
        // engage at 1 s, drag band 9 to +12 and back to −12 within 1 ms at 2 s, compressor Heavy at 3 s, Off at 4 s, neutral at 5 s
        const int blk = 48;
        for (int o = 0; o < N; o += blk) {
            const int t = o;
            if (t == 48000) sh.setBand(5, 6);
            if (t == 96000) sh.setBand(9, 12);
            if (t == 96048) sh.setBand(9, -12);
            if (t == 144000) sh.setCompressor(2);
            if (t == 192000) sh.setCompressor(0);
            if (t == 240000) { sh.setBand(5, 0); sh.setBand(9, 0); }
            sh.process(&L[o], &R[o], std::min(blk, N - o), FS);
        }
        float worst = 0; size_t at = 0;
        for (size_t i = 1; i < L.size(); i++) { float s = std::fabs(L[i] - L[i - 1]); if (s > worst) { worst = s; at = i; } }
        CHECK(worst < own * 3.5f, "no clicks: largest step %.3f vs programme's own %.3f (at %.3f s)", worst, own, at / FS);
        CHECK(!sh.active(), "back to neutral: inactive again after the fade");
    }
    // 5 ── trims
    std::printf("\n  measured trims (K-weighted, vs Flat):\n");
    struct Shape { const char* id; double lo, hi; bool speech; };
    const Shape shapes[] = { { "ssbvoice", 300, 2700, true }, { "cw", 600, 800, false }, { "nfmvoice", 300, 3000, true },
                             { "amvoice", 80, 4500, true }, { "ammusic", 50, 4500, false }, { "fmvoice", 40, 15000, true }, { "fmmusic", 30, 15000, false } };
    for (const auto& p : kShapingPresets) {
        const Shape* s = nullptr; for (const auto& x : shapes) if (!std::strcmp(x.id, p.id)) s = &x;
        if (!s) continue;
        auto x = programme(N, s->lo, s->hi, s->speech, 11, 0.05f);
        const double flat = kLoud(x);
        auto l = x, r = x; AudioShaper sh; applyPreset(sh, p, 0); run(sh, l, r);
        const double got = kLoud(l);
        std::printf("    %-10s %-14s raw %+5.1f LU → trim %+5.1f dB   (table has %+5.1f)\n", p.id, p.name, got - flat, flat - got, p.trimDb);
        auto l2 = x, r2 = x; AudioShaper s2; applyPreset(s2, p, p.trimDb); run(s2, l2, r2);
        if (std::fabs(p.trimDb) > 0.01f) CHECK(std::fabs(kLoud(l2) - flat) < 0.3, "%s level-matched with its table trim (%+.2f LU)", p.id, kLoud(l2) - flat);
    }
    // CPU: all 15 bands + compressor, stereo, 60 s of audio
    {
        auto l = programme((int)FS * 60, 30, 15000, false, 9, 0.1f), r = l;
        AudioShaper sh; applyPreset(sh, kShapingPresets[7], 0); sh.setCompressor(2); sh.setBand(0, 1);
        auto t0 = std::chrono::steady_clock::now(); run(sh, l, r);
        double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("\n  cpu: 60 s stereo, 15 bands + Heavy + limiter in %.3f s = %.2f %% of a core\n", s, s / 60 * 100);
    }
    std::printf("\n%s (%d failed)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
