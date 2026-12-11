// ★★★ WFM's CHANNEL SNR (sig.snr in WFM — what Adaptive NR follows), 12-11.
//
// The field fault (Stuart, Pi 500 RTL V4, BBC Radio 1 99.7): 47 dB zoomed out, 37 zoomed in, 25 at a 2 MHz span, and
// "swinging wildly" at one zoom with the AGC still. In WFM the host's figure came off the WATERFALL's bins (a ±800 kHz
// window of them, its 10th percentile the floor), which change with every zoom, span and FFT size.
//
// The new figure is the listener's own demodulator's: the 15–19 kHz GAP of the multiplex against full deviation
// (RxPipeline::fmGapStep_). This test:
//   1. CALIBRATION — a WFM signal over white noise at a known C/N (in 200 kHz), 3…40 dB, mono and stereo: the raw gap
//      figure, and the published one (raw − kFmGapCnDb), which must equal the C/N above FM threshold;
//   2. NO WATERFALL PARAMETER MOVES IT — the spectrum FFT size and frame rate the pipeline is started with (what a zoom
//      changes) and the capture rate: the same reading;
//   3. BOTH HOST PATHS THE SAME — the shared dial (the whole capture, the dial off-centre) and a listener's own channel
//      (a ClientDsp: a narrow slice, flat to 0.27 of its rate, the dial at DC): the same reading;
//   4. STABILITY — 30 s on a steady signal: the spread of readings (Stuart: "swinging wildly");
//   5. A FADE goes through: 20 → 8 dB must show within ~0.5 s;
//   6. ADJACENT STATIONS ±200 kHz, 20 dB stronger: what the listener's channel filter leaves;
//   7. THE OLD ESTIMATE, emulated (the shim's chanSnrDb lambda on the capture FFT, 4 dB-averaged rows, ±800 kHz window,
//      10th percentile + 4.5 dB), at three FFT sizes, clean and with a crowded band — and SnrPeakMeter at WFM resolution
//      (kWfmRbwHz, the RF alternative) beside it.
#include "vibedsp.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

using vibedsp::RxPipeline;
using vibedsp::cf32;

static int failures = 0;
static void check(bool ok, const char* what, double got, double want) {
    std::printf("   %s %-70s (got %.2f, want %.2f)\n", ok ? "ok  " : "FAIL", what, got, want);
    if (!ok) ++failures;
}

