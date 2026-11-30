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
- Server suites run (2026-11-30, the branch's own build, all green): test-server-audio-first 7, test-server-listener-id
  24, test-server-vfo-ab 115, test-server-vfo-dc 56, test-server-vfo-background 16, test-server-vfo-rec 35,
  test-server-iqout-wide 12, test-server-bg-locked 8, test-fm-defaults 31, test-session-audio-presence 11,
  test-server-bench-wide 18, test-server-aprs-shared 27 (+27 at 960 kS/s), test-server-shared-decoders 47. C++:
  test-listener-batch PASS, test-listener-queue 18, test-bench-wide 74, test-bench-hw 68, test-aprs-onair 27,
  test-wfm-stereo 11.

## Measurements

`bench-rx888` — RX888 at 64.8 MS/s ADC = a 32.4 MS/s locked range, the real front end (USB intake → converter → shared
FFT → listeners on USB 2.7 kHz), real time, 4 s each. `rx-front` = the shared `vibe-dsp` stand-in; `per-lis` = one
listener's own thread; `process` = everything. "Before" = origin/rx888-play's binary; "after" = this branch.

### M5 Pro (Mac, 15 threads), `VIBE_DSP_THREADS=1` (every multi-core server's split) — 2026-11-30

| listeners | front end before | front end after | one listener's thread before → after | process before | process after |
|---:|---:|---:|---:|---:|---:|
| 0  | 12.5 % | 11.6 % | — | 29.2 % | 27.4 % |
| 1  | 12.6 % | 11.7 % | 0.95 → 0.20 % | 28.8 % | 27.1 % |
| 10 | 15.5 % | 12.8 % | 1.75 → 0.25 % | 59.7 % | 34.2 % |
| 30 | 27.6 % | 15.1 % | 2.42 → 0.28 % | 166.2 % | 49.6 % |
| 50 | **43.0 %** | **13.8 %** | 2.55 → 0.30 % | **275.0 %** | **59.6 %** |

Hand-off time on the front end after: 0.03 / 0.18 / 0.82 / 1.55 % at 1 / 10 / 30 / 50 listeners (≈ 0.03 % a listener).
Without the demod split (`VIBE_DSP_THREADS` unset) the same story: front end 30.0 → 13.7 % and process 115.6 → 44.7 %
at 50. (The Mac is shared with other agents; ±2 % between runs is noise. The hottest thread at ≥ 10 listeners after the
change is the RX888 converter, `rx-conv`, not anything a listener adds.)

### Lenovo i5-11300H (x86, 4C/8T, Ubuntu 24.04), `VIBE_DSP_THREADS=1`, 0 listeners on its server at the time

| listeners | front end before | front end after | one listener before → after | process before | process after |
|---:|---:|---:|---:|---:|---:|
| 0  | 22.8 % | 21.3 % | — | 44.2 % | 39.4 % |
| 1  | 24.9 % | 25.0 % | 1.31 → 0.33 % | 49.8 % | 43.5 % |
| 10 | 28.3 % | 25.6 % | 1.22 → 0.35 % | 72.5 % | 50.7 % |
| 30 | 45.4 % | 25.7 % | 1.16 → 0.28 % | 134.2 % | 60.7 % |
| 50 | **54.0 %** | **32.2 %** | 1.16 → 0.28 % | **189.6 %** | **78.0 %** |

(The 50-listener front end after the change is ~6 points above the 30-listener one with only 0.9 % of hand-off in it — the
box was serving its own radio at load 2.8 while measured; the 0–30 rows show no growth.)

### The benchmark's own listener figure (the wide profiles at 32.4 MS/s, M5 Pro, 15 threads)

`VIBE_DSP_THREADS=1 VIBE_BENCH_RADIOS=usrp:3:locked VIBE_BENCH_WIDE_RATE=32400000 vibeserver-bench 3 - - -`, with
`VIBE_LISTENER_BATCH=0` for the old hand-off (same model, so `hotN` shows what the old model missed):

| profile | one wake a block: n (cpuN / hotN) | batched: n (cpuN / hotN) | per listener, total | shared thread per listener |
|---|---|---|---|---|
| SSB/AM/NFM (narrow, NFM heaviest) | **249** (249 / **249** — the shared thread binds) | **938** (938 / 3306) | 3.18 → 1.03 % | 0.237 → 0.018 % |
| WFM | 185 (185 / 238) | 334 (334 / 2670) | 5.22 → 2.89 % | 0.247 → 0.022 % |
| WFM + Advanced RDS | 118 (118 / 238) | 172 (172 / 2670) | 8.15 → 5.57 % | 0.247 → 0.022 % |

Fixed hottest (the front end without listeners) 11–13 % here. Before this branch the model had no `hotN` at all, so the
one-wake-a-block narrow figure it would have printed (~300) was past what the shared thread could actually carry (249).
On a Pi the same rule decides: the figure is the smaller of the cores and the shared thread, and with the batch the
shared thread is no longer the one that binds.

### Pi 4 / Pi 5 — ESTIMATED, not measured

The wake costs about the same on both machines measured: (43.0 − 12.5) / 50 / 1318 ≈ 4.6 µs per listener per block on
the M5, (54.0 − 22.8) / 50 / 1318 ≈ 4.7 µs on the i5. Taking ~3× that on a Pi 4 (Cortex-A72) and ~2× on a Pi 5 (A76):

| capture | blocks/s | Pi 4 shared thread per listener, before → after | 50 listeners, before → after |
|---|---:|---|---|
| RTL 2.4 MS/s | 98 | 0.14 → 0.07 % | +7 → +3.5 % |
| RSP 8 MS/s | 326 | 0.46 → 0.06 % | +23 → +3 % |
| 32.4 MS/s | 1318 | 1.8 → 0.06 % | +90 % (impossible) → +3 % |

Pi 5 ≈ two-thirds of those. Each listener's OWN threads were paying ~2–3× the shared thread's wake cost again (woken per
block, plus the demod ping-pong); that is gone too, which is total CPU the Pi's other three cores get back. The fixed
part (the forward FFT, which no listener count changes) is what decides a Pi's top rate — the wide benchmark measures it
on the box.
