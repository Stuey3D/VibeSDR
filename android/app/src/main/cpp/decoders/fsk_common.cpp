// decoders/fsk_common.cpp — see fsk_common.h. Written for VibeSDR (clean room, docs/v12/CLEAN-FSK.md).
#include "fsk_common.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace vibe {
namespace fsk {

const char* simdPath() {
#if defined(VIBE_FSK_PATH_NEON)
    return "neon";
#elif defined(VIBE_FSK_PATH_SSE)
    return "sse2";
#else
    return "scalar";
#endif
}

void seedRot(Rot4& r, double phi0, double w) {
    for (int k = 0; k < 4; ++k) { const double p = phi0 + k * w; r.re[k] = (float)std::cos(p); r.im[k] = (float)-std::sin(p); }
    r.sre = (float)std::cos(4 * w); r.sim = (float)-std::sin(4 * w);
}

// ═════════════════════════════════════ scalar bodies (the reference) ═════════════════════════════════════════════
static inline void stepLanes(Rot4& r) {
    for (int k = 0; k < 4; ++k) {
        const float a = r.re[k], b = r.im[k];
        r.re[k] = a * r.sre - b * r.sim; r.im[k] = a * r.sim + b * r.sre;
    }
}
void mixS16_scalar(const int16_t* x, int n, float scale, Rot4& r, float* out) {
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        for (int k = 0; k < 4; ++k) { const float v = (float)x[i + k] * scale; out[2 * (i + k)] = v * r.re[k]; out[2 * (i + k) + 1] = v * r.im[k]; }
        stepLanes(r);
    }
    for (int k = 0; i < n; ++i, ++k) { const float v = (float)x[i] * scale; out[2 * i] = v * r.re[k]; out[2 * i + 1] = v * r.im[k]; }
}
void mixC_scalar(const float* z, int n, float scale, Rot4& r, float* out) {
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        for (int k = 0; k < 4; ++k) {
            const float zr = z[2 * (i + k)] * scale, zi = z[2 * (i + k) + 1] * scale;
            out[2 * (i + k)] = zr * r.re[k] - zi * r.im[k]; out[2 * (i + k) + 1] = zr * r.im[k] + zi * r.re[k];
        }
        stepLanes(r);
    }
    for (int k = 0; i < n; ++i, ++k) {
        const float zr = z[2 * i] * scale, zi = z[2 * i + 1] * scale;
        out[2 * i] = zr * r.re[k] - zi * r.im[k]; out[2 * i + 1] = zr * r.im[k] + zi * r.re[k];
    }
}
cf32 sumC_scalar(const float* z, int K) {
    float a0 = 0, a1 = 0, a2 = 0, a3 = 0;
    int i = 0;
    for (; i + 2 <= K; i += 2) { a0 += z[2 * i]; a1 += z[2 * i + 1]; a2 += z[2 * i + 2]; a3 += z[2 * i + 3]; }
    if (i < K) { a0 += z[2 * i]; a1 += z[2 * i + 1]; }
    return cf32(a0 + a2, a1 + a3);
}
void power_scalar(const float* z, int n, float* p) {
    for (int i = 0; i < n; ++i) p[i] = z[2 * i] * z[2 * i] + z[2 * i + 1] * z[2 * i + 1];
}
void llr_scalar(const float* pu, const float* pl, int n, float cu, float cl, float bias, float* o) {
    for (int i = 0; i < n; ++i) {
        const float xu = cu * std::sqrt(pu[i]), xl = cl * std::sqrt(pl[i]);
        o[i] = (std::sqrt(xu * xu + 4.0f) - std::sqrt(xl * xl + 4.0f)) - bias;
    }
}
cf32 dotRC_scalar(const float* t, const float* z, int K) {
    float r0 = 0, i0 = 0, r1 = 0, i1 = 0;
    int j = 0;
    for (; j + 2 <= K; j += 2) {
        r0 += t[j] * z[2 * j];         i0 += t[j] * z[2 * j + 1];
        r1 += t[j + 1] * z[2 * j + 2]; i1 += t[j + 1] * z[2 * j + 3];
    }
    if (j < K) { r0 += t[j] * z[2 * j]; i0 += t[j] * z[2 * j + 1]; }
    return cf32(r0 + r1, i0 + i1);
}

float sumSqS16_scalar(const int16_t* x, int n) {
    float a0 = 0, a1 = 0;
    int i = 0;
    for (; i + 2 <= n; i += 2) { const float u = x[i], v = x[i + 1]; a0 += u * u; a1 += v * v; }
    if (i < n) { const float u = x[i]; a0 += u * u; }
    return a0 + a1;
}
float sumSqF_scalar(const float* x, int n) {
    float a0 = 0, a1 = 0;
    int i = 0;
    for (; i + 2 <= n; i += 2) { a0 += x[i] * x[i]; a1 += x[i + 1] * x[i + 1]; }
    if (i < n) a0 += x[i] * x[i];
    return a0 + a1;
}

