# VibeSDR's own WEFAX receiver (`decoders/radiofax.{h,cpp}`) — and why SSTV was left alone

Branch `b101-clean-wefax-sstv` (from `rx888-play` d8cce08cb), 2026-12-02. A clean-room rewrite of the radiofacsimile
(WEFAX) demodulator.

| Was | Now |
|---|---|
| `android/app/src/main/cpp/decoders/wefax_decoder.{h,cpp}` | **deleted** → `decoders/radiofax.h`, `radiofax.cpp`, `radiofax_kernels.h` |
| `decoders/sstv_decoder.{h,cpp}` | **unchanged** (see *Scope*) — ★ later replaced for performance by `decoders/sstv_rx.*`, branch b101-sstv-v2: `docs/v12/SSTV-V2.md` |

## Scope

The 12-02 licence audit flagged both picture decoders. The provenance check that followed found:

- **WEFAX** — the old decoder derived, through intermediate ports, from GPL-3 radiofax code. It had to be rewritten.
- **SSTV** — derived from slowrx (Oona Räisänen, ISC licence, permissive). **Not rewritten**, and `sstv_decoder.*` was
  not touched on this branch. The SSTV half of the original brief, and its b101 fix 9817b9739, are therefore unaffected.

## Clean-room statement

- The new files were written for VibeSDR from the published transmission format and from measurement. No other WEFAX
  or fax decoder's source was opened, read, grepped, diffed or `git show`n: not the old `wefax_decoder.*` (any
  version), not UberSDR / ka9q, not KiwiSDR's fax extension, not OpenCPN weatherfax_pi, not ACfax, hamfax or fldigi.
  The audit and provenance scratch folders were not opened.
