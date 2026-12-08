// vibe_rx888_dsp.h — the RX888's front end on the host: int16 real samples → complex float at half the rate.
// EXPERIMENTAL (V12, 2026-11-30) — docs/v12/RX888.md.
//
// ★★★ WHAT IT DOES, IN ONE PASS PER STAGE:
//   1. splitConvert (SIMD): the LTC2208's int16 words → de-randomised (when RAND is on: LSB 1 ⇒ XOR the other 15
//      bits) → over-ranges counted, the peak kept and Σx / Σx² summed for the RMS (the gain loop's inputs — the
//      radio has no AGC) →
//      float × 1/32768 → the fs/4 mix and the split into the even / odd sample streams, all at once.
//   2. the half-band (SIMD): one decimate-by-2 low-pass. Output: complex at fs/2, centred on fs/4 — at 64.8 MS/s,
//      32.4 MS/s complex covering 0–32.4 MHz with 16.2 MHz in the middle. Everything after it is the EXISTING wide /
//      locked-range path (one shared FFT, per-listener extraction, background slices) — nothing forked.
//
// ★★ WHY fs/4 MAKES THIS CHEAP. Mixing by e^{-jπn/2} multiplies by 1, −j, −1, +j: no multiplies, only signs, and it
//    leaves the even samples purely REAL and the odd ones purely IMAGINARY. A half-band filter has every tap at an
//    even distance from its centre equal to zero, so with the centre at an odd index:
//        I[m] = Σ_j g[j]·e[m−j]       (the (N+1)/2 non-zero taps, on the even stream e[m] = (−1)^m · x[2m])
//        Q[m] = o[m − D]              (the centre tap alone, on the odd stream o[m] = −(−1)^m · x[2m+1], D = (M+1)/2)
//    — one real FIR at the OUTPUT rate and a delay. Gain 2 overall, so a full-scale real tone is |z| = 1.
//    The spectrum is not inverted: a carrier at f Hz lands at f − fs/4 in the complex output.
// ★★ THE ALIAS (Stuart's aerial has a 0–40 MHz filter): at 64.8 MS/s anything at 32.4–40 MHz FOLDS, mirrored, to
//    fs − f (35.1–36.8 MHz → 29.7–28.0 MHz, 10 m; ~39.8 MHz → 25 MHz, 12 m). That happens in the ADC, before this
//    code — the tests show where it lands; the remedy is a 32 MHz low-pass or 129.6 MS/s.
// ★★ THE IMAGE: the half-band's transition band sits at the two ends of the output (0 Hz and fs/2). A signal at f
//    leaks into fs/2 − f by the filter's response there. The default design (kTaps) keeps that ≥ 70 dB down over
//    0.75–31.65 MHz at 64.8 MS/s (test-rx888 measures it); below 0.75 MHz and above 31.65 it falls away.
//
// ★★★ SIMD (Stuart's rule, feedback_simd_everything): AVX2 (runtime-detected), SSE2, NEON, and a scalar fallback
//     with IDENTICAL output — the same summation order in every path, no fused multiply-add anywhere (the contract
//     pragmas below), so the tests compare bit for bit.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#  include <immintrin.h>
#  define VIBE_RX_X86 1
#  if defined(__SSE2__) || defined(_M_X64)
#    define VIBE_RX_SSE2 1
#  endif
#  if defined(__GNUC__) || defined(__clang__)
#    define VIBE_RX_AVX2 1
#  endif
#endif
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#  include <arm_neon.h>
#  define VIBE_RX_NEON 1
#endif

#if defined(__clang__)
#  define VIBE_RX_NOCONTRACT _Pragma("clang fp contract(off)")
#  define VIBE_RX_NOCONTRACT_FN
#elif defined(__GNUC__)
#  define VIBE_RX_NOCONTRACT
#  define VIBE_RX_NOCONTRACT_FN __attribute__((optimize("fp-contract=off")))
#else
#  define VIBE_RX_NOCONTRACT
#  define VIBE_RX_NOCONTRACT_FN
#endif

