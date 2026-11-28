// bench-unlocked-bank.cpp — b98 PROTOTYPE MEASURE: an UNLOCKED radio (moving centre, an RTL) run DIRECT (today) vs on
// the SHARED ka9q-style bank (vibe_unlocked_bank.h), driving the REAL vibedsp code with synthetic IQ. Standalone: no
// radio, no server, silent, one thread (every vibedsp worker thread is off by default, so thread CPU time is the cost).
//
// Scenarios, each reported as % of ONE core for real-time capture at the rate:
//   direct        today's shared dial: ONE RxPipeline at the capture rate — the windowed display FFT at the engine
//                 rate (fps × FFT_AVG), the one shared zoom view (ZoomSpectrum::Direct: full-rate NCO + FIR cascade),
//                 the audio DDC + demod. N listeners on a shared dial share all of it (one view for everybody).
//   direct-indep  what INDEPENDENT zoom would cost done the DIRECT way: + (N−1) more full-rate ZoomSpectrum::Direct.
//   shared        the bank: one continuous Channelizer (wide row from it) + N independent view slices, each a small
//                 inverse FFT + a ZoomSpectrum at the channel rate; audio still on a full-rate pipeline with its own
//                 display FFT and zoom OFF (= the shim prototype, phase 1).
//   shared-slice  the same with the AUDIO from a slice too (a pipeline at the channel rate, as a locked radio's
//                 listener has) — the end state, no full-rate DDC left at all.
//   +skim         a CW skimmer's 48 kHz segment: DIRECT = its own Channelizer over the capture (vibe_wide_tap.h — what
//                 a one-pipeline radio runs today, here at the bank's size); SHARED = one more extract from the bank.
// Also: the retune-continuity check (frames emitted per second of capture across a 1 kHz-step sweep and jumps — must
// equal the idle count exactly, no skipped / doubled frames) for both methods.
//
//   build (Mac):  c++ -O3 -std=c++17 -I android/app/src/main/cpp -I android/app/src/main/cpp/vibedsp \
//                   -I android/app/src/main/cpp/vibedsp/third_party/kissfft vibeserver/bench-unlocked-bank.cpp \
//                   $(sed -n 's/^\([a-z_]*\.cpp\)$/android\/app\/src\/main\/cpp\/vibedsp\/\1/p' android/app/src/main/cpp/vibedsp/SOURCES) \
//                   android/app/src/main/cpp/vibedsp/third_party/kissfft/kiss_fft.c android/app/src/main/cpp/vibedsp/third_party/kissfft/kiss_fftr.c \
//                   android/app/src/main/cpp/vibedsp/third_party/pffft/pffft.c -lpthread -o bench-unlocked-bank
//   run:          nice -n 19 ./bench-unlocked-bank [seconds=8] [rate=all|2400000] [fft=auto|32768] [fps=20] [quick]
//
// ★★ MEASURED 2026-11-28 (b98-shared-unlocked), 2.4 MS/s, bank 32768 (73 Hz bins), 20 fps, % of ONE core, 0/1/3/10 listeners:
//                              Pi 500 (A76, nice 19, box at load ~11)   Pi 2 (A7 900 MHz, armhf -marm)      Mac M5 Pro
//   direct (shared view)       16.5  27.3  27.0  25.2                   145  221  218  214                  0.66 1.71 1.78 1.72
//   direct-indep (N views)     15.3  26.6  42.0  87.0                   134  214  330  727                  0.74 1.85 3.51 9.87
//   shared-slice               18.4  21.7  29.0  48.3                   202  228  277  408                  1.19 1.35 1.89 3.05
//   direct-indep + skimmer     35.3  45.5  60.9 110.1                   263  348  468  852                  1.34 2.41 3.92 8.95
//   shared-slice + skimmer     19.8  22.9  29.2  45.8                   196  220  281  411                  1.26 1.47 1.91 3.12
//   idle floor 2 fps, 0 lis    direct 2.9 / shared 14.3                 direct 15.8 / shared 129            0.09 / 0.65
//   ★ The bank's fixed price is the continuous forward FFT (98/s at 2.4 MS/s) — paid with NOBODY connected, where the
//     DIRECT display FFT drops to the idle floor's 8/s. On the Pi 2 that FFT alone is ~1.3 cores: a 32k bank at 2.4 MS/s
//     cannot run on one thread there (see the quick sizing runs in the b98 report).
//   ★ Retune continuity, every box: steady / 1 kHz-per-50 ms sweep / 300 kHz jumps = the SAME frame count both ways;
//     the bank's frame gaps are quantised by its hop (10.2 ms at 2.4 MS/s): 41-55 ms vs DIRECT's 48-55 ms at 20 fps.
#include "vibe_unlocked_bank.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <time.h>
#include <vector>

