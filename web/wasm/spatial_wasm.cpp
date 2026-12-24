// spatial_wasm.cpp — ★★★★ 12-24 THE SPATIAL ENHANCER in the browser (Stuart: "lock in this absolutely stunning spatial audio and get
// it in the web client"). A line-for-line port of the Mac app's VibeUpmix51 (flat, 5.1.2, servo, one-sided fix, 2-ERB bands)
// and VibeRoom (Steer's Generic room: 7 virtual speakers through baked KU100 room filters, LR4 80 Hz to a mono sub, the FDN
// tail, the tone calibration, the soft clip) — ios/VibeSDR/VibePowerModule.swift is the reference; change both or neither.
// The page runs it in the playout worklet (audio.ts VibeSink), so every path — Opus, DAB+ AAC, TEF — goes through one place.
//
// Built by scripts/build-spatial-wasm.sh (wasi-sdk, as VoiceNR), scalar pffft. -DSPATIAL_NATIVE_MAIN builds a Mac command
// line that renders a file, for the bench against the Swift (scripts/test-spatial-wasm.sh).
// ★ Differences from the Swift, all numerically neutral: pffft for vDSP (exact DFT scaling handled here), and the 511-tap
//   tone filter by FFT overlap-save instead of vDSP_conv (the same causal convolution; the filter is symmetric).
#include "vibedsp/third_party/pffft/pffft.h"
#include "spatial_room_data.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <algorithm>

#ifndef SPATIAL_NATIVE_MAIN
namespace std { inline namespace __2 {
[[noreturn]] void __libcpp_verbose_abort(const char*, ...) noexcept { __builtin_trap(); }
} }
void* operator new(size_t n) { void* p = std::malloc(n ? n : 1); if (!p) __builtin_trap(); return p; }
void* operator new[](size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }
#endif

namespace {
static float* falloc(size_t n) { float* p = (float*)pffft_aligned_malloc(n * sizeof(float)); std::memset(p, 0, n * sizeof(float)); return p; }
static inline float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }

