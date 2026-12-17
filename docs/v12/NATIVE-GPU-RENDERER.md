# NATIVE GPU RENDERER — spectrum + waterfall without Skia or JS in the draw loop

Decided 2026-12-17 (Stuart): "if we are going to do this do it right … I dont see our brazilian friends with 480p 1GB RAM
32BIT android 9 go phones running this app the way it stands".

## Why (measured, app 688, M5 Pro, AM only, map closed, 30 s xctrace CPU Profiler)

| thread | share of app CPU | on S (super) cores |
|---|---|---|
| main | 61 % | 94 % |
| JS (`com.facebook.react.runtime.JavaScript`) | 29 % | 99 % |
| Hermes GC (`hades`) | 10 % | 100 % |
| audio, `vibe-spectrum` engine, socket | < 1 % | — |

Main thread: ~58 % leaf in the app binary (Skia, stripped), ~21 % memset/memmove, ~16 % Hermes (the UI-runtime
worklets). Causes:
1. `makeRingImage()` copies the WHOLE ring (1024 × (rows+motion) Gray_8 = 1–4 MiB) into a new SkImage every row tick
   (10–120/s); Skia uploads each new image to a new GPU texture on the main thread.
2. `enginePoll` (`useFrameCallback`) runs every display frame (up to 120 Hz) forever, idle or not; Skia's Reanimated
   mappers re-record an SkPicture per changed canvas per frame.
3. The JS thread still drains EVERY spectrum frame from the native socket (`__vibeSpecSockDrain`, a new ArrayBuffer each),
   runs meters/squelch/link, then `engine.push` — which the engine drops (`nativeFedUntil`).

## The design

One shared C++ core (the existing `SpectrumEngine`, android/app/src/main/cpp/spectrum/) + thin GPU backends:

- **Apple: Metal, always.** **Android: auto** — Vulkan when the phone reports usable Vulkan (≥ 1.1 + our features) AND a
  first-run test frame comes out right; otherwise OpenGL ES 3.0; a Vulkan failure at runtime falls back to GLES silently
  and is remembered for that phone. No user setting.
- **Waterfall:** one persistent R8 texture, 1024 × (rows + motion rows), owned by the backend. Each new row = a sub-upload
  of that row (+ its motion-plane cells), never the ring. The fan / wide layer write the rows they change. The fragment
  shader = `WF_EFFECT` (WaterfallView.tsx 406–565) ported line for line (MSL; GLSL ES 3.0; SPIR-V from the GLSL).
  LUT = 256×1 RGBA texture (palette swap recolours history, as now).
- **Trace + peak:** the engine's `width/2` floats into a 1-D float texture; a shader draws the gradient fill (9 LUT
  samples, `specFillPct`) and the peak line (needle colour 0.85, soft σ≈2). The 40–600 ms glide runs in C++, not JS.
- **Pacing:** the platform display link (CADisplayLink / Choreographer) lives natively; the engine says whether anything
  moved (new row, ease, glide, gesture). Nothing moved = no draw, no wake. Never a cap (Oct 2026 holds were rejected as
  laggy).
- **JS:** controls only. It gets what the meters/squelch need (S-meter, SNR, squelch level) at their own rate from the
  engine — not every spectrum frame.

## Stages (Metal first — prove it on the Mac where it was measured)

1. **Proof (Metal):** native view replaces Canvas A (waterfall) + Canvas C trace/peak + `enginePoll`; JS stops draining
   every frame. Needle, static overlay, stamps, labels unchanged. TestFlight build with a temporary "Renderer: Classic /
   GPU" switch → A/B on the same station, 30-s xctrace each (core split, CPU, power).
2. **Metal complete:** needle strips + passband + walls + RF centre + VFO B (Canvas D), the static overlay (band plan,
   ticker, dB lines), stamps (Canvas S), then labels from a glyph atlas made once (station labels, edge readouts, VFO box).
3. **OpenGL ES 3.0** (the floor every Android falls back to; test on the weakest phone).
4. **Vulkan** + detection / test frame / runtime fallback.
5. Remove Skia from the spectrum path once every platform is signed off.

