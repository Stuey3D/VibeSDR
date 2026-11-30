# LISTENER THREADS — each listener on its own thread, and the shared thread no longer pays per listener

Stuart, 2026-11-30: *"we need to make sure each listener is their own thread so that multicore chips especially the pi
can cope"* — and then: *"i thought each listener was their own thread already when we did the threading work for the
pi2"*. He was right. This branch (`listener-threads`, off `rx888-play`) is about the part that was NOT yet on the
listener's own thread.

## RESUME HERE

- Branch `listener-threads` (worktree `~/VibeSDR-v12/.claude/worktrees/listener-threads`), off `origin/rx888-play`.
  GENERAL change (every radio, every locked-range server) — it ships in a real release, so the full `run-tests.sh` runs
  before that release (the coordinator's job).
- Done: the batched wake (shim + both benchmark harnesses), the listener pipelines' deep demod queue, the benchmark
  model's shared-thread bound, `test-listener-batch` (new), `test-bench-wide` (extended). Measured on the M5 Pro and the
  Lenovo (x86) — tables below.
- Not done / open: a Pi 4 / Pi 5 measurement (estimated below from core counts, not measured); the wide benchmark rows
  (`runWideRows`, 1/5/10 WFM listeners) are measurements, so they pick up the change by themselves.
- A/B switch: `VIBE_LISTENER_BATCH=0` (environment) = one block a wake, as before. `bench-rx888 --no-batch` the same.

## What already existed (unchanged)

Per-VFO listeners exist only on a LOCKED range with more than one listener allowed (`perClientDsp()`); on a shared dial
there is one pipeline fanned out. On a locked range BOTH "channel methods" the startup log names (`SHARED / ka9q fast
convolution` and `DIRECT / per-client DDC`) feed listeners the same way: the method only picks how the RADIO's own
pipeline runs (`rx.setSharedChannels`). Every listener is fed by `feedClientChannels`:

| work | thread | where |
|---|---|---|
| IQ intake (driver), the capture cleaner, gain-step smoother | the radio's reader / `vibe-dsp` | `dspLoop` |
| the shared forward FFT (Channelizer, overlap-save) | `vibe-dsp` (one producer) | `feedClientChannels` → `chan_->feed` |
| the wide waterfall row, background-decode slices, VARA tag | `vibe-dsp` | same callback |
| **posting the block to every listener (+ the wake)** | **`vibe-dsp` — per listener, per block** | `handBlockToListeners` |
| the listener's channel cut (`Channelizer::extract`, inverse FFT), VFO B, skimmer/Band slices, raw IQ tap, view channel | `vibe-listener` (one per listener, `ClientDsp::th`) | `clientThread` → `feedOneClient` |
| channel filter, NCO, decimation, demod, stereo/RDS, NR, notch, AGC, squelch, **Opus encode** | the listener's `vibe-demod` worker (`VIBE_DSP_THREADS=1`, every multi-core server) or `vibe-listener` | `RxPipeline` → `clientAudioCb` → `onClientAudio` |
| listener decoders (FT8, CW, DRM, M17 …) | their own decoder workers (already, unchanged) | `DecoderHost` |
| background decoding VFOs | their own workers, batched to 25 ms (already, 8304cc43f) | `vibe_bgdecode.h` |

So extraction, demodulation, audio processing and Opus were ALREADY on each listener's own threads. The one thing still
paid on the shared `vibe-dsp` thread for every listener was the hand-off: a lock, a push and a condition-variable
**notify for every listener on every channelizer block**. A block is one hop of a ≤32768-point FFT, so the block rate
rises with the capture: 98/s on an RTL at 2.4 MS/s, 1318/s at 32.4 MS/s (an RX888 locked range). At 50 listeners that is
66,000 wakes a second on ONE thread — measured, 15.6 % → 30 % of an M5 Pro core (41 % with the demod worker on), and
every listener's own threads were woken 1318 times a second too.

★ The benchmark figure that started this ("19.3 % fixed + 1.33 % per listener on the hottest thread → ~38 listeners")
was a misreading of `lockedUsers.narrow`: `perHottestPct` is ONE LISTENER'S OWN thread, not an increment on the shared
thread, and `profileUsers` never added it to `fixedHottestPct`. But the model DID miss the real per-listener growth of
the shared thread (the wakes) — fixed below.

## What changed

1. **The batched wake** (`vibe_listener_queue.h`, `handBlockToListeners`, `clientThread`). Every block is still posted
   to every listener at once (one shared copy, as before), but a listener's thread is WOKEN only on the push that fills
   ~25 ms of blocks (`listenerBatchBlocks`: whole blocks within 25 ms, ≥ 1; ≤ 64). It then swaps out the whole queue and
   works through it block by block with exactly the per-block code it always ran. A partial batch is taken when the wait's
   deadline passes (`listenerBatchWaitMs`: two batches, ≥ 50 ms). The ~40 ms of slack sits ON TOP of the batch
   (`listenerQueueCap`), so a listener drops only when it is genuinely behind, as before; drops are still counted
   (`dropped`, `g_chanDrops`).
2. **The listener pipeline's demod hand-off** (`RxPipeline::setDemodQueueDepth`, `pipeline.cpp`). Fed a batch at once,
   a listener's thread and its `vibe-demod` worker woke each other for every block (a 4-slot queue). Listener pipelines
   (`clientRetune`: the audio and view pipelines) now get 16 slots with hysteresis (the feeder resumes at half), and for
   EVERY pipeline the worker is notified only when the queue goes empty → non-empty, and the idle condition only when
   somebody waits for what is now true. The radio's own pipeline keeps 4 slots (so `demodWaits` and tune pacing mean
   what they meant).
