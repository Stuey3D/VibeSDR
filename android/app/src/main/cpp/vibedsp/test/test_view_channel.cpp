// test_view_channel — ★★★ beta98 A ZOOMED VIEW NEVER SHOWS A STRONG SIGNAL THAT IS OUTSIDE IT (Stuart 11-28), on every path a view
// is drawn by, at every zoom depth (200 kHz down to 5 kHz):
//   • LISTENER VIEW  — a locked-range listener's own view: a slice of the radio's bank (Channelizer::extract, 32768-pt at 8 MS/s,
//                      the channel span × 1.25 × 2.5 as local_sdr_shim clientRetuneView sizes it, its ctx CAUSAL as the shim
//                      sets vectx) then that channel's ZoomSpectrum (Direct, 1024 bins) — exactly feedOneClient;
//   • SHARED VIEW    — ZoomSpectrum Method::Shared at 8 MS/s (the one shared view of a locked radio);
//   • DIRECT VIEW    — ZoomSpectrum Method::Direct on an RTL's 2.4 MS/s (an unlocked radio).
// Checks, each path, each zoom:
//   • NO LEAK: a strong tone 0.6, 1, 1.6 and 3 spans outside, either side, stays 70 dB under the level the same tone has when it
//     IS in the view, everywhere inside but the 5 % at the edge nearest it. ★ The deep-zoom bug this pins: the extract's
//     zero-phase quarter roll-off wrapped its anti-causal half onto the kept tail of every block, and at 5–20 kHz views a tone one
//     span outside came through as a skirt across the picture at −54…−58 dBc (shallow zoom: −70…−82). Fixed by making the
//     VIEW's cut causal (ExtractCtx::causal) — a pure delay.
//   • FLAT, PLACED: mid-bin tones at the centre and ±45 % of the span within 0.5 dB of each other (Direct 0.6: its own decimator),
//     and the SHARED view drawing every tone exactly where the listener view does and within a bin of the Direct one (it drew
//     2–3 bins low and a few dB uneven below 50 kHz until its residual was mixed out). The common crop offset is noted below.
//   cmake -S android/app/src/main/cpp/vibedsp/test -B build && cmake --build build --target vibedsp_view_channel_tests
#include "vibedsp.h"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <random>
#include <vector>
using namespace vibedsp;

static int failures = 0;
static void check(bool ok, const char* what) { std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++failures; }
static const int BINS = 1024;
static int chanBinsFor(double fs, int N, double need) { int b = 64; while (b < N && fs * b / N < need) b <<= 1; return std::min(b, N); }

struct Src {
    double fs; std::vector<std::pair<double, float>> tones; std::vector<double> ph;
    std::mt19937 g{5}; std::normal_distribution<float> nz{0.0f, 1e-4f};
    void fill(std::vector<cf32>& v) {
        if (ph.size() != tones.size()) ph.assign(tones.size(), 0.0);
        for (auto& x : v) {
            float re = nz(g), im = nz(g);
            for (size_t t = 0; t < tones.size(); ++t) {
                re += tones[t].second * (float)std::cos(ph[t]); im += tones[t].second * (float)std::sin(ph[t]);
                ph[t] += 2 * M_PI * tones[t].first / fs; if (ph[t] > M_PI) ph[t] -= 2 * M_PI;
            }
            x = cf32(re, im);
        }
    }
};
enum Path { LISTENER, SHARED, DIRECT };
/** The last frame of a view centred `viewC` (Hz from the capture centre), `span` wide, with `tones` on the air. */
static std::vector<float> frame(Path path, double viewC, double span, const std::vector<std::pair<double, float>>& tones) {
    std::vector<float> last;
    const double fs = path == DIRECT ? 2.4e6 : 8e6;
    Src s{fs, tones};
    const int BLK = 1 << 16; std::vector<cf32> in(BLK);
    const double secs = 2.5;
    if (path == LISTENER) {
        const int N = 32768; Channelizer ch(N);
        const int cb = chanBinsFor(fs, N, std::max(span * 1.25 * 2.5, 24000.0));
        const double binHz = fs / N, crate = fs * cb / N;
        const int cbin = (int)std::lround(viewC / binHz);
        ZoomSpectrum z(crate, ZoomSpectrum::Method::Direct, BINS);
        z.configure(viewC - cbin * binHz, span, 10.0);
        Channelizer::ExtractCtx ctx; ctx.causal = true;   // ★ as the shim's vectx
        std::vector<cf32> out(cb); long long blk = 0;
        for (double fed = 0; fed < secs * fs; fed += BLK) {
            s.fill(in);
            ch.feed(in.data(), BLK, [&](const cf32* bins, int) {
                const int n = ch.extract(bins, cbin, cb, out.data(), ctx, blk++);
                z.feed(out.data(), n, [&](const float* db, int nb) { last.assign(db, db + nb); });
            });
        }
    } else {
        ZoomSpectrum z(fs, path == SHARED ? ZoomSpectrum::Method::Shared : ZoomSpectrum::Method::Direct, BINS);
        z.configure(viewC, span, 10.0);
        for (double fed = 0; fed < secs * fs; fed += BLK) { s.fill(in); z.feed(in.data(), BLK, [&](const float* db, int nb) { last.assign(db, db + nb); }); }
    }
    return last;
}