namespace vibe {
namespace rx888dsp {

enum class Simd { Auto, Scalar, Sse2, Avx2, Neon };
inline const char* simdName(Simd s) {
    switch (s) { case Simd::Scalar: return "scalar"; case Simd::Sse2: return "SSE2"; case Simd::Avx2: return "AVX2";
                 case Simd::Neon: return "NEON"; default: return "auto"; }
}
/** The best this CPU runs. */
inline Simd bestSimd() {
#if defined(VIBE_RX_AVX2)
    if (__builtin_cpu_supports("avx2")) return Simd::Avx2;
#endif
#if defined(VIBE_RX_SSE2)
    return Simd::Sse2;
#elif defined(VIBE_RX_NEON)
    return Simd::Neon;
#else
    return Simd::Scalar;
#endif
}
inline bool simdAvailable(Simd s) {
    switch (s) {
    case Simd::Scalar: return true;
#if defined(VIBE_RX_SSE2)
    case Simd::Sse2: return true;
#endif
#if defined(VIBE_RX_AVX2)
    case Simd::Avx2: return __builtin_cpu_supports("avx2");
#endif
#if defined(VIBE_RX_NEON)
    case Simd::Neon: return true;
#endif
    default: return false;
    }
}

// ── the ADC's rails ────────────────────────────────────────────────────────────────────────────────────────────
/* ★★ b101 (12-02) OVER-RANGE = WITHIN ONE CODE OF A RAIL (|x| ≥ 32767, i.e. 32767 or −32768) — the reference's figure
 *  (docs/v12/RX888-GAIN-REFERENCE.md §1: "above 32766"). It was 8 codes (32760) while ANY clip cut the gain; now that the
 *  loop runs on an over-range BUDGET (vibe_rx888_caps.h Agc) the count must be the converter's own over-range and
 *  nothing near it, so the budget and the over-range rate the owner sees compare with the reference's 0.1 % figure. */
constexpr int16_t kClipHi = 32766, kClipLo = -32767;
/** One window's figures. ★★ b101: + the DC-removed RMS — Σx and Σx² of the int16 words, accumulated in the SAME pass
 *  that counts the clips (no second read of the samples). Exact integers, so every SIMD path agrees bit for bit. */
struct Stats {
    uint64_t clips = 0, samples = 0;
    int peak = 0;          // max |x| seen (int16 codes, de-randomised)
    int64_t sum = 0;       // Σx   (codes)
    uint64_t sumSq = 0;    // Σx²  (codes²) — 6.5 M samples × 2³⁰ = 2⁵³, far inside 64 bits for a 100 ms window
    void reset() { clips = 0; samples = 0; peak = 0; sum = 0; sumSq = 0; }
    double peakDbfs() const { return peak <= 0 ? -200.0 : 20.0 * std::log10((double)peak / 32768.0); }
    /** Mean power with the DC taken out, in dBFS (0 dBFS = a code of ±32768; a full-scale sine reads −3.0). */
    double rmsDbfs() const {
        if (samples == 0) return -200.0;
        const double n = (double)samples, m = (double)sum / n;
        const double v = (double)sumSq / n - m * m;
        return v <= 0.0 ? -200.0 : 10.0 * std::log10(v / (32768.0 * 32768.0));
    }
};
constexpr float kScale = 1.0f / 32768.0f;

inline int16_t derand(int16_t x) { const uint16_t u = (uint16_t)x; return (int16_t)((u & 1u) ? (u ^ 0xFFFEu) : u); }

// ── stage 1: convert + split (pairs of samples → e, o) ──────────────────────────────────────────────────────────
/** Scalar reference. `parity` = the global pair index of in[0] & 1 (the fs/4 sign pattern's phase). */
VIBE_RX_NOCONTRACT_FN
inline void splitConvertScalar(const int16_t* in, int nPairs, float* e, float* o, int parity, bool rnd, Stats& st) {
    VIBE_RX_NOCONTRACT
    int pk = st.peak; uint64_t cl = 0, sq = 0; int64_t sm = 0;
    for (int p = 0; p < nPairs; ++p) {
        int16_t a = in[2 * p], b = in[2 * p + 1];
        if (rnd) { a = derand(a); b = derand(b); }
        cl += (a > kClipHi || a < kClipLo) + (b > kClipHi || b < kClipLo);
        pk = std::max(pk, std::max(std::abs((int)a), std::abs((int)b)));
        sm += (int)a + (int)b;
        sq += (uint64_t)((int64_t)a * a) + (uint64_t)((int64_t)b * b);
        const float s = ((parity + p) & 1) ? -kScale : kScale;
        e[p] = (float)a * s;
        o[p] = (float)b * -s;
    }
    st.peak = pk; st.clips += cl; st.samples += (uint64_t)nPairs * 2; st.sum += sm; st.sumSq += sq;
}

#if defined(VIBE_RX_SSE2)
inline void splitConvertSse2(const int16_t* in, int nPairs, float* e, float* o, int parity, bool rnd, Stats& st) {
    const __m128i one = _mm_set1_epi16(1), fffe = _mm_set1_epi16((short)0xFFFE);
    const __m128i hi = _mm_set1_epi16(kClipHi), lo = _mm_set1_epi16(kClipLo);
    const float k = kScale;
    const __m128 sE = (parity & 1) ? _mm_setr_ps(-k, k, -k, k) : _mm_setr_ps(k, -k, k, -k);
    const __m128 sO = _mm_sub_ps(_mm_setzero_ps(), sE);
    __m128i mx = _mm_set1_epi16(0), mn = _mm_set1_epi16(0), cnt = _mm_setzero_si128();
    // ★ b101 RMS: Σx in 32-bit lanes (emptied with the clip counters: 4096 × 2 × 32768 < 2³¹), Σx² widened to 64 at once
    //   (one madd lane = a² + b² ≤ 2³¹, which fits an UNSIGNED 32-bit lane — so it is zero-extended, never sign-extended)
    __m128i sAcc = _mm_setzero_si128(), qAcc = _mm_setzero_si128();
    const __m128i z = _mm_setzero_si128();
    uint64_t clips = 0; int64_t sm = 0;
    int p = 0, run = 0;
    for (; p + 4 <= nPairs; p += 4) {
        __m128i v = _mm_loadu_si128((const __m128i*)(in + 2 * p));
        if (rnd) {
            const __m128i m = _mm_cmpeq_epi16(_mm_and_si128(v, one), one);
            v = _mm_xor_si128(v, _mm_and_si128(m, fffe));
        }
        mx = _mm_max_epi16(mx, v); mn = _mm_min_epi16(mn, v);
        cnt = _mm_sub_epi16(cnt, _mm_or_si128(_mm_cmpgt_epi16(v, hi), _mm_cmplt_epi16(v, lo)));
        sAcc = _mm_add_epi32(sAcc, _mm_madd_epi16(v, one));
        { const __m128i q = _mm_madd_epi16(v, v);
          qAcc = _mm_add_epi64(qAcc, _mm_add_epi64(_mm_unpacklo_epi32(q, z), _mm_unpackhi_epi32(q, z))); }
        if (++run == 4096) {   // ★ the 16-bit lane counters are emptied long before they could wrap
            alignas(16) int16_t c[8]; _mm_store_si128((__m128i*)c, cnt);
            for (int i = 0; i < 8; ++i) clips += (uint16_t)c[i];
            alignas(16) int32_t sv[4]; _mm_store_si128((__m128i*)sv, sAcc);
            for (int i = 0; i < 4; ++i) sm += sv[i];
            cnt = _mm_setzero_si128(); sAcc = _mm_setzero_si128(); run = 0;
        }
        const __m128i ev = _mm_srai_epi32(_mm_slli_epi32(v, 16), 16), od = _mm_srai_epi32(v, 16);
        _mm_storeu_ps(e + p, _mm_mul_ps(_mm_cvtepi32_ps(ev), sE));
        _mm_storeu_ps(o + p, _mm_mul_ps(_mm_cvtepi32_ps(od), sO));
    }
    alignas(16) int16_t c[8], a[8], b[8];
    _mm_store_si128((__m128i*)c, cnt); _mm_store_si128((__m128i*)a, mx); _mm_store_si128((__m128i*)b, mn);
    int pk = st.peak;
    for (int i = 0; i < 8; ++i) { clips += (uint16_t)c[i]; pk = std::max(pk, std::max(std::abs((int)a[i]), std::abs((int)b[i]))); }
    { alignas(16) int32_t sv[4]; _mm_store_si128((__m128i*)sv, sAcc); for (int i = 0; i < 4; ++i) sm += sv[i];
      alignas(16) uint64_t qv[2]; _mm_store_si128((__m128i*)qv, qAcc); st.sumSq += qv[0] + qv[1]; }
    st.peak = pk; st.clips += clips; st.samples += (uint64_t)p * 2; st.sum += sm;
    if (p < nPairs) splitConvertScalar(in + 2 * p, nPairs - p, e + p, o + p, parity + p, rnd, st);
}
#endif

#if defined(VIBE_RX_AVX2)
__attribute__((target("avx2")))
inline void splitConvertAvx2(const int16_t* in, int nPairs, float* e, float* o, int parity, bool rnd, Stats& st) {
    const __m256i one = _mm256_set1_epi16(1), fffe = _mm256_set1_epi16((short)0xFFFE);
    const __m256i hi = _mm256_set1_epi16(kClipHi), lo = _mm256_set1_epi16(kClipLo);
    const float k = kScale;
    const __m256 sE = (parity & 1) ? _mm256_setr_ps(-k, k, -k, k, -k, k, -k, k) : _mm256_setr_ps(k, -k, k, -k, k, -k, k, -k);
    const __m256 sO = _mm256_sub_ps(_mm256_setzero_ps(), sE);
    __m256i mx = _mm256_setzero_si256(), mn = _mm256_setzero_si256(), cnt = _mm256_setzero_si256();
    __m256i sAcc = _mm256_setzero_si256(), qAcc = _mm256_setzero_si256();   // ★ b101 RMS — as the SSE2 path
    const __m256i z = _mm256_setzero_si256();
    uint64_t clips = 0; int64_t sm = 0;
    int p = 0, run = 0;
    for (; p + 8 <= nPairs; p += 8) {
        __m256i v = _mm256_loadu_si256((const __m256i*)(in + 2 * p));
        if (rnd) {
            const __m256i m = _mm256_cmpeq_epi16(_mm256_and_si256(v, one), one);
            v = _mm256_xor_si256(v, _mm256_and_si256(m, fffe));
        }
        mx = _mm256_max_epi16(mx, v); mn = _mm256_min_epi16(mn, v);
        cnt = _mm256_sub_epi16(cnt, _mm256_or_si256(_mm256_cmpgt_epi16(v, hi), _mm256_cmpgt_epi16(lo, v)));
        sAcc = _mm256_add_epi32(sAcc, _mm256_madd_epi16(v, one));
        { const __m256i q = _mm256_madd_epi16(v, v);
          qAcc = _mm256_add_epi64(qAcc, _mm256_add_epi64(_mm256_unpacklo_epi32(q, z), _mm256_unpackhi_epi32(q, z))); }
        if (++run == 4096) {
            alignas(32) int16_t c[16]; _mm256_store_si256((__m256i*)c, cnt);
            for (int i = 0; i < 16; ++i) clips += (uint16_t)c[i];
            alignas(32) int32_t sv[8]; _mm256_store_si256((__m256i*)sv, sAcc);
            for (int i = 0; i < 8; ++i) sm += sv[i];
            cnt = _mm256_setzero_si256(); sAcc = _mm256_setzero_si256(); run = 0;
        }
        const __m256i ev = _mm256_srai_epi32(_mm256_slli_epi32(v, 16), 16), od = _mm256_srai_epi32(v, 16);
        _mm256_storeu_ps(e + p, _mm256_mul_ps(_mm256_cvtepi32_ps(ev), sE));
        _mm256_storeu_ps(o + p, _mm256_mul_ps(_mm256_cvtepi32_ps(od), sO));
    }
    alignas(32) int16_t c[16], a[16], b[16];
    _mm256_store_si256((__m256i*)c, cnt); _mm256_store_si256((__m256i*)a, mx); _mm256_store_si256((__m256i*)b, mn);
    int pk = st.peak;
    for (int i = 0; i < 16; ++i) { clips += (uint16_t)c[i]; pk = std::max(pk, std::max(std::abs((int)a[i]), std::abs((int)b[i]))); }
    { alignas(32) int32_t sv[8]; _mm256_store_si256((__m256i*)sv, sAcc); for (int i = 0; i < 8; ++i) sm += sv[i];
      alignas(32) uint64_t qv[4]; _mm256_store_si256((__m256i*)qv, qAcc); st.sumSq += qv[0] + qv[1] + qv[2] + qv[3]; }
    st.peak = pk; st.clips += clips; st.samples += (uint64_t)p * 2; st.sum += sm;
    if (p < nPairs) splitConvertScalar(in + 2 * p, nPairs - p, e + p, o + p, parity + p, rnd, st);
}
#endif

#if defined(VIBE_RX_NEON)
VIBE_RX_NOCONTRACT_FN
inline void splitConvertNeon(const int16_t* in, int nPairs, float* e, float* o, int parity, bool rnd, Stats& st) {
    VIBE_RX_NOCONTRACT
    const int16x8_t one = vdupq_n_s16(1), fffe = vdupq_n_s16((int16_t)0xFFFE);
    const int16x8_t hi = vdupq_n_s16(kClipHi), lo = vdupq_n_s16(kClipLo);
    const float k = kScale;
    const float se[4] = { (parity & 1) ? -k : k, (parity & 1) ? k : -k, (parity & 1) ? -k : k, (parity & 1) ? k : -k };
    const float32x4_t sE = vld1q_f32(se), sO = vnegq_f32(sE);
    int16x8_t mx = vdupq_n_s16(0), mn = vdupq_n_s16(0), cnt = vdupq_n_s16(0);
    // ★ b101 RMS: Σx pairwise into 32-bit lanes (4 codes a lane an iteration; emptied at 4096 → < 2³¹), Σx² as 16×16→32
    //   products (≤ 2³⁰) pairwise into 64-bit lanes. ARMv7 NEON has every one of these (no AArch64-only intrinsics).
    int32x4_t sAcc = vdupq_n_s32(0); uint64x2_t qAcc = vdupq_n_u64(0);
    uint64_t clips = 0; int64_t sm = 0;
    int p = 0, run = 0;
    for (; p + 8 <= nPairs; p += 8) {
        int16x8x2_t v = vld2q_s16(in + 2 * p);     // ★ de-interleaves: val[0] = even samples, val[1] = odd
        for (int h = 0; h < 2; ++h) {
            int16x8_t x = v.val[h];
            if (rnd) {
                const uint16x8_t m = vceqq_s16(vandq_s16(x, one), one);
                x = veorq_s16(x, vandq_s16(vreinterpretq_s16_u16(m), fffe));
            }
            mx = vmaxq_s16(mx, x); mn = vminq_s16(mn, x);
            const uint16x8_t c = vorrq_u16(vcgtq_s16(x, hi), vcltq_s16(x, lo));
            cnt = vsubq_s16(cnt, vreinterpretq_s16_u16(c));
            sAcc = vpadalq_s16(sAcc, x);
            qAcc = vpadalq_u32(qAcc, vreinterpretq_u32_s32(vmull_s16(vget_low_s16(x), vget_low_s16(x))));
            qAcc = vpadalq_u32(qAcc, vreinterpretq_u32_s32(vmull_s16(vget_high_s16(x), vget_high_s16(x))));
            v.val[h] = x;
        }
        if (++run == 4096) {
            int16_t c[8]; vst1q_s16(c, cnt);
            for (int i = 0; i < 8; ++i) clips += (uint16_t)c[i];
            int32_t sv[4]; vst1q_s32(sv, sAcc);
            for (int i = 0; i < 4; ++i) sm += sv[i];
            cnt = vdupq_n_s16(0); sAcc = vdupq_n_s32(0); run = 0;
        }
        const float32x4_t e0 = vcvtq_f32_s32(vmovl_s16(vget_low_s16(v.val[0]))), e1 = vcvtq_f32_s32(vmovl_s16(vget_high_s16(v.val[0])));
        const float32x4_t o0 = vcvtq_f32_s32(vmovl_s16(vget_low_s16(v.val[1]))), o1 = vcvtq_f32_s32(vmovl_s16(vget_high_s16(v.val[1])));
        vst1q_f32(e + p, vmulq_f32(e0, sE)); vst1q_f32(e + p + 4, vmulq_f32(e1, sE));
        vst1q_f32(o + p, vmulq_f32(o0, sO)); vst1q_f32(o + p + 4, vmulq_f32(o1, sO));
    }
    int16_t c[8], a[8], b[8];
    vst1q_s16(c, cnt); vst1q_s16(a, mx); vst1q_s16(b, mn);
    int pk = st.peak;
    for (int i = 0; i < 8; ++i) { clips += (uint16_t)c[i]; pk = std::max(pk, std::max(std::abs((int)a[i]), std::abs((int)b[i]))); }
    { int32_t sv[4]; vst1q_s32(sv, sAcc); for (int i = 0; i < 4; ++i) sm += sv[i];
      uint64_t qv[2]; vst1q_u64(qv, qAcc); st.sumSq += qv[0] + qv[1]; }
    st.peak = pk; st.clips += clips; st.samples += (uint64_t)p * 2; st.sum += sm;
    if (p < nPairs) splitConvertScalar(in + 2 * p, nPairs - p, e + p, o + p, parity + p, rnd, st);
}
#endif

inline void splitConvert(Simd s, const int16_t* in, int nPairs, float* e, float* o, int parity, bool rnd, Stats& st) {
    switch (s) {
#if defined(VIBE_RX_AVX2)
    case Simd::Avx2: splitConvertAvx2(in, nPairs, e, o, parity, rnd, st); return;
#endif
#if defined(VIBE_RX_SSE2)
    case Simd::Sse2: splitConvertSse2(in, nPairs, e, o, parity, rnd, st); return;
#endif
#if defined(VIBE_RX_NEON)
    case Simd::Neon: splitConvertNeon(in, nPairs, e, o, parity, rnd, st); return;
#endif
    default: splitConvertScalar(in, nPairs, e, o, parity, rnd, st); return;
    }
}

// ── stage 2: the half-band FIR on the even stream, interleaved with the delayed odd stream ──────────────────────
/** Scalar reference: out[2m] = Σ_k g[k]·(eb[m+k] + eb[m+L−1−k]) for k = 0 … L/2−1 ascending (the taps are symmetric,
 *  so each multiply serves two samples — half the multiplies), out[2m+1] = ob[m]. L is even (a 4k+3 half-band has
 *  2k+2 non-centre taps). */
VIBE_RX_NOCONTRACT_FN
inline void firScalar(const float* g, int L, const float* eb, const float* ob, int n, float* out) {
    VIBE_RX_NOCONTRACT
    const int H = L / 2;
    for (int m = 0; m < n; ++m) {
        float acc = 0.0f;
        for (int k = 0; k < H; ++k) { const float s = eb[m + k] + eb[m + L - 1 - k]; const float t = g[k] * s; acc = acc + t; }
        out[2 * m] = acc; out[2 * m + 1] = ob[m];
    }
}

#if defined(VIBE_RX_SSE2)
inline void firSse2(const float* g, int L, const float* eb, const float* ob, int n, float* out) {
    const int H = L / 2;
    int m = 0;
    for (; m + 16 <= n; m += 16) {   // four independent chains — each one still sums k in order
        __m128 a0 = _mm_setzero_ps(), a1 = _mm_setzero_ps(), a2 = _mm_setzero_ps(), a3 = _mm_setzero_ps();
        const float* p = eb + m;
        for (int k = 0; k < H; ++k) {
            const __m128 c = _mm_set1_ps(g[k]);
            const float* q = p + L - 1 - k;
            a0 = _mm_add_ps(a0, _mm_mul_ps(c, _mm_add_ps(_mm_loadu_ps(p + k), _mm_loadu_ps(q))));
            a1 = _mm_add_ps(a1, _mm_mul_ps(c, _mm_add_ps(_mm_loadu_ps(p + k + 4), _mm_loadu_ps(q + 4))));
            a2 = _mm_add_ps(a2, _mm_mul_ps(c, _mm_add_ps(_mm_loadu_ps(p + k + 8), _mm_loadu_ps(q + 8))));
            a3 = _mm_add_ps(a3, _mm_mul_ps(c, _mm_add_ps(_mm_loadu_ps(p + k + 12), _mm_loadu_ps(q + 12))));
        }
        const __m128 acc[4] = { a0, a1, a2, a3 };
        for (int j = 0; j < 4; ++j) {
            const __m128 q = _mm_loadu_ps(ob + m + 4 * j);
            _mm_storeu_ps(out + 2 * (m + 4 * j), _mm_unpacklo_ps(acc[j], q));
            _mm_storeu_ps(out + 2 * (m + 4 * j) + 4, _mm_unpackhi_ps(acc[j], q));
        }
    }
    if (m < n) firScalar(g, L, eb + m, ob + m, n - m, out + 2 * m);
}
#endif

#if defined(VIBE_RX_AVX2)
__attribute__((target("avx2")))
inline void firAvx2(const float* g, int L, const float* eb, const float* ob, int n, float* out) {
    const int H = L / 2;
    int m = 0;
    for (; m + 32 <= n; m += 32) {
        __m256 a0 = _mm256_setzero_ps(), a1 = _mm256_setzero_ps(), a2 = _mm256_setzero_ps(), a3 = _mm256_setzero_ps();
        const float* p = eb + m;
        for (int k = 0; k < H; ++k) {
            const __m256 c = _mm256_set1_ps(g[k]);
            const float* q = p + L - 1 - k;
            a0 = _mm256_add_ps(a0, _mm256_mul_ps(c, _mm256_add_ps(_mm256_loadu_ps(p + k), _mm256_loadu_ps(q))));
            a1 = _mm256_add_ps(a1, _mm256_mul_ps(c, _mm256_add_ps(_mm256_loadu_ps(p + k + 8), _mm256_loadu_ps(q + 8))));
            a2 = _mm256_add_ps(a2, _mm256_mul_ps(c, _mm256_add_ps(_mm256_loadu_ps(p + k + 16), _mm256_loadu_ps(q + 16))));
            a3 = _mm256_add_ps(a3, _mm256_mul_ps(c, _mm256_add_ps(_mm256_loadu_ps(p + k + 24), _mm256_loadu_ps(q + 24))));
        }
        const __m256 acc[4] = { a0, a1, a2, a3 };
        for (int j = 0; j < 4; ++j) {
            const __m256 q = _mm256_loadu_ps(ob + m + 8 * j);
            const __m256 lo = _mm256_unpacklo_ps(acc[j], q), hi = _mm256_unpackhi_ps(acc[j], q);
            _mm256_storeu_ps(out + 2 * (m + 8 * j), _mm256_permute2f128_ps(lo, hi, 0x20));
            _mm256_storeu_ps(out + 2 * (m + 8 * j) + 8, _mm256_permute2f128_ps(lo, hi, 0x31));
        }
    }
    if (m < n) firScalar(g, L, eb + m, ob + m, n - m, out + 2 * m);
}
#endif

#if defined(VIBE_RX_NEON)
VIBE_RX_NOCONTRACT_FN
inline void firNeon(const float* g, int L, const float* eb, const float* ob, int n, float* out) {
    VIBE_RX_NOCONTRACT
    const int H = L / 2;
    int m = 0;
    for (; m + 16 <= n; m += 16) {
        float32x4_t a0 = vdupq_n_f32(0), a1 = vdupq_n_f32(0), a2 = vdupq_n_f32(0), a3 = vdupq_n_f32(0);
        const float* p = eb + m;
        for (int k = 0; k < H; ++k) {
            const float32x4_t c = vdupq_n_f32(g[k]);
            const float* q = p + L - 1 - k;
            // ★ vadd, vmul, vadd — never vmla/vfma: the same rounding as the scalar path
            a0 = vaddq_f32(a0, vmulq_f32(c, vaddq_f32(vld1q_f32(p + k), vld1q_f32(q))));
            a1 = vaddq_f32(a1, vmulq_f32(c, vaddq_f32(vld1q_f32(p + k + 4), vld1q_f32(q + 4))));
            a2 = vaddq_f32(a2, vmulq_f32(c, vaddq_f32(vld1q_f32(p + k + 8), vld1q_f32(q + 8))));
            a3 = vaddq_f32(a3, vmulq_f32(c, vaddq_f32(vld1q_f32(p + k + 12), vld1q_f32(q + 12))));
        }
        const float32x4_t acc[4] = { a0, a1, a2, a3 };
        for (int j = 0; j < 4; ++j) {
            float32x4x2_t iq; iq.val[0] = acc[j]; iq.val[1] = vld1q_f32(ob + m + 4 * j);
            vst2q_f32(out + 2 * (m + 4 * j), iq);
        }
    }
    if (m < n) firScalar(g, L, eb + m, ob + m, n - m, out + 2 * m);
}
#endif

inline void fir(Simd s, const float* g, int L, const float* eb, const float* ob, int n, float* out) {
    switch (s) {
#if defined(VIBE_RX_AVX2)
    case Simd::Avx2: firAvx2(g, L, eb, ob, n, out); return;
#endif
#if defined(VIBE_RX_SSE2)
    case Simd::Sse2: firSse2(g, L, eb, ob, n, out); return;
#endif
#if defined(VIBE_RX_NEON)
    case Simd::Neon: firNeon(g, L, eb, ob, n, out); return;
#endif
    default: firScalar(g, L, eb, ob, n, out); return;
    }
}

// ── the filter design ───────────────────────────────────────────────────────────────────────────────────────────
inline double besselI0(double x) {
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 60; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; if (t < 1e-17 * s) break; }
    return s;
}
/** ★ THE DEFAULT LENGTH: 215 taps (108 non-zero + the centre), Kaiser β 8 — at 64.8 MS/s the image is ≥ 70 dB down
 *  from 0.75 MHz to 31.65 MHz and ≥ 80 dB from 1 to 31.4 MHz (test-rx888 measures it). Swept 2026-11-30: 151 taps
 *  gave only 57 dB at 1 MHz; 311 taps (β 7) would reach 70 dB at 0.5 MHz for 45 % more work — not worth it for the
 *  bottom of MW, whose image partner (31.7–31.9 MHz) is a quiet part of the spectrum. Must be 4k+3. */
constexpr int kTaps = 215;
constexpr double kBeta = 8.0;
/** The non-zero, non-centre taps of a Kaiser half-band of `taps` (4k+3), ×2 and normalised so they sum to exactly 1
 *  (the centre tap, 0.5 × 2, is the odd stream's unity delay). */
inline std::vector<float> designHalfband(int taps, double beta) {
    if (taps < 7) taps = 7;
    while ((taps - 3) % 4 != 0) ++taps;
    const int M = (taps - 1) / 2;
    std::vector<double> h((size_t)taps, 0.0);
    const double i0b = besselI0(beta);
    for (int n = 0; n < taps; ++n) {
        const int d = n - M;
        if (d == 0 || (d & 1) == 0) continue;            // centre handled apart; even offsets are the half-band zeros
        const double sinc = std::sin(M_PI * d * 0.5) / (M_PI * d);
        const double r = 2.0 * n / (taps - 1) - 1.0;
        h[(size_t)n] = sinc * besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
    }
    double sum = 0.0;
    for (int n = 0; n < taps; n += 2) sum += h[(size_t)n];
    std::vector<float> g;
    for (int n = 0; n < taps; n += 2) g.push_back((float)(h[(size_t)n] / sum));
    return g;
}

// ── the slice pool: one buffer's work spread over every core (rx888-multicore, 2026-12-08) ──────────────────────
/* ★★★ WHY (Stuart 12-08: "everything that can be split, split it"). At 64.8 MS/s the half-band is ~0.8 GFLOP/s on ONE
 *  thread — fine on an M1 or a Ryzen, ~1.5 cores' worth on a Pi 5's A76, i.e. impossible there unsplit. Every output
 *  sample of the stage depends only on the 107 even and 54 odd input pairs before it, so a buffer cuts into SLICES that
 *  need nothing from each other: each slice converts its own pairs plus the 107 before them (re-converted, ~1 % extra)
 *  and filters them, writing a disjoint part of the output and its own Stats.
 * ★★ A WORK QUEUE, NOT ONE SLICE A CORE: a buffer is ~16 small slices, handed out one at a time from an atomic counter,
 *  so a P-core takes several while a slow E-core (or one the kernel parked) takes one or none — nobody waits on the
 *  slowest core, and the same code runs on any number of cores (defaultWorkers: why 3). The CALLING thread takes slices too, so a
 *  worker woken late costs nothing: the slices it would have taken are simply taken by someone else.
 * ★★ Workers are created ONCE (start), run at whatever rank `init` gives them (the converter's: vibeIqThread), sleep on
 *  a condition variable between buffers, and run() allocates nothing. No workers (one core, or VIBE_RX888_WORKERS=0)
 *  means the caller runs the original single-thread code path — a one-core host does not pay for the pool. */
class SlicePool {
public:
    using Fn = void (*)(void* ctx, int task, int participant);   // participant: 0 = the caller, 1..N = workers
    using Init = void (*)(int worker, void* arg);
    SlicePool() = default;
    ~SlicePool() { stop(); }
    SlicePool(const SlicePool&) = delete;
    SlicePool& operator=(const SlicePool&) = delete;