// ═════════════════════════════════════ NEON (ARMv7 and AArch64) ═══════════════════════════════════════════════════
#if defined(VIBE_FSK_HAVE_NEON)
static inline float hsum(float32x4_t v) {
    float32x2_t s = vadd_f32(vget_low_f32(v), vget_high_f32(v));
    return vget_lane_f32(vpadd_f32(s, s), 0);
}
static inline float32x4_t vsqrt4(float32x4_t x) {
#if defined(__aarch64__)
    return vsqrtq_f32(x);
#else
    // ARMv7 has no vector square root: x·(1/√x), the reciprocal-root estimate refined twice (Newton–Raphson); exact 0
    // for x = 0 (the estimate of 1/√0 is +inf, and 0·inf is NaN — masked).
    float32x4_t e = vrsqrteq_f32(x);
    e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(x, e), e));
    e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(x, e), e));
    const uint32x4_t nz = vcgtq_f32(x, vdupq_n_f32(0.0f));
    return vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(vmulq_f32(x, e)), nz));
#endif
}
static inline void stepLanesV(float32x4_t& lr, float32x4_t& li, float sre, float sim) {
    const float32x4_t nr = vmlsq_n_f32(vmulq_n_f32(lr, sre), li, sim);
    li = vmlaq_n_f32(vmulq_n_f32(lr, sim), li, sre);
    lr = nr;
}
void mixS16_neon(const int16_t* x, int n, float scale, Rot4& r, float* out) {
    float32x4_t lr = vld1q_f32(r.re), li = vld1q_f32(r.im);
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        const float32x4_t v = vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(vld1_s16(x + i))), scale);
        float32x4x2_t o; o.val[0] = vmulq_f32(v, lr); o.val[1] = vmulq_f32(v, li);
        vst2q_f32(out + 2 * i, o);
        stepLanesV(lr, li, r.sre, r.sim);
    }
    vst1q_f32(r.re, lr); vst1q_f32(r.im, li);
    for (int k = 0; i < n; ++i, ++k) { const float v = (float)x[i] * scale; out[2 * i] = v * r.re[k]; out[2 * i + 1] = v * r.im[k]; }
}
void mixC_neon(const float* z, int n, float scale, Rot4& r, float* out) {
    float32x4_t lr = vld1q_f32(r.re), li = vld1q_f32(r.im);
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        const float32x4x2_t v = vld2q_f32(z + 2 * i);
        const float32x4_t zr = vmulq_n_f32(v.val[0], scale), zi = vmulq_n_f32(v.val[1], scale);
        float32x4x2_t o;
        o.val[0] = vmlsq_f32(vmulq_f32(zr, lr), zi, li);
        o.val[1] = vmlaq_f32(vmulq_f32(zr, li), zi, lr);
        vst2q_f32(out + 2 * i, o);
        stepLanesV(lr, li, r.sre, r.sim);
    }
    vst1q_f32(r.re, lr); vst1q_f32(r.im, li);
    for (int k = 0; i < n; ++i, ++k) {
        const float zr = z[2 * i] * scale, zi = z[2 * i + 1] * scale;
        out[2 * i] = zr * r.re[k] - zi * r.im[k]; out[2 * i + 1] = zr * r.im[k] + zi * r.re[k];
    }
}
cf32 sumC_neon(const float* z, int K) {
    float32x4_t a0 = vdupq_n_f32(0), a1 = vdupq_n_f32(0);   // lanes: re, im, re, im
    int i = 0;
    for (; i + 4 <= K; i += 4) { a0 = vaddq_f32(a0, vld1q_f32(z + 2 * i)); a1 = vaddq_f32(a1, vld1q_f32(z + 2 * i + 4)); }
    const float32x4_t a = vaddq_f32(a0, a1);
    float re = vgetq_lane_f32(a, 0) + vgetq_lane_f32(a, 2), im = vgetq_lane_f32(a, 1) + vgetq_lane_f32(a, 3);
    for (; i < K; ++i) { re += z[2 * i]; im += z[2 * i + 1]; }
    return cf32(re, im);
}
void power_neon(const float* z, int n, float* p) {
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        const float32x4x2_t v = vld2q_f32(z + 2 * i);
        vst1q_f32(p + i, vmlaq_f32(vmulq_f32(v.val[0], v.val[0]), v.val[1], v.val[1]));
    }
    for (; i < n; ++i) p[i] = z[2 * i] * z[2 * i] + z[2 * i + 1] * z[2 * i + 1];
}
void llr_neon(const float* pu, const float* pl, int n, float cu, float cl, float bias, float* o) {
    const float32x4_t four = vdupq_n_f32(4.0f), vb = vdupq_n_f32(bias);
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        const float32x4_t xu = vmulq_n_f32(vsqrt4(vld1q_f32(pu + i)), cu), xl = vmulq_n_f32(vsqrt4(vld1q_f32(pl + i)), cl);
        const float32x4_t gu = vsqrt4(vmlaq_f32(four, xu, xu)), gl = vsqrt4(vmlaq_f32(four, xl, xl));
        vst1q_f32(o + i, vsubq_f32(vsubq_f32(gu, gl), vb));
    }
    if (i < n) llr_scalar(pu + i, pl + i, n - i, cu, cl, bias, o + i);
}
float sumSqS16_neon(const int16_t* x, int n) {
    float32x4_t a0 = vdupq_n_f32(0), a1 = vdupq_n_f32(0);
    int i = 0;
    for (; i + 8 <= n; i += 8) {
        const int16x8_t v = vld1q_s16(x + i);
        const float32x4_t lo = vcvtq_f32_s32(vmovl_s16(vget_low_s16(v))), hi = vcvtq_f32_s32(vmovl_s16(vget_high_s16(v)));
        a0 = vmlaq_f32(a0, lo, lo); a1 = vmlaq_f32(a1, hi, hi);
    }
    float s = hsum(vaddq_f32(a0, a1));
    for (; i < n; ++i) { const float u = x[i]; s += u * u; }
    return s;
}
float sumSqF_neon(const float* x, int n) {
    float32x4_t a0 = vdupq_n_f32(0), a1 = vdupq_n_f32(0);
    int i = 0;
    for (; i + 8 <= n; i += 8) { const float32x4_t u = vld1q_f32(x + i), v = vld1q_f32(x + i + 4); a0 = vmlaq_f32(a0, u, u); a1 = vmlaq_f32(a1, v, v); }
    float s = hsum(vaddq_f32(a0, a1));
    for (; i < n; ++i) s += x[i] * x[i];
    return s;
}
cf32 dotRC_neon(const float* t, const float* z, int K) {
    float32x4_t ar0 = vdupq_n_f32(0), ai0 = vdupq_n_f32(0), ar1 = vdupq_n_f32(0), ai1 = vdupq_n_f32(0);
    int j = 0;
    for (; j + 8 <= K; j += 8) {
        const float32x4x2_t z0 = vld2q_f32(z + 2 * j), z1 = vld2q_f32(z + 2 * j + 8);
        const float32x4_t t0 = vld1q_f32(t + j), t1 = vld1q_f32(t + j + 4);
        ar0 = vmlaq_f32(ar0, t0, z0.val[0]); ai0 = vmlaq_f32(ai0, t0, z0.val[1]);
        ar1 = vmlaq_f32(ar1, t1, z1.val[0]); ai1 = vmlaq_f32(ai1, t1, z1.val[1]);
    }
    if (j + 4 <= K) {
        const float32x4x2_t z0 = vld2q_f32(z + 2 * j); const float32x4_t t0 = vld1q_f32(t + j);
        ar0 = vmlaq_f32(ar0, t0, z0.val[0]); ai0 = vmlaq_f32(ai0, t0, z0.val[1]); j += 4;
    }
    float re = hsum(vaddq_f32(ar0, ar1)), im = hsum(vaddq_f32(ai0, ai1));
    for (; j < K; ++j) { re += t[j] * z[2 * j]; im += t[j] * z[2 * j + 1]; }
    return cf32(re, im);
}
#endif

