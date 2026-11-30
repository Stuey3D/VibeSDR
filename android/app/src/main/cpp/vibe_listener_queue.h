// vibe_listener_queue.h — how many channelizer blocks a listener's own DSP thread may have waiting.
//
// ★★★ SIZED BY TIME, NOT BY BLOCK COUNT (2026-10-07). The hand-off to each per-VFO listener's thread
//     held FOUR blocks and dropped the oldest beyond that. A block is one hop of the channelizer's
//     forward FFT, and that FFT is capped at 32768 points — so a block is a fixed number of SAMPLES,
//     and its length in TIME shrinks as the capture rate rises:
//         RTL 2.4 MS/s   24576-sample hop = 10.2 ms   → 4 blocks = 41 ms of slack
//         RSP 8 MS/s     24576-sample hop =  3.1 ms   → 4 blocks = 12 ms of slack
//     "Four is ~12 ms at 8 MSPS" was written down when it was chosen; what was not written down is
//     that the RTLs it was proven on had three and a half times as long. On the Pi 500's RSP1B any
//     hiccup past 12 ms — the listener's thread descheduled, or the DSP thread catching up a backlog
//     and posting several blocks back to back — threw blocks away: chanDrops reached 10, and the
//     listener's audio (measured on its own channel, 2026-10-07) stepped by 3-6 ms, one or two
//     blocks, exactly as often.
// ★★ The slack is now the ~40 ms an RTL listener always had, at every rate: never fewer than the
//    old four blocks, so nothing that worked loses headroom. It adds NO latency in steady state —
//    the queue is empty whenever the listener keeps up, which is nearly always; it only lets a
//    listener that fell briefly behind catch up instead of losing audio. A listener that is
//    genuinely stuck still drops, now after 40 ms rather than 12.
// ★ Memory: the blocks are shared by every listener (one copy per round, held by reference), so a
//   deeper queue costs pointers, not copies, unless a listener is actually behind.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace vibe {

/** The slack, in seconds of signal, a listener's block queue holds before it drops the oldest. */
constexpr double kListenerQueueSlackSec = 0.040;
/** Never fewer blocks than the hand-off always had. */
constexpr size_t kListenerQueueMinBlocks = 4;

/** Blocks of `hopSamples` (at `sampleRate`) that make up kListenerQueueSlackSec. */
inline size_t listenerQueueBlocks(double sampleRate, int hopSamples) {
    if (!(sampleRate > 0.0) || hopSamples <= 0) return kListenerQueueMinBlocks;
    const double blockSec = (double)hopSamples / sampleRate;
    const double n = std::ceil(kListenerQueueSlackSec / blockSec - 1e-9);
    // ★ Bounded above too: a pathological tiny hop must not turn "slack" into seconds of backlog.
    return std::min<size_t>(64, std::max<size_t>(kListenerQueueMinBlocks, (size_t)n));
}