namespace {

constexpr double kDev = 75000.0, kChanBw = 200000.0;

/** The programme multiplex, 2 s of it, looped SEAMLESSLY (every component a whole number of cycles in 2 s — a seam is a
 *  click, and a click a second is a sawtooth in the reading) (computed once per rate and mode; stations start at different points).
 *  Tones below 15 kHz at random phases — a dense, music-like programme — and in stereo a 10 % pilot, an L−R DSB on 38 kHz
 *  and a 4 % RDS-like 57 kHz component. Peak deviation ≈ 75 kHz. */
static const std::vector<float>& mpxTable(double fs, bool stereo) {
    static std::vector<std::pair<std::pair<double, bool>, std::vector<float>>> cache;
    for (auto& c : cache) if (c.first.first == fs && c.first.second == stereo) return c.second;
    std::mt19937 r(stereo ? 77 : 78); std::uniform_real_distribution<double> u(0, 2 * M_PI); std::uniform_int_distribution<int> f(60, 14500);
    std::vector<double> fL, pL, fD, pD;
    for (int i = 0; i < 24; ++i) { fL.push_back(f(r)); pL.push_back(u(r)); fD.push_back(f(r)); pD.push_back(u(r)); }
    std::vector<float> m((size_t)(2.0 * fs));
    for (size_t t = 0; t < m.size(); ++t) {
        const double tt = (double)t / fs;
        double s = 0, d = 0;
        for (size_t i = 0; i < fL.size(); ++i) { s += std::sin(2 * M_PI * fL[i] * tt + pL[i]); d += std::sin(2 * M_PI * fD[i] * tt + pD[i]); }
        s /= 5.0; d /= 5.0;
        m[t] = (float)(stereo ? 0.40 * s + 0.10 * std::sin(2 * M_PI * 19000.0 * tt) + 0.30 * d * std::sin(2 * M_PI * 38000.0 * tt)
                              + 0.04 * std::sin(2 * M_PI * 57000.0 * tt) * (std::sin(2 * M_PI * 1187.5 * tt) > 0 ? 1 : -1)
                              : 0.45 * s);   // ~23 kHz rms deviation either way: a processed station
    }
    cache.push_back({{fs, stereo}, std::move(m)});
    return cache.back().second;
}

struct Station {
    double offHz = 0, ampl = 1.0, ph = 0;
    bool stereo = true;
    size_t t = 0;
    Station(unsigned seed, bool st) : stereo(st), t((size_t)seed * 104729u) {}
    const std::vector<float>* tab = nullptr;   // ★ §10 a programme of its own (the clipped composite)
    cf32 next(double fs) {
        const auto& m = tab ? *tab : mpxTable(fs, stereo);
        const double mpx = m[t++ % m.size()];
        ph += 2 * M_PI * (offHz + kDev * mpx) / fs;
        if (ph > 1e6 || ph < -1e6) ph = std::fmod(ph, 2 * M_PI);
        return cf32((float)(ampl * std::cos(ph)), (float)(ampl * std::sin(ph)));
    }
};

/** The scene: the wanted station at `dialHz`, white noise at C/N `cn` (dB, in 200 kHz, the wanted carrier's), optional
 *  neighbours. Complex noise variance σ² over fs: density σ²/fs, so in 200 kHz σ²·200k/fs. */
struct Scene {
    double fs, cn;
    std::vector<Station> st;
    std::mt19937 rng{1};
    std::normal_distribution<float> g{0.0f, 1.0f};
    float sig;
    Scene(double fs_, double dialHz, double cnDb, bool stereo, unsigned seed = 1) : fs(fs_), cn(cnDb), rng(seed) {
        st.emplace_back(seed * 7 + 1, stereo); st.back().offHz = dialHz;
        sig = (float)std::sqrt(fs / (kChanBw * std::pow(10.0, cnDb / 10.0)) * 0.5);
    }
    void setCn(double cnDb) { cn = cnDb; sig = (float)std::sqrt(fs / (kChanBw * std::pow(10.0, cnDb / 10.0)) * 0.5); }
    void fill(std::vector<cf32>& x) {
        for (auto& v : x) {
            cf32 a{g(rng) * sig, g(rng) * sig};
            for (auto& s : st) a += s.next(fs);
            v = a;
        }
    }
};

struct Sink { static void audio(void*, const float*, int, int, int) {} };
/** §9's audio tap: when `v` is set, the WFM audio (interleaved L,R) is appended to it. */
struct AudioSink { std::vector<float>* v = nullptr;
                   static void audio(void* c, const float* p, int n, int ch, int) { auto* s = (AudioSink*)c; if (!s->v) return;
                       for (int i = 0; i < n; ++i) { s->v->push_back(p[i * ch]); s->v->push_back(p[i * ch + (ch > 1)]); } } };
static AudioSink audioSink;

struct Rx {
    RxPipeline p;
    explicit Rx(double fs, double dialHz, int fftSize = 2048, double fps = 10.0, double flatFrac = 0.45) {
        RxPipeline::Callbacks cb{}; cb.audio = &AudioSink::audio; cb.ctx = &audioSink;
        p.setSnrFlatFrac(flatFrac);
        p.start(fs, fftSize, fps, 48000, cb);
        p.setTune(dialHz, RxPipeline::Mode::WFM, kChanBw);
    }
};

/** Run `secs`, sampling chanSnrDb / fmGapRawDb every 0.1 s after `warm` s. */
struct Readings { std::vector<double> ch, raw; double med() const { auto v = ch; std::sort(v.begin(), v.end()); return v.empty() ? NAN : v[v.size() / 2]; }
                  double medRaw() const { auto v = raw; std::sort(v.begin(), v.end()); return v.empty() ? NAN : v[v.size() / 2]; }
                  double spread() const { return ch.empty() ? NAN : *std::max_element(ch.begin(), ch.end()) - *std::min_element(ch.begin(), ch.end()); }
                  double p95p5() const { auto v = ch; std::sort(v.begin(), v.end()); return v.empty() ? NAN : v[v.size() * 95 / 100] - v[v.size() * 5 / 100]; } };
static Readings runFor(Rx& rx, Scene& sc, double secs, double warm, std::vector<cf32>* tap = nullptr) {
    Readings r;
    const int B = (int)std::lround(sc.fs * 0.02);   // 20 ms blocks
    std::vector<cf32> x((size_t)B);
    double t = 0, nextS = warm;
    while (t < secs) {
        sc.fill(x);
        rx.p.feed(x.data(), B);
        if (tap) tap->insert(tap->end(), x.begin(), x.end());
        t += 0.02;
        if (t >= nextS) {
            nextS += 0.1;
            const float c = rx.p.chanSnrDb(), w = rx.p.fmGapRawDb();
            if (std::isfinite(c)) { r.ch.push_back(c); r.raw.push_back(w); }
        }
    }
    return r;
}

/** The shim's old WFM estimate (local_sdr_shim.cpp chanSnrDb lambda) on the capture FFT: `nw`-point Hann rows, 4 rows
 *  dB-averaged, the channel ±bw/2 summed linear, the 10th percentile of a ±max(8·hw, 50 kHz) window (the outer 1/16 of
 *  the capture excluded) the floor, +4.5 dB, minimum statistics rising 1 dB/s. */
static Readings oldEstimate(const std::vector<cf32>& x, double fs, double dialHz, int nw) {
    Readings r;
    vibedsp::ComplexFFT f(nw);
    std::vector<cf32> wi((size_t)nw), wo((size_t)nw);
    std::vector<float> win((size_t)nw), row((size_t)nw, 0.0f);
    for (int i = 0; i < nw; ++i) win[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / nw));
    const double bin = fs / nw;
    const int cb = (int)std::lround(dialHz / bin), hw2 = std::max(1, (int)(kChanBw / 2 / bin));
    const int wb = std::max(hw2 * 8, (int)std::lround(50e3 / bin));
    const long hop = (long)std::lround(fs / 20.0 / 4.0);   // a 20 fps engine of 4 rows each
    float st = NAN; int rows = 0; long n = 0;
    for (long o = 0; o + nw <= (long)x.size(); o += hop) {
        for (int i = 0; i < nw; ++i) wi[(size_t)i] = x[(size_t)(o + i)] * win[(size_t)i];
        f.forward(wi.data(), wo.data());
        for (int i = 0; i < nw; ++i) row[(size_t)i] += 10.0f * std::log10(std::norm(wo[(size_t)((i + nw / 2) % nw)]) + 1e-30f);
        if (++rows < 4) continue;
        rows = 0;
        auto dbAt = [&](int s) { int i = nw / 2 + s; i = std::max(0, std::min(nw - 1, i)); return row[(size_t)i] / 4.0f; };
        double lin = 0; for (int k = -hw2; k <= hw2; ++k) lin += std::pow(10.0, dbAt(cb + k) / 10.0);
        std::vector<float> ws;
        const int lo = std::max(-nw / 2 + nw / 16, cb - wb), hi = std::min(nw / 2 - 1 - nw / 16, cb + wb);
        const int stride = std::max(1, (hi - lo + 1) / 1024);
        for (int k = lo; k <= hi; k += stride) if (k < cb - hw2 || k > cb + hw2) ws.push_back(dbAt(k));
        std::fill(row.begin(), row.end(), 0.0f);
        if (ws.size() < 8) continue;
        std::nth_element(ws.begin(), ws.begin() + (long)ws.size() / 10, ws.end());
        const float fNow = ws[ws.size() / 10];
        st = std::isfinite(st) ? std::min(fNow, st + 0.05f) : fNow;
        const double rr = lin / ((2 * hw2 + 1) * std::pow(10.0, (st + 4.5) / 10.0));
        if (++n > 20) r.ch.push_back(std::max(0.0, 10.0 * std::log10(rr)));   // after 1 s
    }
    return r;
}

/** SnrPeakMeter at WFM resolution (the RF baseband alternative): passband ±100 kHz, guard kWfmGuardX × 200 kHz. */
static Readings rfMeter(const std::vector<cf32>& x, double fs, double dialHz) {
    Readings r;
    vibedsp::SnrPeakMeter m;
    m.setup(fs, -kChanBw / 2, kChanBw / 2, 0.45 * fs, vibedsp::SnrPeakMeter::kWfmRbwHz, vibedsp::SnrPeakMeter::kWfmGuardX * kChanBw);
    std::vector<cf32> y(4096);
    double ph = 0; const double w = -2 * M_PI * dialHz / fs;
    for (size_t o = 0; o + y.size() <= x.size(); o += y.size()) {
        for (size_t i = 0; i < y.size(); ++i) { y[i] = x[o + i] * cf32((float)std::cos(ph), (float)std::sin(ph)); ph += w; if (ph < -M_PI) ph += 2 * M_PI; }
        m.feed(y.data(), (int)y.size());
        if ((double)o / fs > 2.0 && std::isfinite(m.chanSnrDb())) r.ch.push_back(m.chanSnrDb());
    }
    return r;
}

}  // namespace

