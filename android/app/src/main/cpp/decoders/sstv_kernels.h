// sstv_kernels.h — the SSTV receiver's vector inner loops (sstv_rx.cpp), each beside its scalar body so
// test-sstv-v2 can hold the NEON (armv7 + aarch64) and SSE2 paths to it. Written for VibeSDR (b101 SSTV v2,
// docs/v12/SSTV-V2.md). The project's one SIMD switch is vibedsp/simd_internal.h (VIBE_NEON / VIBE_SSE; VIBE_FORCE_SCALAR
// builds the fallback anywhere); its 4-wide atan2 and dot products are reused, not re-derived.
#pragma once

#include "../vibedsp/simd_internal.h"

#include <cmath>
#include <cstdint>

namespace vibe {
namespace sstvk {

/** The LAG PRODUCT of the analytic signal: p[i] = z[i+L] · conj(z[i]) (interleaved re/im, n outputs from n+L inputs),
 *  and Σ |z[i+L]|² over the block. The product's angle is the phase advance over one sample — the instantaneous
 *  frequency — and its magnitude the signal power, so summing products over a window before taking the angle is an
 *  amplitude-weighted frequency estimate (weak, faded samples count for little; no click where |z| passes near 0). */
static inline float lagProduct(const float* z, float* p, int n, int L = 1) {
    int i = 0;
    float e = 0.0f;
#if VIBE_NEON
    float32x4_t ev = vdupq_n_f32(0.0f);
    for (; i + 4 <= n; i += 4) {
        const float32x4x2_t a = vld2q_f32(z + 2 * i);
        const float32x4x2_t b = vld2q_f32(z + 2 * i + 2 * L);
        float32x4x2_t o;
        o.val[0] = vmlaq_f32(vmulq_f32(b.val[0], a.val[0]), b.val[1], a.val[1]);   // br·ar + bi·ai
        o.val[1] = vmlsq_f32(vmulq_f32(b.val[1], a.val[0]), b.val[0], a.val[1]);   // bi·ar − br·ai
        vst2q_f32(p + 2 * i, o);
        ev = vmlaq_f32(vmlaq_f32(ev, b.val[0], b.val[0]), b.val[1], b.val[1]);
    }
    e = vaddvq_f32(ev);
#elif VIBE_SSE
    __m128 ev = _mm_setzero_ps();
    for (; i + 4 <= n; i += 4) {
        __m128 ar, ai, br, bi;
        vibedsp::sseLoad2(z + 2 * i, ar, ai);
        vibedsp::sseLoad2(z + 2 * i + 2 * L, br, bi);
        const __m128 re = _mm_add_ps(_mm_mul_ps(br, ar), _mm_mul_ps(bi, ai));
        const __m128 im = _mm_sub_ps(_mm_mul_ps(bi, ar), _mm_mul_ps(br, ai));
        vibedsp::sseStore2(p + 2 * i, re, im);
        ev = _mm_add_ps(ev, _mm_add_ps(_mm_mul_ps(br, br), _mm_mul_ps(bi, bi)));
    }
    e = vibedsp::sseAddv(ev);
#endif
    for (; i < n; ++i) {
        const float ar = z[2 * i], ai = z[2 * i + 1], br = z[2 * (i + L)], bi = z[2 * (i + L) + 1];
        p[2 * i] = br * ar + bi * ai;
        p[2 * i + 1] = bi * ar - br * ai;
        e += br * br + bi * bi;
    }
    return e;
}

/** The SYNC SCORE from short-window sums of the lag product: s = (re, im) summed over ~1 ms, a = Σ|p| over the same.
 *  out[i] = ρ² · clamp((fMid − f) / fSlope, −1, 1), f = angle(s)·k (Hz), ρ = |s| / a (1 for a pure tone, ~1/√N on
 *  noise). +1 on the 1200 Hz sync, −1 on the 1500 Hz porch / black and everything above; noise scores near 0. */
static inline void syncScore(const float* sre, const float* sim, const float* sa, float* out, int n,
                             float k, float fMid, float invSlope) {
    int i = 0;
#if VIBE_NEON
    const float32x4_t kv = vdupq_n_f32(k), mid = vdupq_n_f32(fMid), is = vdupq_n_f32(invSlope);
    const float32x4_t one = vdupq_n_f32(1.0f), mone = vdupq_n_f32(-1.0f), tiny = vdupq_n_f32(1e-20f);
    for (; i + 4 <= n; i += 4) {
        const float32x4_t re = vld1q_f32(sre + i), im = vld1q_f32(sim + i), a = vmaxq_f32(vld1q_f32(sa + i), tiny);
        const float32x4_t f = vmulq_f32(vibedsp::fastAtan2q(im, re), kv);
        const float32x4_t c = vminq_f32(one, vmaxq_f32(mone, vmulq_f32(vsubq_f32(mid, f), is)));
        const float32x4_t r2 = vdivq_f32(vmlaq_f32(vmulq_f32(re, re), im, im), vmulq_f32(a, a));
        vst1q_f32(out + i, vmulq_f32(vminq_f32(r2, one), c));
    }
#elif VIBE_SSE
    const __m128 kv = _mm_set1_ps(k), mid = _mm_set1_ps(fMid), is = _mm_set1_ps(invSlope);
    const __m128 one = _mm_set1_ps(1.0f), mone = _mm_set1_ps(-1.0f), tiny = _mm_set1_ps(1e-20f);
    for (; i + 4 <= n; i += 4) {
        const __m128 re = _mm_loadu_ps(sre + i), im = _mm_loadu_ps(sim + i), a = _mm_max_ps(_mm_loadu_ps(sa + i), tiny);
        const __m128 f = _mm_mul_ps(vibedsp::fastAtan2q(im, re), kv);
        const __m128 c = _mm_min_ps(one, _mm_max_ps(mone, _mm_mul_ps(_mm_sub_ps(mid, f), is)));
        const __m128 r2 = _mm_div_ps(_mm_add_ps(_mm_mul_ps(re, re), _mm_mul_ps(im, im)), _mm_mul_ps(a, a));
        _mm_storeu_ps(out + i, _mm_mul_ps(_mm_min_ps(r2, one), c));
    }
#endif
    for (; i < n; ++i) {
        const float re = sre[i], im = sim[i], a = sa[i] > 1e-20f ? sa[i] : 1e-20f;
        const float f = vibedsp::fastAtan2(im, re) * k;
        float c = (fMid - f) * invSlope; c = c < -1.0f ? -1.0f : (c > 1.0f ? 1.0f : c);
        float r2 = (re * re + im * im) / (a * a); r2 = r2 > 1.0f ? 1.0f : r2;
        out[i] = r2 * c;
    }
}

/** PIXELS from window sums of the lag product: out[i] = (angle(s[i])·k − off) · gain — the frequency of each pixel's
 *  slice of the line, mapped so 1500 Hz → 0 and 2300 Hz → 255 (not clamped: colour conversion comes first). */
static inline void pixelValues(const float* sre, const float* sim, float* out, int n, float k, float off, float gain) {
    int i = 0;
#if VIBE_NEON
    const float32x4_t kv = vdupq_n_f32(k), ov = vdupq_n_f32(off), gv = vdupq_n_f32(gain);
    for (; i + 4 <= n; i += 4)
        vst1q_f32(out + i, vmulq_f32(vsubq_f32(vmulq_f32(vibedsp::fastAtan2q(vld1q_f32(sim + i), vld1q_f32(sre + i)), kv), ov), gv));
#elif VIBE_SSE
    const __m128 kv = _mm_set1_ps(k), ov = _mm_set1_ps(off), gv = _mm_set1_ps(gain);
    for (; i + 4 <= n; i += 4)
        _mm_storeu_ps(out + i, _mm_mul_ps(_mm_sub_ps(_mm_mul_ps(vibedsp::fastAtan2q(_mm_loadu_ps(sim + i), _mm_loadu_ps(sre + i)), kv), ov), gv));
#endif
    for (; i < n; ++i) out[i] = (vibedsp::fastAtan2(sim[i], sre[i]) * k - off) * gain;
}

/** int16 pairs (the stored lag products) → float, scaled. */
static inline void i16ToF32(const int16_t* in, float* out, int n, float scale) { vibedsp::convI16ToF32(in, out, n, scale); }


/** One input sample into a bank of K tones (K a multiple of 4): acc_k += z·r_k, then r_k ·= s_k (the tone's phasor
 *  steps on). Lanes run across the tones. Structure-of-arrays: rr/ri phasors, sr/si steps, ar/ai sums. */
static inline void toneStep(float zr, float zi, float* rr, float* ri, const float* sr, const float* si, float* ar, float* ai, int K) {
    int k = 0;
#if VIBE_NEON
    const float32x4_t vzr = vdupq_n_f32(zr), vzi = vdupq_n_f32(zi);
    for (; k + 4 <= K; k += 4) {
        const float32x4_t r0 = vld1q_f32(rr + k), r1 = vld1q_f32(ri + k), s0 = vld1q_f32(sr + k), s1 = vld1q_f32(si + k);
        vst1q_f32(ar + k, vmlsq_f32(vmlaq_f32(vld1q_f32(ar + k), vzr, r0), vzi, r1));   // + zr·rr − zi·ri
        vst1q_f32(ai + k, vmlaq_f32(vmlaq_f32(vld1q_f32(ai + k), vzr, r1), vzi, r0));   // + zr·ri + zi·rr
        vst1q_f32(rr + k, vmlsq_f32(vmulq_f32(r0, s0), r1, s1));
        vst1q_f32(ri + k, vmlaq_f32(vmulq_f32(r0, s1), r1, s0));
    }
#elif VIBE_SSE
    const __m128 vzr = _mm_set1_ps(zr), vzi = _mm_set1_ps(zi);
    for (; k + 4 <= K; k += 4) {
        const __m128 r0 = _mm_loadu_ps(rr + k), r1 = _mm_loadu_ps(ri + k), s0 = _mm_loadu_ps(sr + k), s1 = _mm_loadu_ps(si + k);
        _mm_storeu_ps(ar + k, _mm_sub_ps(_mm_add_ps(_mm_loadu_ps(ar + k), _mm_mul_ps(vzr, r0)), _mm_mul_ps(vzi, r1)));
        _mm_storeu_ps(ai + k, _mm_add_ps(_mm_add_ps(_mm_loadu_ps(ai + k), _mm_mul_ps(vzr, r1)), _mm_mul_ps(vzi, r0)));
        _mm_storeu_ps(rr + k, _mm_sub_ps(_mm_mul_ps(r0, s0), _mm_mul_ps(r1, s1)));
        _mm_storeu_ps(ri + k, _mm_add_ps(_mm_mul_ps(r0, s1), _mm_mul_ps(r1, s0)));
    }
#endif
    for (; k < K; k++) {
        ar[k] += zr * rr[k] - zi * ri[k]; ai[k] += zr * ri[k] + zi * rr[k];
        const float t = rr[k] * sr[k] - ri[k] * si[k]; ri[k] = rr[k] * si[k] + ri[k] * sr[k]; rr[k] = t;
    }
}
/** Put a bank's phasors back on the unit circle. */
static inline void toneRenorm(float* rr, float* ri, int K) {
    for (int q = 0; q < K; q++) { const float g = 1.0f / std::sqrt(rr[q] * rr[q] + ri[q] * ri[q]); rr[q] *= g; ri[q] *= g; }
}

/** A TONE BANK's running sums: for tones k = 0..K−1 (K a multiple of 4, ≤ 64) at ω_k = w0 + k·dw rad/sample,
 *  bre/bim[i·K + k] = Σ_{m<i} z[m]·e^{−jω_k m}, i = 0..n (row 0 is zero). Any window's DFT at every tone is then the
 *  difference of two rows. Each tone's phasor is put back on the unit circle every 256 samples. */
static inline void toneBank(const float* z, int n, float w0, float dw, int K, float* bre, float* bim) {
    float rr[64], ri[64], sr[64], si[64];
    for (int k = 0; k < K; k++) {
        const double w = (double)w0 + (double)dw * k;
        rr[k] = 1.0f; ri[k] = 0.0f; sr[k] = (float)std::cos(w); si[k] = (float)-std::sin(w);
        bre[k] = bim[k] = 0.0f;
    }
    for (int m = 0; m < n; m++) {
        float* ore = bre + (size_t)(m + 1) * K; float* oim = bim + (size_t)(m + 1) * K;
        for (int k = 0; k < K; k++) { ore[k] = ore[k - K]; oim[k] = oim[k - K]; }
        toneStep(z[2 * m], z[2 * m + 1], rr, ri, sr, si, ore, oim, K);
        if ((m & 255) == 255) toneRenorm(rr, ri, K);
    }
}

/** e^x for x ≤ 0 (0 below −80): 2^(x·log2 e) from the exponent bits and a 5th-order polynomial, ~1e-4 relative (posterior weights only). */
static inline float expNeg(float x) {
    if (x < -80.0f) return 0.0f;
    const float y = x * 1.44269504f;
    const float fi = std::floor(y), f = y - fi;
    const float p = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
    union { float v; int32_t i; } u; u.v = p; u.i += (int32_t)fi << 23;
    return u.v;
}

} // namespace sstvk
} // namespace vibe
