// test_view_channel — ★★★ beta98 A LOCKED-RANGE LISTENER'S ZOOMED VIEW, cut the way the server cuts it (Stuart 11-28: make
// keep-sharp cheap on a locked range). The view channel is a slice of the radio's bank (Channelizer::extract, 32768-pt at
// 8 MS/s) sized by vibedsp::zoomViewChannelHz(span), then that channel's own ZoomSpectrum (Direct, 1024 bins) — exactly
// local_sdr_shim's clientRetuneView + feedOneClient. At every zoom depth, for the new width (2.1×) and the old (3.125×):
//   • NO PHANTOM: a strong tone just OUTSIDE the view (1 %, 10 %, 50 % of a span past each edge, and beyond the channel)
//     never shows inside it — every bin inside stays 60 dB under the level that tone has when it IS in the view (the window and
//     filter skirts at the very edge are leakage; a phantom comes through at full strength) (the zoomspec "phantom stations": a real
//     station 155 kHz below the centre reappearing 95 kHz above it);
//   • FLAT, CLEAN EDGES: tones INSIDE the view near both edges (±45 % of the span) land on the right bin, within 1 dB of a
//     tone at the centre — the roll-off never reaches the picture.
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

static const double FS = 8e6;
static const int N = 32768, BINS = 1024;
static int chanBinsFor(double need) { int b = 64; while (b < N && FS * b / N < need) b <<= 1; return std::min(b, N); }

struct Frame { std::vector<float> db; bool got = false; };
/** One view: centre `viewHz` (from the bank centre), `spanHz` wide, channel `needHz` wide; tones at `tones` (Hz from the
 *  bank centre, amplitude). Returns the last frame (the first ones are filter warm-up). */
static Frame view(double viewHz, double spanHz, double needHz, const std::vector<std::pair<double, float>>& tones, int* chanOut = nullptr) {
    Channelizer ch(N);
    const int cb = chanBinsFor(needHz);
    if (chanOut) *chanOut = cb;
    const double binHz = FS / N, crate = FS * cb / N;
    const int cbin = (int)std::lround(viewHz / binHz);
    const double resid = viewHz - cbin * binHz;
    ZoomSpectrum z(crate, ZoomSpectrum::Method::Direct, BINS);
    z.configure(resid, spanHz, 10.0);
    Channelizer::ExtractCtx ctx; std::vector<cf32> out(cb);
    Frame f;
    const int BLK = 1 << 16;
    std::vector<cf32> in(BLK);
    std::mt19937 g(5); std::normal_distribution<float> nz(0.0f, 1e-4f);   // ★ a floor well under the tones
    std::vector<double> ph(tones.size(), 0.0);
    // enough for several frames at the deepest zoom
    const double secs = std::max(1.2, 6.0 * BINS * 4.0 / (crate / std::max(1, (int)(crate / spanHz / 2))) / 1.0);
    long long blk = 0;
    for (double fed = 0; fed < std::min(secs, 3.0) * FS; fed += BLK) {
        for (int i = 0; i < BLK; ++i) {
            float re = nz(g), im = nz(g);
            for (size_t t = 0; t < tones.size(); ++t) { re += tones[t].second * (float)std::cos(ph[t]); im += tones[t].second * (float)std::sin(ph[t]);
                ph[t] += 2 * M_PI * tones[t].first / FS; if (ph[t] > M_PI) ph[t] -= 2 * M_PI; }
            in[i] = cf32(re, im);
        }
        ch.feed(in.data(), BLK, [&](const cf32* bins, int) {
            const int n = ch.extract(bins, cbin, cb, out.data(), ctx, blk++);
            z.feed(out.data(), n, [&](const float* db, int nb) { f.db.assign(db, db + nb); f.got = true; });
        });
    }
    return f;
}
static double median(std::vector<float> v) { std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; }

