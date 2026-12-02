// test-sstv-kernels.cpp — the SSTV receiver's vector inner loops (decoders/sstv_kernels.h, b101 SSTV v2) against their
// references, and one whole picture decoded for scripts/test-sstv-simd.sh to compare SIMD and scalar builds.
//
//   test-sstv-kernels              the checks (registered in scripts/run-tests.sh), and the time of each kernel
//   test-sstv-kernels --dump F     also decode a 6 dB Scottie S2 and a 20 dB PD-120 (tools/sstv_synth.h) and write the
//                                  events + pixels to F
//
// ★ The references are written plainly in double precision; the kernels are the NEON (armv7 + aarch64) or SSE2 bodies
//   on machines that have them, the scalar ones with -DVIBE_FORCE_SCALAR.
#include "decoders/sstv_kernels.h"
#include "decoders/sstv_rx.h"
#include "../tools/sstv_synth.h"

#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static double nowS() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static void kernels() {
    std::mt19937 rng(7); std::normal_distribution<float> g(0.0f, 1.0f);
    const int n = 4099;
    std::vector<float> z((size_t)(n + 8) * 2);
    for (auto& v : z) v = g(rng);
    // lagProduct, lags 1 and 4
    for (int L : {1, 4}) {
        std::vector<float> p((size_t)n * 2);
        const float e = sstvk::lagProduct(z.data(), p.data(), n, L);
        double err = 0, eref = 0;
        for (int i = 0; i < n; i++) {
            const std::complex<double> a(z[2 * i], z[2 * i + 1]), b(z[2 * (i + L)], z[2 * (i + L) + 1]);
            const std::complex<double> r = b * std::conj(a);
            err = std::max({err, std::fabs(r.real() - p[2 * i]), std::fabs(r.imag() - p[2 * i + 1])});
            eref += std::norm(b);
        }
        char w[160]; std::snprintf(w, sizeof w, "lagProduct (lag %d): max error %.2e, energy %.6f vs %.6f", L, err, e, eref);
        ok(err < 1e-5 && std::fabs(e - eref) < 1e-4 * eref, w);
    }
    // syncScore
    {
        std::vector<float> re(n), im(n), a(n), out(n);
        for (int i = 0; i < n; i++) { re[i] = g(rng); im[i] = g(rng); a[i] = std::fabs(g(rng)) * 2 + std::sqrt(re[i] * re[i] + im[i] * im[i]); }
        a[5] = 0; re[5] = im[5] = 0;
        const float k = 12000.0f / (2 * 3.14159265f * 4), mid = -350.0f, is = 1.0f / 150.0f;
        sstvk::syncScore(re.data(), im.data(), a.data(), out.data(), n, k, mid, is);
        double err = 0;
        for (int i = 0; i < n; i++) {
            const double f = std::atan2((double)im[i], (double)re[i]) * k;
            double c = (mid - f) * is; c = std::max(-1.0, std::min(1.0, c));
            const double aa = std::max(1e-20, (double)a[i]);
            const double r2 = std::min(1.0, (re[i] * (double)re[i] + im[i] * (double)im[i]) / (aa * aa));
            err = std::max(err, std::fabs(r2 * c - out[i]));
        }
        char w[120]; std::snprintf(w, sizeof w, "syncScore: max error %.2e (of ±1)", err);
        ok(err < 2e-4, w);
    }
    // pixelValues
    {
        std::vector<float> re(n), im(n), out(n);
        for (int i = 0; i < n; i++) { re[i] = g(rng); im[i] = g(rng); }
        const float k = 12000.0f / (2 * 3.14159265f), off = 1500.0f, gain = 255.0f / 800.0f;
        sstvk::pixelValues(re.data(), im.data(), out.data(), n, k, off, gain);
        double err = 0;
        for (int i = 0; i < n; i++) err = std::max(err, std::fabs((std::atan2((double)im[i], (double)re[i]) * k - off) * gain - out[i]));
        char w[120]; std::snprintf(w, sizeof w, "pixelValues: max error %.2e grey levels", err);
        ok(err < 0.01, w);
    }
    // toneBank: running DFT at 20 tones over 4099 samples
    {
        const int K = 20;
        std::vector<float> bre((size_t)(n + 1) * K), bim((size_t)(n + 1) * K);
        const float w0 = 0.73f, dw = 0.026f;
        sstvk::toneBank(z.data(), n, w0, dw, K, bre.data(), bim.data());
        double err = 0, mag = 0;
        for (int k = 0; k < K; k++) {
            std::complex<double> acc(0, 0);
            for (int m = 0; m < n; m++) {
                acc += std::complex<double>(z[2 * m], z[2 * m + 1]) * std::polar(1.0, -(w0 + (double)dw * k) * m);
                if ((m & 511) == 511 || m == n - 1) {
                    const size_t r = (size_t)(m + 1) * K + k;
                    err = std::max(err, std::abs(acc - std::complex<double>(bre[r], bim[r])));
                    mag = std::max(mag, std::abs(acc));
                }
            }
        }
        char w[140]; std::snprintf(w, sizeof w, "toneBank: max error %.2e against sums up to %.1f (relative %.1e)", err, mag, err / mag);
        ok(err < 2e-3 * std::max(1.0, mag / 10), w);
    }
    // expNeg
    {
        double rel = 0;
        for (float x = -80.0f; x <= 0.0f; x += 0.01f) rel = std::max(rel, std::fabs(sstvk::expNeg(x) - std::exp((double)x)) / std::exp((double)x));
        char w[100]; std::snprintf(w, sizeof w, "expNeg: max relative error %.1e over [-80, 0]", rel);
        ok(rel < 2e-4, w);   // posterior weights: 1e-4 is far below what moves a pixel
    }
    // timing
    {
        std::vector<float> p((size_t)n * 2), bre((size_t)(n + 1) * 20), bim((size_t)(n + 1) * 20);
        const int R = 200;
        double t0 = nowS();
        for (int r = 0; r < R; r++) sstvk::lagProduct(z.data(), p.data(), n, 1);
        const double tl = (nowS() - t0) / R / n * 1e9;
        t0 = nowS();
        for (int r = 0; r < R / 10; r++) sstvk::toneBank(z.data(), n, 0.7f, 0.026f, 20, bre.data(), bim.data());
        const double tb = (nowS() - t0) / (R / 10) / n * 1e9;
        std::printf("  (lagProduct %.2f ns a sample, toneBank %.2f ns a sample for 20 tones)\n", tl, tb);
    }
}

