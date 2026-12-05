// vibe_gain_worker.h — ★★★ b101 A RADIO'S GAIN WRITES, OFF EVERY THREAD THE SAMPLES PASS THROUGH (2026-12-04).
//
// Stuart: "we need to make sure all VibeAGC's do the same for all SDR's". The RX888 taught it (f39ec3e11): a gain step
// there is two blocking USB control transfers, and made on the converter thread they stalled it past its buffering —
// whole buffers dropped, audio and waterfall stutter. The RTL taught it first (the hardware writer, startHwWriter).
// On the Airspy HF+, the Airspy R2 / Mini, the HackRF and the USRP the write was made by whoever asked for it — a
// listener's socket thread, the housekeeping thread, the retune path — while HOLDING THE SHIM'S modeMtx
// (VIBE_HW_LOCK), which the DSP thread takes once per buffer. So the DSP sat out every control transfer, the shim's
// IQ queue (IQ_QUEUE_MAX = 8 buffers: ~9 ms of an HF+ at 912 kS/s) filled behind it, and the oldest buffer went —
// an IQ hole the RTL's own note above IQ_QUEUE_MAX describes word for word.
//
// THE CONTRACT
//   · post(key, job): the job is run on this worker's own thread, never the caller's. The caller holds no device lock
//     for longer than it takes to post.
//   · LATEST WINS PER KEY: a job still waiting when another for the same key arrives is dropped (a gain drag queues
//     one write, not a hundred). Keys are the radio's registers (attenuator, preamp, LNA, VGA …) — or one key for a
//     radio whose gain is written as a whole (the Airspy's mode + stages).
//   · ORDER IS KEPT: the replacing job goes to the BACK, so the jobs that run are exactly the sequence of calls made,
//     with the superseded ones left out (AGC off, then the attenuator, stays in that order).
//   · LANDED: after every job, the `landed` callback runs on the worker — the shim counts it as its own gain write
//     there (noteOwnGainWrite), so the step finder's 0.3 s window opens when the step can actually be in the samples,
//     not only when it was asked for (the RTL's writer does the same, the RX888 its gainHook_).
//   · stop(): pending jobs are dropped, the running one finishes, the thread is joined. A post after stop() runs
//     inline (the old behaviour) — never lost.
//   · VIBE_GAIN_WORKER=0 in the environment runs every job inline, as before: the A/B switch, read once per process.
//
// Header-only and free of the shim, so vibeserver/test-gain-worker.cpp drives exactly this against a stalled write.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <mutex>
#include <chrono>
#include <string>
#include <thread>
#include <utility>
#include "vibe_thread.h"

namespace vibe {

class GainWorker {
public:
    using Job = std::function<void()>;

    explicit GainWorker(const char* threadName) : name_(threadName ? threadName : "vibe-gain") {}
    ~GainWorker() { stop(); }
    GainWorker(const GainWorker&) = delete;
    GainWorker& operator=(const GainWorker&) = delete;

    /** The shim's "a write of ours has just landed" — run on the worker after every job. */
    void setLanded(std::function<void()> f) { std::lock_guard<std::mutex> lk(m_); landed_ = std::move(f); }

    /** The A/B switch: VIBE_GAIN_WORKER=0 → every job inline on the caller (the pre-b101 behaviour). */
    static bool enabledByEnv() {
        static const bool on = [] { const char* e = std::getenv("VIBE_GAIN_WORKER"); return !(e && e[0] == '0'); }();
        return on;
    }
    /** ★★ b101 PACING (the RSP, 12-05 Lenovo bench): at least `ms` between the END of one write and the start of the next.
     *  Writes posted meanwhile still supersede by key, so the newest value is what lands. 0 (the default) = no pacing —
     *  every other radio unchanged. Why: 40 IF writes a second wedged OpenRSP's device (Update 50 ms → 5 s →
     *  ServiceNotResponding, the stream at 4–12 %) on either path; 10 a second was clean. VibeAGC steps at ≤ 5/s. */
    void setMinIntervalMs(int ms) { std::lock_guard<std::mutex> lk(m_); minGapMs_ = ms > 0 ? ms : 0; }
    /** Called by a job, on the worker, when it decided NOT to touch the radio (e.g. its device was closed since it was
     *  posted): the pacing gap is not owed for a write that never happened, so dropped jobs drain at once. */
    void noteNoWrite() { std::lock_guard<std::mutex> lk(m_); noWrite_ = true; }
    /** Tests only: force inline (false) or worker (true) for THIS worker, whatever the environment says. */
    void setEnabled(bool on) { std::lock_guard<std::mutex> lk(m_); forced_ = on ? 1 : 0; }

