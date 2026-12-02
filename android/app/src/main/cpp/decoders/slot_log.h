// decoders/slot_log.h — A PER-SLOT DEBUG LINE FOR THE SLOTTED DECODERS (V12, 2026-11-30, branch ft8-deep-mc).
//
// ★ WHY: Stuart's RX888 (Ryzen 5 5500, 12 threads, DECODE EVERYTHING — 12 Band VFOs) logged "Band: CPU behind (a slotted
//   mode skipped a slot) — decode depth reduced to no Dig deeper" with the machine 25 % busy. Which engine skipped, how
//   long its slot decodes took and on which thread could not be read from the log. VIBE_SLOT_LOG=1 prints one line per
//   slot decoded (mode, slot, wall ms, the decoding thread's own CPU ms, how late it started, passes, decodes, thread id)
//   and one per slot SKIPPED (mode, slot, why), on stderr — the server's log on Linux (journald / docker logs).
//   Off (the default): one cached flag test per slot, nothing else.
#pragma once
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <thread>

namespace vibe {
namespace slotlog {

inline bool on() {
    static const bool v = [] { const char* e = std::getenv("VIBE_SLOT_LOG"); return e && *e && *e != '0'; }();
    return v;
}
/** This thread's CPU time, ms (0 where the clock is missing). */
inline double threadCpuMs() {
#if defined(CLOCK_THREAD_CPUTIME_ID)
    timespec ts{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0) return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
#endif
    return 0.0;
}
inline unsigned threadTag() { return (unsigned)(std::hash<std::thread::id>()(std::this_thread::get_id()) & 0xFFFFF); }

/** ★ A test / bench hook: every line also goes here when set (before the first slot). */
inline std::function<void(const char* line)>& sink() { static std::function<void(const char*)> f; return f; }

inline void emit(const char* line) {
    if (sink()) sink()(line);
    else { std::fputs(line, stderr); std::fputc('\n', stderr); }
}
/** One slot decoded. `tag` names the engine instance (its dial, or its pointer when it has none). */
inline void decoded(const char* mode, double tag, double slotUtc, double wallMs, double cpuMs, double lagMs, int passes, int decodes) {
    if (!on() && !sink()) return;
    char b[200];
    std::snprintf(b, sizeof b, "[slot] %s %.4f slot %.1f decoded wall %.1f ms cpu %.1f ms lag %.0f ms passes %d decodes %d thread %05x",
                  mode, tag, std::fmod(slotUtc, 3600.0), wallMs, cpuMs, lagMs, passes, decodes, threadTag());
    emit(b);
}
/** One slot skipped (the previous still decoding or waiting). */
inline void skipped(const char* mode, double tag, double slotUtc, const char* why) {
    if (!on() && !sink()) return;
    char b[200];
    std::snprintf(b, sizeof b, "[slot] %s %.4f slot %.1f SKIPPED (%s)", mode, tag, std::fmod(slotUtc, 3600.0), why);
    emit(b);
}

} // namespace slotlog

/* ── ★★★ WHY A SLOT WAS SKIPPED (V12, 2026-11-30, branch ft8-deep-mc) ────────────────────────────────────────────────
 *  A slotted engine skips a window when the one before it is still waiting or decoding ("skip, never wait"). The load
 *  ladder read EVERY skip as "the CPU is behind" and took Dig deeper off on every band — on Stuart's RX888 (Ryzen 5 5500,
 *  12 threads, the machine 25 % busy) twice in four minutes. Measured (vibeserver/bench-band-slots.cpp): a busy band's
 *  FT8 slot at full depth with Dig deeper takes 25–45 ms on its own thread on the M5, twelve bands at once, impulsive
 *  noise or not — three orders of magnitude inside the slot. A skip there says nothing about decode depth. So each skip
 *  is put in one of three kinds, and only the kinds that less depth can cure reach the ladder:
 *    BURST   — this window completed less than half a slot (wall clock) after the last one was handed over: the capture
 *              ran faster than real time (a catch-up after a stall, a bridged hole). Not CPU at all: never "behind".
 *    STARVED — real-time spacing, and the worker had not even started on the last window, or it did but used under
 *              kWorkFrac of the wall time on the CPU (it was kept off the CPU — the box, a stall, a VM/container pause).
 *              "Behind" only when the machine has no headroom (Spotter::CpuView::headroom): with idle cores, less depth
 *              frees nothing the stalled thread was waiting for.
 *    WORK    — real-time spacing and the decode running was ON the CPU for at least kWorkFrac of its wall time: it simply
 *              has more work than the slot allows. Less depth is exactly the cure, on any box (a Pi 2's single core
 *              decoding a very busy band): always "behind".
 *  A WORK / STARVED verdict for a skip made while the last decode was running is given when that decode ENDS (its own CPU
 *  time is only known then) — at most one decode later than before.
 *    REPLAYED — (b101, 2026-12-02) the activity gate opened and handed its HELD audio over at once (Spotter::goLive →
 *              Engine::heldReplay), or a window was skipped while held windows were still queued or decoding. Not the
 *              CPU and not a capture jump: never "behind", never fed to the load ladder, and its slot line says "held
 *              audio replayed (gate opened)" — never "the capture ran ahead of real time".
 *  Use (any slotted engine): handed(lane) when a window is handed to the worker; skip(lane, slotSec, workerBusy) when one
 *  is skipped; begin() / end() around each decode on the worker. Thread-safe (atomics; one feeder, one worker). */
struct SkipKinds { uint64_t burst = 0, starved = 0, work = 0, replayed = 0; };

/** The slot line's words for a SkipClassifier kind. */
inline const char* skipWhy(int k) {
    return k == 0 ? "burst: the capture ran ahead of real time" : k == 1 ? "starved: the last window not yet picked up"
         : k == 3 ? "held audio replayed (gate opened)" : "the last window still decoding";
}

class SkipClassifier {
public:
    static constexpr double kBurstFrac = 0.5;   ///< windows closer than this × the slot (wall) = the capture jumped
    static constexpr double kWorkFrac = 0.6;    ///< a decode on the CPU for this × its wall time was doing its own work
    static constexpr int kLanes = 8;
    static double nowSec() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    /** A window handed over (feeder thread). `lane`: the period / submode it belongs to (0 for a one-period engine). */
    void handed(int lane = 0) { last_[idx(lane)].store(nowSec(), std::memory_order_relaxed); }
    /** The gate's held audio is being replayed (feeder thread): every skip until replay(false) is REPLAYED. */
    void replay(bool on) { replay_.store(on, std::memory_order_relaxed); }
    /** A window skipped (feeder thread). `held`: held windows of this engine are still waiting or decoding.
     *  @return the kind (0 burst, 1 starved, 3 replayed), or -1 = decided when the running decode ends. */
    int skip(int lane, double slotSec, bool workerBusy, bool held = false) {
        if (held || replay_.load(std::memory_order_relaxed)) { replayed_.fetch_add(1, std::memory_order_relaxed); return 3; }
        const double last = last_[idx(lane)].load(std::memory_order_relaxed);
        if (last > 0 && nowSec() - last < kBurstFrac * slotSec) { burst_.fetch_add(1, std::memory_order_relaxed); return 0; }
        if (!workerBusy) { starved_.fetch_add(1, std::memory_order_relaxed); return 1; }
        deferred_.fetch_add(1, std::memory_order_relaxed);
        return -1;
    }
    /** Around each decode, on the worker thread. */
    void begin() { w0_ = nowSec(); c0_ = slotlog::threadCpuMs(); }
    void end() {
        const uint64_t d = deferred_.exchange(0, std::memory_order_relaxed);
        if (!d) return;
        const double wallMs = (nowSec() - w0_) * 1e3, cpuMs = slotlog::threadCpuMs() - c0_;
        // ★ no per-thread CPU clock on this platform (cpuMs 0 over a long decode): count it as work — today's reading
        const bool work = !(c0_ > 0) || cpuMs >= kWorkFrac * wallMs;
        (work ? work_ : starved_).fetch_add(d, std::memory_order_relaxed);
    }
    SkipKinds kinds() const {
        SkipKinds k; k.burst = burst_.load(std::memory_order_relaxed); k.starved = starved_.load(std::memory_order_relaxed);
        k.work = work_.load(std::memory_order_relaxed); k.replayed = replayed_.load(std::memory_order_relaxed);
        return k;
    }
private:
    static int idx(int lane) { return lane < 0 ? 0 : lane % kLanes; }
    std::atomic<double> last_[kLanes] = {};
    std::atomic<uint64_t> burst_{0}, starved_{0}, work_{0}, deferred_{0}, replayed_{0};
    std::atomic<bool> replay_{false};
    double w0_ = 0, c0_ = 0;   // the worker's own
};

} // namespace vibe
