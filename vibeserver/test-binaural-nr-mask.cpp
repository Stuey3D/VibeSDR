// test-binaural-nr-mask — ★★ b102 Binaural AM + NR: MID NR (vibedsp/binaural_nr_mask.h). Silent; prints ok / FAIL.
//   1. inactive = pass-through: processInterleaved bit-identical, processMid = the NR's middle on both ears
//   2. perfect reconstruction: the "NR" passes the middle unchanged (delayed by its latency) → out = in, delayed
//   3. the side follows the NR's gain: the middle −12 dB steady → the side −12 dB
//   4. no twinkle reaches the side: the middle's gain flickering frame by frame (1 ↔ 0.1) → the side's level steady
//   5. a real VoiceNR (mono, on the middle) on independent hiss per ear + a centred tone: the tone kept, the side's hiss
//      lowered, and the side's level far steadier than the linked NR's
#include "binaural_nr_mask.h"
#include "voice_clean.h"
#include "third_party/pffft/pffft.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using namespace vibedsp;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
static double db(double x) { return 10.0 * std::log10(x + 1e-30); }
// level of a signal in 10.7 ms blocks (dB) → its std over blocks
static double levelStd(const std::vector<float>& x, size_t a, size_t b) {
    std::vector<double> v; for (size_t i = a; i + 512 <= b; i += 512) { double s = 0; for (size_t k = 0; k < 512; ++k) s += (double)x[i + k] * x[i + k]; v.push_back(db(s / 512)); }
    double m = 0; for (double d : v) m += d; m /= v.size(); double s2 = 0; for (double d : v) s2 += (d - m) * (d - m); return std::sqrt(s2 / v.size());
}
// ★ the twinkle swing: per-bin gain y/x (dB) over 1024-pt Hann frames, its std over time — median over 1–5 kHz bins
static double gainStd(const std::vector<float>& x, const std::vector<float>& y, size_t a, size_t b) {
    const int n = 1024, h = 512; PFFFT_Setup* st = pffft_new_setup(n, PFFFT_REAL);
    float* in = (float*)pffft_aligned_malloc(n * 4); float* X = (float*)pffft_aligned_malloc(n * 4); float* Y = (float*)pffft_aligned_malloc(n * 4);
    const int b0 = 1000 * n / 48000, b1 = 5000 * n / 48000; std::vector<std::vector<double>> g(b1 - b0);
    for (size_t i = a; i + n <= b; i += h) {
        for (int k = 0; k < n; ++k) in[k] = x[i + k] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * k / n));
        pffft_transform_ordered(st, in, X, nullptr, PFFFT_FORWARD);
        for (int k = 0; k < n; ++k) in[k] = y[i + k] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * k / n));
        pffft_transform_ordered(st, in, Y, nullptr, PFFFT_FORWARD);
        for (int q = b0; q < b1; ++q) g[q - b0].push_back(db((Y[2 * q] * Y[2 * q] + Y[2 * q + 1] * Y[2 * q + 1]) / (X[2 * q] * X[2 * q] + X[2 * q + 1] * X[2 * q + 1] + 1e-30)));
    }
    std::vector<double> sd;
    for (auto& v : g) { double m = 0; for (double d : v) m += d; m /= v.size(); double s2 = 0; for (double d : v) s2 += (d - m) * (d - m); sd.push_back(std::sqrt(s2 / v.size())); }
    std::sort(sd.begin(), sd.end()); pffft_aligned_free(in); pffft_aligned_free(X); pffft_aligned_free(Y); pffft_destroy_setup(st);
    return sd[sd.size() / 2];
}
static double pw(const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; ++i) s += (double)x[i] * x[i]; return s / (b - a); }