int main() {
    const double spans[] = { 240000, 200000, 120000, 50000, 20000, 10000, 5000 };
    const double viewC = 1234567.0;   // off any bin, as a listener's view is
    double edgeOf[2][16] = {};
    for (int rule = 0; rule < 2; ++rule) {
        std::printf("── %s ──\n", rule == 0 ? "beta98: channel = zoomViewChannelHz(span) = 2.1 x span" : "before: channel = span x 1.25 x 2.5");
        for (int si = 0; si < (int)(sizeof spans / sizeof spans[0]); ++si) {
            const double span = spans[si];
            const double need = rule == 0 ? zoomViewChannelHz(span) : std::max(span * 1.25 * 2.5, 24000.0);
            int cb = 0;
            // ── flat, clean edges: centre + both edges at ±45 %, equal amplitude ──
            Frame fl = view(viewC, span, need, { { viewC, 0.1f }, { viewC - 0.45 * span, 0.1f }, { viewC + 0.45 * span, 0.1f } }, &cb);
            char w[220];
            if (!fl.got) { std::snprintf(w, sizeof w, "span %.0f kHz: frames came out", span / 1e3); check(false, w); continue; }
            auto at = [&](double hz) { const int b = (int)std::lround((hz - (viewC - span / 2)) / span * BINS); double best = -1e9; int bi = -1;
                for (int k = std::max(0, b - 3); k <= std::min(BINS - 1, b + 3); ++k) if (fl.db[k] > best) { best = fl.db[k]; bi = k; } return std::make_pair(best, bi - b); };
            const auto c0 = at(viewC), lo = at(viewC - 0.45 * span), hi = at(viewC + 0.45 * span);
            std::snprintf(w, sizeof w, "span %6.1f kHz (channel %7.2f kHz): edge tones %+.2f / %+.2f dB vs the centre, on their bins (%+d/%+d)",
                          span / 1e3, FS * cb / N / 1e3, lo.first - c0.first, hi.first - c0.first, lo.second, hi.second);
            check(std::fabs(lo.first - c0.first) < 1.0 && std::fabs(hi.first - c0.first) < 1.0 && std::abs(lo.second) <= 1 && std::abs(hi.second) <= 1, w);
            // ── no phantom: strong tones just outside, one at a time ──
            // ★ the tone's own level when it IS in the view: what a phantom of it would look like
            Frame rf = view(viewC, span, need, { { viewC, 0.5f } });
            double refDb = -1e9; for (float d : rf.db) refDb = std::max(refDb, (double)d);
            // ★ Two regions. INSIDE (all but the 5 % at each edge) is where a phantom would be drawn — a station shown somewhere
            //   it is not, at its full strength (zoomspec.cpp: 155 kHz below the centre shown 95 kHz above it). The EDGE 5 %
            //   nearest the tone carries the window's and the view filter's own skirt of a signal just past it — leakage, the
            //   same for the old width as the new at a given channel (reported, and held to the old width's figure).
            double worstIn = -1e9, worstEdge = -1e9; double atIn = 0;
            const int edgeBins = BINS / 20;
            for (double k : { 0.51, 0.6, 1.0, 1.6, 3.0 }) for (int side : { -1, 1 }) {
                const double t = viewC + side * k * span;
                Frame fp = view(viewC, span, need, { { t, 0.5f } });
                if (!fp.got) continue;
                for (int b = 0; b < (int)fp.db.size(); ++b) {
                    const bool edge = side < 0 ? b < edgeBins : b >= BINS - edgeBins;
                    const double d = fp.db[b] - refDb;
                    if (edge) worstEdge = std::max(worstEdge, d);
                    else if (d > worstIn) { worstIn = d; atIn = side * k; }
                }
            }
            std::snprintf(w, sizeof w, "span %6.1f kHz: a strong tone just outside never shows inside — worst %.1f dBc (tone at %+.2f spans); edge skirt %.1f dBc",
                          span / 1e3, worstIn, atIn, worstEdge);
            check(worstIn < -70.0, w);   // ★ 70 dB under the tone itself: never a station
            edgeOf[rule][si] = worstEdge;
        }
    }
    // ★ the narrower channel never makes the edge skirt of a signal just outside worse than the old width did (+3 dB slack)
    for (int si = 0; si < (int)(sizeof spans / sizeof spans[0]); ++si) {
        char w[160]; std::snprintf(w, sizeof w, "span %6.1f kHz: edge skirt %.1f dBc now, %.1f dBc before", spans[si] / 1e3, edgeOf[0][si], edgeOf[1][si]);
        check(edgeOf[0][si] <= edgeOf[1][si] + 3.0, w);
    }
    std::printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures ? 1 : 0;
}
