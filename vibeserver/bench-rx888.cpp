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
//
// ★★ rx888-multicore (12-08): --workers N|auto splits the converter (vibe_rx888_dsp.h SlicePool), --fft-workers N|auto
//    the shared FFT (Channelizer::setParallel) — the server's defaults are 3 each (auto = every core but one, ≤ 3).
//    --prio gives the threads the server's ranks, --profile splits rx-conv into convert / half-band / queue copy (with
//    --workers 0). The kernel section prints the split stage and the split FFT FLAT OUT (wall = latency per buffer,
//    CPU = the true cost incl. the split's overhead) — the figures to trust on a Mac, whose real-time per-thread % moves
//    ±30 % with core type and clock; and the NEON half-band variants (8 accumulators; FMA) as MEASUREMENT ONLY.
//
// ★★ ON A PI 5 / PI 4 / PI 500 (64-bit Raspberry Pi OS — the RX888 is not built for 32-bit), natively, from a checkout
//    of this branch (sudo apt install g++ if it is missing; ~2 min on a Pi 5, ~4 on a Pi 4; ~300 MB RAM):
//      c++ -O3 -std=c++17 -pthread -I android/app/src/main/cpp vibeserver/bench-rx888.cpp \
//          android/app/src/main/cpp/vibedsp/*.cpp android/app/src/main/cpp/vibedsp/third_party/pffft/pffft.c \
//          android/app/src/main/cpp/vibedsp/third_party/kissfft/kiss_fft*.c -o bench-rx888
//    (generic armv8-a, the same as the shipped arm64 server — no -mcpu.) Then, with nobody listening on that box:
//      nice -n 10 ./bench-rx888 --rates 64.8,129.6 --listeners 0,10 --seconds 5 --workers 0 --fft-workers 0
//      nice -n 10 ./bench-rx888 --no-kernel --rates 64.8,129.6 --listeners 0,10 --seconds 5 --workers 3 --fft-workers 3
//      nice -n 10 ./bench-rx888 --no-kernel --rates 64.8 --listeners 0 --seconds 5 --workers 0 --profile
//    The second line's "hottest" column is the pass/fail (≤ 70 % of a core, no drops). --prio needs root or
//    CAP_SYS_NICE on Linux (it falls back silently), so leave it off on the Pi unless run as the service user.
//    Cross-building from the Mac needs an aarch64 Linux sysroot; the native build above is the simple way.
// Silent. Memory: the 0.125 s test signal (16 MB at 64.8, 32 MB at 129.6) plus the bounded queues.
#include "vibe_listener_queue.h"
#include "vibe_rx888_dsp.h"
#include "vibedsp/vibedsp.h"
#include "vibedsp/vibe_denormals.h"
#include "vibe_thread.h"   // ★ --prio: the server's ranks (vibeIqThread / vibeAudioThread)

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
#include <pthread.h>
#if defined(__APPLE__)
#  include <mach/mach.h>
#endif

using cf32 = std::complex<float>;
using namespace vibe;