// ── ★★★ THE BATCHED WAKE (2026-11-30, Stuart: "we need to make sure each listener is their own thread so that
//     multicore chips especially the pi can cope") ─────────────────────────────────────────────────────────────────
// Every listener already had its own thread (ClientDsp::th — extraction, demodulation, NR/notch/AGC and Opus all run
// there). What was still paid on the ONE shared thread (vibe-dsp) for each listener was the WAKE: a lock, a push and a
// condition-variable notify for every listener on every channelizer block — and the block rate rises with the capture.
// At 32.4 MS/s (an RX888's locked range) that is 1318 wakes a second per listener; measured on an M5 Pro the front end
// went 15.6 % → 30.0 % of a core from 0 to 50 listeners (bench-rx888), the only part of a listener that did not scale
// across cores, and it is the part a 4-core Pi runs out of first.
// ★★ So the producer still posts every block at once (the queue is the same queue), but only WAKES the listener when
//    ~25 ms of blocks are waiting — the same batch the decode-everything background channels use (vibe_bgdecode.h
//    kBatchSec). The listener then takes the whole batch in one go and works through it block by block, exactly as
//    before: the same blocks, the same order, the same code per block — so the audio is the same samples (proved
//    bit-identical in test-listener-batch). A partial batch is never stranded: the listener's wait has a deadline
//    (listenerBatchWaitMs) and takes whatever is there when it passes.
// ★ TRADE-OFF, said plainly: up to one batch (≤ 25 ms) more latency before a listener hears a block, ~12 ms on average,
//   and the blocks of one batch held in memory meanwhile (shared by every listener — one copy, not one each): at
//   32.4 MS/s that is 32 blocks × 256 KB ≈ 8 MB; at an RTL's 2.4 MS/s two blocks, 0.5 MB. Below ~40 blocks a second
//   (a block ≥ 25 ms) the batch is one block and nothing changes at all.
// ★ VIBE_LISTENER_BATCH=0 in the environment turns it off (one block per wake, as before) — for an A/B, never needed.

/** ★★ A listener's RxPipeline is fed a whole batch at once, so its own demod worker (VIBE_DSP_THREADS — every multi-core
 *  server) gets a deeper queue with hysteresis (RxPipeline::setDemodQueueDepth): the listener's thread and its vibe-demod
 *  trade half a queue per wake instead of waking each other for every block. Measured at 32.4 MS/s with 50 listeners
 *  (bench-rx888, M5 Pro, VIBE_DSP_THREADS=1) — see docs/v12/LISTENER-THREADS.md. 16 slots of a channel block each
 *  (a few KB), per listener. */
constexpr int kListenerDemodDepth = 16;

/** The time a listener's wake gathers, in seconds of signal. */
constexpr double kListenerBatchSec = 0.025;
/** Never more than this many blocks to a wake — a pathological tiny hop must not turn a batch into a backlog. */
constexpr size_t kListenerBatchMaxBlocks = 64;

/** Blocks of `hopSamples` (at `sampleRate`) to gather before waking a listener: whole blocks within
 *  kListenerBatchSec, never fewer than one. */
inline size_t listenerBatchBlocks(double sampleRate, int hopSamples) {
    if (!(sampleRate > 0.0) || hopSamples <= 0) return 1;
    const double blockSec = (double)hopSamples / sampleRate;
    const double n = std::floor(kListenerBatchSec / blockSec + 1e-9);
    return std::min<size_t>(kListenerBatchMaxBlocks, std::max<size_t>(1, (size_t)n));
}
/** ★ The queue's bound WITH batching: the batch itself is not "behind", so the ~40 ms of slack sits on top of it. With a
 *  batch of one this is the old bound plus one block. */
inline size_t listenerQueueCap(double sampleRate, int hopSamples, size_t batch) {
    return listenerQueueBlocks(sampleRate, hopSamples) + std::max<size_t>(1, batch);
}
/** How long a listener waits for a full batch before taking what is there: two batches' time, at least 50 ms (so a
 *  capture that stops mid-batch — a park, a rate change — still hands its tail over promptly). */
inline int listenerBatchWaitMs(double sampleRate, int hopSamples, size_t batch) {
    if (!(sampleRate > 0.0) || hopSamples <= 0) return 50;
    const double ms = 2000.0 * (double)batch * (double)hopSamples / sampleRate;
    return (int)std::max(50.0, std::min(500.0, std::ceil(ms)));
}
/** ★ The producer's rule: after a push leaves `queued` blocks waiting, wake the listener only on the push that FILLS a
 *  batch. The listener takes everything once it is awake, so later pushes before it next sleeps need no wake; one that
 *  finds the batch already full when it goes to wait does not sleep (the wait's predicate) — no wake is ever lost. */
inline bool listenerWakeDue(size_t queued, size_t batch) { return batch <= 1 || queued == batch; }

}  // namespace vibe
