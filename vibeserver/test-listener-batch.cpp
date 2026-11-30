// ★★★ A LISTENER IS WOKEN ONCE PER ~25 ms OF BLOCKS, AND HEARS EXACTLY WHAT IT DID (2026-11-30).
//
// Stuart: "we need to make sure each listener is their own thread so that multicore chips especially the pi can cope".
// Every listener already had its own thread (ClientDsp::th); what still landed on the ONE shared thread (vibe-dsp) per
// listener was its WAKE — a notify on every channelizer block, 1318 a second each at 32.4 MS/s. vibe_listener_queue.h
// now batches it (handBlockToListeners / clientThread). Pinned here:
//   1. the policy: whole blocks within 25 ms at every rate, never fewer than one; the old ~40 ms of slack on top;
//   2. NO WAKE IS LOST: a producer posting in bursts and pauses, stopping mid-batch, to a consumer running the shim's
//      own wait/swap loop — every block arrives, in order, and a stranded tail is taken by the wait's deadline;
//   3. THE AUDIO IS THE SAME SAMPLES: a WFM stereo listener and an NFM listener, cut from the shared FFT and demodulated
//      by the real RxPipeline, fed (a) block by block on one thread, (b) through the threaded queue one block a wake (as
//      before) and (c) batched — and (d, e) both again with the demodulator on its own worker (every multi-core server),
//      the batched one through the listener's deep demod queue — the PCM of all five compared bit for bit.
// Silent: no audio device, PCM is only hashed and compared. Bounded: 0.3 s of 8 MS/s test signal (~19 MB).
#include "vibe_listener_queue.h"
#include "vibedsp.h"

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
#include <thread>
#include <vector>

using cf32 = std::complex<float>;
static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("   %s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}
static int fftSizeForRate(double rate) { int s = 4096; while (s < (int)(rate / 75.0) && s < 32768) s *= 2; return s; }
static int hopFor(double rate) { const int n = fftSizeForRate(rate); return n - n / 4; }

/** The shim's hand-off, restated with the policy functions it calls (handBlockToListeners + clientThread). */
template <class T> struct Handoff {
    std::mutex qm; std::condition_variable qcv; std::deque<T> q;
    size_t batch = 1, cap = 4; int waitMs = 50; bool run = true; long dropped = 0; long wakes = 0;
    void post(T v) {
        bool wake;
        { std::lock_guard<std::mutex> lk(qm);
          if (q.size() >= cap) { q.pop_front(); ++dropped; }
          q.push_back(std::move(v));
          wake = vibe::listenerWakeDue(q.size(), batch); }
        if (wake) { ++wakes; qcv.notify_one(); }
    }
    void stop() { { std::lock_guard<std::mutex> lk(qm); run = false; } qcv.notify_all(); }
    /** clientThread's wait: false = stopped. */
    bool take(std::deque<T>& out) {
        for (;;) {
            std::unique_lock<std::mutex> lk(qm);
            const size_t want = std::max<size_t>(1, batch);
            if (want <= 1) qcv.wait(lk, [&] { return !q.empty() || !run; });
            else if (!qcv.wait_for(lk, std::chrono::milliseconds(waitMs), [&] { return q.size() >= want || !run; }) && q.empty())
                continue;
            if (!run) return false;
            out.swap(q);
            return true;
        }
    }
};

/** A broadcast FM station at `offset`: a 1 kHz tone L, 400 Hz R, 19 kHz pilot, 75 kHz deviation, a little noise. */
static std::vector<cf32> fmStation(double fs, size_t n, double offset) {
    std::vector<cf32> x(n);
    std::mt19937 rng(7); std::normal_distribution<float> g(0.f, 0.01f);
    double ph = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / fs;
        const double l = std::sin(2 * M_PI * 1000 * t), r = std::sin(2 * M_PI * 400 * t);
        const double mpx = 0.45 * (l + r) + 0.1 * std::sin(2 * M_PI * 19000 * t) + 0.45 * (l - r) * std::sin(2 * M_PI * 38000 * t);
        ph += 2 * M_PI * (offset + 75000.0 * mpx) / fs;
        if (ph > M_PI) ph -= 2 * M_PI; else if (ph < -M_PI) ph += 2 * M_PI;
        x[i] = cf32((float)(0.5 * std::cos(ph)) + g(rng), (float)(0.5 * std::sin(ph)) + g(rng));
    }
    return x;
}

struct Pcm { std::vector<float> v; };
static void onAudio(void* ctx, const float* pcm, int frames, int ch, int) {
    auto* p = (Pcm*)ctx; p->v.insert(p->v.end(), pcm, pcm + (size_t)frames * ch);
}
struct Blk { std::shared_ptr<std::vector<cf32>> bins; long long index = 0; };