using vibedsp::cf32;

static double threadCpu() {
    timespec ts; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}
static int fftSizeForRate(double rate) {   // the shim's, verbatim
    double want = rate / 75.0; int s = 4096;
    while (s < (int)want && s < 32768) s *= 2;
    return s;
}

struct Iq {
    std::vector<cf32> v;
    explicit Iq(double fs, double secs) {
        v.resize((size_t)(fs * secs));
        std::mt19937 rng(7); std::normal_distribution<float> g(0.0f, 0.02f);
        const double tones[] = {-700e3, -125e3, 12.5e3, 13.1e3, 300e3, 810e3};
        std::vector<double> ph(6, 0.0);
        for (size_t i = 0; i < v.size(); ++i) {
            float re = g(rng), im = g(rng);
            for (int k = 0; k < 6; ++k) { const float a = k == 2 ? 0.05f : 0.01f; re += a * (float)std::cos(ph[k]); im += a * (float)std::sin(ph[k]);
                                          ph[k] += 2 * M_PI * tones[k] / fs; }
            v[i] = cf32(re, im);
        }
    }
};

static constexpr int kBlock = 16384;   // one feed — an RTL's USB transfer is 8-16 k samples
static constexpr int FFT_AVG = 4;

struct Counts { long long wide = 0, zoom = 0, audio = 0; };
static void cbWide(void* c, const float*, int) { ((Counts*)c)->wide++; }
static void cbZoom(void* c, const float*, int) { ((Counts*)c)->zoom++; }
static void cbAudio(void* c, const float*, int, int, int) { ((Counts*)c)->audio++; }

struct Cfg { double fs; int fft; double fps; double secs; double spanHz = 20000; double bwHz = 12500; };

// ── DIRECT ──
static double runDirect(const Cfg& c, const Iq& iq, int listeners, bool indep, bool skim, bool zoomOn = true) {
    Counts k;
    vibedsp::RxPipeline rx;
    vibedsp::RxPipeline::Callbacks cb{}; cb.ctx = &k; cb.spectrum = &cbWide; cb.zoomSpectrum = &cbZoom; cb.audio = &cbAudio;
    rx.start(c.fs, c.fft, c.fps * FFT_AVG, 48000, cb);
    rx.setTune(12.5e3, vibedsp::RxPipeline::Mode::NFM, c.bwHz);
    rx.setZoomBins(1024);
    if (listeners > 0 && zoomOn) rx.setZoomView(10e3, c.spanHz, c.fps);
    if (listeners == 0) rx.setSpectrumOnly(true);
    std::vector<std::unique_ptr<vibedsp::ZoomSpectrum>> extra;
    if (indep) for (int i = 1; i < listeners; ++i) {
        extra.emplace_back(new vibedsp::ZoomSpectrum(c.fs, vibedsp::ZoomSpectrum::Method::Direct, 1024));
        extra.back()->configure(-200e3 + i * 37e3, c.spanHz * (1 + (i % 3)), c.fps);
    }
    std::unique_ptr<vibedsp::Channelizer> sk; std::vector<cf32> skBuf; vibedsp::Channelizer::ExtractCtx skCtx;
    const int skBins = 1024;
    if (skim) { sk.reset(new vibedsp::Channelizer(c.fft)); skBuf.resize(skBins); }
    long long zf = 0;
    auto onZ = [&](const float*, int) { zf++; };
    const size_t total = (size_t)(c.fs * c.secs);
    const double t0 = threadCpu();
    for (size_t done = 0; done < total; done += kBlock) {
        const size_t at = done % (iq.v.size() - kBlock);
        rx.feed(iq.v.data() + at, kBlock);
        for (auto& z : extra) z->feed(iq.v.data() + at, kBlock, onZ);
        if (sk) sk->feed(iq.v.data() + at, kBlock, [&](const cf32* b, int) { sk->extract(b, 4000, skBins, skBuf.data(), skCtx, sk->blockIndex()); });
    }
    return 100.0 * (threadCpu() - t0) / c.secs;
}