// ═════════════════════════════════════ SSE2 (x86-64, and i386 with -msse2) ════════════════════════════════════════
#if defined(VIBE_FSK_HAVE_SSE)
static inline float hsum(__m128 v) {   // movehl + shuffle: SSE2 only (no haddps)
    __m128 t = _mm_add_ps(v, _mm_movehl_ps(v, v));
    t = _mm_add_ss(t, _mm_shuffle_ps(t, t, _MM_SHUFFLE(1, 1, 1, 1)));
    return _mm_cvtss_f32(t);
}
static inline void load2(const float* p, __m128& re, __m128& im) {
    const __m128 a = _mm_loadu_ps(p), b = _mm_loadu_ps(p + 4);
    re = _mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0)); im = _mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1));
}
static inline void store2(float* p, __m128 re, __m128 im) {
    _mm_storeu_ps(p, _mm_unpacklo_ps(re, im)); _mm_storeu_ps(p + 4, _mm_unpackhi_ps(re, im));
}
static inline void stepLanesV(__m128& lr, __m128& li, float sre, float sim) {
    const __m128 sr = _mm_set1_ps(sre), si = _mm_set1_ps(sim);
    const __m128 nr = _mm_sub_ps(_mm_mul_ps(lr, sr), _mm_mul_ps(li, si));
    li = _mm_add_ps(_mm_mul_ps(lr, si), _mm_mul_ps(li, sr));
    lr = nr;
}
void mixS16_sse(const int16_t* x, int n, float scale, Rot4& r, float* out) {
    __m128 lr = _mm_loadu_ps(r.re), li = _mm_loadu_ps(r.im);
    const __m128 sc = _mm_set1_ps(scale);
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        const __m128i w = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(x + i));
        const __m128 v = _mm_mul_ps(_mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(w, w), 16)), sc);
        store2(out + 2 * i, _mm_mul_ps(v, lr), _mm_mul_ps(v, li));
        stepLanesV(lr, li, r.sre, r.sim);
    }
    _mm_storeu_ps(r.re, lr); _mm_storeu_ps(r.im, li);
    for (int k = 0; i < n; ++i, ++k) { const float v = (float)x[i] * scale; out[2 * i] = v * r.re[k]; out[2 * i + 1] = v * r.im[k]; }
}
void mixC_sse(const float* z, int n, float scale, Rot4& r, float* out) {
    __m128 lr = _mm_loadu_ps(r.re), li = _mm_loadu_ps(r.im);
    const __m128 sc = _mm_set1_ps(scale);
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        __m128 zr, zi; load2(z + 2 * i, zr, zi);
        zr = _mm_mul_ps(zr, sc); zi = _mm_mul_ps(zi, sc);
        store2(out + 2 * i, _mm_sub_ps(_mm_mul_ps(zr, lr), _mm_mul_ps(zi, li)), _mm_add_ps(_mm_mul_ps(zr, li), _mm_mul_ps(zi, lr)));
        stepLanesV(lr, li, r.sre, r.sim);
    }
    _mm_storeu_ps(r.re, lr); _mm_storeu_ps(r.im, li);
    for (int k = 0; i < n; ++i, ++k) {
        const float zr = z[2 * i] * scale, zi = z[2 * i + 1] * scale;
        out[2 * i] = zr * r.re[k] - zi * r.im[k]; out[2 * i + 1] = zr * r.im[k] + zi * r.re[k];
    }
}
cf32 sumC_sse(const float* z, int K) {
    __m128 a0 = _mm_setzero_ps(), a1 = _mm_setzero_ps();
    int i = 0;
    for (; i + 4 <= K; i += 4) { a0 = _mm_add_ps(a0, _mm_loadu_ps(z + 2 * i)); a1 = _mm_add_ps(a1, _mm_loadu_ps(z + 2 * i + 4)); }
    float l[4]; _mm_storeu_ps(l, _mm_add_ps(a0, a1));
    float re = l[0] + l[2], im = l[1] + l[3];
    for (; i < K; ++i) { re += z[2 * i]; im += z[2 * i + 1]; }
    return cf32(re, im);
}
void power_sse(const float* z, int n, float* p) {
    int i = 0;
    for (; i + 4 <= n; i += 4) { __m128 re, im; load2(z + 2 * i, re, im); _mm_storeu_ps(p + i, _mm_add_ps(_mm_mul_ps(re, re), _mm_mul_ps(im, im))); }
    for (; i < n; ++i) p[i] = z[2 * i] * z[2 * i] + z[2 * i + 1] * z[2 * i + 1];
}
void llr_sse(const float* pu, const float* pl, int n, float cu, float cl, float bias, float* o) {
    const __m128 four = _mm_set1_ps(4.0f), vb = _mm_set1_ps(bias), vcu = _mm_set1_ps(cu), vcl = _mm_set1_ps(cl);
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        const __m128 xu = _mm_mul_ps(_mm_sqrt_ps(_mm_loadu_ps(pu + i)), vcu), xl = _mm_mul_ps(_mm_sqrt_ps(_mm_loadu_ps(pl + i)), vcl);
        const __m128 gu = _mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(xu, xu), four)), gl = _mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(xl, xl), four));
        _mm_storeu_ps(o + i, _mm_sub_ps(_mm_sub_ps(gu, gl), vb));
    }
    if (i < n) llr_scalar(pu + i, pl + i, n - i, cu, cl, bias, o + i);
}
float sumSqS16_sse(const int16_t* x, int n) {
    __m128 a0 = _mm_setzero_ps(), a1 = _mm_setzero_ps();
    int i = 0;
    for (; i + 8 <= n; i += 8) {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(x + i));
        const __m128 lo = _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(v, v), 16));
        const __m128 hi = _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpackhi_epi16(v, v), 16));
        a0 = _mm_add_ps(a0, _mm_mul_ps(lo, lo)); a1 = _mm_add_ps(a1, _mm_mul_ps(hi, hi));
    }
    float s = hsum(_mm_add_ps(a0, a1));
    for (; i < n; ++i) { const float u = x[i]; s += u * u; }
    return s;
}
float sumSqF_sse(const float* x, int n) {
    __m128 a0 = _mm_setzero_ps(), a1 = _mm_setzero_ps();
    int i = 0;
    for (; i + 8 <= n; i += 8) { const __m128 u = _mm_loadu_ps(x + i), v = _mm_loadu_ps(x + i + 4); a0 = _mm_add_ps(a0, _mm_mul_ps(u, u)); a1 = _mm_add_ps(a1, _mm_mul_ps(v, v)); }
    float s = hsum(_mm_add_ps(a0, a1));
    for (; i < n; ++i) s += x[i] * x[i];
    return s;
}
cf32 dotRC_sse(const float* t, const float* z, int K) {
    __m128 ar0 = _mm_setzero_ps(), ai0 = _mm_setzero_ps(), ar1 = _mm_setzero_ps(), ai1 = _mm_setzero_ps();
    int j = 0;
    for (; j + 8 <= K; j += 8) {
        __m128 zr, zi; load2(z + 2 * j, zr, zi);
        const __m128 t0 = _mm_loadu_ps(t + j);
        ar0 = _mm_add_ps(ar0, _mm_mul_ps(t0, zr)); ai0 = _mm_add_ps(ai0, _mm_mul_ps(t0, zi));
        load2(z + 2 * j + 8, zr, zi);
        const __m128 t1 = _mm_loadu_ps(t + j + 4);
        ar1 = _mm_add_ps(ar1, _mm_mul_ps(t1, zr)); ai1 = _mm_add_ps(ai1, _mm_mul_ps(t1, zi));
    }
    if (j + 4 <= K) {
        __m128 zr, zi; load2(z + 2 * j, zr, zi); const __m128 t0 = _mm_loadu_ps(t + j);
        ar0 = _mm_add_ps(ar0, _mm_mul_ps(t0, zr)); ai0 = _mm_add_ps(ai0, _mm_mul_ps(t0, zi)); j += 4;
    }
    float re = hsum(_mm_add_ps(ar0, ar1)), im = hsum(_mm_add_ps(ai0, ai1));
    for (; j < K; ++j) { re += t[j] * z[2 * j]; im += t[j] * z[2 * j + 1]; }
    return cf32(re, im);
}
#endif