int main() {
    const int SR = 48000, D = 1024, N = SR * 6;
    std::mt19937 rng(7); std::normal_distribution<float> g(0.0f, 0.05f);
    std::vector<float> L(N), R(N);
    for (int i = 0; i < N; ++i) { const float prog = 0.2f * std::sin(2 * M_PI * 700.0 * i / SR); L[i] = prog + g(rng); R[i] = prog + g(rng); }
    std::printf("== 1. inactive\n");
    {
        BinauralNrMask mk(SR, D);
        std::vector<float> lr(2 * 1000), pre(2 * 1000); for (int i = 0; i < 1000; ++i) { pre[2 * i] = lr[2 * i] = L[i]; pre[2 * i + 1] = lr[2 * i + 1] = R[i]; }
        mk.processInterleaved(pre.data(), lr.data(), 1000);
        bool same = true; for (int i = 0; i < 2000; ++i) same &= lr[i] == pre[i];
        ok(same && mk.latency() == 0, "processInterleaved: bit-identical, no latency");
        std::vector<float> mid(1000, 0.3f), out(2000);
        mk.processMid(pre.data(), mid.data(), out.data(), 1000);
        bool m2 = true; for (int i = 0; i < 1000; ++i) m2 &= out[2 * i] == 0.3f && out[2 * i + 1] == 0.3f;
        ok(m2, "processMid: the middle on both ears");
    }
    // run processMid over the whole signal with a given "NR" (the middle, delayed by D, × gain(i))
    auto run = [&](BinauralNrMask& mk, auto gainAt, std::vector<float>& oL, std::vector<float>& oR) {
        mk.setActive(true);
        oL.assign(N, 0); oR.assign(N, 0);
        std::vector<float> pre, mid, out;
        for (int i0 = 0; i0 < N; i0 += 480) {
            const int n = std::min(480, N - i0); pre.resize(2 * n); mid.resize(n); out.resize(2 * n);
            for (int k = 0; k < n; ++k) {
                const int i = i0 + k; pre[2 * k] = L[i]; pre[2 * k + 1] = R[i];
                const int j = i - D; mid[k] = j >= 0 ? 0.5f * (L[j] + R[j]) * gainAt(j) : 0.0f;
            }
            mk.processMid(pre.data(), mid.data(), out.data(), n);
            for (int k = 0; k < n; ++k) { oL[i0 + k] = out[2 * k]; oR[i0 + k] = out[2 * k + 1]; }
        }
    };
    std::printf("== 2. perfect reconstruction\n");
    {
        BinauralNrMask mk(SR, D); std::vector<float> oL, oR;
        run(mk, [](int) { return 1.0f; }, oL, oR);
        const int lat = D + mk.latency(); double e = 0;
        for (int i = SR; i < N; ++i) e = std::max(e, (double)std::fabs(oL[i] - L[i - lat]) + std::fabs(oR[i] - R[i - lat]));
        std::printf("   latency %d (mask %d), max |err| %.2g\n", lat, mk.latency(), e);
        ok(mk.latency() == 512 && e < 1e-4, "out = in, delayed by the NR's frame + 512");
    }
    std::printf("== 3. the side follows the NR's gain\n");
    {
        BinauralNrMask mk(SR, D); std::vector<float> oL, oR;
        run(mk, [](int) { return 0.25f; }, oL, oR);
        const int lat = D + mk.latency();
        std::vector<float> si(N), so(N); for (int i = 0; i < N; ++i) { si[i] = 0.5f * (L[i] - R[i]); so[i] = 0.5f * (oL[i] - oR[i]); }
        const double r = db(pw(so, 2 * SR, N) / pw(si, 2 * SR - lat, N - lat));
        std::printf("   side %.2f dB (middle −12.04)\n", r);
        ok(std::fabs(r + 12.04) < 0.5, "side −12 dB within 0.5");
    }
    std::printf("== 4. no twinkle reaches the side\n");
    {
        BinauralNrMask mk(SR, D); std::vector<float> oL, oR;
        run(mk, [](int j) { return ((j / 2048) & 1) ? 1.0f : 0.1f; }, oL, oR);
        std::vector<float> so(N), mo(N); for (int i = 0; i < N; ++i) { so[i] = 0.5f * (oL[i] - oR[i]); mo[i] = 0.5f * (oL[i] + oR[i]); }
        const double ss = levelStd(so, 2 * SR, N), ms = levelStd(mo, 2 * SR, N);
        std::printf("   level std: middle %.2f dB, side %.2f dB\n", ms, ss);
        ok(ss < 1.0 && ms > 5.0, "the middle flickers (as the NR left it), the side is steady");
    }
    std::printf("== 5. a real VoiceNR on the middle vs linked\n");
    {
        // MID
        VoiceNR nr(SR); nr.setStrength(75.0f / 80.0f); BinauralNrMask mk(SR, nr.latency()); mk.setActive(true);
        std::vector<float> oL(N), oR(N), pre, mid, out;
        VoiceNR ln(SR); ln.setStrength(75.0f / 80.0f); std::vector<float> lL(N), lR(N), lr;
        for (int i0 = 0; i0 < N; i0 += 480) {
            const int n = std::min(480, N - i0); pre.resize(2 * n); mid.resize(n); out.resize(2 * n);
            for (int k = 0; k < n; ++k) { pre[2 * k] = L[i0 + k]; pre[2 * k + 1] = R[i0 + k]; mid[k] = 0.5f * (L[i0 + k] + R[i0 + k]); }
            lr = pre;
            nr.process(mid.data(), n); mk.processMid(pre.data(), mid.data(), out.data(), n);
            ln.processLinkedInterleaved(lr.data(), n);
            for (int k = 0; k < n; ++k) { oL[i0 + k] = out[2 * k]; oR[i0 + k] = out[2 * k + 1]; lL[i0 + k] = lr[2 * k]; lR[i0 + k] = lr[2 * k + 1]; }
        }
        std::vector<float> so(N), sl(N), si(N), mo(N), mi(N);
        for (int i = 0; i < N; ++i) { so[i] = 0.5f * (oL[i] - oR[i]); sl[i] = 0.5f * (lL[i] - lR[i]); si[i] = 0.5f * (L[i] - R[i]); mo[i] = 0.5f * (oL[i] + oR[i]); mi[i] = 0.5f * (L[i] + R[i]); }
        const double sideCut = db(pw(so, 3 * SR, N) / pw(si, 3 * SR, N)), linkCut = db(pw(sl, 3 * SR, N) / pw(si, 3 * SR, N));
        const double tone = db(pw(mo, 3 * SR, N) / pw(mi, 3 * SR, N));
        // the side's per-bin gain against the input side, aligned (MID: the NR's frame + 512; linked: the NR's frame)
        std::vector<float> siM(si.begin(), si.end() - (D + 512)), soM(so.begin() + (D + 512), so.end());
        std::vector<float> siL(si.begin(), si.end() - D), slL(sl.begin() + D, sl.end());
        const double sMid = gainStd(siM, soM, 3 * SR, siM.size()), sLink = gainStd(siL, slL, 3 * SR, siL.size());
        std::printf("   side hiss: MID %.1f dB, linked %.1f dB | middle (tone + hiss) %.2f dB | side per-bin gain std: MID %.2f, linked %.2f dB\n",
                    sideCut, linkCut, tone, sMid, sLink);
        ok(sideCut < -3.0, "the side's hiss lowered");
        ok(tone > -1.0, "the centred tone kept (middle within 1 dB)");
        ok(sMid < 0.5 * sLink, "the side's per-bin gain at least twice as steady as the linked NR's (no twinkles)");
    }
    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