// ── SHARED ──
static double runShared(const Cfg& c, const Iq& iq, int listeners, bool audioSlice, bool skim, long long* viewFrames = nullptr) {
    Counts k;
    vibe::UnlockedBank bank;
    bank.configure(c.fs, c.fft, c.fps * FFT_AVG);
    long long wideRows = 0, vf = 0;
    bank.onWide([&](const float*, int, double, bool) { wideRows++; });
    bank.onView([&](int, const float*, int, double, double) { vf++; });
    for (int i = 0; i < listeners; ++i) bank.setView(i, 100e6 + (i == 0 ? 10e3 : -200e3 + i * 37e3), c.spanHz * (1 + (i % 3)), 1024, c.fps);
    // the audio
    vibedsp::RxPipeline rx;
    vibedsp::RxPipeline::Callbacks cb{}; cb.ctx = &k; cb.audio = &cbAudio;
    std::vector<cf32> aSlice; vibedsp::Channelizer::ExtractCtx aCtx; int aBins = 0;
    if (listeners > 0) {
        if (audioSlice) {
            const double need = std::max(c.bwHz * 2.5, 24000.0);
            aBins = 64; while (aBins < c.fft && c.fs * aBins / c.fft < need) aBins <<= 1;
            rx.start(c.fs * aBins / c.fft, 1024, c.fps, 48000, cb);
            rx.setTune(0.0, vibedsp::RxPipeline::Mode::NFM, c.bwHz);
            aSlice.resize(aBins);
        } else {
            rx.start(c.fs, c.fft, c.fps * FFT_AVG, 48000, cb);   // no spectrum / zoom callbacks = display off
            rx.setTune(12.5e3, vibedsp::RxPipeline::Mode::NFM, c.bwHz);
        }
    }
    std::vector<cf32> skBuf(1024); vibedsp::Channelizer::ExtractCtx skCtx;
    const int aCb = (int)std::lround(12.5e3 / (c.fs / c.fft));
    if (skim || (listeners > 0 && audioSlice))
        bank.onBlock([&](const cf32* b, int, long long bi, double) {
            if (skim) bank.channelizer()->extract(b, 4000, 1024, skBuf.data(), skCtx, bi);
            if (listeners > 0 && audioSlice) { const int g = bank.channelizer()->extract(b, aCb, aBins, aSlice.data(), aCtx, bi); if (g > 0) rx.feed(aSlice.data(), g); }
        });
    const size_t total = (size_t)(c.fs * c.secs);
    const double t0 = threadCpu();
    for (size_t done = 0; done < total; done += kBlock) {
        const size_t at = done % (iq.v.size() - kBlock);
        bank.feed(iq.v.data() + at, kBlock, 100e6);
        if (listeners > 0 && !audioSlice) rx.feed(iq.v.data() + at, kBlock);
    }
    const double pct = 100.0 * (threadCpu() - t0) / c.secs;
    if (viewFrames) *viewFrames = vf;
    return pct;
}

// ── retune continuity: frames per second of capture, steady vs sweeping vs jumping ──
struct Cont { long long frames = 0; double minGap = 1e9, maxGap = 0; int centreErrs = 0; };
static Cont contShared(const Cfg& c, const Iq& iq, int pattern) {
    vibe::UnlockedBank bank; bank.configure(c.fs, c.fft, c.fps * FFT_AVG);
    Cont r; long long samplesIn = 0; double last = -1; double rf = 100e6;
    double viewHz = 100e6 + 10e3;   // shared VFO: the view rides with the dial in a sweep (pattern 1), stays put in a jump
    bank.onView([&](int, const float*, int, double built, double) {
        const double t = samplesIn / c.fs;
        if (last >= 0) { r.minGap = std::min(r.minGap, t - last); r.maxGap = std::max(r.maxGap, t - last); }
        last = t; r.frames++;
        if (std::fabs(built - viewHz) > c.fs / c.fft) r.centreErrs++;   // built centre within a bank bin of the view
    });
    bank.setView(0, viewHz, c.spanHz, 1024, c.fps);
    const size_t total = (size_t)(c.fs * c.secs);
    for (size_t done = 0; done < total; done += kBlock) {
        const size_t at = done % (iq.v.size() - kBlock);
        const double ts = done / c.fs;
        if (pattern == 1) { rf = 100e6 + 1000.0 * std::floor(ts / 0.05); viewHz = rf + 10e3; bank.setView(0, viewHz, c.spanHz, 1024, c.fps); }
        if (pattern == 2) { rf = 100e6 + ((int)(ts / 0.5) % 2 ? 300e3 : 0.0); }   // the centre jumps under a fixed view
        bank.feed(iq.v.data() + at, kBlock, rf);
        samplesIn += kBlock;
    }
    return r;
}
static Cont contDirect(const Cfg& c, const Iq& iq, int pattern) {
    vibedsp::ZoomSpectrum z(c.fs, vibedsp::ZoomSpectrum::Method::Direct, 1024);
    Cont r; long long samplesIn = 0; double last = -1;
    z.configure(10e3, c.spanHz, c.fps);
    const size_t total = (size_t)(c.fs * c.secs);
    for (size_t done = 0; done < total; done += kBlock) {
        const size_t at = done % (iq.v.size() - kBlock);
        const double ts = done / c.fs;
        if (pattern == 2) { const double o = ((int)(ts / 0.5) % 2 ? -290e3 : 10e3); if (o != z.offsetHz()) z.configure(o, c.spanHz, c.fps); }
        if (pattern == 1) { const double o = 10e3 - 1000.0 * std::floor(ts / 0.05); if (o != z.offsetHz()) z.configure(o, c.spanHz, c.fps); }
        z.feed(iq.v.data() + at, kBlock, [&](const float*, int) {
            const double t = samplesIn / c.fs;
            if (last >= 0) { r.minGap = std::min(r.minGap, t - last); r.maxGap = std::max(r.maxGap, t - last); }
            last = t; r.frames++;
        });
        samplesIn += kBlock;
    }
    return r;
}