// ═════════════════════════════════════ the front end ═════════════════════════════════════════════════════════════
static double finite(double v, double dflt) { return std::isfinite(v) ? v : dflt; }

Front::Front(double fs, double centre, double shift, double baud)
    : fs_(fs > 0 && std::isfinite(fs) ? fs : 48000.0), centre_(finite(centre, 1000.0)), shift_(finite(shift, 170.0)), baud_(finite(baud, 45.45)) {
    if (shift_ < 10) shift_ = 10;
    if (baud_ < 1) baud_ = 1;
    if (baud_ > fs_ / 4) baud_ = fs_ / 4;
    design_();
}

void Front::design_() {
    // ★ The final rate: at least 16 samples a bit (the bit clock interpolates between them) and room for both tones
    //   and their keying sidebands (shift + 6·baud, complex). Stage 1 dumps to twice that, stage 2 halves it.
    const double target = std::max(16.0 * baud_, shift_ + 6.0 * baud_);
    const double fc = shift_ / 2 + 1.5 * baud_;
    // ★★ THE MIRROR IMAGE. Real input mixed down leaves each tone's image at −(2·centre + its offset). The dump must
    //   not fold that image onto the band we keep (at a low input rate it can land right on a tone: the RTTY skimmer's
    //   3 kHz channels centred on 750 Hz put it at the dump's Nyquist frequency) unless the dump has already taken it
    //   down 40 dB — so D1 shrinks until neither holds.
    D1_ = std::max(1, (int)std::floor(fs_ / (2.0 * target)));
    for (; D1_ > 1; --D1_) {
        const double r1 = fs_ / D1_;
        bool bad = false;
        for (int sg = -1; sg <= 1; sg += 2) {
            const double fi = -(2 * centre_ + sg * shift_ / 2);
            const double a = std::fabs(std::sin(M_PI * fi * D1_ / fs_) / (D1_ * std::sin(M_PI * fi / fs_)));
            double w = std::fmod(fi, r1); if (w > r1 / 2) w -= r1; if (w < -r1 / 2) w += r1;
            if (a > 0.01 && std::fabs(w) < fc + baud_) bad = true;
        }
        if (!bad) break;
    }
    D2_ = D1_ > 1 ? 2 : std::max(1, (int)std::floor(fs_ / target));
    f1_ = fs_ / D1_; fo_ = f1_ / D2_;
    // Stage 2: Hann-windowed sinc; pass to fc (the tones and a baud and a half either side), stop by fo − fc (what is
    // left there folds outside ±fc). With no decimation at all (fast ASCII at 12 kS/s) nothing folds the mirror image
    // away from the tones and the bit-long sums leak it at ~−20 dB: then the stopband starts before the image's nearest
    // edge. Otherwise short: its impulse response adds to every bit's smearing.
    double stop = fo_ - fc; if (stop < 1.5 * fc) stop = 1.5 * fc;
    const double img = 2 * centre_ - shift_ / 2 - 1.5 * baud_;
    if (D1_ == 1 && D2_ == 1 && img > 1.2 * fc && img < stop) stop = img;
    int L = (int)std::ceil(3.3 * f1_ / (stop - fc)); L |= 1; L = std::max(3, std::min(255, L));
    L2_ = L;
    taps_.assign((size_t)L, 0.0f);
    const double cut = 0.5 * (fc + stop) / f1_;
    double sum = 0;
    std::vector<double> t((size_t)L);
    for (int k = 0; k < L; ++k) {
        const double m = k - (L - 1) / 2.0;
        const double s = m == 0 ? 2 * cut : std::sin(2 * M_PI * cut * m) / (M_PI * m);
        const double w = 0.5 - 0.5 * std::cos(2 * M_PI * (k + 1) / (L + 1));
        t[(size_t)k] = s * w; sum += s * w;
    }
    for (int k = 0; k < L; ++k) taps_[(size_t)k] = (float)(t[(size_t)k] / sum / D1_);
    hist_.assign((size_t)(4 * L), 0.0f); hpos_ = 0; d2_ = 0;
    K_ = std::max(2, (int)std::lround(fo_ / baud_));
    wt_ = 2 * M_PI * (shift_ / 2) / fo_;
    wIn_ = 2 * M_PI * centre_ / fs_;
    setBank(bankSide_, bankStep_);
    ringN_ = 1; while (ringN_ < (size_t)(6 * K_ + 64)) ringN_ <<= 1;
    ring_.assign(2 * ringN_, 0.0f);
    cal_ = MeasCal();
}

