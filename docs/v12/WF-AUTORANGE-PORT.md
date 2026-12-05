# Few-giants waterfall top: the ports (b101, 2026-12-05)

The rule comes from commit 51240bd4e, `src/assets/signalProcessor.ts` `WF_GIANT_*`. The why lives in that file's comments.

On HF only (view centre between 0 and 30 MHz), two tests run on each frame's own 1 dB histogram:
- the trimmed peak stands 12 dB or more clear of the 98th percentile;
- the trimmed peak stands 45 dB or more above the 10th-percentile floor.

When both pass, only the waterfall's top follows the 98th percentile, and the giants clip to white. The waterfall top has its own 5 s mean, 40 dB/s slew and clamps (never below floor + minRange, never above today's ceiling). The spectrum trace, the axis and the floor stay on today's `dbMin…dbMax`.

**Where the rule does not engage, the output is bit-identical to before. This is proven per copy below.**

## RESUME HERE

Ported on branch `b101-wf-autorange-port`. Not pushed or merged: the coordinator merges.

| Copy | State |
|---|---|
| TS (web, iOS app, tvOS) | Already had it (51240bd4e). |
| **Android native engine** `android/app/src/main/cpp/vibedsp/spectrum_processor.{h,cpp}` | **Ported.** `SpectrumFrameOut::wfDbMax`, `wfDbMax()`. The consumers in `spectrum/spectrum_engine.cpp` (`slot->k` and the wide layer's `ToIdx`) use the waterfall range. The axis (liveRange) stays on dbMax. |
| **Android Icom clip floor** | **Fixed** (it was older drift). The native processor now excludes `clipFloorDb` like the TS and the handheld: `hasClipFloor`/`clipFloorDb` in the settings, flushed on change. `spectrum_jsi.cpp` reads `clipFloorDb` (a number, or absent meaning none), and `WaterfallView.tsx` passes it to `engine.setSettings` when it is not null. |
| **R36S handheld** `handheld-ui/src/wf/wf_signal.{h,cpp}`, `wf_model.cpp` | **Ported.** `ProcessedFrame::wfDbMax`, `wfDbMax()`. `slot.k` and the wide layer's `makeToIdx` use the waterfall range. The grid/axis (`app_impl.h`) is unchanged. |
| Golden reference `handheld-ui/test/ref_pipeline.ts` | Fixed: `k: dbPerUnit(frame.dbMin, frame.wfDbMax)`, and the layer uses `getWfRange()`. |
| Website demo `website/assets/demo/demo.js` | Rebuilt cleanly with `node scripts/build-website-demo.mjs` (esbuild resolved from the main checkout's node_modules) and committed. **Not deployed.** |
| Watch: VibeSDR Jr (`spike/WristSDR`) and the locked-phone forwarder (`ios/VibeSDR/WatchSpectrumForwarder.swift`) | **Ported (b101-watch-agc)** after Stuart's decision ("same auto gain as the app and the web" = option 1 below): both run the JS auto-level, few-giants top included. See `WATCH-AUTORANGE.md`. |

Not done or not checked:
- No Android device build. Host compiles only: the processor test, `test_spectrum_engine`, and the handheld goldens.
- No root `tsc`: the worktree has no node_modules. The TS edits are one line in WaterfallView and two in ref_pipeline.ts.
- Nothing has been checked against real RX888 frames on the ports. The prototype's own capture/compare tooling (`scripts/wf-autorange-proto/`) covers the TS. The C++ copies are proven equal to the TS on synthetic frames.

## Tests, and how they were run

**1. Android: `android/app/src/main/cpp/vibedsp/test/run_spectrum_vectors.sh`** (registered in `scripts/run-tests.sh`, about 5 s)
- `gen_spectrum_vectors.mjs` runs the real TS. `test_spectrum_processor.cpp` replays it through the C++. Rows, dB window and the new `wfDbMax` (`spectrum_wf.bin`) must match exactly; trace and peak must be within 1e-5.
- New HF scenarios are appended after the original VHF session, so its bytes are unchanged. The first 2 383 530 input bytes and 5 336 738 output bytes are identical to the pre-change run.
- A baseline is generated with the pre-rule TS (`git show 51240bd4e^:src/assets/signalProcessor.ts`, via `SP_TS=`). The runner counts, per scenario, the frames identical to it.

Result: 1448 frames, 0 row / range / wfDbMax / trace diffs, PASS.

| scenario | frames | engaged | identical to pre-rule |
|---|---|---|---|
| vhf-original | 508 | 0 | 508 |
| hf-quiet-10m (span test fails) | 60 | 0 | 60 |
| hf-busy-broadcast (gap test fails) | 60 | 0 | 60 |
| hf-giants-40m41m | 120 | 120 | 0 |
| hf-giants-intermittent | 120 | 120 | 0 |
| hf-giants-gone (history ages out) | 160 | 38 | 122 |
| hf-giants-avg-interact | 40 | 13 | 27 |
| hf-giants-tune-zoom | 80 | 50 | 30 |
| hf-giants-settings (incl. manual) | 70 | 57 | 13 |
| hf-giants-icom-clip | 80 | 52 | 28 |
| vhf-giants-gate (50.2 MHz and exactly 30 MHz) | 100 | 0 | 100 |
| hf-giants-reset | 50 | 50 | 0 |

**Across all scenarios, every frame with wfDbMax == dbMax is identical to the pre-rule TS: 948 of 948.** This includes frames inside the engaging scenarios once the rule has let go.

Clip-floor check: the C++ built without the clip exclusion fails the Icom scenario (79 row diffs). The scenario therefore tests the fix.

**2. R36S: `handheld-ui/test/run_golden.sh`** (now registered in `scripts/run-tests.sh`, about 4 s)
- New scenario `hf_giants`: 40 m plus two 41 m broadcasters in a 400 kHz view, a drag that takes them out of view and back, then ×√2 zoom keys. The rule engages on 153 of 260 frames. The C++ matches exactly: 2 162 688 ring/processed bytes, 0 off by ±1.
- The TS writes a `G` record (wfDbMax) only when the rule is in force, so all 21 existing golden files regenerate **byte-identical** (`cmp`, before vs after). All 10 old scenarios report "in force on 0". That includes `irregular_*`, which are quiet HF at 7.1 MHz.

## Open decision for Stuart: the watch

The watch draws its spectrum **trace from the row bytes**:
- Jr: `spike/WristSDR/WristSDR/WaterfallBuffer.swift`, traceRow/specRow.
- Companion: `ios/VibeSDRWatch/WaterfallBuffer.swift`.

So clipping the giants in the row clips them in the watch trace too. That breaks "trace untouched".

The companion watch on an **unlocked** phone, and on a locked phone with JS alive, already gets the JS row. **So since 51240bd4e it already clips on HF.** Only the locked-phone native forwarder (a min/max EMA) and Jr (its own Swift processor) differ.

Options:
1. **Accept the clip on the watch.** A 2-inch screen benefits most from seeing the weak band. Port the rule to Jr's `SignalProcessor.swift` (about 15 lines). Note that Jr has a 10 dB centred minimum window, not 30 dB anchored, so the clamp needs adapting. Port it to the forwarder too, which also needs a histogram on its 128-bin row (cheap). All watch paths then match.
2. **Keep the watch on today's scale.** Send the watch a row normalised over `dbMin…dbMax` instead of `frame.row`: a second byte pass in WaterfallView/watchProvider (cheap, 128 bins). Leave Jr and the forwarder alone. The watch then never clips, and the phone/web waterfall does.
3. **Give the watch trace its own normalisation** (send the dB range alongside the row, and redraw the trace over dbMin…dbMax). The waterfall clips and the trace does not, as on the phone. This is the most work: a row-format change across Jr and the companion, plus the BT payload.

My suggestion is option 1 for consistency, or option 2 if Stuart wants the watch trace to keep its giants. In either case, the locked/unlocked difference on the companion watch exists today and should be closed.