int main() {
    const char* names[3] = { "LISTENER VIEW (bank slice + its own zoom, 8 MS/s)", "SHARED VIEW (ZoomSpectrum Shared, 8 MS/s)", "DIRECT VIEW (ZoomSpectrum Direct, 2.4 MS/s)" };
    int placed[3][8][3] = {};
    for (int p = 0; p < 3; ++p) {
        const Path path = (Path)p;
        int si = -1;
        std::printf("── %s ──\n", names[p]);
        const double viewC = path == DIRECT ? 345678.0 : 1234567.0;   // off any bin, as a listener's view is
        for (double span : { 200000.0, 50000.0, 20000.0, 10000.0, 5000.0 }) {
            ++si;
            char w[240];
            // flat and placed. ★ Output bin o shows −span/2 + o·span/BINS … +(o+1)·span/BINS (the crop's peak-hold), so a tone in the
            //   MIDDLE of bin k must peak in bin k exactly; tones at the centre and at ±45 % of the span, each mid-bin.
            const int kc = BINS / 2, kl = (int)(0.05 * BINS), kh = (int)(0.95 * BINS);
            auto hzOf = [&](int k) { return viewC - span / 2 + (k + 0.5) * span / BINS; };
            auto fl = frame(path, viewC, span, { { hzOf(kc), 0.1f }, { hzOf(kl), 0.1f }, { hzOf(kh), 0.1f } });
            if ((int)fl.size() != BINS) { std::snprintf(w, sizeof w, "span %.0f kHz: frames came out", span / 1e3); check(false, w); continue; }
            auto at = [&](int k) { int bi = -1; double best = -1e9;
                for (int q = std::max(0, k - 6); q <= std::min(BINS - 1, k + 6); ++q) if (fl[q] > best) { best = fl[q]; bi = q; }
                return std::make_pair(best, bi - k); };
            const auto c0 = at(kc), lo = at(kl), hi = at(kh);
            std::snprintf(w, sizeof w, "span %6.1f kHz: flat (edge tones %+.2f / %+.2f dB vs the centre) and on their exact bins (%+d / %+d / %+d)",
                          span / 1e3, lo.first - c0.first, hi.first - c0.first, lo.second, c0.second, hi.second);
            // ★★★ beta98 HARD at every zoom, every path (Stuart 11-28): within ±0.5 dB, on the exact bin. The SHARED view used to draw
            //     2–3 bins low and a few dB uneven below a 50 kHz view (the view centre's offset from the bank's bin grid was never
            //     mixed out — ZoomSpectrum::configure, the residual).
            // ★★ THE ONE CROP, EVERY PATH: push_() crops a 4×-oversampled FFT to the span and peak-holds it down to 1024 bins, and
            //    its integer start (lo = (fftN − keep)/2) and group edges put a mid-bin tone up to one output bin (two at a deep
            //    view's low edge) right of the exact bin — the SAME on all three paths, the Direct one included, and the same as
            //    on air today. Moving it would move every signal on every display (Stuart 11-28: nothing changes how signals are
            //    displayed), so it is recorded here, not changed: the paths are held to EACH OTHER — the Shared view must draw
            //    exactly where the listener view does and within a bin of the Direct one — and to ±0.5 dB.
            placed[p][si][0] = lo.second; placed[p][si][1] = c0.second; placed[p][si][2] = hi.second;
            const double flatTol = path == DIRECT ? 0.6 : 0.5;   // ★ Direct's own last decimator ripples +0.55 dB at ±45 % (unchanged)
            check(std::fabs(lo.first - c0.first) <= flatTol && std::fabs(hi.first - c0.first) <= flatTol
                  && std::abs(lo.second) <= 2 && std::abs(c0.second) <= 1 && std::abs(hi.second) <= 1, w);
            // no leak
            auto rf = frame(path, viewC, span, { { viewC, 0.5f } });
            double ref = -1e9; for (float d : rf) ref = std::max(ref, (double)d);
            double worst = -1e9, at1 = 0;
            for (double k : { 0.6, 1.0, 1.6, 3.0 }) for (int side : { -1, 1 }) {
                auto f = frame(path, viewC, span, { { viewC + side * k * span, 0.5f } });
                for (int b = 0; b < (int)f.size(); ++b) {
                    if (side < 0 ? b < BINS / 20 : b >= BINS - BINS / 20) continue;   // ★ the 5 % edge nearest the tone: its own skirt
                    if (f[b] - ref > worst) { worst = f[b] - ref; at1 = side * k; }
                }
            }
            std::snprintf(w, sizeof w, "span %6.1f kHz: a strong signal outside never shows inside — worst %.1f dBc (tone %+.1f spans out)", span / 1e3, worst, at1);
            check(worst < -70.0, w);
        }
    }
    // ★★★ beta98 the SHARED view draws every tone exactly where the LISTENER view does, and within one bin of the DIRECT view
    std::printf("── the paths against each other ──\n");
    const double spans[5] = { 200000.0, 50000.0, 20000.0, 10000.0, 5000.0 };
    for (int si = 0; si < 5; ++si) {
        char w[200];
        bool same = true, near = true;
        for (int t = 0; t < 3; ++t) { same = same && placed[SHARED][si][t] == placed[LISTENER][si][t]; near = near && std::abs(placed[SHARED][si][t] - placed[DIRECT][si][t]) <= 1; }
        std::snprintf(w, sizeof w, "span %6.1f kHz: Shared %+d/%+d/%+d = listener %+d/%+d/%+d, Direct %+d/%+d/%+d", spans[si] / 1e3,
                      placed[SHARED][si][0], placed[SHARED][si][1], placed[SHARED][si][2], placed[LISTENER][si][0], placed[LISTENER][si][1], placed[LISTENER][si][2],
                      placed[DIRECT][si][0], placed[DIRECT][si][1], placed[DIRECT][si][2]);
        check(same && near, w);
    }
    std::printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures ? 1 : 0;
}