void Front::setBank(int side, double stepHz) {
    bankSide_ = std::max(0, std::min(4, side)); bankStep_ = std::isfinite(stepHz) ? stepHz : 0;
    banks_.assign((size_t)(2 * bankSide_ + 1), Bank());
    for (Bank& B : banks_) { B.uH.assign((size_t)(2 * (K_ - 1)), 0.0f); B.lH = B.uH; }
    sel_ = (size_t)bankSide_;
    cal_ = MeasCal();
}

void Front::setCentre(double c) {
    if (!std::isfinite(c)) return;
    centre_ = c; wIn_ = 2 * M_PI * centre_ / fs_;
    cal_ = MeasCal();   // the mirror image moves with the centre
}

const Block& Front::process(const int16_t* x, int n) {
    blk_ = Block(); u_.clear(); l_.clear(); bbBlk_.clear();
    if (n <= 0) { finishBlock_(); return blk_; }
    mix_.resize((size_t)(2 * n));
    seedRot(rot_, phIn_, wIn_);
    mixS16(x, n, 1.0f, rot_, mix_.data());
    phIn_ = std::fmod(phIn_ + n * wIn_, 2 * M_PI);
    runStage2_(n);
    finishBlock_();
    return blk_;
}

const Block& Front::processC(const cf32* z, int n, float scale) {
    blk_ = Block(); u_.clear(); l_.clear(); bbBlk_.clear();
    if (n <= 0) { finishBlock_(); return blk_; }
    mix_.resize((size_t)(2 * n));
    seedRot(rot_, phIn_, wIn_);
    mixC(reinterpret_cast<const float*>(z), n, scale, rot_, mix_.data());
    phIn_ = std::fmod(phIn_ + n * wIn_, 2 * M_PI);
    runStage2_(n);
    finishBlock_();
    return blk_;
}

