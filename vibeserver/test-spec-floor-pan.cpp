// test-spec-floor-pan — the spectrum's noise floor stays put while a listener tunes (b101, Stuart 12-03, RX888).
//
// ★★★ THE BUG: every tune and every pan set the listener's view to PRIMING, which hands it the SHARED wide row until its
// own view emits again. On a 64.8 MS/s RX888 that row has 1977 Hz bins against a 120 kHz view's 117 Hz, so the same
// noise read +12 dB a bin — measured live +15…+21 dB on the floor (p50) of the frame or two it supplied, held for half a
// second by the trace's fast-rise smoothing: the floor "jumped up and down when tuning" (9 kHz steps down MW).
//
// What this holds the server to (vibe_view_priming.h, the rule clientRetuneView uses):
//   1. A tune or a pan at the same span and bin count NEVER primes; a new view channel, span or bin count always does
//      (so a zoom still never freezes the picture).
//   2. On synthetic white noise through the private view's own ZoomSpectrum (Direct — the view channel's RxPipeline is
//      never setSharedChannels — at the channel rate the shim gives a 120 kHz view on a 64.8 MS/s RX888), driven through the exact tune → zoom sequence of 9 kHz and
//      1 kHz steps down MW: frames keep coming at their cadence through every step (no gap for the shared row to
//      cover), and EVERY frame's floor stays within ±1 dB of the steady floor.
//   3. The reason the shared row may not stand in: its floor sits 10·log10(wideBin/viewBin) above the view's — computed
//      for the RX888 (> 1 dB, the bug) and for the radios where it went unseen.
#include "vibedsp.h"
#include "vibe_view_priming.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace vibedsp;

static int failures = 0;
static void check(bool ok, const char* what, double got = 0, double want = 0) {
    if (ok) { std::printf("  ok   %s\n", what); return; }
    std::printf("  FAIL %s   (got %.3f, want %.3f)\n", what, got, want);
    ++failures;
}

static double median(std::vector<float> v) {
    // the inner 82 % of the frame, as the client's auto-range reads it (EDGE_EXCLUDE_FRAC 0.09 each side)
    const size_t e = v.size() * 9 / 100;
    std::vector<float> in(v.begin() + e, v.end() - e);
    std::nth_element(in.begin(), in.begin() + in.size() / 2, in.end());
    return in[in.size() / 2];
}

// The shim's figures for this radio: 64.8 MS/s, the engine's 32768-point FFT, a 120 kHz view at 1024 bins.
static const double kRate = 64.8e6, kCentre = 16.2e6;
static const int    kFft = 32768, kBins = 1024;
static const double kSpan = 120000.0;
static double wideBinHz() { return kRate / kFft; }
/** clientRetuneView's residual: the view centre inside its channel, whose slice sits on a whole engine bin. */
static double residFor(double viewHz) {
    const double off = viewHz - kCentre;
    return off - std::lround(off / wideBinHz()) * wideBinHz();
}