static double wall() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static double tcpu() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
/** ★ rx888-multicore: CPU seconds of ANOTHER thread (the converter's workers), read from the measuring thread. */
struct ThreadClock {
#if defined(__APPLE__)
    mach_port_t port = MACH_PORT_NULL;
    void self() { port = pthread_mach_thread_np(pthread_self()); }
    double read() const {
        if (port == MACH_PORT_NULL) return 0;
        thread_basic_info_data_t bi{}; mach_msg_type_number_t c = THREAD_BASIC_INFO_COUNT;
        if (thread_info(port, THREAD_BASIC_INFO, (thread_info_t)&bi, &c) != KERN_SUCCESS) return 0;
        return bi.user_time.seconds + bi.user_time.microseconds * 1e-6 + bi.system_time.seconds + bi.system_time.microseconds * 1e-6;
    }
#else
    clockid_t id{}; bool ok = false;
    void self() { ok = pthread_getcpuclockid(pthread_self(), &id) == 0; }
    double read() const { if (!ok) return 0; timespec t{}; clock_gettime(id, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
#endif
};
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
static int g_workers = 0;     // ★ rx888-multicore: converter workers (RealToComplex::setThreads); 0 = the single thread
static int g_slice = 8192;    // pairs per slice
static bool g_prio = false;   // --prio: the server's thread ranks (Mac: real-time; Linux: nice −20/−19 where allowed)
static bool g_alloc = false;  // --alloc: a fresh vector per IQ buffer (the bench before 12-08); default recycles, as the server's takeIqBuf
static bool g_profile = false;// --profile: the converter's time split into convert / half-band / queue copy (single thread only)
static rx888dsp::Simd g_simd = rx888dsp::Simd::Auto;
static ThreadClock g_wclk[64]; static std::atomic<int> g_wn{0};
static int g_fftWorkers = 0;  // ★ rx888-multicore: Channelizer::setParallel workers for the shared FFT (rx-front)
static ThreadClock g_fclk[64]; static std::atomic<int> g_fn{0};
static void fftWorkerInit(int i, void*) {
    char nm[16]; std::snprintf(nm, sizeof nm, "rx-front-w%d", i);
    if (g_prio) vibeAudioThread(nm); else { name(nm); vibeFlushDenormals(); }
    g_fclk[i].self(); g_fn.fetch_add(1);
}
static void workerInit(int i, void*) {
    char nm[16]; std::snprintf(nm, sizeof nm, "rx-conv-w%d", i);
    if (g_prio) vibeIqThread(nm); else { name(nm); vibeFlushDenormals(); }
    g_wclk[i].self(); g_wn.fetch_add(1);
}

struct Figures {
    double handoff = 0;   // ★ the front end's time posting to (and waking) the listeners, % of a core
    double usb = 0, conv = 0, front = 0, perListener = 0, listeners = 0, process = 0, hottest = 0;
    double workers = 0, workerMax = 0;                 // ★ rx888-multicore: the converter's workers, total and hottest
    double fWorkers = 0, fWorkerMax = 0;               // ★ the shared FFT's workers
    double pSplit = 0, pFir = 0, pCopy = 0;            // --profile: rx-conv's parts
    double fFft = 0, fCopy = 0, fRow = 0;              // rx-front's parts: the FFT (+ block assembly), the listeners' copy, the waterfall row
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
            const std::string nm = "rx-lis-" + std::to_string(i);
            if (g_prio) vibeAudioThread(nm.c_str()); else { name(nm.c_str()); vibeFlushDenormals(); }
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

    std::atomic<double> cUsb{0}, cConv{0}, cFront{0}, cHand{0}, cFCopy{0}, cFRow{0}, cPSplit{0}, cPFir{0}, cPCopy{0};
    // ★ the server recycles its IQ vectors (takeIqBuf / recycleIqLocked); the bench did not — a 1 MB vector made and
    //   freed every 4 ms, page-faulted fresh each time, on the converter's own thread. --alloc keeps the old behaviour.
    std::mutex fm; std::vector<std::vector<cf32>> freeIq;
    auto iqTake = [&](size_t n) { std::vector<cf32> v; { std::lock_guard<std::mutex> lk(fm); if (!freeIq.empty()) { v = std::move(freeIq.back()); freeIq.pop_back(); } } v.resize(n); return v; };
    auto iqRecycle = [&](std::vector<cf32>&& v) { std::lock_guard<std::mutex> lk(fm); if (freeIq.size() < 64) freeIq.push_back(std::move(v)); };
    // ── rx-front ──
    std::thread front([&] {
        if (g_prio) vibeAudioThread("rx-front"); else { name("rx-front"); vibeFlushDenormals(); }
        g_fn = 0;
        if (g_fftWorkers > 0) { chan.setParallel(g_fftWorkers, &fftWorkerInit, nullptr); while (g_fn.load() < g_fftWorkers) std::this_thread::yield(); }
        std::vector<float> row((size_t)fftSize);
        const double blockRate = outRate / (double)chan.hop();
        const int decim = std::max(1, (int)std::lround(blockRate / 80.0));
        int wd = 0; volatile float sink = 0;
        std::vector<cf32> buf;
        double tCopy = 0, tRow = 0;
        while (iq.pop(buf)) {
            if (!feOnly) chan.feed(buf.data(), (int)buf.size(), [&](const cf32* bins, int nb) {
                if (!lis.empty()) {
                    const double c0 = tcpu();
                    Blk b; b.bins = std::make_shared<std::vector<cf32>>(bins, bins + nb); b.index = chan.blockIndex();
                    const double h0 = wall();
                    for (auto& L : lis) L->q.push(b);
                    cHand.store(cHand.load(std::memory_order_relaxed) + (wall() - h0), std::memory_order_relaxed);
                    tCopy += tcpu() - c0;
                }
                if (++wd >= decim) {
                    const double c0 = tcpu();
                    wd = 0;
                    const int half = nb / 2; const float scale = 1.0f / ((float)nb * (float)nb);
                    for (int i = 0; i < nb; ++i) { const cf32& c = bins[(i + half) % nb]; row[(size_t)i] = 10.0f * std::log10((c.real() * c.real() + c.imag() * c.imag()) * scale + 1e-30f); }
                    sink = sink + row[(size_t)nb / 3];
                    tRow += tcpu() - c0;
                }
            });
            cFront.store(tcpu(), std::memory_order_relaxed);
            cFCopy.store(tCopy, std::memory_order_relaxed); cFRow.store(tRow, std::memory_order_relaxed);
            if (!g_alloc) iqRecycle(std::move(buf));
        }
        cFront.store(tcpu());
        (void)sink;
    });
    // ── rx-conv ──
    std::thread conv([&] {
        if (g_prio) vibeIqThread("rx-conv"); else { name("rx-conv"); vibeFlushDenormals(); }
        rx888dsp::RealToComplex r2c(rx888dsp::kTaps, rx888dsp::kBeta, simd);
        r2c.setRandomiser(true);
        r2c.setSlicePairs(g_slice);
        g_wn = 0;
        if (g_workers > 0) { r2c.setThreads(g_workers, &workerInit, nullptr); while (g_wn.load() < g_workers) std::this_thread::yield(); }
        std::vector<float> out(xferSamples + 64);
        rx888dsp::Stats st;
        // --profile: the stage by hand (RealToComplex::pairs, single thread), timed in its parts
        const std::vector<float> pg = rx888dsp::designHalfband(rx888dsp::kTaps, rx888dsp::kBeta);
        const int pL = (int)pg.size(), pD = ((2 * pL - 1 - 1) / 2 + 1) / 2;
        std::vector<float> peb(xferSamples / 2 + pL + 64, 0.f), pob(xferSamples / 2 + pL + 64, 0.f);
        uint64_t ppair = 0; double tS = 0, tF = 0, tC = 0;
        const rx888dsp::Simd psimd = r2c.simd();
        for (;;) {
            int idx = -1;
            { std::unique_lock<std::mutex> lk(qm);
              qcv.wait(lk, [&] { return !ready.empty() || usbDone.load(); });
              if (ready.empty()) break;
              idx = ready.front(); ready.pop_front(); }
            int n;
            if (g_profile) {   // xferSamples is even: no carry
                const int np = (int)xferSamples / 2;
                const double c0 = tcpu();
                rx888dsp::splitConvert(psimd, bufs[(size_t)idx].data(), np, peb.data() + (pL - 1), pob.data() + pD, (int)(ppair & 1), true, st);
                const double c1 = tcpu();
                rx888dsp::fir(psimd, pg.data(), pL, peb.data(), pob.data(), np, out.data());
                std::memmove(peb.data(), peb.data() + np, sizeof(float) * (size_t)(pL - 1));
                std::memmove(pob.data(), pob.data() + np, sizeof(float) * (size_t)pD);
                ppair += (uint64_t)np;
                tS += c1 - c0; tF += tcpu() - c1; n = np;
            } else n = r2c.process(bufs[(size_t)idx].data(), (int)xferSamples, out.data(), st);
            { std::lock_guard<std::mutex> lk(qm); freeList.push_back(idx); }
            const double c2 = tcpu();
            std::vector<cf32> v = g_alloc ? std::vector<cf32>((size_t)n) : iqTake((size_t)n);   // enqueueIqFloat: one copy into the queue
            std::memcpy(v.data(), out.data(), sizeof(cf32) * (size_t)n);
            iq.push(std::move(v));
            tC += tcpu() - c2;
            cConv.store(tcpu(), std::memory_order_relaxed);
            cPSplit.store(tS, std::memory_order_relaxed); cPFir.store(tF, std::memory_order_relaxed); cPCopy.store(tC, std::memory_order_relaxed);
        }
        cConv.store(tcpu());
    });
    // ── rx-usb (paced) ──
    double t0c[16] = {0}, t1c[16] = {0}; double p0 = 0, p1 = 0;
    double w0c[64] = {0}, w1c[64] = {0}, f0c[64] = {0}, f1c[64] = {0};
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
                t0c[4] = cFCopy.load(); t0c[5] = cFRow.load(); t0c[6] = cPSplit.load(); t0c[7] = cPFir.load(); t0c[8] = cPCopy.load();
                for (int i = 1; i <= g_workers; ++i) w0c[i] = g_wclk[i].read();
                for (int i = 1; i <= g_fftWorkers; ++i) f0c[i] = g_fclk[i].read();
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
        t1c[4] = cFCopy.load(); t1c[5] = cFRow.load(); t1c[6] = cPSplit.load(); t1c[7] = cPFir.load(); t1c[8] = cPCopy.load();
        for (int i = 1; i <= g_workers; ++i) w1c[i] = g_wclk[i].read();
        for (int i = 1; i <= g_fftWorkers; ++i) f1c[i] = g_fclk[i].read();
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
    F.fCopy = 100 * (t1c[4] - t0c[4]) / meas; F.fRow = 100 * (t1c[5] - t0c[5]) / meas; F.fFft = F.front - F.fCopy - F.fRow;
    F.pSplit = 100 * (t1c[6] - t0c[6]) / meas; F.pFir = 100 * (t1c[7] - t0c[7]) / meas; F.pCopy = 100 * (t1c[8] - t0c[8]) / meas;
    for (int i = 1; i <= g_workers; ++i) {
        const double p = 100 * (w1c[i] - w0c[i]) / meas;
        F.workers += p; F.workerMax = std::max(F.workerMax, p);
        if (p > F.hottest) { F.hottest = p; F.hottestName = "conv-w"; }
    }
    for (int i = 1; i <= g_fftWorkers; ++i) {
        const double p = 100 * (f1c[i] - f0c[i]) / meas;
        F.fWorkers += p; F.fWorkerMax = std::max(F.fWorkerMax, p);
        if (p > F.hottest) { F.hottest = p; F.hottestName = "front-w"; }
    }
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

#if defined(VIBE_RX_NEON)
/* ★★ MEASUREMENT ONLY — NOT ADOPTED (12-08, awaiting Stuart): two NEON half-band variants, timed beside today's so a
 *  Pi run reports them too. (a) 8 accumulators of 4 lanes, still vadd/vmul — the SAME per-output summation order, so
 *  bit-identical to today's (checked below); (b) 8 accumulators with FUSED multiply-add — fewer instructions, but each
 *  product is no longer rounded before the add: the output differs from today's in the last bit (~1e-7) and from the
 *  SSE2/AVX2/scalar paths, so the tests could no longer compare paths bit for bit. */
static void firNeon8(const float* g, int L, const float* eb, const float* ob, int n, float* out, bool fma) {
    const int H = L / 2; int m = 0;
    for (; m + 32 <= n; m += 32) {
        float32x4_t a[8]; for (auto& x : a) x = vdupq_n_f32(0);
        const float* p = eb + m;
        for (int k = 0; k < H; ++k) {
            const float32x4_t c = vdupq_n_f32(g[k]); const float* q = p + L - 1 - k;
            if (fma) { for (int j = 0; j < 8; ++j) a[j] = vfmaq_f32(a[j], c, vaddq_f32(vld1q_f32(p + k + 4 * j), vld1q_f32(q + 4 * j))); }
            else     { for (int j = 0; j < 8; ++j) a[j] = vaddq_f32(a[j], vmulq_f32(c, vaddq_f32(vld1q_f32(p + k + 4 * j), vld1q_f32(q + 4 * j)))); }
        }
        for (int j = 0; j < 8; ++j) { float32x4x2_t iq; iq.val[0] = a[j]; iq.val[1] = vld1q_f32(ob + m + 4 * j); vst2q_f32(out + 2 * (m + 4 * j), iq); }
    }
    if (m < n) rx888dsp::firScalar(g, L, eb + m, ob + m, n - m, out + 2 * m);
}
static void firVariants() {
    const auto g = rx888dsp::designHalfband(rx888dsp::kTaps, rx888dsp::kBeta); const int L = (int)g.size(), n = 131072;
    std::vector<float> eb((size_t)n + L + 64), ob((size_t)n + 64), o0((size_t)2 * n), o1((size_t)2 * n), o2((size_t)2 * n);
    std::mt19937 r(1); std::uniform_real_distribution<float> u(-1, 1); for (auto& v : eb) v = u(r); for (auto& v : ob) v = u(r);
    auto best = [&](int which, std::vector<float>& o) {
        double b = 1e9;
        for (int rep = 0; rep < 20; ++rep) {
            const double c0 = tcpu();
            if (which == 0) rx888dsp::fir(rx888dsp::Simd::Neon, g.data(), L, eb.data(), ob.data(), n, o.data());
            else firNeon8(g.data(), L, eb.data(), ob.data(), n, o.data(), which == 2);
            b = std::min(b, tcpu() - c0);
        }
        return b;
    };
    const double t0 = best(0, o0), t1 = best(1, o1), t2 = best(2, o2);
    double md = 0; for (size_t i = 0; i < o0.size(); i += 2) md = std::max(md, (double)std::fabs(o0[i] - o2[i]));
    const double perS = 64.8e6 / 2 / n;   // transfers a second at 64.8 MS/s
    std::printf("\n== MEASUREMENT ONLY, NOT ADOPTED: the NEON half-band, one 512 KB transfer, one thread (%% of a core at 64.8 MS/s)\n");
    std::printf("   today (4 accumulators, mul + add)        %.3f ms  %5.1f %%\n", t0 * 1e3, 100 * t0 * perS);
    std::printf("   8 accumulators, mul + add                 %.3f ms  %5.1f %%  bit-identical to today: %s\n", t1 * 1e3, 100 * t1 * perS, o0 == o1 ? "yes" : "NO");
    std::printf("   8 accumulators, FUSED multiply-add        %.3f ms  %5.1f %%  max |diff| vs today %.1e (NOT bit-identical)\n", t2 * 1e3, 100 * t2 * perS, md);
}
#endif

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
        else if (a == "--workers" && i + 1 < argc) { const std::string w = argv[++i]; g_workers = w == "auto" ? rx888dsp::defaultWorkers() : std::max(0, std::min(63, std::atoi(w.c_str()))); }
        else if (a == "--fft-workers" && i + 1 < argc) { const std::string w = argv[++i]; g_fftWorkers = w == "auto" ? rx888dsp::defaultWorkers() : std::max(0, std::min(63, std::atoi(w.c_str()))); }
        else if (a == "--slice" && i + 1 < argc) g_slice = std::max(256, std::atoi(argv[++i]));
        else if (a == "--prio") g_prio = true;
        else if (a == "--alloc") g_alloc = true;
        else if (a == "--profile") g_profile = true;
        else if (a == "--simd" && i + 1 < argc) { const std::string v = argv[++i];
            g_simd = v == "scalar" ? rx888dsp::Simd::Scalar : v == "sse2" ? rx888dsp::Simd::Sse2 : v == "avx2" ? rx888dsp::Simd::Avx2 : v == "neon" ? rx888dsp::Simd::Neon : rx888dsp::Simd::Auto;
            if (!rx888dsp::simdAvailable(g_simd)) g_simd = rx888dsp::Simd::Auto; }
        else { std::printf("bench-rx888 [--rates 64.8,129.6] [--listeners 0,1,10] [--seconds 3] [--no-kernel] [--no-batch]\n"
                           "            [--workers N|auto] [--fft-workers N|auto] [--slice PAIRS] [--prio] [--alloc] [--profile] [--simd scalar|neon|sse2|avx2]\n"); return 2; }
    }
    if (g_profile && g_workers > 0) { std::printf("--profile times the single-thread stage: use it with --workers 0\n"); return 2;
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
        // ★ rx888-multicore: the SPLIT stage flat out, 512 KB transfers as the driver hands them over — the WALL time a
        //   buffer takes (the latency that must stay under the 4.05 ms between transfers) and the CPU it costs in all
        //   (the split's overhead: re-converted slice edges, wake-ups, the wait), against the single thread.
        std::printf("\n== the stage split over workers, flat out (%s, 512 KB transfers, slice %d pairs)\n",
                    rx888dsp::simdName(g_simd == rx888dsp::Simd::Auto ? rx888dsp::bestSimd() : g_simd), g_slice);
        std::printf("   %-8s %14s %16s %18s\n", "workers", "wall / buffer", "CPU / buffer", "CPU per s @64.8");
        const std::vector<int16_t> x2 = hfBand(64.8e6, 0.125);
        const int xs = 262144;
        std::vector<int> wl = { 0, 1, 3, 7 };
        if (g_workers > 0 && g_workers != 1 && g_workers != 3 && g_workers != 7) wl.push_back(g_workers);
        for (int w : wl) {
            rx888dsp::RealToComplex r(rx888dsp::kTaps, rx888dsp::kBeta, g_simd);
            r.setSlicePairs(g_slice);
            if (w > 0) r.setThreads(w, g_prio ? &workerInit : nullptr, nullptr);
            if (g_prio) vibeIqThread("bench-main");
            std::vector<float> out((size_t)xs + 64);
            rx888dsp::Stats st;
            const int nb = (int)(x2.size() / xs);
            double bestWall = 1e9, bestCpu = 1e9;
            for (int rep = 0; rep < 7; ++rep) {
                const double w0 = wall(), c0 = pcpu();
                for (int k = 0; k < nb; ++k) r.process(x2.data() + (size_t)k * xs, xs, out.data(), st);
                const double dw = (wall() - w0) / nb, dc = (pcpu() - c0) / nb;
                if (rep) { bestWall = std::min(bestWall, dw); bestCpu = std::min(bestCpu, dc); }   // rep 0 warms
            }
            std::printf("   %-8d %11.3f ms %13.3f ms %16.1f %%\n", w, bestWall * 1e3, bestCpu * 1e3, 100 * bestCpu * 64.8e6 / xs);
        }
        // ★ the shared FFT (Channelizer, 32768 points) the same way: one converter buffer (131072 complex = 5⅓ blocks)
        std::printf("\n== the shared 32768-pt FFT, blocks side by side (Channelizer::setParallel), flat out\n");
        std::printf("   %-8s %14s %16s %18s\n", "workers", "wall / buffer", "CPU / buffer", "CPU per s @64.8");
        {
            const int nc = 131072, reps = 48;
            std::vector<cf32> iqb((size_t)nc);
            std::mt19937 rr(7); std::normal_distribution<float> gg(0.f, 0.1f);
            for (auto& v : iqb) v = cf32(gg(rr), gg(rr));
            for (int w : wl) {
                vibedsp::Channelizer ch(32768);
                if (w > 0) ch.setParallel(w, g_prio ? &fftWorkerInit : nullptr, nullptr);
                volatile float sinkv = 0;
                double bestWall = 1e9, bestCpu = 1e9;
                for (int rep = 0; rep < 6; ++rep) {
                    const double w0 = wall(), c0 = pcpu();
                    for (int k = 0; k < reps; ++k) ch.feed(iqb.data(), nc, [&](const cf32* b, int) { sinkv = sinkv + b[5].real(); });
                    const double dw = (wall() - w0) / reps, dc = (pcpu() - c0) / reps;
                    if (rep) { bestWall = std::min(bestWall, dw); bestCpu = std::min(bestCpu, dc); }
                }
                // a buffer at 64.8 MS/s = 131072 complex at 32.4 MS/s → 247 buffers a second
                std::printf("   %-8d %11.3f ms %13.3f ms %16.1f %%\n", w, bestWall * 1e3, bestCpu * 1e3, 100 * bestCpu * 32.4e6 / nc);
            }
        }
    }

#if defined(VIBE_RX_NEON)
    if (kernel) firVariants();
#endif
    // ── 2. the whole front end in real time ──
    std::printf("\n== real time: USB intake → converter → shared FFT → listeners (USB 2.7 kHz), %.0f s each\n", seconds);
    std::printf("   converter: %s, %d worker%s (slice %d pairs)%s%s%s\n", rx888dsp::simdName(g_simd == rx888dsp::Simd::Auto ? rx888dsp::bestSimd() : g_simd),
                g_workers, g_workers == 1 ? "" : "s", g_slice, g_prio ? ", server thread ranks (--prio)" : "",
                g_alloc ? ", a fresh IQ vector per buffer (--alloc)" : ", IQ vectors recycled (as the server)", g_profile ? ", --profile" : "");
    std::printf("   shared FFT: %d worker%s (Channelizer::setParallel)\n", g_fftWorkers, g_fftWorkers == 1 ? "" : "s");
    std::printf("   listener wake: %s\n", g_batch ? "BATCHED (~25 ms a wake — the server since 2026-11-30)" : "every block (--no-batch)");
    std::printf("   %-9s %4s | %7s %7s %8s %8s %9s | %8s %8s | %-9s | %s\n", "ADC rate", "lis", "rx-usb", "rx-conv", "rx-front", "handoff",
                "per-lis", "process", "hottest", "thread", "drops usb/iq/lis");
    bool allOk = true;
    for (double fs : rates) {
        std::vector<int16_t> sig = hfBand(fs, 0.125);
        for (int n : ns) {
            const Figures F = run(fs, n, sig, 0.7, seconds, g_simd, false);
            const bool ok = F.hottest <= 70.0 && F.usbDrops == 0 && F.iqDrops == 0 && F.lisDrops == 0 && !F.behind;
            allOk &= ok || fs > 100e6;
            std::printf("   %5.1f MS/s %4d | %6.1f%% %6.1f%% %7.1f%% %7.2f%% %8.2f%% | %7.1f%% %7.1f%% | %-9s | %ld/%ld/%ld%s%s\n",
                        fs / 1e6, n, F.usb, F.conv, F.front, F.handoff, F.perListener, F.process, F.hottest, F.hottestName.c_str(),
                        F.usbDrops, F.iqDrops, F.lisDrops, F.behind ? " BEHIND" : "", ok ? "" : "  ✗");
            if (g_workers > 0)
                std::printf("   %21s  conv workers ×%d: %.1f%% in all, hottest %.1f%%  → converter total %.1f%%\n", "", g_workers,
                            F.workers, F.workerMax, F.conv + F.workers);
            if (g_profile)
                std::printf("   %21s  rx-conv = convert+split %.1f%% · half-band %.1f%% · queue copy %.1f%% · rest %.1f%%\n", "",
                            F.pSplit, F.pFir, F.pCopy, F.conv - F.pSplit - F.pFir - F.pCopy);
            std::printf("   %21s  rx-front = FFT+assembly %.1f%% · listeners' block copy %.1f%% · waterfall row %.1f%%\n", "",
                        F.fFft, F.fCopy, F.fRow);
            if (g_fftWorkers > 0)
                std::printf("   %21s  FFT workers ×%d: %.1f%% in all, hottest %.1f%%  → front end total %.1f%%\n", "", g_fftWorkers,
                            F.fWorkers, F.fWorkerMax, F.front + F.fWorkers);
            std::fflush(stdout);
        }
    }
    std::printf("\npeak RSS %.1f MB. A pass = the hottest thread ≤ 70 %% of one core and nothing dropped (the server benchmark's rule).\n",
                rssMaxKB() / 1024.0);
    return allOk ? 0 : 1;
}