void Front::runStage2_(int n) {
    // Stage 1: the dump — whole runs of D1 summed with the vector sum, the partial one carried to the next call.
    int i = 0;
    while (i < n) {
        const int take = std::min(D1_ - accN_, n - i);
        acc_ += sumC(mix_.data() + 2 * i, take);
        accN_ += take; i += take;
        if (accN_ < D1_) break;
        // one stage-1 sample → the stage-2 ring (written twice, so the dot product reads it contiguously)
        float* h = hist_.data();
        h[2 * hpos_] = acc_.real(); h[2 * hpos_ + 1] = acc_.imag();
        h[2 * (hpos_ + L2_)] = acc_.real(); h[2 * (hpos_ + L2_) + 1] = acc_.imag();
        hpos_ = hpos_ + 1 == L2_ ? 0 : hpos_ + 1;
        acc_ = cf32(); accN_ = 0;
        if (++d2_ >= D2_) {
            d2_ = 0;
            // the oldest sample is at hpos_: taps are symmetric, so their order against it does not matter
            const cf32 y = dotRC(taps_.data(), h + 2 * hpos_, L2_);
            bbBlk_.push_back(y.real()); bbBlk_.push_back(y.imag());
        }
    }
}

void Front::finishBlock_() {
    const int m = (int)(bbBlk_.size() / 2);
    blk_.n = m;
    first_ = total_;
    if (m == 0) return;
    // the ring of baseband (absolute indices)
    for (int i = 0; i < m; ++i) {
        const size_t r = (size_t)((total_ + i) & (long long)(ringN_ - 1));
        ring_[2 * r] = bbBlk_[(size_t)(2 * i)]; ring_[2 * r + 1] = bbBlk_[(size_t)(2 * i + 1)];
    }
    // each tone to 0 Hz (rotators at the final rate), appended after the K−1 kept samples; then the matched filters,
    // the sum over one bit (K samples) ending at each new sample — for every pair of the bank
    const size_t keep = (size_t)(2 * (K_ - 1));
    const double blkA = 1.0 - std::exp(-m / (kBankTau * fo_));
    for (size_t k = 0; k < banks_.size(); ++k) {
        Bank& B = banks_[k];
        const double wo = 2 * M_PI * ((double)k - bankSide_) * bankStep_ / fo_;
        const double wu = wt_ + wo, wl = -wt_ + wo;
        B.uH.resize(keep + (size_t)(2 * m)); B.lH.resize(keep + (size_t)(2 * m));
        Rot4 ru, rl;
        seedRot(ru, B.phU, wu); mixC(bbBlk_.data(), m, 1.0f, ru, B.uH.data() + keep);
        seedRot(rl, B.phL, wl); mixC(bbBlk_.data(), m, 1.0f, rl, B.lH.data() + keep);
        B.phU = std::fmod(B.phU + m * wu, 2 * M_PI); B.phL = std::fmod(B.phL + m * wl, 2 * M_PI);
        B.u.resize((size_t)(2 * m)); B.l.resize((size_t)(2 * m)); B.pu.resize((size_t)m); B.pl.resize((size_t)m);
        for (int i = 0; i < m; ++i) {
            const cf32 a = sumC(B.uH.data() + 2 * i, K_), c = sumC(B.lH.data() + 2 * i, K_);
            B.u[(size_t)(2 * i)] = a.real(); B.u[(size_t)(2 * i + 1)] = a.imag();
            B.l[(size_t)(2 * i)] = c.real(); B.l[(size_t)(2 * i + 1)] = c.imag();
        }
        power(B.u.data(), m, B.pu.data()); power(B.l.data(), m, B.pl.data());
        std::memmove(B.uH.data(), B.uH.data() + 2 * m, keep * sizeof(float));
        std::memmove(B.lH.data(), B.lH.data() + 2 * m, keep * sizeof(float));
        B.uH.resize(keep); B.lH.resize(keep);
        if (banks_.size() > 1) {
            // the pair's share of the signal: how far apart its two tones' energies are (noise adds to both alike),
            // averaged over a few seconds
            float e = 0;
            for (int i = 0; i < m; ++i) e += std::fabs(B.pu[(size_t)i] - B.pl[(size_t)i]);
            B.score += blkA * (e / m - B.score);
        }
    }
    if (banks_.size() > 1) {
        size_t best = sel_;
        for (size_t k = 0; k < banks_.size(); ++k) if (banks_[k].score > banks_[best].score) best = k;
        if (best != sel_ && banks_[best].score > kBankSwitch * banks_[sel_].score) { sel_ = best; cal_ = MeasCal(); }
    }
    const Bank& S = banks_[sel_];
    u_.assign(S.u.begin(), S.u.end()); l_.assign(S.l.begin(), S.l.end());
    pu_.assign(S.pu.begin(), S.pu.end()); pl_.assign(S.pl.begin(), S.pl.end());
    total_ += m;
    blk_.u = u_.data(); blk_.l = l_.data(); blk_.pu = pu_.data(); blk_.pl = pl_.data(); blk_.bb = bbBlk_.data();
}