/** 11. ★★★ WFM's DISPLAY SNR (sig.snrPk — the dial; SnrPeakMeter at kWfmRbwHz, the floor at kWfmFloorQ over ±kWfmGuardHz). */
static void section11() {
    std::printf("\n11. WFM's display SNR (sig.snrPk): peak density over the floor of the real gaps\n");
    struct R { double med, spread; int n, of; };
    // `nb`: neighbours {offset, amplitude}; `fs`, `dial`, flat fraction; `secs`
    auto run = [](double fs, double dial, double cn, const std::vector<std::pair<double, double>>& nb, double flat = 0.45,
                  int fft = 2048, double fps = 10.0, double secs = 8.0, bool mono = false) {
        Scene sc(fs, dial, cn, !mono, 81);
        for (size_t i = 0; i < nb.size(); ++i) { sc.st.emplace_back((unsigned)(101 + i), true); sc.st.back().offHz = nb[i].first; sc.st.back().ampl = nb[i].second; }
        Rx rx(fs, dial, fft, fps, flat);
        const int B = (int)std::lround(fs * 0.02); std::vector<cf32> x((size_t)B); std::vector<double> v; int of = 0;
        for (int i = 0; i * 0.02 < secs; ++i) { sc.fill(x); rx.p.feed(x.data(), B); if (i * 0.02 >= 2.0 && i % 5 == 0) { ++of; if (std::isfinite(rx.p.snrPkDb())) v.push_back(rx.p.snrPkDb()); } }
        std::sort(v.begin(), v.end());
        return R{ v.empty() ? NAN : v[v.size() / 2], v.empty() ? NAN : v.back() - v.front(), (int)v.size(), of };
    };
    std::printf("      clean band, stereo, 2.4 MS/s, dial +300 kHz:\n");
    double clean[64];
    const double cns[] = {10, 15, 20, 30, 40, 55};
    for (int i = 0; i < 6; ++i) { const R r = run(2.4e6, 300e3, cns[i], {}); clean[i] = r.med; std::printf("        C/N %4.0f → %6.2f (spread %.2f)\n", cns[i], r.med, r.spread); }
    // a crowded band: the strong local with neighbours every 200 kHz (alternate +0 / −10 dB of it, and a +6 dB one 500 kHz off)
    // a crowded band as a real one is: stations on most channels, the dial's neighbours both 200 kHz away, a few channels
    // empty (−500 kHz, and −700 / +900 kHz unless the dial is there) — the only places the true floor shows
    auto crowd = [](double dial, double a) { std::vector<std::pair<double, double>> v; int i = 0;
        for (double o : {-900e3, -300e3, -100e3, 100e3, 500e3, 700e3}) { if (std::fabs(o - dial) < 1e3) continue; v.push_back({o, a * (i++ % 2 ? 1.0 : 0.316)}); }
        v.push_back({-300e3 + 1.0, 2.0 * a}); return v; };
    {
        const R r = run(2.4e6, 300e3, 55, crowd(300e3, 1.0));
        std::printf("      strong local C/N 55, a crowded band (neighbours ±200 kHz, 0 / −10 dB, one +6 dB, three empty channels): %.2f (clean %.2f)\n", r.med, clean[5]);
        check(std::fabs(r.med - clean[5]) <= 2.0, "crowded band: the strong local reads its clean figure (±2 dB)", r.med, clean[5]);
    }
    {
        // a weak station (C/N 15) between strong ones: ±200 kHz +20 dB, the rest +10 dB
        Scene dummy(2.4e6, 0, 15, true);
        std::vector<std::pair<double, double>> nb = {{100e3, 10.0}, {500e3, 10.0}, {-300e3, 3.16}, {700e3, 3.16}, {-700e3, 3.16}};
        const R r = run(2.4e6, 300e3, 15, nb);
        std::printf("      weak C/N 15 between +20 dB neighbours at ±200 kHz: %.2f (clean %.2f)\n", r.med, clean[1]);
        check(std::fabs(r.med - clean[1]) <= 2.5, "weak station between strong neighbours: its own figure, not 0 (±2.5 dB)", r.med, clean[1]);
    }
    {
        double lo = 1e9, hi = -1e9;
        struct Cfg { double fs; int fft; double fps; } cfgs[] = { {2.4e6, 512, 10}, {2.4e6, 65536, 5}, {1.2e6, 2048, 10}, {2.048e6, 16384, 20}, {3.2e6, 8192, 25} };
        for (const auto& c : cfgs) { const R r = run(c.fs, 300e3, 30, {}, 0.45, c.fft, c.fps); lo = std::min(lo, r.med); hi = std::max(hi, r.med);
            std::printf("      fs %.3f MS/s fft %6d %3.0f fps: %.2f\n", c.fs / 1e6, c.fft, c.fps, r.med); }
        check(hi - lo <= 1.0, "zoom-proof: FFT size / rate / capture rate spread ≤ 1 dB", hi - lo, 1.0);
    }
    {
        // a listener's own slice: 600 kS/s, flat 0.27 (±162 kHz) — neighbours at ±200 kHz show only as skirts
        const R a = run(600e3, 0, 30, {});
        const R b = run(600e3, 0, 30, {{-200e3, 1.0}, {200e3, 1.0}});
        const R c = run(600e3, 0, 30, {{-200e3, 10.0}, {200e3, 10.0}});
        std::printf("      a listener's slice (600 kS/s, flat ±162 kHz), C/N 30: alone %.2f (%d/%d readings), ±200 kHz equal %.2f (%d/%d), ±200 kHz +20 dB %.2f (%d/%d) (shared dial clean %.2f)\n",
                    a.med, a.n, a.of, b.med, b.n, b.of, c.med, c.n, c.of, clean[3]);
        const R d = run(600e3, 0, 30, {{-200e3, 0.1}, {200e3, 0.1}});
        const R e = run(600e3, 0, 55, {{-200e3, 0.1}, {200e3, 0.1}});
        std::printf("      …±200 kHz −20 dB: C/N 30 %.2f (%d/%d), C/N 55 %.2f (%d/%d)\n", d.med, d.n, d.of, e.med, e.n, e.of);
        check(std::fabs(a.med - clean[3]) <= 1.0, "slice = shared dial on a clean band (±1 dB)", a.med, clean[3]);
    }
    {
        // ★ a listener's channel (ClientDsp) reads it off the SHARED forward FFT instead (WfmBinsMeter), one block in `every`
        auto bins = [&](double cn, const std::vector<std::pair<double, double>>& nb, int fft, double secs = 8.0, double dial = 300e3) {
            constexpr double fs = 2.4e6;
            Scene sc(fs, dial, cn, true, 81);
            for (size_t i = 0; i < nb.size(); ++i) { sc.st.emplace_back((unsigned)(101 + i), true); sc.st.back().offHz = nb[i].first; sc.st.back().ampl = nb[i].second; }
            vibedsp::Channelizer ch(fft);
            vibedsp::WfmBinsMeter m; m.configure(fft, fs / fft);
            const int every = std::max(1, (int)std::lround(fs / ch.hop() / 16.0));
            const int cbin = (int)std::lround(dial / (fs / fft));
            std::vector<cf32> x((size_t)(fs * 0.02)); std::vector<double> v; long blk = 0; double t = 0; int of = 0;
            while (t < secs) {
                sc.fill(x);
                ch.feed(x.data(), (int)x.size(), [&](const cf32* X, int) { if (!m.holdStep(false, false, ch.hop() / fs) && blk % every == 0) m.feed(X, cbin, 100e3); ++blk; });
                t += 0.02;
                if (t >= 2.0 && std::fmod(t, 0.1) < 0.02) { ++of; if (std::isfinite(m.snrDb())) v.push_back(m.snrDb()); }
            }
            std::sort(v.begin(), v.end());
            return R{ v.empty() ? NAN : v[v.size() / 2], v.empty() ? NAN : v.back() - v.front(), (int)v.size(), of };
        };
        std::printf("      a listener's channel off the shared FFT (WfmBinsMeter, ~16 blocks/s):\n");
        for (int fft : {8192, 32768}) {
            const R a = bins(30, {}, fft), b = bins(30, {{100e3, 1.0}, {500e3, 1.0}}, fft), c = bins(30, {{100e3, 10.0}, {500e3, 10.0}}, fft);
            const R d = bins(55, crowd(300e3, 1.0), fft);
            const R e = bins(15, {{100e3, 10.0}, {500e3, 10.0}, {-300e3, 3.16}, {700e3, 3.16}, {-700e3, 3.16}}, fft);
            std::printf("        fft %5d: C/N 30 alone %.2f, ±200 kHz equal %.2f, ±200 kHz +20 dB %.2f; crowded C/N 55 %.2f (spread %.2f); weak C/N 15 between +20 dB %.2f\n",
                        fft, a.med, b.med, c.med, d.med, d.spread, e.med);
            char t[128];
            std::snprintf(t, sizeof t, "listener channel (fft %d) = shared dial, clean C/N 30 (±1 dB)", fft); check(std::fabs(a.med - clean[3]) <= 1.0, t, a.med, clean[3]);
            std::snprintf(t, sizeof t, "listener channel (fft %d), ±200 kHz +20 dB: still its own figure (±2 dB)", fft); check(std::fabs(c.med - clean[3]) <= 2.0, t, c.med, clean[3]);
            std::snprintf(t, sizeof t, "listener channel (fft %d), crowded C/N 55 (±2 dB)", fft); check(std::fabs(d.med - clean[5]) <= 2.0, t, d.med, clean[5]);
            std::snprintf(t, sizeof t, "listener channel (fft %d), weak C/N 15 between +20 dB (±2.5 dB)", fft); check(std::fabs(e.med - clean[1]) <= 2.5, t, e.med, clean[1]);
            std::snprintf(t, sizeof t, "listener channel (fft %d): steady (spread ≤ 2 dB)", fft); check(d.spread <= 2.0, t, d.spread, 2.0);
        }
    }
    {
        // the front-end hold (as §9): a burst at signal power + phase jump every 0.25 s × 6, the shim's 0.3 s guard each
        double dip[3];
        for (int note = 0; note < 3; ++note) {   // 2 = no step at all: the meter's own scatter over the same span
            constexpr double fs = 2.4e6;
            Scene sc(fs, 300e3, 30, true, 83); Rx rx(fs, 300e3);
            const int B = (int)std::lround(fs * 0.02); std::vector<cf32> x((size_t)B);
            std::mt19937 rr(5); std::normal_distribution<float> gg(0.0f, 1.0f);
            std::vector<double> before, after; double guardUntil = -1;
            for (int i = 0; i * 0.02 < 7.0; ++i) {
                const double t = i * 0.02;
                sc.fill(x);
                for (int e = 0; e < (note == 2 ? 0 : 6); ++e) { const double te = 3.0 + 0.25 * e;
                    if (t <= te && te < t + 0.02) { const int a = (int)((te - t) * fs); for (int k = a; k < std::min(B, a + (int)(0.008 * fs)); ++k) x[(size_t)k] = cf32(gg(rr) * 0.7071f, gg(rr) * 0.7071f) * 3.0f; guardUntil = te + 0.3; } }
                if (note && t < guardUntil) rx.p.noteGainStep(0.1);
                rx.p.feed(x.data(), B);
                const float v = rx.p.snrPkDb();
                if (std::isfinite(v)) { if (t >= 2.0 && t < 3.0) before.push_back(v); if (t >= 3.0) after.push_back(v); }
            }
            std::sort(before.begin(), before.end());
            const double base = before[before.size() / 2], mn = *std::min_element(after.begin(), after.end());
            dip[note] = base - mn;
        }
        std::printf("      a front-end step ×6 (8 ms burst 10 dB over the signal): display dip without the note %.2f dB, with %.2f dB (no step: %.2f)\n", dip[0], dip[1], dip[2]);
        check(dip[1] - dip[2] <= 1.0, "display SNR held through front-end steps (dip ≤ 1 dB beyond its own scatter)", dip[1] - dip[2], 1.0);
    }
    {
        const R r = run(2.4e6, 300e3, 40, crowd(300e3, 1.0), 0.45, 2048, 10, 32.0);
        std::printf("      jitter: 30 s, crowded, C/N 40: median %.2f, max − min %.2f\n", r.med, r.spread);
        check(r.spread <= 2.0, "steady: 30 s max − min ≤ 2 dB", r.spread, 2.0);
    }
}

