# RX888 front end on the Apple GPU (Metal): measured feasibility + plan

Status: INVESTIGATION (2026-12-10). No VibeServer source was changed. The bench code lives in the session scratchpad
(`scratchpad/gpu/cpuprof.cpp`, `gpubench.mm`, `thtop.c`) and is not committed.

## 0. Verdict (short)

**It works, and it is exact, but at about 0.4 of a core it is not worth building now. It does not fix the burst problem.**

* **Feasible and correct.** The whole RX888 front end runs on the M1 Air's 7-core GPU at 7× real time when flat out:
  the half-band, the overlap-save forward FFT, 66 background channel cuts with their IFFTs, and the waterfall row.
  Paced at real time it keeps the GPU at its **lowest clock (396 MHz), 30 % busy, 0.56 W**. Every output matches the
  CPU path to −129 dB or better.
* **The saving is small, because the front end is small.** Live on the Air, the movable part costs **~55 % of one core**
  out of ~310 %. The other ~2.1 cores are decoders, demods and skimmers, which stay on the CPU. The GPU path still costs
  ~10 % of a core (Metal submit and completion threads, 4-block batches), plus ~5 % for the work around it (stats,
  fan-out). Net: **~40 % of a core freed (≈ 13 % of the engine)**, or ~45 % with 12 ms batches.
* **Power is about break-even.** The GPU adds 0.56 W (measured with macmon). The CPU work it replaces is roughly
  0.5–0.6 W, inferred from ~3.3 W of CPU power for ~3.1 cores. That is not a clear thermal win on the fanless Air.
* **Bursts.** The front-end threads already run in the real-time IQ work group on P-cores. A burst hurts the decoders,
  and the GPU does not help them. macOS also gives the GPU no real-time guarantee: Photos and media analysis use the GPU
  too. That would add a new way to drop IQ.
* **Do these first (CPU only, every platform):** stop the 256 KB-per-consumer block copies, and use fewer
  SlicePool workers on the Air. The live cost is ~2× the single-thread cost. Keep the GPU bench and plan below for
  later, if the CPU still matters after that.

## 1. The path today, and what could move

RX888 at 64.8 MS/s ADC (int16, real) → 32.4 MS/s complex. One USB transfer = 512 KB = 262 144 words = 4.05 ms =
131 072 complex out = 5⅓ channelizer blocks (N = 32768, hop 24576, 1318.4 blocks/s).

| Stage | Where now (thread) | Data rate | GPU? | What must come back to the CPU |
|---|---|---|---|---|
| USB reap | `vibe-rx888-usb` (libusb) | 130 MB/s int16 | no (USB) | — |
| De-randomise, clip/peak/Σx/Σx² stats, fs/4 mix, 215-tap half-band (108 non-zero, 54 MACs/out) | `vibe-rx888` + `vibe-rx888-w1..3` (`rx888dsp::RealToComplex`) | in 130 MB/s, out 259 MB/s cf32 | **yes** (`r2c` kernel, bit-close: 3e-8) | the gain loop's Stats (clips, peak, Σx, Σx²) — a reduction, a few hundred bytes per transfer |
| Overlap-save window + forward FFT N=32768 | `vibe-dsp` + `vibe-dsp-fft1..3` (`Channelizer::feed`, vDSP) | 1318 FFTs/s, 345 MB/s of bins | **yes** | the bins (256 KB/block), for whatever stays on the CPU (listeners, voice skimmer, VARA tag) — in a shared (unified) buffer, no copy |
| Block copy per consumer (`handBlockToListeners`, `bgRun_.feedBlock`, `voiceHub_`) | `vibe-dsp` | 345 MB/s per consumer | goes away for bg if extracts move; listeners could take a ref to the GPU slot | — |
| Wide waterfall row (40/s: \|X\|² → dB, fftshift) | `vibe-dsp` (`emitWideFromBins`) | 40 × 128 KB/s | **yes** (`wide` kernel) | the dB row (128 KB, 40/s) |
| Background VFO cuts: gather + taper + causal phase + 1/N + block rotation + small IFFT (57 × 64 bins + Band slices 512 bins) | `vibe-bgdsp` (`processBlock` → `extract`) | 1318 × 63 small IFFTs/s | **yes** (fused `xifft` kernel) | each VFO's channel IQ: 48 samples × 8 B per block (≈ 30 MB/s total for 57 VFOs — trivial) |
| Radar canceller, demod (`rx->feed`), decoders | `vibe-bgdsp`, `vibe-bgdemod`, `vibe-bgdec`, band skimmers | — | **no** (branchy, stateful, small) | — |
| Per-listener pipeline (own extract, zoomspec views, demod, NR, Opus) | listener threads | — | extract/zoom could, later; the rest no | — |