// ── measurement calibration ────────────────────────────────────────────────────────────────────────────────────────
const Front::MeasCal& Front::measCal(int Km, bool complexIn) {
    if (cal_.built && cal_.Km == Km && cal_.cplx == complexIn) return cal_;
    MeasCal c; c.Km = Km; c.built = true; c.cplx = complexIn;
    const int Dt = D1_ * D2_;
    // the whole chain's impulse response at the input rate (the dump ⊗ the stage-2 taps), and its autocorrelation at
    // lags that are whole final-rate samples: the baseband noise covariance R[m] (σ² = 1)
    std::vector<double> h((size_t)(D1_ * L2_), 0.0);
    for (int l = 0; l < L2_; ++l) for (int i = 0; i < D1_; ++i) h[(size_t)(l * D1_ + i)] = taps_[(size_t)l];
    std::vector<double> R((size_t)Km, 0.0);
    for (int m = 0; m < Km; ++m) {
        double s = 0; const size_t lag = (size_t)m * (size_t)Dt;
        for (size_t j = lag; j < h.size(); ++j) s += h[j] * h[j - lag];
        R[(size_t)m] = s;
    }
    auto Rm = [&](int a, int b) { const int d = std::abs(a - b); return d < Km ? R[(size_t)d] : 0.0; };
    for (int t = 0; t < 2; ++t) {
        const double dHz = (t == 0 ? 1 : -1) * shift_ / 2 + bankOffsetHz();
        // |H| at the tone's offset
        std::complex<double> H = 0;
        for (size_t j = 0; j < h.size(); ++j) H += h[j] * std::polar(1.0, -2 * M_PI * dHz * (double)j / fs_);
        c.H[t] = std::abs(H);
        // the columns: the tone, and (real input) its mirror image at −(2·centre + d), both at the final rate
        const int nc = complexIn ? 1 : 2;
        const double w0 = 2 * M_PI * dHz / fo_, w1 = 2 * M_PI * (-(2 * centre_ + dHz)) / fo_;
        std::vector<std::complex<double>> M((size_t)(Km * nc));
        for (int k = 0; k < Km; ++k) {
            M[(size_t)(k * nc)] = std::polar(1.0, w0 * k);
            if (nc == 2) M[(size_t)(k * nc + 1)] = std::polar(1.0, w1 * k);
        }
        // G = MᴴM (nc×nc), its inverse, P = G⁻¹Mᴴ (nc×Km)
        std::complex<double> G[2][2] = {};
        for (int a = 0; a < nc; ++a) for (int b = 0; b < nc; ++b)
            for (int k = 0; k < Km; ++k) G[a][b] += std::conj(M[(size_t)(k * nc + a)]) * M[(size_t)(k * nc + b)];
        std::complex<double> Gi[2][2] = {};
        bool ok = true;
        if (nc == 1) { if (std::abs(G[0][0]) < 1e-9) ok = false; else Gi[0][0] = 1.0 / G[0][0]; }
        else {
            const std::complex<double> det = G[0][0] * G[1][1] - G[0][1] * G[1][0];
            // ★ the mirror image aliased onto the tone itself (a centre where 2c + 2d is a multiple of the rate): the
            //   two columns are the same and the fit cannot tell them apart — no measurement rather than a wrong one
            if (std::abs(det) < 0.05 * std::abs(G[0][0]) * std::abs(G[1][1])) ok = false;
            else { Gi[0][0] = G[1][1] / det; Gi[1][1] = G[0][0] / det; Gi[0][1] = -G[0][1] / det; Gi[1][0] = -G[1][0] / det; }
        }
        if (!ok) { c.ncol[t] = 0; continue; }
        std::vector<std::complex<double>> P((size_t)(nc * Km));
        for (int a = 0; a < nc; ++a) for (int k = 0; k < Km; ++k) {
            std::complex<double> s = 0;
            for (int b = 0; b < nc; ++b) s += Gi[a][b] * std::conj(M[(size_t)(k * nc + b)]);
            P[(size_t)(a * Km + k)] = s;
        }
        // Ga = (P R Pᴴ)₀₀ ; Gr = tr(R) − tr(M P R) (the residual's expected energy, R being the noise covariance)
        std::complex<double> ga = 0;
        for (int k1 = 0; k1 < Km; ++k1) for (int k2 = 0; k2 < Km; ++k2) ga += P[(size_t)k1] * Rm(k1, k2) * std::conj(P[(size_t)k2]);
        std::complex<double> trMPR = 0;
        for (int k = 0; k < Km; ++k) for (int j = 0; j < Km; ++j) {
            std::complex<double> mp = 0;   // (M P)[k][j]
            for (int a = 0; a < nc; ++a) mp += M[(size_t)(k * nc + a)] * P[(size_t)(a * Km + j)];
            trMPR += mp * Rm(j, k);
        }
        c.Ga[t] = ga.real(); c.Gr[t] = Km * R[0] - trMPR.real();
        c.ncol[t] = nc;
        c.pinv[t].resize((size_t)(nc * Km));
        for (size_t q = 0; q < P.size(); ++q) c.pinv[t][q] = cf32((float)P[q].real(), (float)P[q].imag());
        for (int a = 0; a < nc; ++a) {
            c.col[t][a].resize((size_t)Km);
            for (int k = 0; k < Km; ++k) c.col[t][a][(size_t)k] = cf32((float)M[(size_t)(k * nc + a)].real(), (float)M[(size_t)(k * nc + a)].imag());
        }
    }
    c.ok = c.ncol[0] > 0 && c.ncol[1] > 0 && c.Gr[0] > 0 && c.Gr[1] > 0;
    cal_ = c;
    return cal_;
}