static void section10() {
    // 10. ★★★ THE TWO GAPS (12-11, Pi 500 V4 anchors). Horizon 104.7 — loud, composite-clipped (deviation 72 avg / 77 peak,
    //     "Stereo · Compressed"), clean by ear — read 1 dB (panel MPX S/N 16); Diverse 102.8 (neighbour crunch) 0, 98.8 4, Flex
    //     96.1 (buried, multipath 20 %) 0, Radio 1 ~25. The clipped composite: (mono + L−R) driven 1.7× into a hard clip at
    //     0.85, then the stereo coder's MPX low-pass (53 kHz, Blackman 1201 taps), then a 9 % pilot and 4 % RDS — what a
    //     composite clipper with RDS inserted after it transmits.
    std::printf("\n10. the two gaps — 15–19 kHz and 60–72 kHz, the lower noise wins (the Pi 500 anchors)\n");
    {
        constexpr double fs = 1.2e6;
        auto clipped = [&](bool lowpass, double drive = 1.7) {
            std::mt19937 r(91); std::uniform_real_distribution<double> u(0, 2 * M_PI); std::uniform_int_distribution<int> f(60, 14500);
            std::vector<double> fL, pL, fD, pD;
            for (int i = 0; i < 24; ++i) { fL.push_back(f(r)); pL.push_back(u(r)); fD.push_back(f(r)); pD.push_back(u(r)); }
            const size_t N = (size_t)(2.0 * fs);
            std::vector<float> c(N), m(N);
            for (size_t t = 0; t < N; ++t) {
                const double tt = (double)t / fs; double a = 0, d = 0;
                for (size_t i = 0; i < fL.size(); ++i) { a += std::sin(2 * M_PI * fL[i] * tt + pL[i]); d += std::sin(2 * M_PI * fD[i] * tt + pD[i]); }
                const double v = drive * (0.40 * a / 5.0 + 0.30 * d / 5.0 * std::sin(2 * M_PI * 38000.0 * tt));
                c[t] = (float)std::max(-0.85, std::min(0.85, v));
            }
            if (lowpass) {
                const int K = 1201, H = K / 2; std::vector<float> h((size_t)K); double sh = 0;
                const double fc = 53000.0 / fs;
                for (int k = 0; k < K; ++k) { const int j = k - H; const double w = 0.42 - 0.5 * std::cos(2 * M_PI * k / (K - 1)) + 0.08 * std::cos(4 * M_PI * k / (K - 1));
                    h[(size_t)k] = (float)(w * (j == 0 ? 2 * fc : std::sin(2 * M_PI * fc * j) / (M_PI * j))); sh += h[(size_t)k]; }
                for (auto& v : h) v = (float)(v / sh);
                for (size_t t = 0; t < N; ++t) { double acc = 0; for (int k = 0; k < K; ++k) acc += h[(size_t)k] * c[(t + N + (size_t)k - H) % N]; m[t] = (float)acc; }
            } else m = c;
            for (size_t t = 0; t < N; ++t) { const double tt = (double)t / fs;
                m[t] += (float)(0.09 * std::sin(2 * M_PI * 19000.0 * tt) + 0.04 * std::sin(2 * M_PI * 57000.0 * tt) * (std::sin(2 * M_PI * 1187.5 * tt) > 0 ? 1 : -1)); }
            return m;
        };
        static const std::vector<float> clipLp = clipped(true), clipRaw = clipped(false), clipMild = clipped(true, 1.25);
        struct Sc { const char* name; double cn; const std::vector<float>* tab; double nbOff, nbAmpl, echo, ifBw; double lo, hi; };
        // the anchors: must-get ranges [lo, hi] for the published figure
        std::vector<Sc> sc = {
            {"Horizon: clipped composite, C/N 30",                30, &clipLp, 0, 0, 0, 0,         22, 32},
            {"Horizon + 104.5 at −200 kHz, 6 dB down",            30, &clipLp, -200e3, 0.5, 0, 0,  22, 32},
            {"Horizon, AUTO filter narrowed to 80.9 kHz",         30, &clipLp, -200e3, 0.5, 0, 80900, 22, 32},
            {"Horizon, clipped with NO MPX low-pass (report)",    30, &clipRaw, 0, 0, 0, 0,        -1, 99},
            {"Radio 1: clean stereo, C/N 28",                     28, nullptr, 0, 0, 0, 0,         25, 30},
            {"98.8: clean stereo, C/N 8",                          8, nullptr, 0, 0, 0, 0,          0, 10},
            {"Flex: C/N 6, a 20 % echo 6 µs late",                 6, nullptr, 0, 0, 0.2, 0,        0, 8},
            {"Flex: C/N 6, a 45 % echo 6 µs late",                 6, nullptr, 0, 0, 0.45, 0,       0, 8},
            {"clean C/N 30, a 30 % echo 6 µs late (report)",      30, nullptr, 0, 0, 0.3, 0,       -1, 99},
            {"Diverse: C/N 25, ±200 kHz neighbours +20 dB (report)", 25, nullptr, 200e3, 10.0, 0, 0, -1, 99},
            {"Diverse: ±200 kHz +20 dB, narrowed 110 kHz (report)",25, nullptr, 200e3, 10.0, 0, 110000, -1, 99},
            {"Diverse: C/N 25, −200 kHz neighbour +26 dB",        25, nullptr, -200e3, 20.0, 0, 0,  0, 6},
            {"Diverse: C/N 25, −200 kHz neighbour +30 dB",        25, nullptr, -200e3, 31.6, 0, 0,  0, 6},
            {"Diverse: C/N 25, −200 kHz neighbour +35 dB",        25, nullptr, -200e3, 56.2, 0, 0,  0, 6},
            {"Diverse: C/N 40, −200 kHz neighbour +35 dB",        40, nullptr, -200e3, 56.2, 0, 0,  0, 6},
            {"Diverse: C/N 25, ±200 kHz neighbours +26 dB",       25, nullptr, 200e3, 20.0, 0, 0,  0, 6},
            {"Horizon at C/N 20",                                 20, &clipLp, 0, 0, 0, 0,  18, 23},
            {"Horizon at C/N 25",                                 25, &clipLp, 0, 0, 0, 0,  22, 28},
            {"Horizon at C/N 40",                                 40, &clipLp, 0, 0, 0, 0,  22, 35},
            {"a milder clipper (drive 1.25), C/N 30",             30, &clipMild, 0, 0, 0, 0,  22, 32},
            {"C/N 12, a 45 % echo",                               12, nullptr, 0, 0, 0.45, 0,  0, 12},
            {"C/N 20, a 45 % echo (report)",                      20, nullptr, 0, 0, 0.45, 0,  -1, 99},
            {"C/N 3 (below threshold)",                            3, nullptr, 0, 0, 0, 0,  0, 3.5},
        };
        for (const auto& c : sc) {
            Scene s(fs, 0.0, c.cn, true, 61);
            s.st[0].tab = c.tab;
            if (c.nbAmpl > 0) {
                if (c.nbOff > 0) for (double o : {-c.nbOff, c.nbOff}) { s.st.emplace_back((unsigned)(o > 0 ? 71 : 73), true); s.st.back().offHz = o; s.st.back().ampl = c.nbAmpl; }
                else { s.st.emplace_back(75u, true); s.st.back().offHz = c.nbOff; s.st.back().ampl = c.nbAmpl; }
            }
            Rx rx(fs, 0.0);
            if (c.ifBw > 0) rx.p.setIfBandwidth(c.ifBw);
            vibedsp::MpxMeasure panel; panel.setThreaded(false); panel.configure(fs);   // the Advanced RDS panel, same IQ
            double panelSum = 0; int panelN = 0;
            const int B = (int)std::lround(fs * 0.02);
            const int D = (int)std::lround(6e-6 * fs);
            std::vector<cf32> x((size_t)B), hist((size_t)D, cf32(0, 0));
            std::vector<double> pub, lo, hi;
            for (int i = 0; i < 300; ++i) {
                s.fill(x);
                if (c.echo > 0) for (auto& v : x) { const cf32 e = hist[(size_t)(i * B + (&v - x.data())) % D]; hist[(size_t)(i * B + (&v - x.data())) % D] = v; v += (float)c.echo * e; }
                rx.p.feed(x.data(), B);
                panel.feed(x.data(), B, 1);
                if (i >= 200) { vibedsp::MpxMeasure::Out o; int ew = 0; unsigned sq = 0; panel.snapshot(o, nullptr, ew, nullptr, sq);
                                if (o.snrOk) { panelSum += o.snrDb; ++panelN; } }
                if (i >= 100 && i % 5 == 0) { pub.push_back(rx.p.chanSnrDb()); lo.push_back(rx.p.fmGapLoRawDb() - RxPipeline::kFmGapCnDb); hi.push_back(rx.p.fmGapHiRawDb() - RxPipeline::kFmGapCnDb); }
            }
            auto med = [](std::vector<double> v) { v.erase(std::remove_if(v.begin(), v.end(), [](double q) { return !std::isfinite(q); }), v.end()); if (v.empty()) return (double)NAN; std::sort(v.begin(), v.end()); return v[v.size() / 2]; };
            const double m = med(pub);
            std::printf("      %-50s published %6.2f   (15–19 kHz gap alone %6.2f, 60–72 kHz gap %6.2f, diff %5.1f)  panel MPX S/N %5.1f\n", c.name, m, med(lo), med(hi), med(hi) - med(lo), panelN ? panelSum / panelN : NAN);
            if (c.tab == &clipLp && c.cn >= 30) check(panelN && panelSum / panelN >= 30.0, "…and the panel's MPX S/N stops reading the clipper as noise (≥ 30)", panelN ? panelSum / panelN : 0, 30.0);
            if (c.lo >= 0) { char t[128]; std::snprintf(t, sizeof t, "%s: %g…%g", c.name, c.lo, c.hi); check(m >= c.lo && m <= c.hi, t, m, c.lo); }
        }
    }

}