/* ── VibeUpmix51(height: false, top2: true, flat: true) ─────────────────────────────────────────────────────── */
struct Upmix {
    static const int N = 2048, H = 512, B = N / 2 + 1, NC = 8;
    PFFFT_Setup* fft;
    float *win, *inL, *inR, *acc[8], *work, *tmp, *spec;
    float *lr, *li, *rr, *ri, *yr[8], *yi[8];
    float *pll, *prr, *plrR, *plrI, *qPL, *qPR, *qXR, *qXI, *sPL, *sPR, *sXR, *sXI, *bPL, *bPR, *bXR, *bXI;
    float *lp7, *hp1k, *lowC;
    float *m, *coh, *gc, *amb, *ng, *t1, *t2;
    double* psum;
    int sbLo[B], sbHi[B];
    int fill = 0; bool smoothStarted = false;
    // outs (top2, flat, untuned): src, gain, delay
    float gain[8]; int delay[8]; float* dly[8]; int dPos[8];
    float* fifo; int fcap, fr = 0, fw = 0, fn = 0;   // interleaved 8-channel frames
    Upmix() {
        fft = pffft_new_setup(N, PFFFT_REAL);
        win = falloc(N); inL = falloc(N); inR = falloc(N); work = falloc(N); tmp = falloc(N); spec = falloc(N);
        for (int c = 0; c < 8; c++) { acc[c] = falloc(N); yr[c] = falloc(B); yi[c] = falloc(B); }
        lr = falloc(B); li = falloc(B); rr = falloc(B); ri = falloc(B);
        float** sets[] = { &pll, &prr, &plrR, &plrI, &qPL, &qPR, &qXR, &qXI, &sPL, &sPR, &sXR, &sXI, &bPL, &bPR, &bXR, &bXI,
                           &lp7, &hp1k, &lowC, &m, &coh, &gc, &amb, &ng, &t1, &t2 };
        for (auto p : sets) *p = falloc(B);
        psum = (double*)std::calloc(B + 1, sizeof(double));
        for (int i = 0; i < N; i++) win[i] = sqrtf(0.5f - 0.5f * cosf(2 * (float)M_PI * (float)i / (float)N));
        const float binHz = 48000.0f / (float)N, bw = 2.0f;   // VibeUpmix51.bandERB
        for (int k = 0; k < B; k++) {
            float f = (float)k * 48000.0f / (float)N;
            lp7[k] = 1 / (1 + powf(f / 7000, 4));
            float x = (f / 1000) * (f / 1000); hp1k[k] = x / (1 + x);
            const float a0 = 80, a1 = 150;
            lowC[k] = f <= a0 ? 1 : f >= a1 ? 0 : 0.5f * (1 + cosf((float)M_PI * (f - a0) / (a1 - a0)));
            int half = (int)roundf(0.5f * bw * 24.7f * (4.37f * f / 1000 + 1) / binHz);
            sbLo[k] = std::max(0, k - half); sbHi[k] = std::min(B - 1, k + half);
        }
        const float c = sqrtf(2.0f);
        const float g[8] = { 1, 1, c, 0, 0.7f, 0.7f, 1, 1 }; const int d[8] = { 0, 0, 0, 0, 576, 576, 384, 384 };
        for (int j = 0; j < 8; j++) { gain[j] = g[j]; delay[j] = d[j]; dly[j] = falloc(std::max(1, d[j])); dPos[j] = 0; }
        fcap = 8192; fifo = falloc((size_t)fcap * NC);
        reset();
    }
    void reset() {
        std::memset(inL, 0, N * 4); std::memset(inR, 0, N * 4); fill = 0;
        for (int c = 0; c < 8; c++) std::memset(acc[c], 0, N * 4);
        fr = fw = 0; fn = H; std::memset(fifo, 0, (size_t)fcap * NC * 4); fw = H;   // out = H frames of silence
        smoothStarted = false;
        for (int j = 0; j < 8; j++) { std::memset(dly[j], 0, std::max(1, delay[j]) * 4); dPos[j] = 0; }
    }
    void forward(const float* x, float* re, float* im) {
        for (int i = 0; i < N; i++) tmp[i] = x[i] * win[i];
        pffft_transform_ordered(fft, tmp, spec, work, PFFFT_FORWARD);
        re[0] = spec[0]; im[0] = 0; re[N / 2] = spec[1]; im[N / 2] = 0;
        for (int k = 1; k < N / 2; k++) { re[k] = spec[2 * k]; im[k] = spec[2 * k + 1]; }
    }
    void inverse(const float* re, const float* im, int c) {
        spec[0] = re[0]; spec[1] = re[N / 2];
        for (int k = 1; k < N / 2; k++) { spec[2 * k] = re[k]; spec[2 * k + 1] = im[k]; }
        pffft_transform_ordered(fft, spec, tmp, work, PFFFT_BACKWARD);   // = N·x
        const float k = 1.0f / (float)N; float* a = acc[c];
        for (int i = 0; i < N; i++) a[i] += tmp[i] * (win[i] * k);
    }
    void bandAvg(const float* x, float* y) {
        for (int k = 0; k < B; k++) psum[k + 1] = psum[k] + (double)x[k];
        for (int k = 0; k < B; k++) { int lo = sbLo[k], hi = sbHi[k]; y[k] = (float)((psum[hi + 1] - psum[lo]) / (double)(hi - lo + 1)); }
    }
    void frame() {
        forward(inL, lr, li); forward(inR, rr, ri);
        if (smoothStarted) {
            const float a = 0.95f, b = 1 - a, fa = 0.6f, fb = 0.4f;
            for (int k = 0; k < B; k++) {
                float pl = lr[k] * lr[k] + li[k] * li[k], pr = rr[k] * rr[k] + ri[k] * ri[k];
                float xr = lr[k] * rr[k] + li[k] * ri[k], xi = li[k] * rr[k] - lr[k] * ri[k];
                pll[k] = pll[k] * a + pl * b; prr[k] = prr[k] * a + pr * b; plrR[k] = plrR[k] * a + xr * b; plrI[k] = plrI[k] * a + xi * b;
                qPL[k] = qPL[k] * fa + pl * fb; qPR[k] = qPR[k] * fa + pr * fb; qXR[k] = qXR[k] * fa + xr * fb; qXI[k] = qXI[k] * fa + xi * fb;
            }
        } else {
            for (int k = 0; k < B; k++) {
                float pl = lr[k] * lr[k] + li[k] * li[k], pr = rr[k] * rr[k] + ri[k] * ri[k];
                float xr = lr[k] * rr[k] + li[k] * ri[k], xi = li[k] * rr[k] - lr[k] * ri[k];
                pll[k] = qPL[k] = pl; prr[k] = qPR[k] = pr; plrR[k] = qXR[k] = xr; plrI[k] = qXI[k] = xi;
            }
        }
        smoothStarted = true;
        bandAvg(pll, sPL); bandAvg(prr, sPR); bandAvg(plrR, sXR); bandAvg(plrI, sXI);
        bandAvg(qPL, bPL); bandAvg(qPR, bPR); bandAvg(qXR, bXR); bandAvg(qXI, bXI);
        for (int k = 0; k < B; k++) {   // ★ the servo
            float pS = sPL[k] + sPR[k] + 1e-20f, pF = bPL[k] + bPR[k] + 1e-20f;
            float cS = sqrtf(sXR[k] * sXR[k] + sXI[k] * sXI[k]) / sqrtf(sPL[k] * sPR[k] + 1e-20f);
            float cF = sqrtf(bXR[k] * bXR[k] + bXI[k] * bXI[k]) / sqrtf(bPL[k] * bPR[k] + 1e-20f);
            float d = fabsf(cF - cS) + fabsf((bPL[k] - bPR[k]) / pF - (sPL[k] - sPR[k]) / pS);
            float g = std::min(1.0f, std::max(0.0f, (d - 0.1f) / 0.2f));
            if (g > 0) {
                sPL[k] += g * (bPL[k] - sPL[k]); sPR[k] += g * (bPR[k] - sPR[k]); sXR[k] += g * (bXR[k] - sXR[k]); sXI[k] += g * (bXI[k] - sXI[k]);
                pll[k] += g * (qPL[k] - pll[k]); prr[k] += g * (qPR[k] - prr[k]); plrR[k] += g * (qXR[k] - plrR[k]); plrI[k] += g * (qXI[k] - plrI[k]);
            }
        }
        for (int k = 0; k < B; k++) {
            const float eps = 1e-20f;
            float mm = sqrtf(sXR[k] * sXR[k] + sXI[k] * sXI[k]);
            float rt = sqrtf(sPL[k] * sPR[k] + eps);
            float ch = mm / rt;
            float sim = (2 * mm) / (sPL[k] + sPR[k] + eps);
            float s = clampf(sim * (1 / 0.7f) + (-0.3f / 0.7f), 0, 1); s = s * sqrtf(s);
            float g = std::max(s * ch, lowC[k]);
            float am = powf(clampf(ch * -1 + 1, 0, 1), 0.7f);
            { float a = sPL[k], b = sPR[k]; float r = std::min(a, b) / (std::max(a, b) + 1e-20f); am *= std::min(1.0f, r / 0.3f); }
            float t1r = (lr[k] + rr[k]) * 0.5f, t1i = (li[k] + ri[k]) * 0.5f;
            float cr = g * t1r, ci = g * t1i;
            float y0r = lr[k] - cr, y0i = li[k] - ci, y1r = rr[k] - cr, y1i = ri[k] - ci;
            float sh = am * lp7[k];
            float y4r = sh * lr[k], y4i = sh * li[k], y5r = sh * rr[k], y5i = sh * ri[k];
            float n = clampf(-(sXR[k] / rt), 0, 1);
            float sr = (lr[k] - rr[k]) * 0.5f * n, si = (li[k] - ri[k]) * 0.5f * n;
            y0r -= sr; y0i -= si; y1r += sr; y1i += si; y4r += sr; y4i += si; y5r += sr; y5i += si;
            float sh2 = sqrtf(am) * hp1k[k];
            yr[6][k] = sh2 * lr[k]; yi[6][k] = sh2 * li[k]; yr[7][k] = sh2 * rr[k]; yi[7][k] = sh2 * ri[k];
            float u = am * lp7[k]; u = u * u * 0.49f; u += hp1k[k] * hp1k[k] * am;
            float fg = sqrtf(clampf(u * -1 + 1, 0.25f, 1));
            yr[0][k] = y0r * fg; yi[0][k] = y0i * fg; yr[1][k] = y1r * fg; yi[1][k] = y1i * fg;
            yr[2][k] = cr; yi[2][k] = ci; yr[4][k] = y4r; yi[4][k] = y4i; yr[5][k] = y5r; yi[5][k] = y5i;
        }
        for (int c = 0; c < 8; c++) if (c != 3) inverse(yr[c], yi[c], c);   // (the LFE's gain is 0 when flat)
        for (int i = 0; i < H; i++) {
            float* o = fifo + (size_t)((fw + i) % fcap) * NC;
            for (int j = 0; j < 8; j++) {
                float v = j == 3 ? 0.0f : acc[j][i] * gain[j];
                if (delay[j] > 0) { float* dd = dly[j]; int& p = dPos[j]; float x = dd[p]; dd[p] = v; if (++p == delay[j]) p = 0; v = x; }
                if (v > 0.9f || v < -0.9f) { float av = fabsf(v); v = (v < 0 ? -1.0f : 1.0f) * (0.9f + 0.1f * tanhf((av - 0.9f) / 0.1f)); }
                o[j] = v;
            }
        }
        fw = (fw + H) % fcap; fn += H;
        for (int c = 0; c < 8; c++) { std::memmove(acc[c], acc[c] + H, (N - H) * 4); std::memset(acc[c] + (N - H), 0, H * 4); }
    }
    /** frames of stereo in → the same number of 8-channel frames into dst */
    void process(const float* l, const float* r, int frames, float* dst) {
        for (int i = 0; i < frames; i++) {
            inL[N - H + fill] = l[i]; inR[N - H + fill] = r[i]; fill++;
            if (fill == H) {
                frame();
                std::memmove(inL, inL + H, (N - H) * 4); std::memmove(inR, inR + H, (N - H) * 4);
                fill = 0;
            }
        }
        for (int i = 0; i < frames; i++) {
            if (fn > 0) { std::memcpy(dst + i * NC, fifo + (size_t)fr * NC, NC * 4); fr = (fr + 1) % fcap; fn--; }
            else std::memset(dst + i * NC, 0, NC * 4);
        }
    }
};

