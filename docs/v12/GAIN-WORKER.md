# Gain writes off the sample path — the gain worker (b101)

`android/app/src/main/cpp/vibe_gain_worker.h`. A radio's gain writes run on a thread of their own, never on the thread
that asked (a listener's socket, VibeAGC on the DSP tick, the kick) while that thread holds the shim's `modeMtx`
(`VIBE_HW_LOCK`), which the DSP thread takes once per buffer. `VIBE_GAIN_WORKER=0` in the environment = the old in-line
path, read once per process.

| radio | where | thread |
|---|---|---|
| RTL-SDR | the shim's hardware writer (`startHwWriter`) | long-standing |
| RX888 | its own `vibe-rx888-gain` | f39ec3e11 |
| Airspy HF+, Airspy R2/Mini, HackRF, USRP | `vibe-ahf-gain`, `vibe-asp-gain`, `vibe-hrf-gain`, `vibe-usrp-gain` | b101 |
| **SDRplay RSP** | **`vibe-rsp-gain`** (`sdrplay_source.cpp`) | **b101, 12-05 (branch b101-rsp-gainworker)** |

## RESUME HERE (12-05)

- **SDRplay done, tested on the stub and on a real RSP1A.** Branch `b101-rsp-gainworker`, not merged.
  `test-gain-worker` 64/64 (Mac). The bench (`vibeserver/tool-rsp-gain-bench.cpp`) ran twice on the Lenovo's RSP1A.
- **Open decision: pace the RSP's IF writes on the worker.** A listener's IF slider dragged at 40 steps a second
  wedges OpenRSP's device: each Update takes 50 ms and then **5 s, then returns `ServiceNotResponding`**, and the stream
  falls to 4–12 % of its rate. It happens whichever path makes the writes. 10 a second is fine, and VibeAGC's own budget
  (IF ≥ 250 ms apart, ≤ 5 writes/s) is fine. With the worker the DSP never feels it (modeMtx held ≤ 0.02 ms, 0 IQ
  drops). On the old path the slider's thread held modeMtx for 5 s per move: 5760 of 5855 buffers dropped, an 86 s
  DSP stall. A spacing on the worker (for example ≥ 100 ms between gain-struct Updates, latest wins in between) would
  stop the wedge itself. The worker makes that free for the caller. It is NOT built: the safe threshold between 10/s
  and 40/s is unmeasured. It needs another few minutes on an idle RSP, and the cause may be in OpenRSP (vendor/openrsp).
- Not tested live: VibeAGC (the shim's loop) converging on the worker. The bench drives the setters VibeAGC calls, at
  its budget ceiling, and checks the API's own IF AGC converging through the worker. It does not run the shim. A
  scratch server on an idle RSP would close that gap.

## How the RSP is hooked

`sdrplay_api_Update` is a round trip to the API service and it blocks. Every public gain setter of `SdrplaySource`
is now a thin front. The old body is unchanged, renamed `*Now`, and posted to the worker, which runs it under
`api_mtx`:

`setGainTenthDb`, `setLnaState`, `setIfGainReduction`, `setGainPair` (VibeAGC's one-Update pair), `setIfAgc`,
`setIfAgcSetPoint` (the RSP's own AGC set point), `restartIfAgc` (the kick), `setIfAgcDynamics`. The `dcRecalibrate`
after an LNA move goes with its body.

- **The caller never takes `api_mtx`.** A worker blocked in Update holds it, so waiting for it under modeMtx would
  bring the stall back.
- **Shadows.** The front records what was asked, tagged with its post sequence. `currentLnaState`, `currentIfGr`,
  `ifAgcEnabled` and `ifAgcSetPointDbfs` answer with the asked value until that write has landed, then read the
  parameter block again. Without this, VibeAGC's per-tick check "was the gain set from elsewhere?" would trip on every
  write still in flight.
- **Refusals answer at once, from the asked state.** `setIfGainReduction` and `setGainPair` return false while the
  IF AGC is ASKED on, the same rule as before. `setGainPair`'s true now means queued. An API refusal is counted on the
  worker (`gainRejects()`), and VibeAGC reads that every tick and trips on three, as it did.
- **Latest wins only for states.** The LNA, IF reduction, pair, slider, set point and dynamics are final states:
  the newest replaces one still waiting. IF AGC on/off and restart are events (the API acts on a transition), so each
  gets a key of its own and is never dropped. Order is kept.
- **close() drops what is waiting.** It bumps an epoch before taking `api_mtx`, and a job from an older epoch does
  nothing. Bumping it after the lock let ten queued writes through first: the worker re-takes the lock between jobs
  faster than a waiting close() wakes. The job in flight finishes whole.
- **open()** writes its seed values with the `*Now` forms, struct only and before Init, on its own thread.
- **Landed hook.** `setGainLandedHook` → the shim's `noteOwnGainWrite()` (the step smoother's window), as for the
  other radios.
- Not moved, on purpose: `setFrequency`, `setSampleRate`, `restartStream`, notches, bias-T and antenna. They are
  stream changes, not gain steps. The RTL is untouched.

## Tests

- **`vibeserver/test-gain-worker.cpp` §4** (`scripts/run-tests.sh test-gain-worker`). The real `SdrplaySource`
  runs against a stub `sdrplay_api`: `-DVIBE_SDRPLAY_STUB_API` binds the test's functions instead of dlopen, and no
  shipped build defines it. Every gain Update sleeps 50–200 ms. Proven: no drop, modeMtx ≤ 0.07 ms per move, every
  Update off the caller and the DSP, the getters right on every move, superseded writes skipped (4 struct Updates for
  24 moves), the last move's values in the radio, the take-over's AGC OFF written first, gRdB written only with the
  AGC off, AGC on/off/on all written ("101"), two restarts both whole, re-enable seeding 59 before the AGC goes on,
  set point latest-wins (1 of 10 written), 3 refusals counted, nothing run after close(), re-open clean. The control
  (`setGainWorkerEnabled(false)`) drops 1465 of 1738 buffers with every Update on the caller. **64/64**, three runs.

## Live measurements — Lenovo RSP1A (serial 2235030199), 12-05

The bench used OpenRSP 3.15 (the installed `vibeserver-rsp.service`) at 7.1 MHz, 2 MS/s, on the YouLoop + LaNA. Its
queue is bounded like the shim's int16 USB path: max(262144, 0.25 s) samples. Each phase moves the gain under a
stand-in modeMtx while a stand-in DSP thread takes it once per buffer. The full logs were run1.txt and run2.txt
(scratch, not kept).

Run 2 (both rounds alike; round 1 shown):

| phase | path | Updates (on caller) | Update p50 / p99 / max ms | modeMtx hold max ms | IQ drops | DSP gap max ms |
|---|---|---|---|---|---|---|
| VibeAGC 5/s, 50 moves (pair, LNA every 4th) | old | 75 (75) | 0.23 / 0.31 / 0.31 | 0.36 | 0 / 20448 | 64.0 |
| | worker | 74 (0) | 0.23 / 0.45 / 0.69 | **0.02** | 0 / 20448 | 64.8 |
| IF slider 10/s, 20 moves | old | 20 (20) | 0.29 / 0.44 / 0.44 | 0.45 | 0 | 64.0 |
| | worker | 20 (0) | 0.23 / 0.32 / 0.32 | **0.01** | 0 | 64.0 |
| LNA slider 20/s, 20 moves (+ DC recal each) | old | 40 (40) | 0.08 / 1.40 / 1.40 | 1.47 | 0 | 48.2 |
| | worker | 40 (0) | 0.23 / 0.33 / 0.33 | **0.02** | 0 | 62.8 |
| IF slider 40/s, 40 moves | worker | 10 (0) | 50.4 / **5000** / 5000 | **0.02** | 0 / 1109 | 48.3 |

Run 1, the same 40/s drag on the **old** path: 40 Updates on the caller, p50 50 ms, p90 5000 ms, **modeMtx held
5010 ms**, **5760 of 5855 buffers dropped**, **DSP gap 86 s**. (Run 1's queue was 8 buffers deep, which drops on
OpenRSP's ~47 ms delivery bursts alone, worker or not: ~700 of 20448 in both modes. Run 2 bounds it by time, as the
shim does.)

What it shows:

- **On a healthy OpenRSP an Update costs ~0.25 ms** (p99 ≤ 1.4 ms), well inside the shim's 0.25 s queue. At normal
  rates the old path dropped nothing on this host either. The gain the worker buys is the bad case: a write that
  blocks for seconds (the wedge above, a busy or hung service, `ServiceNotResponding`) no longer holds modeMtx at
  all. The worst hold measured on the worker was **0.03 ms**, against **5 s** in line.
- **No waterfall freeze.** The DSP's longest gap was the same in both modes (48–65 ms, OpenRSP's own delivery
  bursts), even through the 5 s wedge on the worker. On the old path the wedge stalled it for 86 s.
- **The radio's own sample counter showed no holes** (`usbDroppedSamples` 0) in any phase.
- **The AGC converges through the worker.** The API's IF AGC was switched on through the worker, seeded at gRdB 59
  with a −30 dBFS set point. The first GainChange came 0.10 s after the switch, and it settled in ~1 s at gRdB 43,
  ADC peak −21…−25 dBFS, with small moves to 41 after. That switch was 4 Updates, none on the caller.

### What was done on the Lenovo (12-05, GMT)

Both RSPs are held by the installed service: RSP1A 2235030199 = `vibeserver@2235030199` on :48001, RSP1B 240513CA60 =
`vibeserver@240513CA60` on :48002. The bench needs the radio to itself, so the RSP1A's worker was stopped for each
run. Listeners were 0 on :48000/:48001/:48002, checked before and again right before each stop. The RSP1B was not
touched.

- Built the bench on the Lenovo in `vibeserver-build:bookworm-amd64` from a minimal copy in `~/rspgw-bench`, not
  `~/vibesdr-src`. Ran it as user `vibeserver` from `/tmp/rspgw`. Both were deleted afterwards.
- Run 1: `systemctl stop vibeserver@2235030199` at 02:29:48. The bench was killed by its 240 s timeout, stuck in the
  old-path 40/s wedge. `systemctl start` at 02:33:53. The worker reported "in use by another program" until the API
  service released the device (02:33:58), then reopened the RSP1A at 02:34:24 (0.898 MHz, 3 MS/s, as before).
- Run 2: stop at 02:35:01, the bench finished normally, start at 02:36:38, RSP1A reopened at 02:36:38.
- Total RSP1A downtime ≈ 6 min 15 s. The RSP1B worker, the front door and `vibeserver-rsp` were never restarted, and
  the RSP1B's journal shows nothing in the window.
- Final state 02:37: `vibeserver`, `vibeserver-rsp`, `vibeserver@2235030199` (new PID, NRestarts 0) and
  `vibeserver@240513CA60` (same PID 3463143) are all active. All three ports answer `vibeserver.json` with
  `iqDrops 0`. The installed package is 12.0.0~beta100-local50 and the `/etc/vibeserver/vibeserver.conf` md5 is
  unchanged. Nothing was installed, published or edited.

To re-run it: build `vibeserver/tool-rsp-gain-bench.cpp` + `sdrplay_source.cpp` with
`-DVIBE_HAVE_SDRPLAY -DVIBE_OPENRSP_LIB="/usr/lib/vibeserver/openrsp/libsdrplay_api.so.3" -I vendor/openrsp/include`.
Then run `sudo -u vibeserver ./tool-rsp-gain-bench --serial <idle RSP> --freq 7100000 --rate 2000000 --secs 10`.
`BENCH_FAST_DRAG_OLD=1` adds the old-path 40/s drag. Expect that to wedge the device for about 200 s.

## b101 coordinator follow-up (12-05): RSP writes PACED at ≥ 100 ms
The open decision above is settled in code: `GainWorker::setMinIntervalMs(100)` on the RSP's worker only (every other
radio 0 = unpaced). Writes posted during the gap supersede by key, so the newest value is what lands; events (AGC on/off,
restart) are kept in order, just spaced. A job dropped because its device closed calls `noteNoWrite()` and owes no gap,
so close() still drains at once. 10/s was measured clean on the Lenovo, 40/s wedged OpenRSP; VibeAGC steps at ≤ 5/s, so it
never waits. `test-gain-worker` testPacing: 40 asks in 0.4 s → 6 writes, ≥ 100 ms apart, last value lands — 68/0.