int main(int argc, char** argv) {
    const double secs = argc > 1 ? std::atof(argv[1]) : 8.0;
    std::vector<double> rates = {2400000, 2560000, 3200000};
    if (argc > 2 && std::string(argv[2]) != "all") rates = {std::atof(argv[2])};
    const int fftForce = argc > 3 && std::string(argv[3]) != "auto" ? std::atoi(argv[3]) : 0;
    const double fps = argc > 4 ? std::atof(argv[4]) : 20.0;
    const bool quick = argc > 5 && std::string(argv[5]) == "quick";   // ★ the Pi 2's sizing run: direct, shared-slice, idle
    std::printf("bench-unlocked-bank: %.0f s of capture per run, %g fps, 20 kHz deep-zoom views, NFM audio; %% of ONE core\n", secs, fps);
    for (double fs : rates) {
        Cfg c{fs, fftForce ? fftForce : fftSizeForRate(fs), fps, secs};
        Iq iq(fs, 1.0);
        std::printf("\n== %.3f MS/s, bank FFT %d (%.1f Hz bins, %.0f blocks/s) ==\n", fs / 1e6, c.fft, fs / c.fft,
                    fs / (c.fft - c.fft / vibedsp::Channelizer::OVERLAP_DIV));
        std::printf("%-26s %8s %8s %8s %8s\n", "scenario", "0 lis", "1 lis", "3 lis", "10 lis");
        auto row = [&](const char* name, auto fn) {
            std::printf("%-26s", name);
            for (int n : {0, 1, 3, 10}) { std::printf(" %7.2f%%", fn(n)); std::fflush(stdout); }
            std::printf("\n");
        };
        row("direct (shared view)",       [&](int n) { return runDirect(c, iq, n, false, false); });
        if (!quick) row("direct, keep-sharp OFF",     [&](int n) { return runDirect(c, iq, n, false, false, false); });
        if (!quick) row("direct-indep (N views)",     [&](int n) { return runDirect(c, iq, n, true, false); });
        if (!quick) row("shared (audio full-rate)",   [&](int n) { return runShared(c, iq, n, false, false); });
        row("shared-slice (audio slice)", [&](int n) { return runShared(c, iq, n, true, false); });
        if (!quick) row("direct-indep + skimmer",     [&](int n) { return runDirect(c, iq, n, true, true); });
        if (!quick) row("shared-slice + skimmer",     [&](int n) { return runShared(c, iq, n, true, true); });
        {   Cfg ci = c; ci.fps = 2.0;   // the idle floor: nobody connected
            std::printf("%-26s %7.2f%% (direct)  %7.2f%% (shared)\n", "idle floor 2 fps, 0 lis", runDirect(ci, iq, 0, false, false), runShared(ci, iq, 0, false, false)); }
        // continuity
        Cfg cc = c; cc.secs = std::min(secs, 6.0);
        const char* pn[] = {"steady", "sweep 1 kHz/50 ms", "jump 300 kHz/0.5 s"};
        for (int p = 0; p < (quick ? 0 : 3); ++p) {
            const Cont s = contShared(cc, iq, p), d = contDirect(cc, iq, p);
            std::printf("continuity %-20s shared %lld frames gap %.4f-%.4f s, centre errs %d | direct %lld frames gap %.4f-%.4f s\n",
                        pn[p], s.frames, s.minGap, s.maxGap, s.centreErrs, d.frames, d.minGap, d.maxGap);
        }
    }
    return 0;
}