## What must match (inventory 12-17, WaterfallView.tsx unless noted)

- Layout: band strip 20 pt, ticker 22 pt, spectrum `specFrac`, waterfall below, overscan row, `devRowPx`, ring 1024 ×
  1024→2048/4096 (RAM tier), deck occlusion tiles (`wfTiles`).
- Waterfall uniforms: uHeadF, uFrac, uN, uQuant, uRows, uVisibleRows, uTexW, uDrawW/H, uSharp (preset sharpBase),
  uContrast, uMoLo/Hi, uRowPx, uColPx, uZA/uZB (screen ease). Row pacing = wfPace.ts rowPace/clockPace/contPace
  (40 ms playout, whole rows at rest, continuous in a gesture) — moves into C++.
- Stamps (≤ 3): band 13 pt rgba(0,0,0,.55), ticks, 9.5 pt Atkinson labels, fade in 8 rows / out last 30 %.
- Spectrum backdrop image (RN Image, bgImageUrl/bgOpacity) stays an RN view under the GPU view.
- Static overlay: rgb(2,2,2) backing, band plan (BAND_HEX @ .92, ITU region), strip border, ticker backing, ticks, dB lines.
- Needle (needleGeometry.ts): Doppler dashed line, VFO B (passband .16, hatching, edges, grey when parked), A/B cross-fade
  .75→1 200 ms, frost, acrylic sideband gradients, edge glow strips (σ 8), walls, RF-centre dashes, LED needle strip
  (halo σ 28·sc / 16·sc / 6·sc + crisp core; needleIntensity, needleColor).
- RN text today (stage 2 → atlas): station labels (4 rows, colours by kind, stems, span bars), VFO box, passband edge
  readouts, RF CENTRE, DC spike, LOWER/UPPER LIMIT, tuned label (DAB), VFO A/B tags, station ID, ORBCOMM, pointer tag,
  band labels, ticker labels, dB axis labels.
- Gestures stay RN (tap/pan/pinch → SDRScreen); `hzAtXY` needs `rowAtLine` from the native head.
- Not in scope: MapMiniWaterfall, DoorSpectrogram (separate Skia waterfalls — later).

## Test loop

- Look/behaviour: the iPad simulator on the dev Mac (local signed builds do NOT launch on the Mac — dyld refuses the Expo
  frameworks; see memory app_airsea_heap_leak_snap).
- Cost: TestFlight build on Stuart's M5 Pro, `xcrun xctrace record --template 'CPU Profiler' --attach <pid> --time-limit 30s`,
  parsed per thread × core type (scripts kept in the session scratchpad; to be added under scripts/).

## Stage 1 status (12-17, built overnight)

- Engine GPU mode (`SpectrumEngine::setGpu` / `pollGpu`): dirty rows only — proven against the full image after every
  step through zooms, tunes, growth and missed pick-ups (`test_spectrum_engine.cpp` "GPU rows": 0 mismatches, 3 whole
  uploads in 3000 frames, 1.5–2.25 rows a pick-up at rest).
- Pacer port `gpu_pace.h` — frame-identical to `wfPace.ts` + paceTick (`scripts/test_gpu_pace.ts` + `test_gpu_pace.cpp`,
  6000 frames, 0 differ; in run-tests.sh).
- `modules/vibe-spectrum/VibeGpuWaterfall.mm` — Metal view (parts "wf" and "spec"), WF_SKSL ported to MSL, 4× MSAA trace
  fill + blurred peak line, CADisplayLink at 60 (120 while moving, 15 idle). Legacy RCTViewManager (RN interop layer).
- Switch: Menu → waterfall speed card → "Renderer (Test)" CLASSIC | GPU (iOS/iPad/Mac only, default Classic,
  `lsv_gpu_renderer`); switching remounts WaterfallView.
- Checked in the iPad simulator against the Air's RX888 (full span): picture matches Classic (colours, history, fill).
- Not yet in GPU mode: deck-occlusion tiles (draws the whole waterfall), the scale stamps' first appearance needs a check.
- Simulator dev loop: `scripts/build-ios-sim.sh`; `lsv_dev_open_url` one-shot test link (useDeepLinks.ts).
