// vibedsp/slice_pool.h — a small fixed pool that runs ONE job's tasks on the calling thread + N workers (rx888-multicore,
// 2026-12-08). Used by the RX888 converter (vibe_rx888_dsp.h RealToComplex) and the Channelizer's block-parallel
// forward FFT (Channelizer::setParallel).
//
// ★★ A WORK QUEUE, NOT ONE TASK A CORE: tasks are handed out one at a time from an atomic counter, so a fast core takes
//  several while a slow one (an E-core, or one the kernel parked) takes one or none — nobody waits on the slowest core.
//  The CALLING thread takes tasks too, so a worker woken late costs nothing: what it would have taken is simply taken by
//  someone else.
// ★★ Workers are created ONCE (start), run at whatever rank `init` gives them, sleep on a condition variable between
//  jobs, and run() allocates nothing. No workers = run() is a plain loop on the caller.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>
#if defined(__has_include)
#  if __has_include(<unistd.h>)
#    include <unistd.h>
#  endif
#endif

namespace vibedsp {

class SlicePool {
public:
    using Fn = void (*)(void* ctx, int task, int participant);   // participant: 0 = the caller, 1..N = workers
    using Init = void (*)(int worker, void* arg);
    SlicePool() = default;
    ~SlicePool() { stop(); }
    SlicePool(const SlicePool&) = delete;
    SlicePool& operator=(const SlicePool&) = delete;

    void start(int n, Init init = nullptr, void* arg = nullptr) {
        stop();
        if (n <= 0) return;
        quit_ = false;
        for (int i = 0; i < n; ++i)
            th_.emplace_back([this, i, init, arg] {
                if (init) init(i + 1, arg);
                loop(i + 1);
            });
    }
    void stop() {
        { std::lock_guard<std::mutex> lk(m_); quit_ = true; }
        cv_.notify_all();
        for (auto& t : th_) if (t.joinable()) t.join();
        th_.clear();
    }
    int workers() const { return (int)th_.size(); }

    /** Tasks 0 … n−1 on the caller and the workers; returns once every one has finished. Not re-entrant: one caller. */
    void run(int n, Fn fn, void* ctx) {
        if (n <= 0) return;
        if (th_.empty() || n == 1 || n > 0xFFFF) { for (int t = 0; t < n; ++t) fn(ctx, t, 0); return; }
        fn_ = fn; ctx_ = ctx;
        nTasks_.store(n, std::memory_order_relaxed);
        done_.store(0, std::memory_order_relaxed);
        uint32_t g;
        { std::lock_guard<std::mutex> lk(m_);
          g = ++gen_;
          claim_.store(((uint64_t)g << 32) | ((uint64_t)n << 16), std::memory_order_release); }
        cv_.notify_all();
        int mine = 0;
        for (int t; (t = claim(g)) >= 0; ++mine) fn(ctx, t, 0);
        if (mine) { if (done_.fetch_add(mine, std::memory_order_acq_rel) + mine == n) return; }
        // every task is claimed; wait for the ones still running elsewhere — a short spin, then sleep
        for (int i = 0; i < 200; ++i) {   // ★ ~0.2 ms at most (a yield is ~1 µs): spin 0 / 200 / 4000 measured alike
            if (done_.load(std::memory_order_acquire) == n) return;
            std::this_thread::yield();
        }
        std::unique_lock<std::mutex> lk(dm_);
        dcv_.wait(lk, [&] { return done_.load(std::memory_order_acquire) == n; });
    }

private:
    /** The next task of job `g`, or −1 when there is none (or `g` is over). ONE word carries the job's generation, its
     *  task count and the next index [gen:32 | n:16 | next:16], claimed by CAS — so a worker that wakes late can never
     *  pair job g's index with job g+1's count (it did, in the first draft: an extra task, done_ overshot, run() hung). */
    int claim(uint32_t g) {
        uint64_t t = claim_.load(std::memory_order_acquire);
        for (;;) {
            if ((uint32_t)(t >> 32) != g) return -1;
            const int idx = (int)(t & 0xFFFF), n = (int)((t >> 16) & 0xFFFF);
            if (idx >= n) return -1;
            if (claim_.compare_exchange_weak(t, t + 1, std::memory_order_acq_rel, std::memory_order_acquire)) return idx;
        }
    }
    void loop(int me) {
        uint32_t seen = 0;
        for (;;) {
            uint32_t g;
            { std::unique_lock<std::mutex> lk(m_);
              cv_.wait(lk, [&] { return quit_ || gen_ != seen; });
              if (quit_) return;
              g = seen = gen_; }
            int mine = 0;
            for (int t; (t = claim(g)) >= 0; ++mine) fn_(ctx_, t, me);
            if (mine && done_.fetch_add(mine, std::memory_order_acq_rel) + mine == nTasks_.load(std::memory_order_relaxed)) {
                std::lock_guard<std::mutex> lk(dm_);
                dcv_.notify_one();
            }
        }
    }
    std::vector<std::thread> th_;
    std::mutex m_, dm_;
    std::condition_variable cv_, dcv_;
    bool quit_ = false;
    uint32_t gen_ = 0;
    std::atomic<uint64_t> claim_{0};
    std::atomic<int> nTasks_{0}, done_{0};
    Fn fn_ = nullptr;
    void* ctx_ = nullptr;
};

/** Cores FITTED, not online — vibe_thread_layout.h's reason: a phone that hot-unplugs idle cores reads 1 at boot. */
inline int coresFitted() {
    int n = (int)std::thread::hardware_concurrency();
#if defined(_SC_NPROCESSORS_CONF)
    n = std::max(n, (int)sysconf(_SC_NPROCESSORS_CONF));
#endif
    return std::max(1, n);
}
/** ★ A pool's default size: every core but the caller's, at most `cap`; `env` (if set) overrides, 0 = no pool. */
inline int defaultWorkers(const char* env, int cap) {
    if (const char* e = env ? std::getenv(env) : nullptr) { const int v = std::atoi(e); return std::max(0, std::min(63, v)); }
    return std::max(0, std::min(cap, coresFitted() - 1));
}

}  // namespace vibedsp