/* ── VibeRoom ─────────────────────────────────────────────────────────────────────────────────────────────── */
struct Room {
    static const int B = 512, N = 1024, P = 4, S = 7, NF = 2048;
    static constexpr int upch[7] = { 0, 1, 2, 4, 5, 6, 7 };
    static constexpr float subW[7] = { 0.5496540069580078f, 0.5496540069580078f, 0.47872859239578247f, 0.46783140301704407f, 0.4624761641025543f, 0.6026836037635803f, 0.6026836037635803f };
    static const int subDelay = 101;
    static constexpr float tailGain = 0.02329772338271141f;
    static constexpr float tailIn[7] = { 1.1481536626815796f, 1.1481536626815796f, 1.0f, 0.9772372245788574f, 0.9660508632659912f, 1.258925437927246f, 1.258925437927246f };
    static constexpr int fdnLen[8] = { 1150, 1480, 1699, 1993, 2230, 2531, 2823, 3125 };
    static constexpr float fdnG[8] = { 0.19622096419334412f, 0.12296854704618454f, 0.09017957001924515f, 0.05946987122297287f, 0.04251488298177719f, 0.027760351076722145f, 0.01835877262055874f, 0.011970505118370056f };
    static const int preLen = 1180;
    static constexpr float sL[8] = { 1, -1, 1, -1, 1, -1, 1, -1 }, sR[8] = { 1, 1, -1, -1, 1, 1, -1, -1 };
    static const int latency = 2048 + 512 + 255;

