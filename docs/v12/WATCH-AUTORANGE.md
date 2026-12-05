# Watch waterfall auto gain = the app's and the web's (b101, 2026-12-05)

Stuart's decision: "Watch needs the same auto gain as the app and the web." This takes option 1 from
`WF-AUTORANGE-PORT.md` (accept the clip on the watch), and goes further than the rule itself: both Swift copies now run
the JS auto-level, not a looser version of it.

## RESUME HERE

Branch `b101-watch-agc`. Not pushed or merged: the coordinator merges.

| Path | Before | Now |
|---|---|---|
| **VibeSDR Jr** (standalone watch) `spike/WristSDR/WristSDR/SignalProcessor.swift` | Its own looser port. No edge or no-data exclusion, no slew, no view-change adopt, no settings flush. A 10 dB **centred** minimum window, a hard-held frozen floor, and no few-giants rule. | `SignalProcessor` wraps the new `WfAutoLevel`, which is `signalProcessor.ts` line for line, including the few-giants top. Jr's own extras (SNR readout, manual crown range) stay in the wrapper. |
| **Companion watch, phone LOCKED** `ios/VibeSDR/WatchSpectrumForwarder.swift` | A min/max EMA (α 0.1) with a linear map. It looked different from the unlocked phone. | The full frame goes through the same `WfAutoLevel` with the phone's settings, then the same VFO crop as `watchProvider.sendRow`. The watch now draws the same row locked or unlocked. |
| Companion watch, phone unlocked / JS alive | The JS row. | Unchanged (it already had the rule since 51240bd4e). |

**Plumbing for the locked path.** The forwarder needs the phone's settings. They come over a new bridge method,
`VibeWatchModule.setWatchSpectrumLevels(autoContrast, wfBrightness, spatialSmooth, manual, manualMinDb, manualMaxDb)`,
declared in `VibeWatchModule.m` and implemented in `VibeWatchModule.swift`. `watchProvider.setProcessorSettings` calls
it every time it mirrors settings into its JS processor, so the two always hold the same values. On Android the module
is absent, and the optional call does nothing.

`start()`'s brightness and contrast arguments stay for the bridge signature, but nothing reads them now. JS always
passed 0 for both anyway.

**Two copies, kept identical.** `WfAutoLevel` sits between `// ── BEGIN WfAutoLevel ──` and `// ── END WfAutoLevel ──`
in both Swift files. The two belong to different Xcode projects, and sharing one file would have meant editing both
pbxproj files. `run.sh` fails if the two blocks differ by a byte. **Edit one, copy it to the other, and run `run.sh`.**

## Deliberate watch differences (everything else is bit-exact to the TS)

1. **Jr manual range keeps the crown's ≥10 dB window.** The JS widens any manual window to 30 dB (`minRangeDb`).
   Jr's crown lets the user set 10 dB on purpose, so `minRangeAppliesToManual = false` for Jr only. The forwarder
   follows the JS, because it mirrors the phone's manual window.
2. **`reset()` adopts the next frame's range outright.** The JS `reset()` keeps the old ceiling and slews from it at
   40 dB/s. Jr's reset exists to drop a latched range on reconnect (see its comment, 2026-07-28), so it now also
   clears the slew clocks. The forwarder does the same on `start()`, so a new locked feed doesn't slew from whatever
   the last lock left behind. The harness reference models this with the JS's own first-frame path: after `p.reset()`
   it sets `lastMaxAt` and `lastMinAt` to 0.
3. **Not ported, because no watch path has them:** FFT averaging (`avgFrames`; `watchProvider` never mirrors it, so
   its JS processor runs at 0 too), the interacting bypass, the Icom clip floor (Jr has no Icom spectrum path, and the
   forwarder serves UberSDR/VibeServer only), the spectrum trace EMA, and peak hold.
4. **Settings flush keys.** The JS flushes on `autoContrast`, `wfBrightness`, `wfContrast`, `wfSharpness`,
   `minRangeDb`, `clipFloorDb` and `manualRange` (compared by object identity). The watch copies compare by value on
   the keys they have. In practice the only difference is that the forwarder doesn't flush its 5 s histories when the
   phone's sharpness or contrast changes.
5. **HF gate on the forwarder.** It reads hardware Hz plus the converter offset (the display centre), which is what
   the JS watch path sees. With no converter that is simply the server's centre.

## Task 3: does anything on the watch read the row bytes as dB?

No. The row bytes feed only `WaterfallBuffer`: the waterfall texture, `specRow` (the trace) and `peakRow` (peak hold).
Both watches draw those as normalised 0–255 with no dB axis. The readouts come from elsewhere:
- Jr's SNR bar and readout come from the raw bins and the histogram floor (`SignalProcessor.snrDb`/`level`). UberSDR
  uses radiod's per-packet channel SNR.
- The companion's meter, SNR and level arrive from the phone with each row. In the locked forwarder they still come
  from the old min/max EMA, which is deliberately left alone, so the pill reads as it did.

**Accepted (Stuart):** on HF with a few giants in view, the watch trace's giants now clip at the top, the same as the
waterfall. That was already true on the companion with the phone unlocked.

One side effect: the peak-hold fall (32 units/s, sized for "a typical 80 dB window") now falls a little faster in dB
terms when the waterfall window narrows. This is cosmetic, and identical on both watches.

## Tests and how they were run