int main() {
    if (std::getenv("WCS_ONLY11")) { section11(); std::printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures); return failures ? 1 : 0; }
    if (std::getenv("WCS_ONLY10")) { section10(); std::printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures); return failures ? 1 : 0; }
    std::printf("\nWFM channel SNR — the MPX gap against full deviation (RxPipeline::fmGapStep_)\n");
    std::printf("   kFmGapCnDb = %.1f\n", RxPipeline::kFmGapCnDb);

    // 1. calibration
    std::printf("\n 1. calibration: C/N in 200 kHz → raw gap figure / published (median of 3 s)\n");
    std::printf("      C/N   mono raw  mono pub   stereo raw  stereo pub\n");
    double offAbove = 0; int nAbove = 0;
    for (double cn : {3.0, 6.0, 9.0, 12.0, 15.0, 20.0, 25.0, 30.0, 35.0, 40.0}) {
        double out[4];
        for (int s = 0; s < 2; ++s) {
            Scene sc(1.2e6, 0.0, cn, s == 1, 3);
            Rx rx(1.2e6, 0.0);
            const Readings r = runFor(rx, sc, 4.0, 1.0);
            out[2 * s] = r.medRaw(); out[2 * s + 1] = r.med();
            if (s == 1) std::printf("              (stereo: 15–19 kHz gap %.2f, 60–72 kHz gap %.2f — the same scale)\n", rx.p.fmGapLoRawDb(), rx.p.fmGapHiRawDb());
            if (cn >= 9.0 && cn <= 25.0) { offAbove += r.medRaw() - cn; ++nAbove; }
        }
        std::printf("    %5.1f   %7.2f  %7.2f    %8.2f   %8.2f\n", cn, out[0], out[1], out[2], out[3]);
        if (cn >= 9.0 && cn <= 25.0) {   // above FM threshold, below the programme / pilot-leak ceiling
            char t[96]; std::snprintf(t, sizeof t, "published = C/N above threshold, mono   (%g dB)", cn);
            check(std::fabs(out[1] - cn) <= 1.0, t, out[1], cn);
            std::snprintf(t, sizeof t, "published = C/N above threshold, stereo (%g dB)", cn);
            check(std::fabs(out[3] - cn) <= 1.0, t, out[3], cn);
        }
        if (cn <= 6.0) check(out[3] <= cn + 0.5, "below threshold it never reads HIGH (the clicks count)", out[3], cn);
        if (cn >= 35.0) check(out[3] >= 28.0, "a strong station reads strong (the pilot leak is out)", out[3], 28.0);
    }
    std::printf("      raw − C/N, mean over 9…25 dB, mono + stereo: %.2f dB (kFmGapCnDb)\n", offAbove / nAbove);

    // 2. no waterfall parameter moves it: spectrum FFT size and frame rate, and the capture rate
    std::printf("\n 2. zoom-proof: the spectrum FFT size / rate and the capture rate (C/N 15 dB, stereo)\n");
    {
        double lo = 1e9, hi = -1e9;
        struct Cfg { double fs; int fft; double fps; } cfgs[] = { {2.4e6, 512, 10}, {2.4e6, 8192, 25}, {2.4e6, 65536, 5}, {1.2e6, 2048, 10}, {2.048e6, 16384, 20} };
        for (const auto& c : cfgs) {
            Scene sc(c.fs, 300000.0, 15.0, true, 5);
            Rx rx(c.fs, 300000.0, c.fft, c.fps);
            const double m = runFor(rx, sc, 4.0, 1.0).med();
            std::printf("      fs %.3f MS/s  fft %6d  %4.0f fps: %.2f dB\n", c.fs / 1e6, c.fft, c.fps, m);
            lo = std::min(lo, m); hi = std::max(hi, m);
        }
        check(hi - lo <= 1.0, "spread across FFT sizes / rates / capture rates ≤ 1 dB", hi - lo, 1.0);
    }

    // 3. both host paths: the shared dial (capture, dial off-centre) vs a listener's channel (slice, flat 0.27)
    std::printf("\n 3. the shared dial vs a listener's own channel (C/N 12 dB, stereo)\n");
    {
        Scene a(2.4e6, -450000.0, 12.0, true, 9);
        Rx ra(2.4e6, -450000.0);
        const double shared = runFor(ra, a, 5.0, 1.0).med();
        Scene b(600000.0, 0.0, 12.0, true, 9);   // the ClientDsp's slice: 600 kS/s (chanBinsFor(200 kHz) of a 2.4 MS/s capture)
        Rx rb(600000.0, 0.0, 256, 10.0, 0.27);
        const double own = runFor(rb, b, 5.0, 1.0).med();
        std::printf("      shared %.2f dB, listener's channel %.2f dB\n", shared, own);
        check(std::fabs(shared - own) <= 1.0, "shared dial = ClientDsp channel (≤ 1 dB)", std::fabs(shared - own), 1.0);
    }

    // 4. stability: 30 s steady
    std::printf("\n 4. stability: 30 s on a steady signal, a reading every 0.1 s\n");
    for (double cn : {8.0, 20.0, 35.0}) {
        Scene sc(1.2e6, 0.0, cn, true, 11);
        Rx rx(1.2e6, 0.0);
        const Readings r = runFor(rx, sc, 31.0, 1.0);
        std::printf("      C/N %4.1f: median %.2f, max − min %.2f dB, p95 − p5 %.2f dB (%zu readings)\n", cn, r.med(), r.spread(), r.p95p5(), r.ch.size());
        char t[96]; std::snprintf(t, sizeof t, "C/N %g dB: 30 s spread (max − min) ≤ 2 dB", cn);
        check(r.spread() <= 2.0, t, r.spread(), 2.0);
    }

    // 5. a fade: 20 → 8 dB
    std::printf("\n 5. a fade 20 → 8 dB\n");
    {
        Scene sc(1.2e6, 0.0, 20.0, true, 13);
        Rx rx(1.2e6, 0.0);
        runFor(rx, sc, 3.0, 99.0);
        sc.setCn(8.0);
        double t250 = NAN, t500 = NAN;
        const int B = (int)(1.2e6 * 0.02); std::vector<cf32> x((size_t)B);
        for (int i = 1; i <= 50; ++i) {
            sc.fill(x); rx.p.feed(x.data(), B);
            if (i == 13) t250 = rx.p.chanSnrDb();
            if (i == 25) t500 = rx.p.chanSnrDb();
        }
        std::printf("      0.26 s after: %.2f dB, 0.5 s after: %.2f dB, 1 s after: %.2f dB\n", t250, t500, rx.p.chanSnrDb());
        check(t500 <= 11.0, "a fade shows within 0.5 s (≤ 3 dB above the new 8 dB)", t500, 11.0);
    }

    // 6. adjacent stations
    std::printf("\n 6. neighbours at ±200 kHz, 20 dB stronger (C/N of the wanted 20 dB, stereo)\n");
    {
        Scene sc(1.2e6, 0.0, 20.0, true, 17);
        for (double o : {-200000.0, 200000.0}) { sc.st.emplace_back((unsigned)(o > 0 ? 91 : 93), true); sc.st.back().offHz = o; sc.st.back().ampl = 10.0; }
        Rx rx(1.2e6, 0.0);
        const double m = runFor(rx, sc, 4.0, 1.0).med();
        // ★ what the listener's channel filter lets through of them IS in the audio (it is in the multiplex): a real loss,
        //   reported — but never a gain, and never the collapse the waterfall window shows (section 7)
        std::printf("      reads %.2f dB (clean: 20)\n", m);
        check(m <= 20.5 && m >= 12.0, "±200 kHz neighbours +20 dB: lower, never higher, no collapse (12…20.5)", m, 20.0);
    }

    // 7. the old estimate (waterfall window) and the RF alternative, on the SAME IQ
    std::printf("\n 7. the old waterfall-window estimate vs this, 2.4 MS/s capture, stereo, dial at +300 kHz\n");
    std::printf("      scene                         C/N    gap(new)  old@2048  old@8192  old@32768  RF meter\n");
    for (int crowd = 0; crowd < 2; ++crowd) {
        for (double cn : {8.0, 20.0, 35.0}) {
            Scene sc(2.4e6, 300000.0, cn, true, 21);
            if (crowd) for (double o : {-700000.0, -500000.0, -300000.0, -100000.0, 100000.0, 500000.0, 700000.0, 900000.0}) {
                sc.st.emplace_back((unsigned)(o / 1000 + 5000), true); sc.st.back().offHz = o; sc.st.back().ampl = 3.0;
            }
            Rx rx(2.4e6, 300000.0);
            std::vector<cf32> tap; tap.reserve((size_t)(2.4e6 * 6));
            const double g = runFor(rx, sc, 6.0, 1.0, &tap).med();
            const double o1 = oldEstimate(tap, 2.4e6, 300000.0, 2048).med();
            const double o2 = oldEstimate(tap, 2.4e6, 300000.0, 8192).med();
            const double o3 = oldEstimate(tap, 2.4e6, 300000.0, 32768).med();
            const double rf = rfMeter(tap, 2.4e6, 300000.0).med();
            std::printf("      %-28s %5.1f   %7.2f   %7.2f   %7.2f   %8.2f   %7.2f\n",
                        crowd ? "crowded (8 stations +10 dB)" : "clean", cn, g, o1, o2, o3, rf);
            static double cleanG[3]; const int ci = cn == 8.0 ? 0 : cn == 20.0 ? 1 : 2;
            if (!crowd) cleanG[ci] = g;
            else {
                char t[96]; std::snprintf(t, sizeof t, "crowded band, C/N %g: the gap figure within 4 dB of the clean band's", cn);
                check(std::fabs(g - cleanG[ci]) <= 4.0, t, g, cleanG[ci]);
            }
            if (crowd && cn == 20.0) check(o2 < cn - 6.0, "crowded band: the old waterfall window reads ≥ 6 dB LOW (the field fault)", o2, cn);
        }
    }

    // 9. a FRONT-END STEP (12-11, Stuart: "zoom in rapidly and it drops to a low dB, then it recovers") — an RTL's IF filter /
    //    centre write: the R82xx re-locks its PLL, so a few ms of the IQ are garbage (noise at the signal's power), then the
    //    carrier returns at another phase and level. The shim stamps the write on the capture and holds the pipelines' guard
    //    for kFeGuardSec (noteGainStep(0.1) on every block — smoothGainSteps), modelled here block for block.
    std::printf("\n 9. a front-end step (IF filter / centre write): burst + phase jump + level step, C/N 20 dB stereo\n");
    {
        constexpr double fs = 1.2e6, kFeGuardSec = 0.3, blk = 0.02;
        const int B = (int)std::lround(fs * blk);
        struct Ev { double at, landDelay; };
        // feeds `secs`; every event in `evs` stamps the guard at ev.at and lands (the transient) ev.landDelay later
        auto run = [&](Scene& sc, Rx& rx, double secs, const std::vector<Ev>& evs, bool note, double burstSec,
                       std::vector<double>* trace, std::vector<float>* audio = nullptr, double fadeAt = -1, double fadeTo = 0,
                       std::vector<double>* traceLo = nullptr) {
            std::vector<cf32> x((size_t)B);
            std::mt19937 rr(99); std::normal_distribution<float> gg(0.0f, 1.0f); std::uniform_real_distribution<float> uph(0.8f, 2.6f);
            double t = 0; long n0 = 0; float lvl = 1.0f, phs = 0.0f; double guardUntil = -1;
            std::vector<std::pair<long, long>> bursts;
            for (const auto& e : evs) { const long a = std::lround((e.at + e.landDelay) * fs); bursts.push_back({a, a + std::lround(burstSec * fs)}); }
            while (t < secs - 1e-9) {
                if (fadeAt >= 0 && t >= fadeAt && t < fadeAt + blk) sc.setCn(fadeTo);
                sc.fill(x);
                for (int i = 0; i < B; ++i) {
                    const long ai = n0 + i;
                    for (const auto& b : bursts) {
                        if (ai == b.first) { phs += uph(rr); lvl = lvl > 0.9f ? 0.7f : 1.0f; }
                        if (ai >= b.first && ai < b.second) x[(size_t)i] = cf32(gg(rr) * 0.7071f, gg(rr) * 0.7071f);
                    }
                    x[(size_t)i] *= std::polar(lvl, phs);
                }
                for (const auto& e : evs) if (t + blk > e.at && t <= e.at + blk) guardUntil = std::max(guardUntil, e.at + kFeGuardSec);
                if (note && t < guardUntil) rx.p.noteGainStep(0.1);
                rx.p.feed(x.data(), B);
                n0 += B; t += blk;
                if (trace) trace->push_back(rx.p.chanSnrDb());
                if (traceLo) traceLo->push_back(rx.p.fmGapLoRawDb() - RxPipeline::kFmGapCnDb);
            }
        };
        auto minAfter = [](const std::vector<double>& tr, double from, double to, double blk) {
            double m = 1e9; for (size_t i = (size_t)(from / blk); i < tr.size() && i * blk < to; ++i) if (std::isfinite(tr[i])) m = std::min(m, tr[i]); return m; };
        auto baseOf = [](const std::vector<double>& tr, double from, double to, double blk) {
            std::vector<double> v; for (size_t i = (size_t)(from / blk); i < tr.size() && i * blk < to; ++i) if (std::isfinite(tr[i])) v.push_back(tr[i]);
            std::sort(v.begin(), v.end()); return v.empty() ? NAN : v[v.size() / 2]; };
        struct Case { const char* name; std::vector<Ev> evs; double burst; };
        std::vector<Case> cases = {
            {"one step, 8 ms burst",                {{3.0, 0.0}}, 0.008},
            {"one step, 20 ms burst",               {{3.0, 0.0}}, 0.020},
            {"one step landing 0.2 s after its stamp", {{3.0, 0.2}}, 0.008},
        };
        { Case z{"rapid zoom: 6 steps 0.25 s apart", {}, 0.008}; for (int i = 0; i < 6; ++i) z.evs.push_back({3.0 + 0.25 * i, 0.03}); cases.push_back(z); }
        for (const auto& c : cases) {
            double dip[2], dipLo = 0;
            for (int note = 0; note < 2; ++note) {
                Scene sc(fs, 0.0, 20.0, true, 41); Rx rx(fs, 0.0);
                std::vector<double> tr, trLo; run(sc, rx, 7.0, c.evs, note == 1, c.burst, &tr, nullptr, -1, 0, &trLo);
                const double base = baseOf(tr, 1.5, 3.0, blk);
                dip[note] = base - minAfter(tr, 3.0, 7.0, blk);
                if (!note) dipLo = baseOf(trLo, 1.5, 3.0, blk) - minAfter(trLo, 3.0, 7.0, blk);
                if (note) { char tt[128]; std::snprintf(tt, sizeof tt, "%s — WITH the note: dip ≤ 1 dB", c.name); check(dip[1] <= 1.0, tt, dip[1], 1.0); }
            }
            std::printf("      %-42s dip without the note %5.2f dB (the 15–19 kHz gap alone %5.2f), with %4.2f dB\n", c.name, dip[0], dipLo, dip[1]);
            if (c.evs.size() == 1 && c.burst < 0.01 && c.evs[0].landDelay == 0.0)
                check(dipLo >= 2.0, "…and without the note the gap still reacts as before (the field fault reproduced)", dipLo, 2.0);
        }
        // the cap: the guard held for 5 s solid (a host that never stops stepping) and a REAL fade 20 → 8 at 3.5 s inside it
        {
            Scene sc(fs, 0.0, 20.0, true, 43); Rx rx(fs, 0.0);
            std::vector<Ev> evs; for (double e = 3.0; e < 8.0; e += 0.1) evs.push_back({e, 0.0});
            std::vector<double> tr; run(sc, rx, 9.0, evs, true, 0.0, &tr, nullptr, 3.5, 8.0);
            const double at55 = tr[(size_t)(5.5 / blk) - 1], at60 = tr[(size_t)(6.0 / blk) - 1];
            std::printf("      cap: guard solid 3…8 s, a real fade 20 → 8 dB at 3.5 s: %.2f dB at 5.5 s, %.2f at 6.0 s (held ≤ %.1f s)\n",
                        at55, at60, RxPipeline::kFmGapMaxHoldSec);
            check(at60 <= 11.0, "the cap: a real fade under endless holds shows by 2.5 s after the hold began", at60, 11.0);
        }
        // a hole (noteInputGap) with the splice's phase jump
        {
            double dip[2];
            for (int note = 0; note < 2; ++note) {
                Scene sc(fs, 0.0, 20.0, true, 47); Rx rx(fs, 0.0);
                std::vector<cf32> x((size_t)B); std::vector<double> tr; float ph = 0;
                for (int i = 0; i < 350; ++i) {
                    sc.fill(x);
                    if (i == 150) { ph = 1.9f; if (note) rx.p.noteInputGap(); }
                    for (auto& v : x) v *= std::polar(1.0f, ph);
                    rx.p.feed(x.data(), B); tr.push_back(rx.p.chanSnrDb());
                }
                dip[note] = baseOf(tr, 1.5, 3.0, blk) - minAfter(tr, 3.0, 7.0, blk);
            }
            std::printf("      a hole (a 1.9 rad splice): dip without noteInputGap %.2f dB, with %.2f dB\n", dip[0], dip[1]);
            check(dip[1] <= 1.0, "a hole told with noteInputGap: dip ≤ 1 dB", dip[1], 1.0);
        }
        // ★ AUDIO (report only): the same transient in the demodulated audio — the peak sample-to-sample step within 60 ms of
        //   the step vs the largest anywhere in the 1 s before it
        {
            Scene sc(fs, 0.0, 20.0, true, 41); Rx rx(fs, 0.0);
            std::vector<float> au; audioSink.v = &au;
            std::vector<double> tr; run(sc, rx, 4.5, {{3.0, 0.0}}, true, 0.008, &tr, &au);
            audioSink.v = nullptr;
            // the RMS of the first difference (a click is broadband: the difference lifts it over the programme) in 5 ms windows
            auto peakStep = [&](double a, double b) { double m = 0; const size_t w = 240 * 2;
                for (size_t i0 = (size_t)(a * 48000) * 2; i0 + w + 2 <= std::min(au.size(), (size_t)(b * 48000) * 2); i0 += w) {
                    double e = 0; for (size_t i = i0 + 2; i < i0 + w + 2; ++i) e += (double)(au[i] - au[i - 2]) * (au[i] - au[i - 2]);
                    m = std::max(m, std::sqrt(e / w)); }
                return m; };
            const double before = peakStep(2.0, 2.95), at = peakStep(2.95, 3.25);
            std::printf("      audio (report only): loudest 5 ms of the differenced audio %.4f in the second before, %.4f around the step (%+.1f dB)\n",
                        before, at, 20 * std::log10(at / std::max(1e-9, before)));
        }
    }

    section10();
    section11();

    // 8. cost: the gap figure itself is a log10 a call on MpxNoiseMeter's existing windows; time a WFM pipeline anyway
    {
        Scene sc(2.4e6, 300000.0, 20.0, true, 31);
        Rx rx(2.4e6, 300000.0);
        const int B = (int)(2.4e6 * 0.02); std::vector<cf32> x((size_t)B); sc.fill(x);
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 250; ++i) rx.p.feed(x.data(), B);
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("\n 8. a whole WFM pipeline at 2.4 MS/s on this machine: %.1f %% of a core (the gap figure is inside the noise)\n", s / 5.0 * 100.0);
    }

    std::printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures ? 1 : 0;
}