## 2. Where the CPU goes (measured, not guessed)

### 2a. Live, per thread, on the Air (read-only libproc snapshot, 10 s, no `sample`, no suspension)

`thtop` reads each thread's name and CPU time twice via `proc_pidinfo(PROC_PIDTHREADINFO)` — no sampling, nothing
stopped. Taken 02:25–02:26, **11 minutes after a reboot (load average 12–16, post-boot bursts still running)**, background
decoding on (57 VFOs), apparently no audio listener. Two 10-s runs:

| Thread(s) | Run 1 | Run 2 | Role |
|---|---|---|---|
| vibe-bgdec ×101 | 87.1 | 87.6 | decoders |
| vibe-bgdsp ×1 | 39.2 | 41.1 | bg front: extract + radar cancellers + per-VFO demod feed |
| vibe-bgdemod ×89 | 35.7 | 37.1 | demods |
| vibe-bandcw/psk/rtty, vibe-bghfdl, ft8slot, ndb, navwarm | 92.8 | 78.0 | band skimmers + decoders |
| **vibe-rx888 (converter) + vibe-rx888-w1..3** | 6.6 + 15.5 | 6.8 + 16.0 | **half-band R2C** |
| **vibe-dsp + vibe-dsp-fft1..3** | 12.8 + 15.9 | 12.6 + 15.5 | **forward FFT, fan-out, wide row** |
| vibe-rx888-usb | 3.6 | 3.7 | libusb |
| unnamed ×49, hotplug | 10.6 | 2.9 | HTTP, misc |
| **total** | **319.6** | **303.0** | |

A third run at 02:36 (after another reboot, with one listener on) agreed: total 318 %. The front end was vibe-rx888
6.8 + w 16.2 + vibe-dsp 14.8 + dsp-fft 16.1. The listener added vibe-listener 11.2 + vibe-demod 3.2. vibe-bgdsp was 41.9.