    Upmix up;
    PFFFT_Setup* fft;
    float *H, *fdl, *hist, *work, *tmp, *accz, *hpBlk, *exBlk, *outQ, *toneH, *toneHist, *up8;
    int up8cap = 0, slot = 0, fill = 0, outPos = 0;
    double xz[S * 16]; double hpC[5], lpC[5];
    float subRing[4096]; int subPos = 0;
    float hp1a = 0, hp1b = 0, hp2a = 0, hp2b = 0;
    float pre[4096]; int prePos = 0;
    float* fdn; float fdnLP[8]; int fdnPos = 0;
    float centreSpread = 0, csNow = 0;

    static void lr4c(bool high, double* c) {
        double w = tan(M_PI * 80.0 / 48000), k2 = w * w, q = sqrt(2.0), a0 = 1 + q * w + k2;
        double b0 = high ? 1 / a0 : k2 / a0, b1 = high ? -2 / a0 : 2 * k2 / a0;
        c[0] = b0; c[1] = b1; c[2] = b0; c[3] = 2 * (k2 - 1) / a0; c[4] = (1 - q * w + k2) / a0;
    }
    inline double bq(const double* c, double x, int o) {
        double y = c[0] * x + c[1] * xz[o] + c[2] * xz[o + 1] - c[3] * xz[o + 2] - c[4] * xz[o + 3];
        xz[o + 1] = xz[o]; xz[o] = x; xz[o + 3] = xz[o + 2]; xz[o + 2] = y; return y;
    }
    Room() {
        fft = pffft_new_setup(N, PFFFT_REAL);
        H = falloc((size_t)S * 2 * P * N); fdl = falloc((size_t)S * P * N); hist = falloc((size_t)S * N);
        work = falloc(N); tmp = falloc(N); accz = falloc(N); hpBlk = falloc((size_t)S * B); exBlk = falloc(2 * B);
        outQ = falloc(2 * B); toneH = falloc(N); toneHist = falloc(2 * N); fdn = falloc(8 * 8192);
        const float* fir = (const float*)kRoomFir; const float* tone = (const float*)kRoomTone;
        const float sc = 1.0f / (float)N;   // pffft: forward = DFT, backward = N·x
        for (int c = 0; c < S; c++) for (int e = 0; e < 2; e++) for (int p = 0; p < P; p++) {
            for (int i = 0; i < N; i++) tmp[i] = i < B ? fir[(c * 2 + e) * NF + p * B + i] * sc : 0;
            pffft_transform(fft, tmp, H + (size_t)((c * 2 + e) * P + p) * N, work, PFFFT_FORWARD);
        }
        // the tone filter, as a causal convolution: vDSP_conv correlates, so the taps reversed (symmetric: the same)
        for (int i = 0; i < N; i++) tmp[i] = i < 511 ? tone[510 - i] * sc : 0;
        pffft_transform(fft, tmp, toneH, work, PFFFT_FORWARD);
        lr4c(true, hpC); lr4c(false, lpC);
        reset();
    }
    void reset() {
        up.reset(); slot = 0; fill = 0; outPos = 0; subPos = 0; prePos = 0; fdnPos = 0; hp1a = hp1b = hp2a = hp2b = 0;
        std::memset(hist, 0, (size_t)S * N * 4); std::memset(fdl, 0, (size_t)S * P * N * 4);
        std::memset(xz, 0, sizeof xz); std::memset(subRing, 0, sizeof subRing); std::memset(pre, 0, sizeof pre);
        std::memset(fdn, 0, 8 * 8192 * 4); std::memset(fdnLP, 0, sizeof fdnLP);
        std::memset(outQ, 0, 2 * B * 4); std::memset(toneHist, 0, 2 * N * 4);
        csNow = centreSpread;
    }
    void block() {
        slot = (slot + P - 1) % P;
        for (int c = 0; c < S; c++) {
            float* h = hist + (size_t)c * N;
            std::memmove(h, h + B, B * 4); std::memcpy(h + B, hpBlk + (size_t)c * B, B * 4);
            pffft_transform(fft, h, fdl + (size_t)(c * P + slot) * N, work, PFFFT_FORWARD);
        }
        for (int e = 0; e < 2; e++) {
            std::memset(accz, 0, N * 4);
            for (int c = 0; c < S; c++) for (int p = 0; p < P; p++)
                pffft_zconvolve_accumulate(fft, fdl + (size_t)(c * P + (slot + p) % P) * N, H + (size_t)((c * 2 + e) * P + p) * N, accz, 1.0f);
            pffft_transform(fft, accz, tmp, work, PFFFT_BACKWARD);
            // + the sub and the tail, then the tone calibration (overlap-save over [previous block | this block])
            float* th = toneHist + (size_t)e * N;
            std::memmove(th, th + B, B * 4);
            for (int i = 0; i < B; i++) th[B + i] = tmp[B + i] + exBlk[e * B + i];
            pffft_transform(fft, th, accz, work, PFFFT_FORWARD);
            std::memset(tmp, 0, N * 4);
            pffft_zconvolve_accumulate(fft, accz, toneH, tmp, 1.0f);
            pffft_transform(fft, tmp, accz, work, PFFFT_BACKWARD);
            for (int i = 0; i < B; i++) outQ[i * 2 + e] = accz[B + i];   // outGain 1 (0 dB)
        }
    }
    static inline float soft(float v) {
        const float k = 0.891251f, r = 0.108749f; float a = fabsf(v); if (a <= k) return v;
        return (v < 0 ? -1.0f : 1.0f) * (k + r * tanhf((a - k) / r));
    }
    void process(float* l, float* r, int frames) {   // in place
        if (up8cap < frames) { if (up8) pffft_aligned_free(up8); up8 = falloc((size_t)frames * 8); up8cap = frames; }
        up.process(l, r, frames, up8);
        const float a = 0.9806f;
        for (int i = 0; i < frames; i++) {
            if (outPos == B) { block(); outPos = 0; fill = 0; }
            csNow += (centreSpread - csNow) * 0.0001f;
            float th = csNow * (float)M_PI / 2, cg = cosf(th), sg = sinf(th) * 0.70710678f, cc = up8[i * 8 + 2];
            l[i] = soft(outQ[outPos * 2]); r[i] = soft(outQ[outPos * 2 + 1]); outPos++;
            float sub = 0, tx = 0;
            for (int c = 0; c < S; c++) {
                float raw = up8[i * 8 + upch[c]];
                double x = (double)(c == 2 ? raw * cg : (c < 2 ? raw + cc * sg : raw)); int o = c * 16;
                float h = (float)bq(hpC, bq(hpC, x, o), o + 4), lo = (float)bq(lpC, bq(lpC, x, o + 8), o + 12);
                hpBlk[c * B + fill] = h; sub += lo * subW[c]; tx += h * tailIn[c];
            }
            subRing[subPos] = sub; float sv = subRing[(subPos - subDelay + 4096) % 4096]; subPos = (subPos + 1) % 4096;
            float y1 = a * (hp1b + tx - hp1a); hp1a = tx; hp1b = y1; float y2 = a * (hp2b + y1 - hp2a); hp2a = y1; hp2b = y2;
            pre[prePos] = y2; float xin = pre[(prePos - preLen + 4096) % 4096]; prePos = (prePos + 1) % 4096;
            float o8[8], sum = 0, tl = 0, tr = 0;
            for (int j = 0; j < 8; j++) { o8[j] = fdn[j * 8192 + (fdnPos - fdnLen[j] + 8192) % 8192]; sum += o8[j]; }
            for (int j = 0; j < 8; j++) {
                float fb = (o8[j] - 0.25f * sum) * fdnG[j]; fdnLP[j] += 0.55f * (fb - fdnLP[j]); fdn[j * 8192 + fdnPos] = fdnLP[j] + xin;
                tl += o8[j] * sL[j]; tr += o8[j] * sR[j];
            }
            fdnPos = (fdnPos + 1) % 8192;
            exBlk[fill] = sv + tl * tailGain; exBlk[B + fill] = sv + tr * tailGain;
            fill++;
        }
    }
};
constexpr int Room::upch[7]; constexpr float Room::subW[7]; constexpr float Room::tailIn[7]; constexpr int Room::fdnLen[8];
constexpr float Room::fdnG[8]; constexpr float Room::sL[8]; constexpr float Room::sR[8];

