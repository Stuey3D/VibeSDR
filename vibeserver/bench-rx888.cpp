// bench-rx888 — the RX888 front end on THIS machine, without a radio (V12, 2026-11-30 — docs/v12/RX888.md).
//
// Feeds int16 REAL samples at 64.8 and 129.6 MS/s, in real time, through the whole front end the driver and the server
// would run, and reports each thread's share of one core:
//   · rx-usb   (stands in for vibe-rx888-usb, the reaper): a 512 KB transfer every 4.05 ms copied into a pool buffer
//              (usbfs copies each completed URB to the user buffer in the reaping thread), queued for the converter,
//              the oldest dropped when the converter is behind — the driver's own policy;
//   · rx-conv  (vibe-rx888): de-randomise + clip count + fs/4 + half-band ÷2 (vibe_rx888_dsp.h, the best SIMD here),
//              then the copy into the server's bounded IQ queue (enqueueIqFloat's job — a quarter-second bound);
//   · rx-front (vibe-dsp, the locked-range front end): the shared forward FFT (Channelizer at the server's
//              fftSizeForRate — 32768 points), each block copied once and posted to every listener, and the wide
//              waterfall row at 80 rows a second;
//   · rx-lis-N (each listener's own thread): its channel cut from the block (Channelizer::extract at chanBinsFor) and
//              its RxPipeline (USB, 2.7 kHz). Opus is not linked here — add ~1 % a listener for the encode.
// Standalone on purpose (vibedsp + our headers only), so it cross-builds for another machine in one command:
//   c++ -O3 -std=c++17 -pthread -I android/app/src/main/cpp vibeserver/bench-rx888.cpp \
//       android/app/src/main/cpp/vibedsp/*.cpp android/app/src/main/cpp/vibedsp/third_party/pffft/pffft.c \
//       android/app/src/main/cpp/vibedsp/third_party/kissfft/kiss_fft*.c -o bench-rx888
//   run: nice -n 10 ./bench-rx888 [--rates 64.8,129.6] [--listeners 0,1,10] [--seconds 3]
// Silent. Memory: the 0.125 s test signal (16 MB at 64.8, 32 MB at 129.6) plus the bounded queues.
#include "vibe_listener_queue.h"
#include "vibe_rx888_dsp.h"
#include "vibedsp/vibedsp.h"
#include "vibedsp/vibe_denormals.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <sys/resource.h>
#include <thread>
#include <time.h>
#include <vector>
#if defined(__linux__)
#  include <pthread.h>
#endif

using cf32 = std::complex<float>;
using namespace vibe;

static double wall() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static double tcpu() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static double pcpu() { rusage r{}; getrusage(RUSAGE_SELF, &r); return r.ru_utime.tv_sec + r.ru_utime.tv_usec * 1e-6 + r.ru_stime.tv_sec + r.ru_stime.tv_usec * 1e-6; }
static long rssMaxKB() { rusage r{}; getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
    return r.ru_maxrss / 1024;
#else
    return r.ru_maxrss;
#endif
}
static void name(const char* n) {
#if defined(__APPLE__)
    pthread_setname_np(n);
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), n);
#endif
}
/** The server's own geometry (local_sdr_shim.cpp fftSizeForRate / chanBinsFor, as vibe_benchmark_wide.h restates it). */
static int fftSizeForRate(double rate) { int s = 4096; while (s < (int)(rate / 75.0) && s < 32768) s *= 2; return s; }
static int chanBinsFor(double rate, int fftSize, double bwHz) {
    const double need = std::max(bwHz * 2.5, 24000.0);
    int b = 64;
    while (b < fftSize && rate * (double)b / (double)fftSize < need) b <<= 1;
    return std::min(b, fftSize);
}