`bash spike/WristSDR/tools/watch-autorange/run.sh` takes about 20 s on the Mac and makes two small `swiftc` builds,
plus node.
1. It checks that the two `WfAutoLevel` blocks are byte-identical (282 lines).
2. `gen_watch_vectors.mjs` drives the **real** `src/assets/signalProcessor.ts`. It records every input frame (f32
   bins, centre, bandwidth and an injected clock) and every output (row bytes, dbMin, dbMax, wfDbMax). The scenarios
   are `android/.../gen_spectrum_vectors.mjs`'s, minus the features no watch path has, plus threshold sweeps and a
   Kiwi-shaped frame. Each scenario runs on a fresh processor on both sides.
3. `harness.swift` replays the vectors. It is built once with `-D JR` against Jr's `SignalProcessor` public API, and
   once with `-D FWD` against the forwarder's `WfAutoLevel` (set up as `setLevels`/`start()` set it up). Every row
   byte and every dB value must match **bit for bit**.

Result (2026-12-05): **jr 1898 frames, 680 engaged, 0 row diffs, 0 range diffs. fwd 1913 frames, 692 engaged, 0, 0.
PASS.** The fwd session adds a spatial-smooth off/on step.

| scenario | frames | engaged |
|---|---|---|
| vhf-fm-settle-tune (retune spike, pans → adopt, band flush) | 171 | 0 |
| vhf-zoom-freeze (bin-count change, < 25 kHz floor freeze) | 150 | 0 |
| vhf-edges-nan-gap (−256 markers, NaN bin, 2.5 s gap) | 52 | 0 |
| vhf-settings (contrast, brightness, manual 60 dB and back) | 95 (fwd 110) | 0 |
| vhf-reset | 50 | 0 |
| tiny-and-odd-sizes (17, 4, 1000, 5 bins) | 40 | 0 |
| hf-quiet-10m (span test fails) | 60 | 0 |
| hf-busy-broadcast (gap test fails) | 60 | 0 |
| hf-giants-40m41m-then-gone (engages, then the 5 s history ages out) | 280 | 192 |
| hf-giants-intermittent | 120 | 120 |
| hf-giants-edges-nan-gap | 40 | 40 |
| hf-giants-tune-zoom | 80 | 50 |
| hf-giants-settings (manual: rule off) | 70 | 58 |
| hf-giants-kiwi-u8 (whole-dB bins, −255 markers) | 80 | 80 |
| hf-giants-threshold-span (giant swept through peak − floor = 45 dB) | 200 | 46 (fwd 52) |
| hf-giants-threshold-gap (giant swept through peak − p98 = 12 dB) | 200 | 44 (fwd 50) |
| vhf-giants-gate (50.2 MHz and exactly 30 MHz: gate shut) | 100 | 0 |
| hf-giants-reset | 50 | 50 |

Engaged = frames where wfDbMax ≠ dbMax in the TS. In the fwd session the threshold sweeps engage a few frames more,
because they begin later on the PRNG stream (an extra scenario step runs first). Each side is compared against its own
TS run.

**The harness can fail.** I checked this by mutating a scratch copy of Jr's file. Each of these mutations FAILS the
run: gap 12 → 13 dB (44 frames differ), span 45 → 44 dB (48), the percentile walk `>=` → `>` (79), dropping the
bandwidth half of the view-change test (81), and dropping the 9 % edge exclusion (693). Before the threshold sweeps
were added, the gap mutation passed, which is why the sweeps exist.

**Typecheck:** Jr's `SignalProcessor.swift` passes `swiftc -typecheck` for `arm64_32-apple-watchos10.0`, and
`WatchSpectrumForwarder.swift` for `arm64-apple-ios16.0`, both Swift 5 mode.

**Cost:** 4.3 µs per 1024-bin frame on the M5 Pro (`swiftc -O`, 20 000 frames). Even 20× slower on a watch, that is
under 0.1 ms per frame at 10–20 fps.

**Not done:**
- No full `xcodebuild` of the Jr or companion targets.
- No root `tsc` (the worktree has no node_modules). The TS change is 7 lines in `watchProvider.ts`: one optional
  method on the `Native` type and one optional call.
- `VibeWatchModule.swift`'s new method has not been compiled (it needs the React headers). It is a pass-through.

## Device checks owed (Stuart)

1. **Jr on HF at night** (40 m with the 41 m broadcasters in view, any server): the faint CW/digital should be visible
   and the broadcasters should clip white, as on the phone or web. 10 m quiet and VHF/FM should look as before. If
   anything changes there, it is the 30 dB minimum window, which used to be 10 dB centred: quiet bands now keep the
   noise dark with headroom above, as on the phone.
2. **Jr manual range**: set floor/ceil 10 dB apart on the crown, and the window should stay 10 dB.
3. **Companion, phone locked vs unlocked**, same band: the wrist waterfall should look the same. Before, locking
   switched to a flatter min/max look. Change the phone's waterfall brightness or auto-contrast while unlocked, lock,
   and the locked wrist should carry the change.
4. Jr reconnect: the first rows after a reconnect should have the right levels at once, with no fade.

No copy changed. The watch `sdrTutorialTips` (Jr `WristSDRApp.swift`, companion `VibeSDRWatchApp.swift`) say nothing
about waterfall levels, and no control moved. If the coordinator writes a b101 release note for the few-giants rule,
it can say the watch (Jr, and the companion with the phone locked) now matches.
