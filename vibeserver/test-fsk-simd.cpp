// test-fsk-simd.cpp — the FSK receivers' kernels (decoders/fsk_common.h): every body this machine can run — scalar
// always, NEON on ARM (ARMv7 and AArch64), SSE2 on x86 — on the same random data, compared within float tolerance,
// and timed (b101, 12-02: "every hot loop SIMD, NEON + SSE2 + scalar, all three producing the same results").
//
// The scalar body is the reference; a vector body may differ only by the order of its float additions (and, on
// ARMv7, by its two-step reciprocal square root), so each comparison is relative to the size of the result.
#include "decoders/fsk_common.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace vibe::fsk;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

static double relErr(const float* a, const float* b, int n) {
    double e = 0, m = 1e-20;
    for (int i = 0; i < n; ++i) { e = std::max(e, (double)std::fabs(a[i] - b[i])); m = std::max(m, (double)std::fabs(a[i])); }
    return e / m;
}
template <class F> static double nsPer(F f, int n, int reps = 200) {
    const auto t0 = std::chrono::steady_clock::now();
    for (int r = 0; r < reps; ++r) f();
    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / reps / n;
}

struct Body {
    const char* name;
    void (*mixS16)(const int16_t*, int, float, Rot4&, float*);
    void (*mixC)(const float*, int, float, Rot4&, float*);
    cf32 (*sumC)(const float*, int);
    void (*power)(const float*, int, float*);
    void (*llr)(const float*, const float*, int, float, float, float, float*);
    cf32 (*dotRC)(const float*, const float*, int);
    float (*sumSqS16)(const int16_t*, int);
    float (*sumSqF)(const float*, int);
};