struct Engine { Room room; float* buf = nullptr; int cap = 0; };
}

extern "C" {
__attribute__((export_name("sp_create"))) Engine* sp_create() { return new Engine(); }
__attribute__((export_name("sp_latency"))) int sp_latency() { return Room::latency; }
/** n frames: L at [0, n), R at [n, 2n) — the page writes them, sp_process works in place. */
__attribute__((export_name("sp_buffer"))) float* sp_buffer(Engine* e, int n) {
    if (!e || n <= 0) return nullptr;
    if (n > e->cap) { if (e->buf) pffft_aligned_free(e->buf); e->buf = falloc((size_t)n * 2); e->cap = n; }
    return e->buf;
}
__attribute__((export_name("sp_process"))) void sp_process(Engine* e, int n) { if (e && e->buf && n <= e->cap) e->room.process(e->buf, e->buf + n, n); }
__attribute__((export_name("sp_reset"))) void sp_reset(Engine* e) { if (e) e->room.reset(); }
/** 0 = the centre speaker, 1 = none (parametric-stereo DAB+); eased over ~0.2 s. */
__attribute__((export_name("sp_centre"))) void sp_centre(Engine* e, float spread) { if (e) e->room.centreSpread = spread; }
}

#ifdef SPATIAL_NATIVE_MAIN
#include <cstdio>
#include <vector>
// spatial_native in.f32 (interleaved stereo 48 kHz) out.f32 [centreSpread] — 480-frame calls, as the bench; output aligned as roomcs's.
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); long nb = ftell(f); fseek(f, 0, SEEK_SET);
    std::vector<float> x(nb / 4); fread(x.data(), 4, x.size(), f); fclose(f);
    int n = (int)(x.size() / 2), pad = Room::latency + 4096, tot = n + pad;
    std::vector<float> l(tot, 0), r(tot, 0); for (int i = 0; i < n; i++) { l[i] = x[2 * i]; r[i] = x[2 * i + 1]; }
    Engine* e = sp_create(); if (argc > 3) sp_centre(e, (float)atof(argv[3])); sp_reset(e);
    for (int i = 0; i < tot; ) {
        int k = std::min(480, tot - i); float* b = sp_buffer(e, k);
        memcpy(b, &l[i], k * 4); memcpy(b + k, &r[i], k * 4); sp_process(e, k); memcpy(&l[i], b, k * 4); memcpy(&r[i], b + k, k * 4); i += k;
    }
    std::vector<float> o(n * 2); for (int j = 0; j < n; j++) { o[2 * j] = l[j + 2048 + 512]; o[2 * j + 1] = r[j + 2048 + 512]; }
    FILE* g = fopen(argv[2], "wb"); fwrite(o.data(), 4, o.size(), g); fclose(g); printf("ok %d\n", n); return 0;
}
#endif