- The interface was learned from the **callers only**: `vibe_decoder_host.h` (Config fields parsed from the attach
  message, the callbacks, `Stats` and the `kTone*/kLook*` constants used for the hourly log line), `vibe_bgdecode.h`
  (the gallery tap's 0x01/0x02/0x03/0x04 frames and its keep/drop rules), `vibe_benchmark_decoders.h`, the clients'
  phase names (`DecoderClient.ts`, `main.ts`), the tools in `tools/wefax-bench`, and the tests
  (`test-wefax-phasing`, `test-decoder-hardening`, `test-bgdecode`, `test-decoder-hosts`, `test-gallery-snr-taps`).
  `vibe_wefax_finish.h` (ours) was read and is used unchanged.
- The old decoder was used **only as a black box**: compiled from an untouched `git archive d8cce08cb` in a scratch
  folder (warnings suppressed), fed recordings and synthetic audio, its PGMs and log lines kept as the "before". Its
  phasing test (`test-wefax-phasing`, our own test) was also run against it to see the expected event sequences.
  **One incident:** a failed black-box compile on the Lenovo (a missing include path) printed one line of the old
  source, an `#include "auto_level.h"` directive. Nothing else of it was seen; that line informs nothing here.
- **Disclosed for completeness:** the brief named the b101 fixes that must survive, so their **commit messages** were read
  (`git log` text and `--stat` file names only, never the diffs). 4c196a775's message describes the old decoder's new
  channel filter in outline (a windowed-sinc complex low-pass, ~4 ms, computed every 4th sample to 12 kHz, cut at the
  deviation plus 0.35 / 0.5 / 0.75 of the video bandwidth). The new band-pass has the same broad shape — it is the
  textbook way to build one — but its window (Kaiser), its width (0.10 / 0.20 / 0.35, chosen by the sweep below, not
  taken from that message) and its structure (a complex band-pass with no separate mixer) are this decoder's own.
  Our own tests' comments (`test-wefax-phasing.cpp`) also describe faults the old decoder once had; they were read as
  the contract, as the brief allows.
- Comments in the new code cite the standards and this document, never another project.

### Sources

- WMO, *Manual on the Global Telecommunication System* (WMO-No. 386), radio-facsimile attachment: FM subcarrier,
  black 1500 Hz / white 2300 Hz; 60/90/120/240 lpm; IOC 576 and 288; start signal 300 Hz (IOC 576) / 675 Hz (IOC 288)
  for 5–10 s; phasing (a white pulse 5 % of the line on black) ~30 s; stop signal 450 Hz ~5 s, then black.
- NWS, *Worldwide Marine Radiofacsimile Broadcast Schedules* (rfax.pdf): the same parameters as broadcast, station by
  station (`docs/v12/WEFAX-STATIONS.md`, `docs/WEFAX-WORLD-STATIONS.md`).
- Textbook DSP: Kaiser-windowed FIR design (Kaiser 1974; the I0 series), the quadrature FM discriminator (the angle
  of z[n]·z*[n−1]), integrate-and-dump sampling, Hann-windowed single-bin DFT projection, Pearson correlation.
- Image metrics for the evaluation: SSIM, Wang, Bovik, Sheikh & Simoncelli, IEEE Trans. Image Proc. 13(4), 2004.
- Project code reused: `vibedsp/simd_internal.h` (dotCplx, dotReal, fastAtan2/fastAtan2q, convI16ToF32 — NEON, SSE2,
  scalar) and `vibe_wefax_finish.h`.

## Design

**Signal path** (`radiofax.cpp`):

1. int16 → float (`convI16ToF32`).
2. **Band-pass, decimating.** A Kaiser-windowed (β 6.5, ~4 ms) low-pass shifted up to the carrier, i.e. a complex
   band-pass, evaluated only at every D-th sample (D = round(fs / 12 kHz): 4 at 48 kHz) with `dotCplx`. It is designed
   for whatever rate the decoder is built with — the **b101 48 kHz channel-filter fix (4c196a775) holds by
   construction**: the negative-frequency image never reaches the discriminator (`test-wefax-demod` §2: steady black,
   mid grey and white read 0, 127.5 and 255 with spread ≤ 0.5 grey; a grey ramp is linear to 1.6/255). Half-width
   = deviation + 0.20 × the video bandwidth (760 Hz at 120 lpm, IOC 576; narrow 0.10, wide 0.35) — **measured**, see
   below.
3. **FM discriminator**: the angle of z[n]·z*[n−1] with vibedsp's 4-wide atan2 (`rfx::phaseSteps`), → grey, clicks
   limited to −0.25 … 1.25 (`rfx::stepsToGrey`).
4. **Pixels**: each pixel is the exact time-average of the grey over its own slice of the line — an integrate-and-dump
   at a fractional pixel clock (no resampler, no drift; a line is exactly 60/lpm s of input).
5. **Reading each raw line**: start/stop tone level = the share of the line's (Hann-windowed, mean-removed) energy at
   300 / 675 / 450 Hz (10 = a pure tone, ~8 a black/white square wave, < 0.5 on noise and other modes; a tone line
   reads over 1.5); a phasing line = the brightest window 5 % wide stands ≥ 0.45 above a rest that is ≤ 0.25 with dark
   flanks (window averages, so it still works at 0 dB SNR); the pulse centre to a fraction of a pixel (half-height
   weighted centroid); chart vs noise = the best Pearson correlation with the line above over small shifts, on 200 bins
   (coarse strokes under heavy noise) and on pixels (fine detail the bins average away).
6. **State machine** — free-run (app) / wait (background) → START on 7 of the last 10 lines with the start tone →
   phasing period (ends where the chart begins: 3 chart/paper lines in a row; or 10 lines without a pulse; or a minute)
   → verdict (used if at least a third of the period's lines agree within ±2 %, at least 5) → picture → STOP on 7 of
   10 stop-tone lines. Also: phasing without a start tone (12 of the last 20 lines agree) starts a picture; in the
   background (and after a stop tone) a chart out of the noise starts one, **drawn from where it began** (up to 30
   lines back); a background picture that has been noise for 360 lines ends. Drawn line 0 is centred on the phasing
   pulse. Start/stop-tone lines are held back until the tone fires or proves false, so a finished chart has no 450 Hz
   stripes at its foot and the phasing's black lines are not drawn either.

**Contract kept** (callers unchanged apart from the include): `Config` (lpm whitelisted 60/90/100/120/180/240, width
clamped 64…4096, carrier/deviation NaN- and range-checked), `process(int16, n)`, `width()`, `takeStats()` and its
fields, `kToneWindow/kToneHits/kLookWindow/kLookHits` (+ `kToneLevel`, which the hourly line now prints instead of a
hard-coded 3.5), `onLine/onStart/onStop/onPhase/onDiag`, the phase numbers (0 standing by … 4 stop tone) and the diag
phrases the tests and logs look for.

**What the old one did that this one does differently, on purpose**
- No per-line auto-level: grey is linear in frequency (it was stretched 2 %…98 % a line). Paper and ink are set per
  chart by `vibe_wefax_finish.h` (gallery) and the clients' `wefaxCrisp`, as before; a linear scale is what makes the
  raw PSNR to the truth higher at every SNR and lets a satellite picture keep its real greys.
- Phasing lines and tone lines are not drawn (the old chart began with ~16 black phasing lines).
- The phasing period ends where the chart begins instead of after a fixed 40 lines.

## SIMD

Every hot loop: the band-pass (`dotCplx`), the discriminator (`phaseSteps`: NEON `vld2q` + `fastAtan2q`, SSE2
`sseLoad2` + `fastAtan2q`), grey mapping, int16 conversion, the line reading (`dotReal`, `centreWindow`, `sum`).
Scalar fallbacks throughout (`VIBE_FORCE_SCALAR`).

| check | result |
|---|---|
| `test-wefax-demod` §1, kernels vs scalar reference (Mac, NEON) | phaseSteps ≤ 2e-6 rad; others exact |
| `scripts/test-wefax-simd.sh` on the Mac (NEON vs scalar build) | events identical; 5 of 361 800 pixels differ, by 1 |
| the same on the Lenovo (SSE2 vs scalar, x86-64) | events identical; 1 of 361 800 pixels differs, by 1 |
| armv7 (32-bit NEON via `neon_compat.h`) | `radiofax.cpp` compiles for armv7 NEON (`-fsyntax-only`, Xcode clang); not run |

## CPU (decoder only, `process()` on this thread's CPU clock, 923 s of DDK 7880 audio at 48 kHz, best of 3)

| machine | old | new (SIMD) | new (scalar) |
|---|---|---|---|
| Mac M5 (busy: other suites running) | 1.271 s (0.138 % of a core) | **0.264 s (0.029 %)** | 0.771 s (0.084 %) |
| Lenovo i5-11300H (SSE2) | 4.529 s (0.491 %) | **0.564 s (0.061 %)** | 1.298 s (0.141 %) |

Whole-tool runs (WAV read included) on the 5 h of non-fax audio below: 27.9 s → 5.6 s on the Mac.

## Results

All "old" figures are the untouched rx888-play d8cce08cb decoder (with its b101 fixes), run as a black box.
Images: `/private/tmp/…/scratchpad/wefax-sstv-compare/` (OLD left, NEW right), see the report.

### Real recordings (Stuart's RX888 via UberSDR, 2026-10-05, 15 min each)

| recording | old | new |
|---|---|---|
| DDK 7880 (start tone, phasing, ice chart) | START 133.9 s; phasing 38/38 used, pulse 21.6 %; 1532 lines | START 132.9 s; phasing 59/60 used, pulse 21.7 %; 1516 lines (no phasing lines drawn) |
| Northwood 4610, app (joined mid-chart) | STOP 567.9 s; draws on after it | STOP 567.9 s; draws on after it (stop-tone lines not drawn) |
| Northwood 4610, background | "chart out of the noise" at 2.9 s, 1122 lines, STOP 567.9 s | at 5.4 s **with backfill**, 1129 lines, STOP 567.9 s, no stop-tone stripes |
| NAVTEX 2 h, SSTV 90 + 15 min, FT8 1 h, MSF, DCF77 (background) | 0 charts begun | **0 charts begun** |

Finished as the gallery saves them (`finishChart`): the same charts, the new one's text and thin lines a little
crisper (`wefax-real-*-finished-crop.png`).

### Synthetic (`tools/wefax-bench/wefax_synth.py` → both decoders → `wefax_score.py`)

Four NOAA charts from `scripts/wefax-world/corpus` (PYAA12, PWBA90, PPBA10 line charts; evst99 satellite), 300 lines,
start tone + 30 s phasing + chart + stop tone, app options. Raw = the decoder's lines (grey fitted by gain + offset);
finished = after `vibe_wefax_finish.h` (what the gallery and clients show). |dx| = line-alignment error (truth column
0 vs drawn column 0, px). PYAA12 here; all four in `wefax-synthetic-table.md` beside the images.

| condition | raw PSNR old → new | raw SSIM old → new | finished PSNR old → new | finished SSIM old → new | \|dx\| old / new |
|---|---|---|---|---|---|
| clean | 22.13 → 22.55 | 0.976 → 0.961 | 19.57 → 20.81 | 0.942 → 0.945 | 0 / 0 |
| 20 dB | 21.75 → 22.40 | 0.824 → 0.875 | 19.67 → 20.75 | 0.942 → 0.944 | 0 / 0 |
| 10 dB | 18.65 → 20.47 | 0.516 → 0.595 | 19.64 → 20.42 | 0.935 → 0.938 | 0 / 0 |
| 6 dB | 15.45 → 18.15 | 0.411 → 0.490 | 18.83 → 19.84 | 0.758 → 0.883 | 0 / 0 |
| 3 dB | 12.38 → 15.16 | 0.299 → 0.404 | 15.61 → 17.87 | 0.475 → 0.629 | 0 / 0 |
| 0 dB | 10.36 → 11.88 | 0.173 → 0.275 | 10.89 → 13.87 | 0.320 → 0.416 | 0 / 0 |
| 10 dB + 0.3 Hz Rayleigh fade | 13.67 → 15.60 | 0.395 → 0.471 | 14.68 → 17.08 | 0.577 → 0.689 | 0 / 0 |
| 15 dB, dial 80 Hz off | 21.05 → 22.42 | 0.786 → 0.921 | 20.90 → 22.43 | 0.955 → 0.961 | 0 / 0 |
| 20 dB, clock +100 ppm | 9.71 → 9.73 | 0.446 → 0.460 | 7.79 → 7.83 | 0.497 → 0.503 | lean 0.179 / 0.180 px/line |

Slant: neither decoder corrects a clock error (the finisher does, for known stations); the lean is the same, and the
residual wobble about it is smaller (0.46 → 0.32 px). Where the old scores higher: **clean raw SSIM** (−0.015 …
−0.018 on all four charts) and PPBA10's raw PSNR clean / 20 dB (21.25 → 20.90, 20.95 → 20.79): the narrower
band-pass softens edges slightly. Finished, the new one is better
there too, and from 20 dB down it is better on every measure. The chosen width trades exactly this (sweep, PYAA12):

| band-pass share | clean raw SSIM | 6 dB finished SSIM | 3 dB finished SSIM |
|---|---|---|---|
| 0.12 | 0.949 | — | 0.697 |
| **0.20 (chosen)** | 0.961 | 0.883 | 0.640 |
| 0.30 | 0.969 | 0.81 | 0.532 |

### Detection vs SNR (6 transmissions each, background options; PWBA90, pulse placed anywhere on the line)

| SNR (2500 Hz) | old: start tone / phased | new: start tone / phased |
|---|---|---|
| 6, 3, 0 dB | 6 / 6 | 6 / 6 |
| −3 dB | 6 / 6 | 6 / 6 |
| −5 dB and below | 0 / 0 | 0 / 0 |

A chart joined part-way (no start tone, no phasing; 4 charts, 160 lines), background:

| SNR | old: begun / lines drawn | new: begun / lines drawn |
|---|---|---|
| 10, 6, 3 dB | 4 / 150–151 | 4 / 158 |
| 0 dB | 4 / 137 | 4 / 162 |
| −3 dB | 0 / 0 | 2 / 78 |

Every chart of the NOAA corpus sent whole at 10 dB (15 charts, 600 lines): **one START each** (the old one split
evpz11 in two).

## Tests

| suite | result |
|---|---|
| test-wefax-phasing (unchanged; the R36S / JMH / Northwood cases) | all good |
| test-wefax-demod (new: kernels, grey scale, 4 rates × 4 lpm, 2/3/4-px strokes, whole transmissions, IOC 288) | 48 / 0 |
| scripts/test-wefax-simd.sh (new; Mac NEON, Lenovo SSE2) | PASS / PASS |
| test-bgdecode, test-decoder-hosts, test-decoder-hardening, test-gallery-snr-taps, test-wefax-finish, test-bench-decoders, test-gallery-quality | pass |
| full `run-tests.sh` (VIBE_RADE_PREFIX set, Mac busy) | every C++ suite passes except two that are sensitive to load: test-passband-cost and test-sat-ft4. Both pass on a rerun and neither uses WEFAX. The ~124 Node/tsx suites failed to start because the long scratch TMPDIR overflowed tsx's IPC socket path (EINVAL). The WEFAX TS suites were then run by hand with a short TMPDIR, and all pass: test_wefax_align, test_wefax_crisp, test_wefax_lost, test_wefax_stations, test_wefax_clean 16/0 and test-setup-bg-wefax. |
| b101 fix CRISP ff432ed48 (test_wefax_crisp, test-wefax-finish) | untouched code; pass. (CLEAN c63cf3e4f / 58f58ae41: the whole CLEAN feature was then removed, see below) |

## Build

`vibeserver/CMakeLists.txt`, `android/app/src/main/cpp/CMakeLists.txt`, `modules/vibe-local-sdr/build_ios.sh` and
`scripts/run-tests.sh` list `radiofax.cpp`. **The prebuilt `libvibelocalsdr_ios.a` still holds the old decoder until
`build_ios.sh` is run** (not run on this branch, by instruction). The web client's one comment naming the old file
(`main.ts`) was left so the built page is not touched.

## WEFAX CLEAN removed (Stuart 12-02)

"Happy with the wefax results — the new one looks exactly like what I was aiming for with the image cleanup tool … the
post-processing cleanup button can be pulled as it never gave noticeable results anyway." Then, on CRISP: keep it.

**Removed, end to end:**
- Server: the gallery's `?clean=1` copy of a chart (`local_sdr_shim.cpp`) and `vibe_wefax_clean.h`. The header held the
  CLEAN filter and the never-wired experimental STRONG CLEAN / ENHANCE (fdec246cf, b5a478b01, 2cd3c6557). An old client
  asking for `?clean=1` on a chart simply gets the chart as saved. `gallery.json ?clean=1` is the separate quality
  filter ("no loss on our side") and stays.
- Web page: the `#decClean` and `#galClean` keys, the live re-clean (`cleanBand` over the crisp rows), "CLEAN repaints
  PREV" (`repaintDecPrev`, `decPrevCrisp`), and the gallery's clean picture and download URL. The remembered switch
  (`localStorage['vibe.wefaxClean']`) is removed once on load and never read.
- App: the CLEAN key in `DecoderPanel` and in `GalleryOverlay`, and the live repaint in `DecoderImageCanvas` (including
  PREV). Also `services/wefaxCleanLive.ts` and `src/utils/wefaxClean.ts`. A stale AsyncStorage value is simply never
  read.
- Tests: `vibeserver/test-wefax-clean.cpp`, `scripts/test_wefax_clean.ts` and `scripts/test-web-wefax-clean.mjs`, with
  their `run-tests.sh` entries.
- Copy: a beta101 note in About; the b100 "WEFAX: A CLEAN SWITCH" note now says it was removed. The tours, website and
  watch tips never mentioned it.

**Kept:** `vibe_wefax_finish.h` unchanged. The gallery still saves every chart auto-aligned (slant and clock), with its
margin found and CRISP applied. The clients still do the same live: `wefaxAlign`, `wefaxCrisp`, and ADJ / SHIFT /
SLANT.