So the brief's premise needs correcting: the "remaining ~1.6 cores" is **not** front end. Decoders + demods + skimmers
are ~2.1 cores, `vibe-bgdsp` ~0.4, and the whole GPU-movable front end (R2C + forward FFT + DSP thread) is
**~55 % of one core** (22 % R2C, 28 % FFT/DSP thread, plus ~3 % of bgdsp's extracts). The USB thread (3.7 %) stays.

### 2b. Offline, one thread, the same vibedsp sources (cpuprof.cpp; 1 s of signal)

| Stage | M5 Pro | M1 Air (P-core, while serving) |
|---|---|---|
| A. R2C half-band (NEON), 64.8 → 32.4 MS/s | 10.0 % | 15.2 % |
| B. forward FFT N=32768 ×1318/s (vDSP) | 5.5 % | 7.4 % |
| C. one 256 KB block copy per block, **per consumer** | 0.4 % | 0.9 % |
| D. wide row, 40/s | 0.2 % | 0.3 % |
| E. 57 × 64-bin + 6 × 512-bin extracts | 1.6 % | 2.5 % |
| sum A–E (2 consumers) | ~18 % | ~27 % |

Live it costs about twice the single-thread figure (~55 % vs ~27 %): the work is split over 8 threads (converter + 3,
DSP + 3) with a SlicePool hand-off per buffer, runs on whatever core is free (E-cores included), and contends with ~250
other busy threads. That overhead is exactly what a GPU offload would also remove.

At N = 131072 (M5 Pro): R2C 9.9 %, FFT 5.4 %, wide 0.7 %, extracts 1.6 % — the same total.

## 3. The Metal bench (gpubench.mm)

One command buffer per batch of B blocks; everything in `MTLStorageModeShared` (unified memory: the CPU reads bins,
rows and channel IQ in place — **no copies back**). Per batch: `carry` (overlap tail) → `r2c` (the exact VibeServer
half-band, fs/4 mix, de-randomiser) → forward FFT → `xifft` (gather + weights + per-block rotation + inverse FFT, fused,
one threadgroup per channel) for 60 × 64-bin and 6 × 512-bin channels → `wide` dB row. Three slots in flight. Two FFT
implementations:

* **MPSGraph** (`fastFourierTransform`, complex64, compiled executables, encoded into an `MPSCommandBuffer`).
* **Hand-written**: four-step FFT (N = N1·N2, two dispatches, radix-2 in threadgroup memory, double-precision twiddle
  table), the overlap-save window read straight from the linear buffer (no gather copy), extract fused into the IFFT.
  One compute encoder, 6 dispatches per command buffer.

**Correctness (both machines), against the CPU reference (`RealToComplex` scalar → `Channelizer::feed` → `extract`):**
R2C max error 3e-8 (signal 0.39); bins −131 dB below peak; 64/256/512/2048-bin channels −130 dB. Numerically
indistinguishable from the CPU path (float rounding only).

"CPU" below = CPU time per second of real-time signal, in % of one core, **paced at real time** (a batch submitted as
its last sample would have arrived), with the pacing loop's own cost (≤ 0.6 %) not subtracted. "Process" includes
Metal's completion-handler / driver threads.

### M5 Pro (20-core GPU class), N = 32768

| FFT | B (ms/CB) | latency p50 / p99 | GPU time/CB p50 | submit thread | whole process | flat-out |
|---|---|---|---|---|---|---|
| MPSGraph | 1 (0.76) | 0.29 / 0.94 ms | 0.03 ms | 15.1 % | 24.5 % | 12× |
| MPSGraph | 4 (3.0) | 0.84 / 2.55 ms | 0.28 ms | 6.4 % | 9.5 % | 37× |
| MPSGraph | 16 (12.1) | 1.90 / 3.81 ms | 0.98 ms | 3.5 % | 4.7 % | 40× |
| hand-written | 1 (0.76) | 0.23 / 0.72 ms | 0.08 ms | 4.0 % | 12.8 % | 16× |
| hand-written | **4 (3.0)** | **0.90 / 2.57 ms** | 0.44 ms | **2.4 %** | **5.8 %** | 30× |
| hand-written | 16 (12.1) | 2.05 / 4.07 ms | 1.42 ms | 1.3 % | 2.5 % | 33× |
| hand-written, N=131072 | 1 (3.0) | 0.83 / 3.03 ms | 0.47 ms | 1.9 % | 5.0 % | 25× |
| hand-written, N=131072 | 4 (12.1) | 2.18 / 4.04 ms | 1.52 ms | 1.3 % | 2.5 % | 32× |

MPSGraph's encode alone is 0.08–0.24 ms per command buffer (most of its CPU); the hand-written path encodes in
0.03–0.07 ms. **MPSGraph is the wrong tool here**; the hand-written kernels are both cheaper and exact.

### M1 Air (7-core GPU), live server running

Same binary, copied to /tmp on the Air and deleted afterwards. Run at 02:36–02:40, 5 min after a reboot, with one
listener connected and background decoding on. The server's own ~3.1 cores were running on the same chip throughout.

| FFT | N | B (ms/CB) | latency p50 / p99 / max | GPU time/CB p50 | GPU busy (at its clock) | submit thread | whole process | flat-out |
|---|---|---|---|---|---|---|---|---|
| hand-written | 32768 | 1 (0.76) | 0.65 / 0.81 / 3.9 ms | 0.36 ms | 48 % | 8.3 % | 24.1 % | 5.0× |
| hand-written | 32768 | **4 (3.0)** | **1.62 / 1.88 / 3.5 ms** | 1.17 ms | 39 % | **4.2 %** | **10.3 %** | 7.1× |
| hand-written | 32768 | 16 (12.1) | 5.19 / 5.50 / 7.0 ms | 4.40 ms | 36 % | 2.2 % | 4.5 % | 8.0× |
| MPSGraph | 32768 | 4 (3.0) | 1.54 / 1.89 / 8.5 ms | 0.68 ms | 23 % | 14.9 % | 22.6 % | 9.0× |
| hand-written | 131072 | 1 (3.0) | 1.61 / 1.88 / 5.8 ms | 1.18 ms | 39 % | 3.9 % | 9.9 % | 6.8× |

Correctness on the M1: R2C 3e-8, bins −129 dB, channels −130 to −132 dB. No slot ever ran out (0 waits) in any paced run.

**Power (macmon, sudoless, 1-s samples, B=4 hand-written):** before: GPU 0.00 W, CPU 3.1–3.5 W, package 3.7–4.2 W.
During: **GPU 0.56 W at 396 MHz, 30 % usage**, CPU 3.24–3.40 W, package 4.6–4.8 W. After: back to 0 W within 2 s.
That is the GPU's lowest DVFS state. The front end barely wakes it.

Notes:
* MPSGraph's FFT uses less GPU time than my radix-2 kernels (0.68 vs 1.17 ms/CB) but 3.5× the CPU (0.29 ms encode
  per CB). A radix-4/8 version of the hand-written FFT should close most of the GPU-time gap. GPU time is not the
  constraint here; CPU is.