3. **The benchmark** (`vibe_benchmark_wide.h runLocked`, `measureProfile`; `vibe_bench_profiles.h profileUsers`). The
   harness runs the same batched hand-off and deep demod queue as the server, and TIMES the front end's hand-off. The
   front end without listeners is the fixed path; the hand-off per listener (`perFixedHottestPct`) is charged to the
   listener's total and bounds the figure on the shared thread: `hotN = (70 − fixedHottest) / perFixedHottest`, and the
   figure is never more than that. JSON gains `hotN` and `perFixedHottestPct`; the page and the app read neither (no UI
   change), `by` stays `cpu`.

Thread priorities unchanged: `vibe-listener` and `vibe-demod` take the audio rung, `vibe-dsp` stays where it was
(vibe_thread.h). No new threads.

## Trade-offs (said plainly)

- **Latency**: up to one batch (≤ 25 ms) before a listener's thread sees a block, ~12 ms on average. At an RTL's
  2.4 MS/s a batch is two blocks (20 ms); at 912 kS/s (HF+) a block is 13.5 ms and the batch is one — no change.
- **Memory**: the blocks of one batch stay alive meanwhile (shared by all listeners — one copy, not one each): at
  32.4 MS/s 32 blocks × 256 KB ≈ 8 MB; at 2.4 MS/s two blocks ≈ 0.5 MB. Bound per listener queue = slack + batch
  (85 blocks at 32.4 MS/s, 6 at 2.4) — blocks are shared, so the bound is on the shared set, not × listeners. The deep
  demod queue: 16 channel blocks per listener pipeline (a few KB each).
- **Audio content**: unchanged — proved bit-identical (below).

## Tests

- `vibeserver/test-listener-batch.cpp` (new, in run-tests.sh): the policy at every rate; no lost wake (20,003 blocks in
  bursts and pauses, a stop mid-batch, all in order, tail within the deadline); and the PCM of a WFM stereo and an NFM
  listener through the real RxPipeline, fed synchronously / one block a wake / batched / split 4-slot / split 16-slot
  batched — **bit-identical, all five**.
- `vibeserver/test-bench-wide.cpp`: the shared-thread bound (174 listeners at one wake a block, the cores bind once
  batched; JSON carries it).
- Server suites run: see the commit / report.

## Measurements

`bench-rx888` — RX888 at 64.8 MS/s ADC = a 32.4 MS/s locked range, the real front end (USB intake → converter → shared
FFT → listeners on USB 2.7 kHz), real time, 4 s each. `rx-front` = the shared `vibe-dsp` stand-in; `per-lis` = one
listener's own thread; `process` = everything. "Before" = origin/rx888-play's binary; "after" = this branch.

See the tables in the branch's report (filled from the runs listed there).