/** One bounded hand-off queue: drops the OLDEST when full, and counts it (the server's queues do the same). */
template <class T> struct BQ {
    std::mutex m; std::condition_variable cv; std::deque<T> q; size_t cap = 8, held = 0; long dropped = 0; bool stop = false;
    size_t (*weight)(const T&) = nullptr;
    size_t batch = 1; int waitMs = 50;   // ★ the server's batched wake (vibe_listener_queue.h) — listeners only
    void push(T v) {
        bool wake;
        { std::lock_guard<std::mutex> lk(m);
          const size_t w = weight ? weight(v) : 1;
          while (!q.empty() && held + w > cap) { held -= weight ? weight(q.front()) : 1; q.pop_front(); ++dropped; }
          held += w; q.push_back(std::move(v));
          wake = vibe::listenerWakeDue(q.size(), batch); }
        if (wake) cv.notify_one();
    }
    bool popAll(std::deque<T>& out) {
        std::unique_lock<std::mutex> lk(m);
        for (;;) {
            if (batch <= 1) cv.wait(lk, [&] { return stop || !q.empty(); });
            else cv.wait_for(lk, std::chrono::milliseconds(waitMs), [&] { return stop || q.size() >= batch; });
            if (stop && q.empty()) return false;
            if (!q.empty()) break;
        }
        out.swap(q); held = 0;
        return true;
    }
    bool pop(T& v) {
        std::unique_lock<std::mutex> lk(m);
        cv.wait(lk, [&] { return stop || !q.empty(); });
        if (q.empty()) return false;
        v = std::move(q.front()); q.pop_front(); held -= weight ? weight(v) : 1;
        return true;
    }
    void close() { { std::lock_guard<std::mutex> lk(m); stop = true; } cv.notify_all(); }
};

/** A busy HF band as the ADC would see it: ~40 carriers from LF to 30 MHz (whole cycles in the loop, so it repeats
 *  seamlessly), AM-ish level spread, noise; peak about −8 dBFS; RANDOMISED as the ADC would send it. */
static std::vector<int16_t> hfBand(double fs, double seconds) {
    const size_t n = (size_t)std::llround(fs * seconds);
    std::vector<float> acc(n, 0.0f);
    std::mt19937 rng(42);
    std::normal_distribution<float> g(0.f, 1.f);
    for (auto& v : acc) v = 0.004f * g(rng);
    const double base = 1.0 / seconds;   // Hz per whole cycle in the loop
    for (int k = 0; k < 40; ++k) {
        const double f = std::round((0.2e6 + k * 0.74e6 + 0.01e6 * (k % 7)) / base) * base;
        const float a = 0.02f * (float)std::pow(0.85, k % 9);
        const double w = 2.0 * M_PI * f / fs, ph = 0.37 * k;
        for (size_t i = 0; i < n; ++i) acc[i] += a * (float)std::cos(w * (double)i + ph);
    }
    std::vector<int16_t> o(n);
    for (size_t i = 0; i < n; ++i) {
        const float v = std::max(-1.0f, std::min(1.0f, acc[i]));
        o[i] = rx888dsp::derand((int16_t)std::lround(v * 32767.0f));   // ★ the randomiser is its own inverse
    }
    return o;
}

static bool g_batch = true;   // --no-batch: one block per wake, as before 2026-11-30

struct Figures {
    double handoff = 0;   // ★ the front end's time posting to (and waking) the listeners, % of a core
    double usb = 0, conv = 0, front = 0, perListener = 0, listeners = 0, process = 0, hottest = 0;
    std::string hottestName;
    long usbDrops = 0, iqDrops = 0, lisDrops = 0; bool behind = false;
};