/** Decode with the receiver at 12 kHz: the events (mode, size, statuses) and the pixels at `complete`. */
static void decodeTo(const std::vector<int16_t>& pcm, std::string& events, std::vector<uint8_t>& px) {
    int W = 0, H = 0;
    SstvDecoder d(12000, true, true);
    d.onMode = [&](uint8_t, const std::string& n) { events += "mode " + n + "; "; };
    d.onImageStart = [&](int w, int h) { W = w; H = h; px.assign((size_t)w * h * 3, 0); events += "start " + std::to_string(w) + "x" + std::to_string(h) + "; "; };
    d.onLine = [&](int y, int w, const uint8_t* rgb) { if (y >= 0 && y < H && w == W) std::memcpy(&px[(size_t)y * w * 3], rgb, (size_t)w * 3); };
    d.onRedrawStart = [&]() { events += "redraw; "; };
    d.onComplete = [&]() { events += "complete; "; };
    for (size_t i = 0; i < pcm.size(); i += 240) d.process(&pcm[i], (int)std::min<size_t>(240, pcm.size() - i));
    std::vector<int16_t> z(12000, 0);
    for (int k = 0; k < 4; k++) d.process(z.data(), (int)z.size());
}

int main(int argc, char** argv) {
#if VIBE_NEON
    std::printf("SSTV receiver kernels — NEON\n");
#elif VIBE_SSE
    std::printf("SSTV receiver kernels — SSE2\n");
#else
    std::printf("SSTV receiver kernels — scalar\n");
#endif
    kernels();
    if (argc > 2 && !std::strcmp(argv[1], "--dump")) {
        FILE* f = std::fopen(argv[2], "wb");
        if (!f) return 2;
        struct T { const char* mode; double snr; };
        std::string head; std::vector<uint8_t> all;
        for (const T& t : {T{"S2", 6.0}, T{"PD120", 20.0}}) {
            const auto* md = sstvsynth::defOf(t.mode);
            sstvsynth::Channel ch; ch.snrDb = t.snr; ch.seed = 11;
            const auto pcm = sstvsynth::transmit(sstvsynth::transmission(*md, sstvsynth::card(md->W, md->H)), ch);
            std::string ev; std::vector<uint8_t> px;
            decodeTo(pcm, ev, px);
            head += std::string(t.mode) + ": " + ev + "\n";
            all.insert(all.end(), px.begin(), px.end());
        }
        // a header line, an events line (two pictures) then the pixels — scripts/test-sstv-simd.sh reads two lines
        std::string h1 = head.substr(0, head.find('\n')), h2 = head.substr(head.find('\n') + 1);
        if (!h2.empty() && h2.back() == '\n') h2.pop_back();
        std::fprintf(f, "%s\n%s\n", h1.c_str(), h2.c_str());
        std::fwrite(all.data(), 1, all.size(), f);
        std::fclose(f);
    }
    std::printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