bool Front::measure(int t, long long start, double& a2, double& res) const {
    const MeasCal& c = cal_;
    if (!c.ok || c.Km <= 0) return false;
    const int Km = c.Km, nc = c.ncol[t];
    if (start < total_ - (long long)ringN_ + 2 || start + Km > total_) return false;
    // the window, the fit (coefficients = P·w), the residual (w − M·a)
    cf32 a[2] = {};
    for (int k = 0; k < Km; ++k) { const cf32 w = bbAt(start + k); for (int q = 0; q < nc; ++q) a[q] += c.pinv[t][(size_t)(q * Km + k)] * w; }
    double r = 0;
    for (int k = 0; k < Km; ++k) {
        cf32 w = bbAt(start + k);
        for (int q = 0; q < nc; ++q) w -= c.col[t][q][(size_t)k] * a[q];
        r += std::norm(w);
    }
    a2 = std::norm(a[0]); res = r;
    return true;
}

// ── Atc ────────────────────────────────────────────────────────────────────────────────────────────────────────────
void Atc::update(float pu, float pl, bool upper) {
    // the OFF tone's energy is noise; the ON tone's is a² + noise
    const float on = upper ? pu : pl, off = upper ? pl : pu;
    if (n_ == 0) { s2_ = std::max(off, 1e-12f); au2_ = al2_ = std::max(on - s2_, 0.0f); }
    s2_ += aN_ * (off - s2_);
    if (s2_ < 1e-12f) s2_ = 1e-12f;
    float& a2 = upper ? au2_ : al2_;
    a2 += aA_ * (std::max(on - s2_, 0.0f) - a2);
    ++n_;
}
void Atc::coeffs(float& cu, float& cl, float& bias) const {
    const float s2 = std::max(s2_, 1e-12f);
    const float au = std::sqrt(std::max(au2_, 0.0f)), al = std::sqrt(std::max(al2_, 0.0f));
    cu = 2 * au / s2; cl = 2 * al / s2; bias = (au2_ - al2_) / s2;
}

bool parseFraming(const std::string& f, int& bits, char& parity, double& stop) {
    if (f.size() < 3 || f[0] < '5' || f[0] > '8') return false;
    const char p = (char)std::toupper((unsigned char)f[1]);
    if (p != 'N' && p != 'E' && p != 'O' && p != 'M' && p != 'S') return false;
    char* e = nullptr;
    const double s = std::strtod(f.c_str() + 2, &e);
    if (e == f.c_str() + 2 || !(s >= 1.0 && s <= 2.5)) return false;
    bits = f[0] - '0'; parity = p; stop = s;
    return true;
}

} // namespace fsk
} // namespace vibe