static Figures run(double fs, int nListeners, const std::vector<int16_t>& sig, double warm, double meas, rx888dsp::Simd simd,
                   bool feOnly) {
    Figures F;
    const double outRate = fs / 2;
    const int fftSize = fftSizeForRate(outRate);
    const int chanBins = chanBinsFor(outRate, fftSize, 2700.0);
    const double chanRate = outRate * chanBins / fftSize;
    const size_t xferSamples = 512 * 1024 / 2;
    const int pool = (fs > 100e6 ? 24 : 16) + 8;

    // the driver's buffers
    std::vector<std::vector<int16_t>> bufs((size_t)pool, std::vector<int16_t>(xferSamples));
    std::mutex qm; std::condition_variable qcv; std::deque<int> ready; std::vector<int> freeList;
    for (int i = 0; i < pool; ++i) freeList.push_back(i);
    std::atomic<bool> running{true}, usbDone{false};
    long usbDrops = 0;

    // the server's IQ queue — a quarter-second bound
    BQ<std::vector<cf32>> iq; iq.weight = [](const std::vector<cf32>& v) { return v.size(); };
    iq.cap = std::max<size_t>(262144, (size_t)(outRate * 0.25));

    struct Blk { std::shared_ptr<std::vector<cf32>> bins; long long index = 0; };
    struct Lis { BQ<Blk> q; vibedsp::RxPipeline pipe; vibedsp::Channelizer::ExtractCtx ectx; std::vector<cf32> slice; std::thread th;
                 std::atomic<double> cpu{0}; int centreBin = 0; };
    std::vector<std::unique_ptr<Lis>> lis;
    vibedsp::Channelizer chan(fftSize);
    const double binHz = outRate / fftSize;
    const double freqs[] = { 3.573e6, 7.074e6, 10.136e6, 14.074e6, 18.100e6, 21.074e6, 24.915e6, 28.074e6, 5.357e6, 1.836e6 };
    for (int i = 0; i < nListeners; ++i) {
        auto L = std::make_unique<Lis>();
        {   const int hop = fftSize - fftSize / vibedsp::Channelizer::OVERLAP_DIV;
            L->q.batch = g_batch ? listenerBatchBlocks(outRate, hop) : 1;
            L->q.cap = listenerQueueCap(outRate, hop, L->q.batch);
            L->q.waitMs = listenerBatchWaitMs(outRate, hop, L->q.batch); }
        L->slice.resize((size_t)chanBins);
        const double f = freqs[i % 10] + 1000.0 * (i / 10);
        L->centreBin = (int)std::lround((f - fs / 4) / binHz);
        vibedsp::RxPipeline::Callbacks cb;
        cb.audio = [](void*, const float*, int, int, int) {};
        if (g_batch) L->pipe.setDemodQueueDepth(kListenerDemodDepth);   // ★ as the server's listener pipelines
        L->pipe.start(chanRate, 1024, 10.0, 48000, cb);
        L->pipe.setTune(0.0, vibedsp::RxPipeline::Mode::SSB_USB, 2700.0);
        Lis* lp = L.get();
        L->th = std::thread([lp, &chan, chanBins, i] {
            const std::string nm = "rx-lis-" + std::to_string(i); name(nm.c_str());
            vibeFlushDenormals();
            std::deque<Blk> batch;
            while (lp->q.popAll(batch)) {
                for (const Blk& b : batch) {
                    const int got = chan.extract(b.bins->data(), lp->centreBin, chanBins, lp->slice.data(), lp->ectx, b.index);
                    if (got > 0) lp->pipe.feed(lp->slice.data(), got);
                }
                batch.clear();
                lp->cpu.store(tcpu(), std::memory_order_relaxed);
            }
            lp->cpu.store(tcpu());
        });
        lis.push_back(std::move(L));
    }

    std::atomic<double> cUsb{0}, cConv{0}, cFront{0}, cHand{0};
    // ── rx-front ──
    std::thread front([&] {
        name("rx-front"); vibeFlushDenormals();
        std::vector<float> row((size_t)fftSize);
        const double blockRate = outRate / (double)chan.hop();
        const int decim = std::max(1, (int)std::lround(blockRate / 80.0));
        int wd = 0; volatile float sink = 0;
        std::vector<cf32> buf;
        while (iq.pop(buf)) {
            if (!feOnly) chan.feed(buf.data(), (int)buf.size(), [&](const cf32* bins, int nb) {
                if (!lis.empty()) {
                    Blk b; b.bins = std::make_shared<std::vector<cf32>>(bins, bins + nb); b.index = chan.blockIndex();
                    const double h0 = wall();
                    for (auto& L : lis) L->q.push(b);
                    cHand.store(cHand.load(std::memory_order_relaxed) + (wall() - h0), std::memory_order_relaxed);
                }
                if (++wd >= decim) {
                    wd = 0;
                    const int half = nb / 2; const float scale = 1.0f / ((float)nb * (float)nb);
                    for (int i = 0; i < nb; ++i) { const cf32& c = bins[(i + half) % nb]; row[(size_t)i] = 10.0f * std::log10((c.real() * c.real() + c.imag() * c.imag()) * scale + 1e-30f); }
                    sink = sink + row[(size_t)nb / 3];
                }
            });
            cFront.store(tcpu(), std::memory_order_relaxed);
        }
        cFront.store(tcpu());
        (void)sink;
    });
    // ── rx-conv ──
    std::thread conv([&] {
        name("rx-conv"); vibeFlushDenormals();
        rx888dsp::RealToComplex r2c(rx888dsp::kTaps, rx888dsp::kBeta, simd);
        r2c.setRandomiser(true);
        std::vector<float> out(xferSamples + 64);
        rx888dsp::Stats st;
        for (;;) {
            int idx = -1;
            { std::unique_lock<std::mutex> lk(qm);
              qcv.wait(lk, [&] { return !ready.empty() || usbDone.load(); });
              if (ready.empty()) break;
              idx = ready.front(); ready.pop_front(); }
            const int n = r2c.process(bufs[(size_t)idx].data(), (int)xferSamples, out.data(), st);
            { std::lock_guard<std::mutex> lk(qm); freeList.push_back(idx); }
            std::vector<cf32> v((size_t)n);                         // enqueueIqFloat: one copy into the queue
            std::memcpy(v.data(), out.data(), sizeof(cf32) * (size_t)n);
            iq.push(std::move(v));
            cConv.store(tcpu(), std::memory_order_relaxed);
        }
        cConv.store(tcpu());
    });
    // ── rx-usb (paced) ──
    double t0c[8] = {0}, t1c[8] = {0}; double p0 = 0, p1 = 0;
    std::vector<double> l0((size_t)nListeners), l1((size_t)nListeners);
    std::thread usb([&] {
        name("rx-usb");
        const size_t total = sig.size();
        size_t pos = 0;
        const double w0 = wall(); double fed = 0; bool measuring = false;
        while (fed < warm + meas) {
            if (!measuring && fed >= warm) {
                measuring = true;
                t0c[0] = cUsb.load(); t0c[1] = cConv.load(); t0c[2] = cFront.load(); t0c[3] = cHand.load(); p0 = pcpu();
                for (int i = 0; i < nListeners; ++i) l0[(size_t)i] = lis[(size_t)i]->cpu.load();
            }
            int idx = -1;
            { std::lock_guard<std::mutex> lk(qm);
              if (!freeList.empty()) { idx = freeList.back(); freeList.pop_back(); }
              else if (!ready.empty()) { idx = ready.front(); ready.pop_front(); ++usbDrops; } }
            if (idx >= 0) {
                int16_t* d = bufs[(size_t)idx].data();
                size_t left = xferSamples, o = 0;
                while (left) { const size_t c = std::min(left, total - pos); std::memcpy(d + o, sig.data() + pos, c * 2); pos = (pos + c) % total; o += c; left -= c; }
                { std::lock_guard<std::mutex> lk(qm); ready.push_back(idx); }
                qcv.notify_one();
            }
            fed += (double)xferSamples / fs;
            cUsb.store(tcpu(), std::memory_order_relaxed);
            const double ahead = fed - (wall() - w0);
            if (ahead > 0) std::this_thread::sleep_for(std::chrono::microseconds((long long)(ahead * 1e6)));
            else if (ahead < -0.05) F.behind = true;
        }
        t1c[0] = cUsb.load(); t1c[1] = cConv.load(); t1c[2] = cFront.load(); t1c[3] = cHand.load(); p1 = pcpu();
        for (int i = 0; i < nListeners; ++i) l1[(size_t)i] = lis[(size_t)i]->cpu.load();
    });
    usb.join();
    usbDone = true; qcv.notify_all();
    conv.join();
    iq.close(); front.join();
    for (auto& L : lis) { L->q.close(); L->th.join(); }
    F.usb = 100 * (t1c[0] - t0c[0]) / meas; F.conv = 100 * (t1c[1] - t0c[1]) / meas; F.front = 100 * (t1c[2] - t0c[2]) / meas;
    F.process = 100 * (p1 - p0) / meas;
    F.handoff = 100 * (t1c[3] - t0c[3]) / meas;
    for (int i = 0; i < nListeners; ++i) {
        const double p = 100 * (l1[(size_t)i] - l0[(size_t)i]) / meas;
        F.listeners += p;
        if (p > F.hottest) { F.hottest = p; F.hottestName = "listener"; }
    }
    F.perListener = nListeners ? F.listeners / nListeners : 0;
    const std::pair<double, const char*> th[] = { { F.usb, "rx-usb" }, { F.conv, "rx-conv" }, { F.front, "rx-front" } };
    for (auto& t : th) if (t.first > F.hottest) { F.hottest = t.first; F.hottestName = t.second; }
    F.usbDrops = usbDrops; F.iqDrops = iq.dropped;
    for (auto& L : lis) F.lisDrops += L->q.dropped;
    for (auto& L : lis) L->pipe.stop();
    return F;
}