/** One listener's chain over `blocks`: mode 0 = synchronous, 1 = threaded one block a wake, 2 = threaded and batched. */
static std::vector<float> listen(const std::vector<Blk>& blocks, int fftSize, double fs, int centreBin, int chanBins,
                                 vibedsp::RxPipeline::Mode mode, double bw, int how, long* wakesOut, int splitDepth = 0) {
    vibedsp::Channelizer chan(fftSize);   // extract() reads only the geometry; the blocks come from the shared one
    Pcm pcm;
    vibedsp::RxPipeline pipe;
    vibedsp::RxPipeline::Callbacks cb; cb.ctx = &pcm; cb.audio = onAudio;
    const double chanRate = fs * chanBins / fftSize;
    if (splitDepth > 0) { pipe.setDemodThread(true); pipe.setDemodQueueDepth(splitDepth); }   // ★ every multi-core server's way
    pipe.start(chanRate, 1024, 10.0, 48000, cb);
    pipe.setTune(0.0, mode, bw);
    vibedsp::Channelizer::ExtractCtx ectx;
    std::vector<cf32> slice((size_t)chanBins);
    auto one = [&](const Blk& b) {
        const int got = chan.extract(b.bins->data(), centreBin, chanBins, slice.data(), ectx, b.index);
        if (got > 0) pipe.feed(slice.data(), got);
    };
    if (how == 0) { for (const auto& b : blocks) one(b); }
    else {
        Handoff<Blk> h;
        const int hop = fftSize - fftSize / 4;
        h.batch = how == 2 ? vibe::listenerBatchBlocks(fs, hop) : 1;
        h.cap = blocks.size() + 1;            // ★ content only: nothing may drop (the drop rule is test-listener-queue's)
        h.waitMs = vibe::listenerBatchWaitMs(fs, hop, h.batch);
        std::thread th([&] { std::deque<Blk> got; while (h.take(got)) { for (const auto& b : got) one(b); got.clear(); } });
        std::mt19937 rng(3);
        for (size_t i = 0; i < blocks.size(); ++i) {
            h.post(blocks[i]);
            if (rng() % 7 == 0) std::this_thread::sleep_for(std::chrono::microseconds(rng() % 400));
        }
        // let the tail drain (the wait's deadline takes a partial batch), then stop
        const auto t0 = std::chrono::steady_clock::now();
        for (;;) {
            { std::lock_guard<std::mutex> lk(h.qm); if (h.q.empty()) break; }
            if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(5)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));   // the last batch being worked through
        h.stop(); th.join();
        if (wakesOut) *wakesOut = h.wakes;
    }
    pipe.stop();
    return pcm.v;
}