    void start(int n, Init init = nullptr, void* arg = nullptr) {
        stop();
        if (n <= 0) return;
        quit_ = false;
        for (int i = 0; i < n; ++i)
            th_.emplace_back([this, i, init, arg] {
                if (init) init(i + 1, arg);
                loop(i + 1);
            });
    }
    void stop() {
        { std::lock_guard<std::mutex> lk(m_); quit_ = true; }
        cv_.notify_all();
        for (auto& t : th_) if (t.joinable()) t.join();
        th_.clear();
    }
    int workers() const { return (int)th_.size(); }

    /** Tasks 0 … n−1 on the caller and the workers; returns once every one has finished. Not re-entrant: one caller. */
    void run(int n, Fn fn, void* ctx) {
        if (n <= 0) return;
        if (th_.empty() || n == 1 || n > 0xFFFF) { for (int t = 0; t < n; ++t) fn(ctx, t, 0); return; }
        fn_ = fn; ctx_ = ctx;
        nTasks_.store(n, std::memory_order_relaxed);
        done_.store(0, std::memory_order_relaxed);
        uint32_t g;
        { std::lock_guard<std::mutex> lk(m_);
          g = ++gen_;
          claim_.store(((uint64_t)g << 32) | ((uint64_t)n << 16), std::memory_order_release); }
        cv_.notify_all();
        int mine = 0;
        for (int t; (t = claim(g)) >= 0; ++mine) fn(ctx, t, 0);
        if (mine) { if (done_.fetch_add(mine, std::memory_order_acq_rel) + mine == n) return; }
        // every task is claimed; wait for the ones still running elsewhere — a short spin (a slice is ~10–100 µs),
        // then sleep
        for (int i = 0; i < 4000; ++i) {
            if (done_.load(std::memory_order_acquire) == n) return;
            std::this_thread::yield();
        }
        std::unique_lock<std::mutex> lk(dm_);
        dcv_.wait(lk, [&] { return done_.load(std::memory_order_acquire) == n; });
    }

private:
    /** The next task of job `g`, or −1 when there is none (or `g` is over). ONE word carries the job's generation, its
     *  task count and the next index [gen:32 | n:16 | next:16], claimed by CAS — so a worker that wakes late can never
     *  pair job g's index with job g+1's count (it did, in the first draft: an extra task, done_ overshot, run() hung). */
    int claim(uint32_t g) {
        uint64_t t = claim_.load(std::memory_order_acquire);
        for (;;) {
            if ((uint32_t)(t >> 32) != g) return -1;
            const int idx = (int)(t & 0xFFFF), n = (int)((t >> 16) & 0xFFFF);
            if (idx >= n) return -1;
            if (claim_.compare_exchange_weak(t, t + 1, std::memory_order_acq_rel, std::memory_order_acquire)) return idx;
        }
    }
    void loop(int me) {
        uint32_t seen = 0;
        for (;;) {
            uint32_t g;
            { std::unique_lock<std::mutex> lk(m_);
              cv_.wait(lk, [&] { return quit_ || gen_ != seen; });
              if (quit_) return;
              g = seen = gen_; }
            int mine = 0;
            for (int t; (t = claim(g)) >= 0; ++mine) fn_(ctx_, t, me);
            if (mine && done_.fetch_add(mine, std::memory_order_acq_rel) + mine == nTasks_.load(std::memory_order_relaxed)) {
                std::lock_guard<std::mutex> lk(dm_);
                dcv_.notify_one();
            }
        }
    }
    std::vector<std::thread> th_;
    std::mutex m_, dm_;
    std::condition_variable cv_, dcv_;
    bool quit_ = false;
    uint32_t gen_ = 0;
    std::atomic<uint64_t> claim_{0};
    std::atomic<int> nTasks_{0}, done_{0};
    Fn fn_ = nullptr;
    void* ctx_ = nullptr;
};

/** ★ The workers a host gets by default: every core but the caller's, at most 3 — so a Pi 5 (4 cores) uses all four.
 *  ★★ THE TRADE-OFF (measured 12-08, M5 Pro, NEON, one 512 KB transfer flat out — bench-rx888): the buffer's WALL time
 *     0.39 ms single → 0.21 (1 worker) → 0.11 (3) → 0.09 (7), its CPU in all 0.39 → 0.41 → 0.42 → 0.47 ms. Past 3 the
 *     latency barely moves (it is ~40× under the 4.05 ms deadline already) while the CPU grows ~10 % more in wake-ups
 *     and idle claims — so 3, not "every core". VIBE_RX888_WORKERS overrides (0 = the single-thread path, ≤ 63). */
inline int defaultWorkers() {
    if (const char* e = std::getenv("VIBE_RX888_WORKERS")) { const int v = std::atoi(e); return std::max(0, std::min(63, v)); }
    const unsigned hc = std::thread::hardware_concurrency();
    return hc <= 1 ? 0 : (int)std::min(3u, hc - 1);
}

/** ★★★ THE WHOLE STAGE, streaming: int16 real at fs in, complex float at fs/2 out. Not thread-safe (one per radio,
 *  on the converter thread). Buffers grow to the largest block once and are reused — no per-call allocation.
 *  ★★ rx888-multicore (12-08): setThreads(n) spreads each buffer of ≥ 2 slices over the caller + n workers (SlicePool).
 *  The output and the Stats are BIT-IDENTICAL to the single-thread path: every output sample is the same arithmetic on
 *  the same inputs in the same order (only WHICH thread does it changes), and the Stats are exact integers (counts, Σx,
 *  Σx², a max), so per-slice partials added in slice order equal the one-pass figures exactly — the gain loop's inputs
 *  do not move by a bit. test-rx888 checks both against the unsplit path. */
class RealToComplex {
public:
    explicit RealToComplex(int taps = kTaps, double beta = kBeta, Simd s = Simd::Auto) { configure(taps, beta, s); }
    void configure(int taps, double beta, Simd s = Simd::Auto) {
        g_ = designHalfband(taps, beta);
        L_ = (int)g_.size();
        taps_ = 2 * L_ - 1;
        const int M = (taps_ - 1) / 2;
        D_ = (M + 1) / 2;
        simd_ = (s == Simd::Auto || !simdAvailable(s)) ? bestSimd() : s;
        sizeScratch();
        reset();
    }
    /** ★★ rx888-multicore: `workers` threads beside the caller (0 = the single-thread path, as before). Creates the threads
     *  NOW (call it before streaming, from the thread that will call process); `init(i, arg)` runs first on worker i
     *  (1…n) — the driver names it and gives it the converter's rank (vibeIqThread). */
    void setThreads(int workers, SlicePool::Init init = nullptr, void* arg = nullptr) {
        pool_.reset();
        if (workers > 0) { pool_.reset(new SlicePool); pool_->start(workers, init, arg); }
        sizeScratch();
    }
    int threads() const { return pool_ ? pool_->workers() : 0; }
    /** Pairs per slice (the work queue's grain). 8192 = 16 slices a 512 KB transfer; ≥ 256. Bench / tests only. */
    void setSlicePairs(int n) { slice_ = std::max(256, n); sizeScratch(); }
    int slicePairs() const { return slice_; }
    void reset() {
        eh_.assign((size_t)L_ - 1, 0.0f); oh_.assign((size_t)D_, 0.0f);
        pair_ = 0; haveCarry_ = false;
    }
    Simd simd() const { return simd_; }
    int taps() const { return taps_; }
    int nonZeroTaps() const { return L_ + 1; }
    /** Samples of group delay at the OUTPUT rate (what a tone's phase is late by). */
    double delayOut() const { return (double)(L_ - 1) / 2.0; }
    void setRandomiser(bool on) { rnd_ = on; }
    bool randomiser() const { return rnd_; }