    void post(int key, Job job) {
        if (!job) return;
        bool inlineRun = false;
        {
            std::lock_guard<std::mutex> lk(m_);
            const bool enabled = forced_ >= 0 ? forced_ == 1 : enabledByEnv();
            if (stopped_ || !enabled) inlineRun = true;
            else {
                for (auto it = q_.begin(); it != q_.end(); ++it)
                    if (it->key == key) { q_.erase(it); superseded_.fetch_add(1, std::memory_order_relaxed); break; }
                q_.push_back(Item{key, std::move(job)});
                posted_.fetch_add(1, std::memory_order_relaxed);
                if (!thr_.joinable()) { run_ = true; thr_ = std::thread([this] { loop(); }); }
            }
        }
        if (inlineRun) { job(); written_.fetch_add(1, std::memory_order_relaxed); return; }
        cv_.notify_one();
    }

    /** Drop a job still waiting for `key` (the running one, if any, finishes). */
    void cancel(int key) {
        std::lock_guard<std::mutex> lk(m_);
        for (auto it = q_.begin(); it != q_.end(); ++it)
            if (it->key == key) { q_.erase(it); return; }
    }

    /** True once nothing is queued or running (tests; a caller that must know the radio has it). */
    bool waitIdle(int timeoutMs) {
        std::unique_lock<std::mutex> lk(m_);
        return idleCv_.wait_for(lk, std::chrono::milliseconds(timeoutMs), [this] { return q_.empty() && !busy_; });
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lk(m_);
            stopped_ = true; run_ = false; q_.clear();
        }
        cv_.notify_all();
        if (thr_.joinable() && thr_.get_id() != std::this_thread::get_id()) thr_.join();
    }

    uint64_t posted() const     { return posted_.load(std::memory_order_relaxed); }
    uint64_t written() const    { return written_.load(std::memory_order_relaxed); }
    uint64_t superseded() const { return superseded_.load(std::memory_order_relaxed); }

private:
    struct Item { int key; Job job; };

    void loop() {
        vibeThreadName(name_.c_str());   // ★ asleep but for a gain write; not real-time work (the RX888's vibe-rx888-gain)
        std::unique_lock<std::mutex> lk(m_);
        for (;;) {
            cv_.wait(lk, [this] { return !q_.empty() || !run_; });
            if (!run_) break;
            if (minGapMs_ > 0 && haveLast_) {   // ★★ b101 pacing: newer posts supersede while we wait
                const auto due = lastEnd_ + std::chrono::milliseconds(minGapMs_);
                if (cv_.wait_until(lk, due, [this] { return !run_; })) break;
                if (q_.empty()) continue;
            }
            Item it = std::move(q_.front()); q_.pop_front();
            busy_ = true; noWrite_ = false;
            std::function<void()> landed = landed_;
            lk.unlock();
            it.job();
            written_.fetch_add(1, std::memory_order_relaxed);
            if (landed) landed();
            lk.lock();
            if (!noWrite_) { lastEnd_ = std::chrono::steady_clock::now(); haveLast_ = true; }
            busy_ = false;
            if (q_.empty()) idleCv_.notify_all();
        }
        busy_ = false;
        idleCv_.notify_all();
    }

    std::string name_;
    std::mutex m_;
    std::condition_variable cv_, idleCv_;
    std::deque<Item> q_;
    std::thread thr_;
    std::function<void()> landed_;
    bool run_ = false, stopped_ = false, busy_ = false;
    int forced_ = -1;
    int minGapMs_ = 0;
    bool haveLast_ = false, noWrite_ = false;
    std::chrono::steady_clock::time_point lastEnd_{};
    std::atomic<uint64_t> posted_{0}, written_{0}, superseded_{0};
};

}  // namespace vibe