* "Whole process" minus "submit thread" (~6 %) is Metal's completion-handler and driver threads. In a real build the
  completion would wake the DSP thread, which wakes anyway, so some of that is a cost the server already pays.
* B=4 (one batch every 3 ms, near the 4.05 ms USB transfer) is the sweet spot. It adds ~1.6 ms of latency (p99 1.9 ms),
  which is less than the CPU path's own per-transfer compute on 8 threads and far inside the 40 ms listener slack.

## 4. Expected saving on the Air

| | % of one core (Air, live) |
|---|---|
| Moves off the CPU: R2C (vibe-rx888 6.8 + w1..3 16.2) | −23 |
| Moves off the CPU: forward FFT + wide row (vibe-dsp-fft 16.1 + most of vibe-dsp 14.8) | −27 |
| Moves off the CPU: bg extracts + the 256 KB block copy into its queue (part of vibe-bgdsp) | −4 |
| GPU path's own CPU, B=4 (submit + Metal threads) | +10 |
| Stays on the CPU: Stats reduction summing, the DSP thread's fan-out to listeners / voice skimmer / VARA tag | +3 to +5 |
| **Net** | **≈ −40 (B=4), ≈ −45 (B=16)** |

That is ~0.4 core out of ~3.1, or ~13 % of the engine. The GPU stays at its minimum clock. Latency is +1.6 ms at B=4.
Power is roughly break-even (+0.56 W GPU against an estimated −0.5 to −0.6 W CPU). For comparison, the bg decoders
alone are ~2.1 cores.

## 5. Risks

* **The saving is modest.** ~0.4–0.5 core out of ~3. The decoders (~2.1 cores) are the bulk and stay on the CPU.
  Cheaper, CPU-only wins for the same threads exist (see §7) and should be weighed first.
* **GPU contention / scheduling.** macOS gives no real-time GPU priority to a user process; WindowServer, Photos
  analysis (`mediaanalysisd` also uses the GPU and ANE), and Spotlight compete. A blocked GPU = dropped IQ for every
  listener. Mitigation: ≥ 3 slots in flight (12 ms+ of slack), a watchdog per command buffer (latency > N ms or a
  `MTLCommandBufferStatusError` → fall back to the CPU path for that buffer, sticky after repeated misses), and log it.
  Burst behaviour under `mediaanalysisd` is **not yet measured** — it is the deciding test (step 3 of the plan).