int main() {
    std::vector<Body> bodies = { { "scalar", mixS16_scalar, mixC_scalar, sumC_scalar, power_scalar, llr_scalar, dotRC_scalar, sumSqS16_scalar, sumSqF_scalar } };
#if defined(VIBE_FSK_HAVE_NEON)
    bodies.push_back({ "neon", mixS16_neon, mixC_neon, sumC_neon, power_neon, llr_neon, dotRC_neon, sumSqS16_neon, sumSqF_neon });
#endif
#if defined(VIBE_FSK_HAVE_SSE)
    bodies.push_back({ "sse2", mixS16_sse, mixC_sse, sumC_sse, power_sse, llr_sse, dotRC_sse, sumSqS16_sse, sumSqF_sse });
#endif
    std::printf("── bodies on this machine:");
    for (const Body& b : bodies) std::printf(" %s", b.name);
    std::printf(" (dispatch uses %s) ──\n", simdPath());

    std::mt19937 g(7); std::normal_distribution<float> nd(0, 1);
    const int N = 963;   // not a multiple of 4 or 8: every tail path runs
    std::vector<int16_t> x16(N); for (auto& v : x16) v = (int16_t)std::max(-32767.f, std::min(32767.f, 8000 * nd(g)));
    std::vector<float> z(2 * N); for (auto& v : z) v = nd(g);
    std::vector<float> pu(N), pl(N); for (int i = 0; i < N; ++i) { pu[i] = std::fabs(5 * nd(g)) + 0.01f; pl[i] = std::fabs(5 * nd(g)); }
    pl[3] = 0;   // an exact zero (the ARMv7 square root's special case)
    std::vector<float> taps(N); for (auto& v : taps) v = nd(g);

    // the scalar reference
    const Body& S = bodies[0];
    std::vector<float> rMixS(2 * N), rMixC(2 * N), rPow(N), rLlr(N);
    { Rot4 r; seedRot(r, 0.3, 0.0123); S.mixS16(x16.data(), N, 1.5f, r, rMixS.data()); }
    { Rot4 r; seedRot(r, -1.1, 0.2); S.mixC(z.data(), N, 0.5f, r, rMixC.data()); }
    S.power(z.data(), N, rPow.data());
    S.llr(pu.data(), pl.data(), N, 0.8f, 1.3f, 0.25f, rLlr.data());
    const cf32 rSum = S.sumC(z.data(), N), rDot = S.dotRC(taps.data(), z.data(), N);
    const float rSq16 = S.sumSqS16(x16.data(), N), rSqF = S.sumSqF(z.data(), 2 * N);

    for (size_t k = 1; k < bodies.size(); ++k) {
        const Body& B = bodies[k];
        std::printf("── %s against scalar ──\n", B.name);
        std::vector<float> o(2 * N), o1(N);
        { Rot4 r; seedRot(r, 0.3, 0.0123); B.mixS16(x16.data(), N, 1.5f, r, o.data()); ok(relErr(rMixS.data(), o.data(), 2 * N) < 1e-5, std::string("mixS16 (int16 × rotator) ") + std::to_string(relErr(rMixS.data(), o.data(), 2 * N))); }
        { Rot4 r; seedRot(r, -1.1, 0.2); B.mixC(z.data(), N, 0.5f, r, o.data()); ok(relErr(rMixC.data(), o.data(), 2 * N) < 1e-5, std::string("mixC (complex × rotator) ") + std::to_string(relErr(rMixC.data(), o.data(), 2 * N))); }
        B.power(z.data(), N, o1.data()); ok(relErr(rPow.data(), o1.data(), N) < 1e-6, "power |z|²");
        B.llr(pu.data(), pl.data(), N, 0.8f, 1.3f, 0.25f, o1.data()); ok(relErr(rLlr.data(), o1.data(), N) < 1e-4, std::string("llr (soft decision) ") + std::to_string(relErr(rLlr.data(), o1.data(), N)));
        const cf32 s = B.sumC(z.data(), N), d = B.dotRC(taps.data(), z.data(), N);
        ok(std::abs(s - rSum) < 1e-4 * (std::abs(rSum) + std::sqrt((double)N)), "sumC (bit-long sum)");
        ok(std::abs(d - rDot) < 1e-4 * (std::abs(rDot) + std::sqrt((double)N)), "dotRC (FIR dot product)");
        ok(std::fabs(B.sumSqS16(x16.data(), N) - rSq16) < 1e-5 * rSq16, "sumSqS16 (level meter)");
        ok(std::fabs(B.sumSqF(z.data(), 2 * N) - rSqF) < 1e-5 * rSqF, "sumSqF (level meter, complex input)");
    }

    // ── the cost of each body (ns per sample, this machine) ──
    std::printf("── cost, ns per sample (n = %d) ──\n", N);
    for (const Body& B : bodies) {
        std::vector<float> o(2 * N), o1(N); volatile float sink = 0;
        Rot4 r; seedRot(r, 0.3, 0.0123);
        const double a = nsPer([&] { B.mixS16(x16.data(), N, 1.0f, r, o.data()); }, N);
        const double b = nsPer([&] { B.mixC(z.data(), N, 1.0f, r, o.data()); }, N);
        const double c = nsPer([&] { B.power(z.data(), N, o1.data()); }, N);
        const double d = nsPer([&] { B.llr(pu.data(), pl.data(), N, 0.8f, 1.3f, 0.25f, o1.data()); }, N);
        const double e = nsPer([&] { sink = sink + B.sumC(z.data(), N).real(); }, N);
        const double f = nsPer([&] { sink = sink + B.dotRC(taps.data(), z.data(), N).real(); }, N);
        std::printf("   %-7s mixS16 %.2f  mixC %.2f  power %.2f  llr %.2f  sumC %.2f  dotRC %.2f\n", B.name, a, b, c, d, e, f);
    }

    // ── the whole front end, through the dispatch: a pure tone lands in its own filter, not the other ──
    {
        Front fr(48000, 1000, 170, 100);
        std::vector<int16_t> tone(48000);
        for (int i = 0; i < 48000; ++i) tone[i] = (int16_t)std::lround(10000 * std::cos(2 * M_PI * 1085.0 * i / 48000));
        double eu = 0, el = 0;
        for (int i = 0; i < 48000; i += 960) { const Block& b = fr.process(&tone[i], 960); for (int k = 0; k < b.n; ++k) { eu += b.pu[k]; el += b.pl[k]; } }
        // a bit-long sum puts the other tone 1.7 cycles away: its sidelobe there is −16.4 dB (|sinc 1.7|²)
        const double sep = 10 * std::log10(eu / el);
        ok(sep > 15.5 && sep < 17.5, "front end (" + std::string(simdPath()) + "): a tone in the upper filter reads " + std::to_string(sep) + " dB over the lower (the bit-long sum's sidelobe: 16.4)");
        std::printf("   front end checksum (%s): %.9e\n", simdPath(), eu);
    }
    if (fails) { std::printf("  %d FAILED\n", fails); return 1; }
    std::printf("  all passed\n");
    return 0;
}
