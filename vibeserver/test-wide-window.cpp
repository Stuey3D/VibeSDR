// test-wide-window.cpp — the wide waterfall row's window in frequency (vibe_wide_window.h; Stuart 12-16: zoomed out, strong
// MW carriers grew skirts tens of kHz wide, "Christmas trees"; zoomed in they are crisp).
//   1. EXACT: Blackman-Harris applied to the unwindowed bins (7 taps) = the DFT of the windowed samples, to float precision.
//   2. THE SKIRTS: a strong carrier half-way between bins (the worst case) — the rectangular row's skirt vs the windowed one's,
//      10 / 30 / 100 bins out (zoomed out a bin is a few kHz: 30 bins ≈ the skirts in Stuart's screenshot).
//   3. LEVELS: a carrier's PEAK reads as it did (rectangular −8 dB vs windowed + the coherent gain back), within 0.1 dB on a
//      bin, and the scalloping (half-way between bins) is 0.8 dB, not the rectangular row's 3.9 dB.
//   4. NOISE: the floor rises by the window's noise bandwidth — Blackman-Harris ENBW 2.00 bins = +3.0 dB with the peaks held —
//      said, not hidden: the zoomed-in Nuttall view (ENBW 2.02 bins) has the same floor.
#include "vibe_wide_window.h"
#include <cmath>
#include <complex>
#include <cstdio>
#include <vector>

using cf = std::complex<float>;
static int fails = 0;
static void ok(bool c, const char* what) { std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); if (!c) ++fails; }

static std::vector<cf> dft(const std::vector<cf>& x) {
    const int n = (int)x.size(); std::vector<cf> X((size_t)n);
    for (int k = 0; k < n; ++k) {
        std::complex<double> s = 0;
        for (int t = 0; t < n; ++t) s += std::complex<double>(x[(size_t)t]) * std::polar(1.0, -2.0 * M_PI * (double)k * t / n);
        X[(size_t)k] = cf((float)s.real(), (float)s.imag());
    }
    return X;
}
static double dbRect(const std::vector<cf>& X, int k) { const double n = (double)X.size(); return 10 * std::log10(std::norm(X[(size_t)k]) / (n * n) + 1e-30) - 8.0; }
static double dbBh(const std::vector<cf>& X, int k) { const double n = (double)X.size(); return 10 * std::log10(vibe::widewin::bhPower(X.data(), (int)X.size(), k) / (n * n) + 1e-30) - 8.0 + vibe::widewin::kCoherentDb; }

int main() {
    const int N = 1024;
    using namespace vibe::widewin;
    // ── 1. exact against the windowed samples ──
    {
        std::vector<cf> x((size_t)N), xw((size_t)N);
        unsigned s = 1; auto rnd = [&] { s = s * 1664525u + 1013904223u; return (float)((s >> 8) & 0xffff) / 65536.0f - 0.5f; };
        for (int t = 0; t < N; ++t) {
            x[(size_t)t] = cf(rnd(), rnd()) + std::polar(3.0f, (float)(2 * M_PI * 77.3 * t / N));
            const double a = 2 * M_PI * t / N;
            const float w = (float)(kA0 - kA1 * std::cos(a) + kA2 * std::cos(2 * a) - kA3 * std::cos(3 * a));
            xw[(size_t)t] = x[(size_t)t] * w;
        }
        const auto X = dft(x), XW = dft(xw);
        double worst = 0, ref = 0;
        for (int k = 0; k < N; ++k) { worst = std::max(worst, (double)std::abs(std::sqrt(bhPower(X.data(), N, k)) - std::abs(XW[(size_t)k]))); ref = std::max(ref, (double)std::abs(XW[(size_t)k])); }
        char b[160]; std::snprintf(b, sizeof b, "in frequency = the windowed samples' DFT (worst |difference| %.2e of a %.1f peak, every bin incl. the wrap)", worst, ref);
        ok(worst < 1e-3 * ref, b);
    }
    // ── 2 + 3. a strong carrier half-way between bins, and on a bin ──
    for (double f : {300.5, 300.0}) {
        std::vector<cf> x((size_t)N);
        for (int t = 0; t < N; ++t) x[(size_t)t] = std::polar(1.0f, (float)(2 * M_PI * f * t / N));
        const auto X = dft(x);
        const int c = (int)std::floor(f);
        const double pkR = std::max(dbRect(X, c), dbRect(X, c + 1)), pkB = std::max(dbBh(X, c), dbBh(X, c + 1));
        char b[200];
        if (f == 300.0) {
            std::snprintf(b, sizeof b, "on a bin the peak reads as before: rectangular %.2f dB, windowed %.2f dB", pkR, pkB);
            ok(std::fabs(pkR - pkB) < 0.1, b);
        } else {
            std::snprintf(b, sizeof b, "half-way between bins (worst scalloping): rectangular %.2f dB, windowed %.2f dB (−0 dB on a bin)", pkR, pkB);
            ok(pkB > pkR + 2.0 && pkB > -8.0 - 1.0, b);   // BH scalloping 0.83 dB, rectangular 3.92
            for (int off : {10, 30, 100}) {
                const double r = dbRect(X, c + off) - pkR, w = dbBh(X, c + off) - pkB;
                std::snprintf(b, sizeof b, "the skirt %3d bins out: rectangular %6.1f dBc, windowed %6.1f dBc", off, r, w);
                ok(w < -90 && w < r - 40, b);
            }
        }
    }
    // ── 4. the noise floor's move, said ──
    {
        std::vector<cf> x((size_t)N); unsigned s = 7;
        auto g = [&] { s = s * 1664525u + 1013904223u; double u1 = ((s >> 8) + 1) / 16777217.0; s = s * 1664525u + 1013904223u; double u2 = (s >> 8) / 16777216.0; return (float)(std::sqrt(-2 * std::log(u1)) * std::cos(2 * M_PI * u2)); };
        double r = 0, w = 0; const int R = 40;
        for (int rep = 0; rep < R; ++rep) {
            for (auto& v : x) v = cf(g(), g());
            const auto X = dft(x);
            for (int k = 0; k < N; ++k) { r += std::pow(10.0, dbRect(X, k) / 10); w += std::pow(10.0, dbBh(X, k) / 10); }
        }
        const double d = 10 * std::log10(w / r);
        char b[160]; std::snprintf(b, sizeof b, "the noise floor moves +%.2f dB (the window's noise bandwidth; peaks unchanged)", d);
        ok(d > 2.7 && d < 3.3, b);
    }
    std::printf(fails ? "FAILED (%d)\n" : "PASSED (0 failures)\n", fails);
    return fails ? 1 : 0;
}