* **Fanless Air thermals.** The GPU path does the same arithmetic on lower-clocked silicon; at < 20 % of the GPU it
  should run cooler than 4 P-core-equivalents of NEON, but that is inferred from CPU time, not measured power (no
  sudo for `powermetrics`). Measure with `macmon` (already installed on the Air, no sudo) before deciding.
* **Bit-exactness.** GPU float order differs from NEON: −130 dB differences, not bit-identical. test-rx888 /
  test-channelizer-par compare bit for bit today; the GPU path needs tolerance-based tests (−120 dB) and the CPU path
  remains the reference.
* **Phase reference.** The per-block rotation uses `blockIndex` in double precision; it must stay on the CPU (as in the
  bench) — float on the GPU would lose precision after ~10⁵ blocks.
* **Two code paths.** Linux/Pi/Android keep the CPU path; every channelizer change (taper, causal delay, the 12-10
  comb fix) must land in both. The bench's kernels share the weight tables with the CPU code, which limits drift.
* **Memory.** 3 slots × (lin + tmp + spec) at N=32768, B=6 ≈ 15 MB of shared buffers — fine on 8 GB.
* **Failure / fallback.** No Metal device (VM, old Intel Mac), or `newLibraryWithSource` fails → CPU path, as now.

## 6. Plan

1. **Prototype behind a flag (Mac only, `VIBE_GPU_FRONT=1`)**: a `GpuFrontEnd` class in `vibedsp/` (Objective-C++,
   compiled only for the Mac server) that owns the Metal state and implements `r2c` + four-step FFT + `wide` with the
   bench's kernels, fed one USB transfer at a time (a GPU-side ring handles the 5⅓ blocks per transfer). Output: a ring
   of bin slots in shared memory; the DSP thread's `onBlock` callbacks run on the completion, in order, with the same
   `blockIndex`, so listeners, voice skimmer, VARA tag and bg `feedBlock` are untouched. Stats (clips/peak/Σx/Σx²) via
   a threadgroup reduction, summed on the CPU per transfer (they are integers: exact). Libusb transfer buffers become
   `newBufferWithBytesNoCopy`/shared `MTLBuffer` contents, so the int16 never gets copied.
   **First prototype step:** lift `gpubench.mm`'s kernels into that class and A/B it offline on the comb harness's
   recordings (scratchpad/comb) — the channel outputs must match the CPU path to −120 dB.
2. **Move the background cuts** (`xifft`): bgRun_ hands its VFO list (centre bin, bins, taper div) to the GPU front;
   `processBlock` receives slices instead of bins — removes bgdsp's extracts and the 256 KB/block copy into its queue.
3. **Measure on the Air, the deciding test**: per-thread CPU (thtop) and `macmon` power, before/after, through a
   reboot burst (the 12-10 burst test). Ship only if the front end's ~55 % falls to ≤ 15 % and no IQ is dropped
   during the burst.
4. Later, optional: listeners' channels and zoomspec views from the same GPU slot (one more fused kernel per listener).

## 7. CPU-only alternatives worth doing first or alongside

* `handBlockToListeners` and `bgRun_.feedBlock` copy 256 KB per block per consumer (0.9 % of a P-core each on the
  Air); a ref-counted slot ring would remove the copies on every platform.
* The front end's live cost is ~2× its single-thread cost: 8 threads + SlicePool hand-offs for ~27 % of work. Fewer
  workers on the Air (e.g. `VIBE_RX888_WORKERS=1`, `VIBE_FFT_WORKERS=1`) may cut the overhead; check it keeps up in a burst.
* 215 → shorter half-band taps is a quality trade (documented in vibe_rx888_dsp.h) — not proposed.