static void runMethod(ZoomSpectrum::Method m, const char* name) {
    std::printf("\n%s — tune → zoom steps through the private view\n", name);
    // the view channel the shim builds for a 120 kHz view: chanBinsFor(150 kHz) engine bins → 128 bins here
    const int chanBins = 128;
    const double fs = kRate * chanBins / kFft;      // 253125 Hz
    const double fps = 10.0;
    ZoomSpectrum z(fs, m, kBins);
    vibe::viewprime::Shape shape;

    std::mt19937 rng(12345);
    std::normal_distribution<float> g(0.0f, 1e-4f);
    const int blk = 2531;                            // ~10 ms of channel samples
    std::vector<cf32> iq(blk);
    long long fed = 0;
    std::vector<long long> frameAt;                  // sample index of each frame
    std::vector<double> floors;

    auto feed = [&](double seconds) {
        const long long until = fed + (long long)(seconds * fs);
        while (fed < until) {
            for (auto& s : iq) s = cf32(g(rng), g(rng));
            z.feed(iq.data(), blk, [&](const float* db, int n) {
                frameAt.push_back(fed + blk);
                floors.push_back(median(std::vector<float>(db, db + n)));
            });
            fed += blk;
        }
    };
    // what clientRetuneView does for one message: the rule, then the zoom FFT re-pointed (setZoomView → configure)
    int primes = 0;
    auto retuneView = [&](double viewHz, bool rebuilt) {
        if (vibe::viewprime::needsPriming(shape, rebuilt, kSpan, kBins)) ++primes;
        z.configure(residFor(viewHz), kSpan, fps);
    };

    retuneView(711000, /*rebuilt=*/true);            // the first zoom builds the view channel: it primes, rightly
    check(primes == 1, "the first view (a new channel) primes");
    feed(3.0);                                       // settle
    const size_t settled = floors.size();
    check(settled > 10, "the private view produces frames", (double)settled, 10);
    std::vector<double> s(floors.begin() + settled / 2, floors.end());
    std::sort(s.begin(), s.end());
    const double steady = s[s.size() / 2];
    const long long nominal = frameAt[settled - 1] - frameAt[settled - 2];
    std::printf("  steady floor %.2f dB, a frame every %.0f ms\n", steady, 1000.0 * nominal / fs);

    const size_t from = floors.size();
    primes = 0;
    std::vector<double> steps;
    for (int f = 702000; f >= 558000; f -= 9000) steps.push_back(f);       // Stuart's recording: 9 kHz down MW
    for (int i = 1; i <= 12; ++i) steps.push_back(558000 - 1000.0 * i);    // and held 1 kHz steps
    double prev = 711000;
    for (double f : steps) {
        retuneView(prev, false);     // "tune": clientRetune → clientRetuneView, the view still where it was
        feed(0.02);
        retuneView(f, false);        // "zoom": the view follows the dial, same span
        feed(0.25);
        prev = f;
    }
    check(primes == 0, "no tune or pan primes the view (the shared row never stands in)", primes, 0);

    long long worstGap = 0; double worstLift = 0, worstDrop = 0;
    for (size_t i = from; i < floors.size(); ++i) {
        worstGap  = std::max(worstGap, frameAt[i] - frameAt[i - 1]);
        worstLift = std::max(worstLift, floors[i] - steady);
        worstDrop = std::min(worstDrop, floors[i] - steady);
    }
    std::printf("  %zu frames over %zu steps: worst gap %.0f ms, floor %+.2f / %+.2f dB\n", floors.size() - from,
                steps.size(), 1000.0 * worstGap / fs, worstLift, worstDrop);
    check(worstGap <= nominal * 3 / 2, "frames keep their cadence through every step (nothing to cover)",
          1000.0 * worstGap / fs, 1000.0 * nominal * 1.5 / fs);
    check(worstLift <= 1.0, "the floor never rises more than 1 dB across the steps", worstLift, 1.0);
    check(worstDrop >= -1.0, "the floor never falls more than 1 dB across the steps", worstDrop, -1.0);

    // A zoom still primes — the decimation may change and the window empties; the picture must not stop.
    check(vibe::viewprime::needsPriming(shape, false, kSpan / 2, kBins), "a zoom (new span) primes");
    check(vibe::viewprime::needsPriming(shape, false, kSpan / 2, 2048), "a new bin count primes");
    check(vibe::viewprime::needsPriming(shape, true, kSpan / 2, 2048), "a rebuilt view channel primes");
    check(!vibe::viewprime::needsPriming(shape, false, kSpan / 2, 2048), "the same shape again does not");
}

int main() {
    std::printf("Spectrum floor across tune / pan steps (vibe_view_priming.h)\n");
    // ★ Direct only: clientRetuneView's RxPipeline never calls setSharedChannels, so a listener's view is always Direct.
    runMethod(ZoomSpectrum::Method::Direct, "Direct (the listener view's method)");

    std::printf("\nWhy the shared row may not cover a pan: its floor over a 120 kHz / 1024-bin view's\n");
    struct R { const char* radio; double rate; } rs[] = {
        {"RX888 MkII 64.8 MS/s", 64.8e6}, {"RX888 129.6 MS/s", 129.6e6}, {"RSP 8 MS/s", 8e6}, {"RTL 2.4 MS/s", 2.4e6}};
    for (auto& r : rs) {
        const double excess = 10.0 * std::log10((r.rate / kFft) / (kSpan / kBins));
        std::printf("  %-22s wide bin %7.1f Hz: %+5.1f dB\n", r.radio, r.rate / kFft, excess);
    }
    check(10.0 * std::log10(wideBinHz() / (kSpan / kBins)) > 1.0,
          "on the RX888 the shared row's floor is more than 1 dB off the view's (the bug this guards)");

    std::printf("\n%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