    /** `n` int16 samples → up to (n+carry)/2 complex samples in `out` (interleaved I, Q). Returns the complex count.
     *  `st` accumulates the clip / peak figures. */
    int process(const int16_t* in, int n, float* out, Stats& st) {
        if (n <= 0) return 0;
        const int16_t* src = in;
        int cnt = n;
        if (haveCarry_) {   // an odd block left one sample over — pair it with this block's first
            int16_t two[2] = { carry_, in[0] };
            pairs(two, 1, out, st);
            haveCarry_ = false;
            src = in + 1; cnt = n - 1;
            const int done = 1;
            const int more = cnt / 2;
            if (more > 0) pairs(src, more, out + 2 * done, st);
            if (cnt & 1) { carry_ = src[cnt - 1]; haveCarry_ = true; }
            return done + more;
        }
        const int np = cnt / 2;
        if (np > 0) pairs(src, np, out, st);
        if (cnt & 1) { carry_ = src[cnt - 1]; haveCarry_ = true; }
        return np;
    }

private:
    void sizeScratch() {
        const size_t per = (size_t)(L_ - 1) + (size_t)slice_ + 64;
        scr_.resize((size_t)threads() + 1);
        for (auto& sc : scr_) { sc.e.assign(per, 0.0f); sc.o.assign(per, 0.0f); }
        tmpO_.assign((size_t)L_, 0.0f);
    }
    /** One slice: pairs [p0, p0+cnt) → out[2·p0 …]. The 107 pairs before p0 are converted again into this participant's
     *  scratch (Stats not counted — the slice that owns them counts them); slice 0 takes the stream's history instead. */
    static void sliceTask(void* ctx, int t, int who) {
        RealToComplex& R = *(RealToComplex*)ctx;
        const int H = R.L_ - 1, p0 = t * R.slice_, cnt = std::min(R.slice_, R.jobNp_ - p0);
        Scratch& sc = R.scr_[(size_t)who];
        float* e = sc.e.data();
        float* ob = sc.o.data();          // odd values in the SAME layout as e: ob[j] ↔ e[j]
        float* o = ob + (H - R.D_);       // what fir reads: o[m] = the odd pair D before output m
        if (p0 == 0) {
            std::memcpy(e, R.eh_.data(), sizeof(float) * (size_t)H);
            std::memcpy(o, R.oh_.data(), sizeof(float) * (size_t)R.D_);
        } else {
            Stats none;
            splitConvert(R.simd_, R.jobIn_ + 2 * (p0 - H), H, e, ob, (int)((R.pair_ + (uint64_t)(p0 - H)) & 1), R.rnd_, none);
        }
        splitConvert(R.simd_, R.jobIn_ + 2 * p0, cnt, e + H, ob + H, (int)((R.pair_ + (uint64_t)p0) & 1), R.rnd_, R.part_[(size_t)t]);
        fir(R.simd_, R.g_.data(), R.L_, e, o, cnt, R.jobOut_ + 2 * (size_t)p0);
    }
    void pairsParallel(const int16_t* in, int np, float* out, Stats& st) {
        const int H = L_ - 1;
        const int n = (np + slice_ - 1) / slice_;
        if ((int)part_.size() < n) part_.resize((size_t)n);   // grows once, to the largest buffer
        for (int t = 0; t < n; ++t) part_[(size_t)t] = Stats{};
        jobIn_ = in; jobOut_ = out; jobNp_ = np;
        pool_->run(n, &RealToComplex::sliceTask, this);
        for (int t = 0; t < n; ++t) {   // ★ slice order — integer sums, so the order does not even matter; kept fixed anyway
            const Stats& p = part_[(size_t)t];
            st.clips += p.clips; st.samples += p.samples; st.sum += p.sum; st.sumSq += p.sumSq;
            st.peak = std::max(st.peak, p.peak);
        }
        // the history for the next buffer: the last H pairs, converted again (Stats already counted)
        Stats none;
        splitConvert(simd_, in + 2 * (np - H), H, eh_.data(), tmpO_.data(), (int)((pair_ + (uint64_t)(np - H)) & 1), rnd_, none);
        std::memcpy(oh_.data(), tmpO_.data() + (H - D_), sizeof(float) * (size_t)D_);
        pair_ += (uint64_t)np;
    }
    void pairs(const int16_t* in, int np, float* out, Stats& st) {
        if (pool_ && np >= 2 * slice_) { pairsParallel(in, np, out, st); return; }
        const size_t need = (size_t)np + (size_t)L_ + 64;
        if (eb_.size() < need) { eb_.assign(need, 0.0f); ob_.assign(need, 0.0f); }
        std::memcpy(eb_.data(), eh_.data(), sizeof(float) * (size_t)(L_ - 1));
        std::memcpy(ob_.data(), oh_.data(), sizeof(float) * (size_t)D_);
        splitConvert(simd_, in, np, eb_.data() + (L_ - 1), ob_.data() + D_, (int)(pair_ & 1), rnd_, st);
        fir(simd_, g_.data(), L_, eb_.data(), ob_.data(), np, out);
        std::memcpy(eh_.data(), eb_.data() + np, sizeof(float) * (size_t)(L_ - 1));
        std::memcpy(oh_.data(), ob_.data() + np, sizeof(float) * (size_t)D_);
        pair_ += (uint64_t)np;
    }
    std::vector<float> g_, eh_, oh_, eb_, ob_;
    struct Scratch { std::vector<float> e, o; };
    std::vector<Scratch> scr_;          // one per participant (0 = the caller)
    std::vector<Stats> part_;           // one per slice
    std::vector<float> tmpO_;
    std::unique_ptr<SlicePool> pool_;
    int slice_ = 8192;
    const int16_t* jobIn_ = nullptr; float* jobOut_ = nullptr; int jobNp_ = 0;
    int L_ = 0, D_ = 0, taps_ = 0;
    Simd simd_ = Simd::Scalar;
    bool rnd_ = true;
    uint64_t pair_ = 0;
    int16_t carry_ = 0; bool haveCarry_ = false;
};

}  // namespace rx888dsp
}  // namespace vibe