int main() {
    unsetenv("VIBE_DSP_THREADS"); unsetenv("VIBE_DEMOD_THREAD"); unsetenv("VIBE_SPEC_THREAD");

    std::printf("── 1. the policy: whole blocks within 25 ms, ≥ 1; the ~40 ms slack on top ──\n");
    const double rates[] = { 250000, 912000, 2048000, 2400000, 8000000, 10000000, 32400000, 64800000 };
    for (double r : rates) {
        const int hop = hopFor(r);
        const size_t b = vibe::listenerBatchBlocks(r, hop);
        const double ms = b * hop / r * 1000.0, blockMs = hop / r * 1000.0;
        char s[200];
        std::snprintf(s, sizeof s, "%6.3f MS/s: block %5.2f ms -> batch %2zu (%5.1f ms, %4.0f wakes/s), cap %3zu, wait %3d ms",
                      r / 1e6, blockMs, b, ms, r / hop / b, vibe::listenerQueueCap(r, hop, b), vibe::listenerBatchWaitMs(r, hop, b));
        check(b >= 1 && (b == 1 || ms <= 25.0 + 1e-6) && (ms + blockMs > 25.0 - 1e-6 || b == vibe::kListenerBatchMaxBlocks)
              && vibe::listenerQueueCap(r, hop, b) == vibe::listenerQueueBlocks(r, hop) + b, s);
    }
    check(vibe::listenerBatchBlocks(2400000, hopFor(2400000)) == 2, "RTL 2.4 MS/s: two blocks a wake (20 ms)");
    check(vibe::listenerBatchBlocks(912000, hopFor(912000)) == 1, "Airspy HF+ 912 kS/s: a block is 13.5 ms, two would pass 25 — one a wake, as before");
    check(vibe::listenerBatchBlocks(0, 0) == 1 && vibe::listenerBatchBlocks(-5, 100) == 1, "nonsense in: one block a wake");
    check(vibe::listenerWakeDue(1, 1) && vibe::listenerWakeDue(5, 1), "batch of one: every push wakes (the old behaviour)");
    check(!vibe::listenerWakeDue(3, 8) && vibe::listenerWakeDue(8, 8) && !vibe::listenerWakeDue(9, 8), "batch of 8: only the push that fills it");

    std::printf("── 2. no wake is lost: bursts, pauses, a stop mid-batch ──\n");
    {
        Handoff<long long> h; h.batch = 8; h.cap = 1 << 20; h.waitMs = 50;
        std::vector<long long> seen; std::mutex sm;
        std::thread th([&] { std::deque<long long> got; while (h.take(got)) { std::lock_guard<std::mutex> lk(sm); for (auto v : got) seen.push_back(v); got.clear(); } });
        std::mt19937 rng(11);
        const long long N = 20003;   // ★ not a multiple of 8: the last 3 are a stranded tail
        for (long long i = 0; i < N; ++i) {
            h.post(i);
            const unsigned k = rng() % 100;
            if (k < 3) std::this_thread::sleep_for(std::chrono::microseconds(rng() % 3000));
            else if (k < 4) std::this_thread::yield();
        }
        const auto t0 = std::chrono::steady_clock::now();
        size_t n = 0;
        while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3)) {
            { std::lock_guard<std::mutex> lk(sm); n = seen.size(); }
            if ((long long)n == N) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        const double tailMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        h.stop(); th.join();
        bool inOrder = (long long)seen.size() == N;
        for (size_t i = 0; inOrder && i < seen.size(); ++i) inOrder = seen[i] == (long long)i;
        char s[200];
        std::snprintf(s, sizeof s, "%lld blocks posted, %zu arrived in order, %ld wakes (%.1f blocks a wake), tail in %.0f ms",
                      N, seen.size(), h.wakes, h.wakes ? (double)N / h.wakes : 0.0, tailMs);
        check(inOrder && h.wakes > 0 && h.wakes <= N / 8 + 1 && tailMs < 500, s);
    }

    std::printf("── 3. the audio is the same samples: synchronous vs one-a-wake vs batched ──\n");
    {
        const double fs = 8000000.0;
        const int fftSize = fftSizeForRate(fs);
        const size_t n = (size_t)(fs * 0.3);
        const auto x = fmStation(fs, n, fs / 4);
        vibedsp::Channelizer chan(fftSize);
        std::vector<Blk> blocks;
        chan.feed(x.data(), (int)x.size(), [&](const cf32* bins, int nb) {
            Blk b; b.bins = std::make_shared<std::vector<cf32>>(bins, bins + nb); b.index = chan.blockIndex(); blocks.push_back(b);
        });
        auto chanBinsFor = [&](double bw) { const double need = std::max(bw * 2.5, 24000.0); int b = 64;
                                            while (b < fftSize && fs * b / fftSize < need) b <<= 1; return std::min(b, fftSize); };
        struct M { const char* name; vibedsp::RxPipeline::Mode mode; double bw; } modes[] = {
            { "WFM stereo", vibedsp::RxPipeline::Mode::WFM, 200000.0 }, { "NFM", vibedsp::RxPipeline::Mode::NFM, 12500.0 } };
        for (const auto& m : modes) {
            const int cbins = chanBinsFor(m.bw);
            long w1 = 0, w2 = 0;
            const auto ref = listen(blocks, fftSize, fs, fftSize / 4, cbins, m.mode, m.bw, 0, nullptr);
            const auto old = listen(blocks, fftSize, fs, fftSize / 4, cbins, m.mode, m.bw, 1, &w1);
            const auto bat = listen(blocks, fftSize, fs, fftSize / 4, cbins, m.mode, m.bw, 2, &w2);
            // ★ with the demodulator on its own worker (VIBE_DSP_THREADS): the old 4-slot queue fed a block a wake, and
            //   the listener's deep queue (kListenerDemodDepth, hysteresis) fed a batch at a time
            const auto sp4 = listen(blocks, fftSize, fs, fftSize / 4, cbins, m.mode, m.bw, 1, nullptr, 4);
            const auto spd = listen(blocks, fftSize, fs, fftSize / 4, cbins, m.mode, m.bw, 2, nullptr, vibe::kListenerDemodDepth);
            const bool same3 = sp4.size() == ref.size() && std::memcmp(sp4.data(), ref.data(), ref.size() * sizeof(float)) == 0;
            const bool same4 = spd.size() == ref.size() && std::memcmp(spd.data(), ref.data(), ref.size() * sizeof(float)) == 0;
            char s2[200];
            std::snprintf(s2, sizeof s2, "%s, demod on its own worker: 4-slot one-a-wake %s, %d-slot batched %s", m.name,
                          same3 ? "IDENTICAL" : "DIFFERS", vibe::kListenerDemodDepth, same4 ? "IDENTICAL" : "DIFFERS");
            check(same3 && same4, s2);
            double rms = 0; for (float v : ref) rms += (double)v * v; rms = ref.empty() ? 0 : std::sqrt(rms / ref.size());
            const bool same1 = old.size() == ref.size() && std::memcmp(old.data(), ref.data(), ref.size() * sizeof(float)) == 0;
            const bool same2 = bat.size() == ref.size() && std::memcmp(bat.data(), ref.data(), ref.size() * sizeof(float)) == 0;
            char s[240];
            std::snprintf(s, sizeof s, "%s: %zu blocks -> %zu PCM samples (rms %.3f); one-a-wake %s (%ld wakes), batched %s (%ld wakes)",
                          m.name, blocks.size(), ref.size(), rms, same1 ? "IDENTICAL" : "DIFFERS", w1, same2 ? "IDENTICAL" : "DIFFERS", w2);
            check(ref.size() > 10000 && rms > 0.01 && same1 && same2 && w2 < w1, s);
        }
    }

    std::printf("   %s — %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