int main(int argc, char** argv) {
    std::vector<double> rates = { 64.8e6, 129.6e6 };
    std::vector<int> ns = { 0, 1, 10 };
    double seconds = 3.0;
    bool kernel = true;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto list = [&](const char* s) { std::vector<double> v; std::string t; for (const char* p = s;; ++p) { if (*p == ',' || !*p) { if (!t.empty()) v.push_back(std::atof(t.c_str())); t.clear(); if (!*p) break; } else t += *p; } return v; };
        if (a == "--rates" && i + 1 < argc) { rates.clear(); for (double r : list(argv[++i])) rates.push_back(r < 1000 ? r * 1e6 : r); }
        else if (a == "--listeners" && i + 1 < argc) { ns.clear(); for (double r : list(argv[++i])) ns.push_back((int)r); }
        else if (a == "--seconds" && i + 1 < argc) seconds = std::max(1.0, std::atof(argv[++i]));
        else if (a == "--no-kernel") kernel = false;
        else if (a == "--no-batch") g_batch = false;
        else { std::printf("bench-rx888 [--rates 64.8,129.6] [--listeners 0,1,10] [--seconds 3] [--no-kernel] [--no-batch]\n"); return 2; }
    }
    const unsigned cores = std::thread::hardware_concurrency();
    std::printf("bench-rx888: %u hardware threads, best SIMD here: %s, half-band %d taps\n", cores,
                rx888dsp::simdName(rx888dsp::bestSimd()), rx888dsp::kTaps);

    // ── 1. the kernels alone (one thread, flat out): the converter's cost per real second of samples ──
    if (kernel) {
        std::printf("\n== kernel cost, one thread flat out — %% of one core per real second of input\n");
        const std::vector<int16_t> x = hfBand(64.8e6, 0.0625);
        for (auto s : { rx888dsp::Simd::Scalar, rx888dsp::Simd::Sse2, rx888dsp::Simd::Avx2, rx888dsp::Simd::Neon }) {
            if (!rx888dsp::simdAvailable(s)) continue;
            rx888dsp::RealToComplex r(rx888dsp::kTaps, rx888dsp::kBeta, s);
            std::vector<float> out(x.size() + 64);
            rx888dsp::Stats st;
            const size_t chunk = 262144;
            double best = 1e9;
            for (int rep = 0; rep < 5; ++rep) {
                const double c0 = tcpu();
                for (size_t p = 0; p + chunk <= x.size(); p += chunk) r.process(x.data() + p, (int)chunk, out.data(), st);
                best = std::min(best, tcpu() - c0);
            }
            const double perSec = best / ((double)(x.size() / chunk * chunk) / 64.8e6);
            // split + convert alone
            std::vector<float> e(chunk / 2), o(chunk / 2);
            double bs = 1e9;
            for (int rep = 0; rep < 5; ++rep) {
                const double c0 = tcpu();
                for (size_t p = 0; p + chunk <= x.size(); p += chunk) rx888dsp::splitConvert(s, x.data() + p, (int)chunk / 2, e.data(), o.data(), 0, true, st);
                bs = std::min(bs, tcpu() - c0);
            }
            const double splitPerSec = bs / ((double)(x.size() / chunk * chunk) / 64.8e6);
            std::printf("   %-7s convert+split %5.1f %%  whole stage %5.1f %% at 64.8 MS/s  (%5.1f %% at 129.6)\n",
                        rx888dsp::simdName(s), 100 * splitPerSec, 100 * perSec, 200 * perSec);
        }
    }

    // ── 2. the whole front end in real time ──
    std::printf("\n== real time: USB intake → converter → shared FFT → listeners (USB 2.7 kHz), %.0f s each\n", seconds);
    std::printf("   listener wake: %s\n", g_batch ? "BATCHED (~25 ms a wake — the server since 2026-11-30)" : "every block (--no-batch)");
    std::printf("   %-9s %4s | %7s %7s %8s %8s %9s | %8s %8s | %-9s | %s\n", "ADC rate", "lis", "rx-usb", "rx-conv", "rx-front", "handoff",
                "per-lis", "process", "hottest", "thread", "drops usb/iq/lis");
    bool allOk = true;
    for (double fs : rates) {
        std::vector<int16_t> sig = hfBand(fs, 0.125);
        for (int n : ns) {
            const Figures F = run(fs, n, sig, 0.7, seconds, rx888dsp::Simd::Auto, false);
            const bool ok = F.hottest <= 70.0 && F.usbDrops == 0 && F.iqDrops == 0 && F.lisDrops == 0 && !F.behind;
            allOk &= ok || fs > 100e6;
            std::printf("   %5.1f MS/s %4d | %6.1f%% %6.1f%% %7.1f%% %7.2f%% %8.2f%% | %7.1f%% %7.1f%% | %-9s | %ld/%ld/%ld%s%s\n",
                        fs / 1e6, n, F.usb, F.conv, F.front, F.handoff, F.perListener, F.process, F.hottest, F.hottestName.c_str(),
                        F.usbDrops, F.iqDrops, F.lisDrops, F.behind ? " BEHIND" : "", ok ? "" : "  ✗");
            std::fflush(stdout);
        }
    }
    std::printf("\npeak RSS %.1f MB. A pass = the hottest thread ≤ 70 %% of one core and nothing dropped (the server benchmark's rule).\n",
                rssMaxKB() / 1024.0);
    return allOk ? 0 : 1;
}
