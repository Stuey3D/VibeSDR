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
    cf32 next(double fs) {
        const auto& m = mpxTable(fs, stereo);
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

struct Rx {
    RxPipeline p;
    explicit Rx(double fs, double dialHz, int fftSize = 2048, double fps = 10.0, double flatFrac = 0.45) {
        RxPipeline::Callbacks cb{}; cb.audio = &Sink::audio;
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

int main() {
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
