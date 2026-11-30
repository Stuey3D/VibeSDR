# Dig deeper holds on a big box — why a slot was skipped (branch `ft8-deep-mc`, 2026-11-30)

## RESUME HERE

- **Built:** every slotted engine (FT8 / FT4 / FT2, JS8, WSPR, Q65, FST4 / FST4W) now says WHY it skipped a slot
  (`decoders/slot_log.h` `SkipClassifier`: BURST / STARVED / WORK), and the Band spotter lets only the kinds that less
  depth can cure reach the load ladder. `VIBE_SLOT_LOG=1` prints a line per slot decoded and skipped.
- **Tested:** `test-slot-skips` (new, 23 checks) and the digital / band / background suites (counts in the commit and the
  agent report). `vibeserver/bench-band-slots.cpp` measures slot decodes in real time on 1–12 busy bands.
- **Not done / open:** the real cause on Stuart's RX888 has not been seen on the box itself — run it there with
  `VIBE_SLOT_LOG=1` (docker: add it to the compose environment) and read the `[slot] … SKIPPED (…)` lines next time the
  ladder logs. The ladder line now names the engine and the kind.

## What Stuart saw

RX888 on a Ryzen 5 5500 (12 threads), DECODE EVERYTHING: 12 Band VFOs 2200 m – 10 m, the machine 25 % busy, Stuart
listening. Log: `FT8 dig deeper: on (from the benchmark)`, then twice in four minutes
`background decoding: Band: CPU behind (a slotted mode skipped a slot) — decode depth reduced to no Dig deeper`.

## Measured (M5 Pro, `bench-band-slots`, real time, gate on the slice's own bins, one shared ladder, a listener on)

Every band given the same busy 20 m (the worst case: every band as busy as 20 m). Dig deeper on, full depth.

| run | FT8 slot wall avg / max | FT8 decodes a slot | FT4 | FT2 | JS8 lanes | skips | process CPU |
|---|---|---|---|---|---|---|---|
| 2 bands, 60 FT8 a slot, 40 s | 23 / 24 ms | 45 | 6 / 7 ms | 3 / 4 ms | 3–4 ms | 0 | 2 % of a core |
| 12 bands, 80 FT8 a slot, 150 s | 37 / 45 ms | 54 | 10 / 18 ms | 4 / 7 ms | 3–6 ms | 0 | 14 % of a core |
| 2 bands, 80 a slot + 200 impulses/s (clip splatter) | 37 / 40 ms | 50 | 10 / 11 ms | 4 / 6 ms | 3–4 ms | 0 | 4 % |
| 12 bands + an 8 s hole in the capture (bridged) | 31 / 42 ms | 38 | 9 / 13 ms | 4 / 9 ms | 3–6 ms | 0 | 13 % |

Each engine's slot decodes ran on its own thread (12 distinct threads per mode for 12 bands); the decode's thread CPU
equals its wall time (never waiting). **Both hypotheses in the brief are false on this measurement:** a busy band's FT8 slot
at full depth with Dig deeper takes ~40 ms, 0.3 % of its 15 s slot — it does not take > 15 s on one thread; and no two
bands' slots queue on a shared worker (FT8/FT4/FT2/WSPR have one worker per engine; JS8's submodes share one per engine;
only Q65 shares a process-wide decoder per period, and Q65 is VHF/UHF only — not on 2200 m – 10 m). A Ryzen 5 5500 core is
slower than an M5's, but not by 300×.

So a pool for one slot's candidates, or slot N+1 on another worker, would buy nothing here — **not built** (it would add
threads and a second window's memory per engine for no measured gain).

## Where a skip can come from without the CPU being short

An engine skips when its last window is still waiting or decoding as the next completes ("skip, never wait"). With
decodes this short, that happens only when:

- **BURST** — windows complete faster than real time: the host's decode thread catching up a backlog, a hole bridged
  with zeros (`BgRunner::bridgeBand`), a stall then a flood. Shown in `test-slot-skips` §2: an FT2 decoder fed 30 s of
  capture at once skips 6 slots, every one a burst. (In the band bench an 8 s hole did not cause one — the activity gate
  holds the engines off silence — but a hole while a window is live, or a catch-up, does.)
- **STARVED** — the worker was kept off the CPU: not picked up within a slot, or decoding but mostly not running (a
  stall, a container/VM pause, a box whose cores are all busy).
- **WORK** — the decode was on the CPU for its whole wall time and still outran the slot (a Pi 2 core on a very busy band).

Only the last is cured by less depth; the second only when the machine really has no core to spare.

## What changed

- `decoders/slot_log.h` — `SkipClassifier` (per engine; lanes for multi-period engines) and the `VIBE_SLOT_LOG` line.
- Every slotted engine hands it each hand-over, each skip, and each decode's begin / end. A skip made while a decode runs
  is judged when that decode ends: its thread's CPU ≥ 60 % of its wall time = WORK, else STARVED.
- `digi::Engine::skipKinds()` (default: every skip WORK — an unclassified engine reads as before).
- `digi::Spotter` — the pause rule, the ladder and the governor's budget read `cpuSkipsSince`: WORK always, STARVED only
  without headroom, BURST never. A WORK skip steps DEPTH even nobody-listening-with-headroom (less depth is its cure), but
  at the minimum it pauses no continuous mode there (beta94's rule kept — `LoadLadder::behind(…, mayShed=false)`).
  The ladder's line names the engine: `a slotted mode skipped a slot: FT8 14.0740, its decode outran the slot`.
  A burst / starved-with-headroom skip is logged at most every 10 min: "… not the CPU: depth and modes kept".
- `CpuView::headroom` ← `fullcpu::Live::headroom()`: at least `kStarvedNeedsSpare` (1.0) core idle, MEASURED (/proc/stat);
  unknown (Android) = no headroom = today's reading. Set in NORMAL (a listener on) as well as FULL.
- The health pill's skipped count (`slotsSkipped`) is unchanged — every skip still counts there.

## CPU effect

Two steady-clock reads and two thread-CPU reads per slot decode, a few atomics per hand-over — nothing measurable. The
slot line is off unless `VIBE_SLOT_LOG=1` (one cached flag test per slot).

## Risks

- A genuine overload whose skips classify as STARVED on a box that measures a core idle (bursty load between two health
  ticks) no longer drops depth from the skip — the backlog trigger (`kPauseBehindSec`), the front end's drop watch and
  the box budget still do.
- A WORK skip now steps depth nobody-listening-with-headroom, where beta94 ignored every skip there. Correct (less depth
  is the cure for a decode outrunning its slot), but it is a change.

## Reproduce

```
S=<scratch>; D=android/app/src/main/cpp/decoders
# deps exactly as run-tests.sh builds test-digi-spots (see its deps_for / cobjs_for), then:
$S/bench-band-slots --bands 12 --secs 150 --ft8 80            # [--deep 0] [--clips 200] [--gap 8 --gap-at 40] [--quiet 0]
VIBE_TESTS="test-slot-skips" bash scripts/run-tests.sh
```
