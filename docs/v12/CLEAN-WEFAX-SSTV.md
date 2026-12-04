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
   lines back); a background picture that has been noise for 360 lines ends. ★ b101 12-03: "chart" lines must also
   peak at shift 0 (psr), a chart out of the noise is on probation for its first minute, and the gallery trims a
   background chart's static tail — see "Why static became charts" below. Drawn line 0 is centred on the phasing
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

## The gallery's noise-page gate (b101, Stuart 12-02) — `vibe_wefax_noise.h`

Background WEFAX starts charts on weak signals (Boston NMF 6340.5 at −2…−12 dB) and on interference. Many saved charts
(about 1.4 MB each) were pure static. **A finished chart with no picture anywhere is no longer saved or listed.** A
chart with structure in ANY region stays: partial charts, fades, a chart above a band of noise, a header strip.

**The measure** runs on the finished chart (what the gallery would save), at half resolution:
1. Per 64-row block, every column's mean is removed. Then every row's mean is removed. This takes out steady vertical
   bars, the phasing bars, fades and noise bands.
2. A line detector: the mean along a 33-pixel segment at 12 orientations.
3. CFAR per band of 32 rows: z = |R − median| / (1.4826·MAD) for that band and orientation. A texture that fills the
   band (bars, moiré, zig-zag, the streaky rows of a weak chart) is the band's spread, so it scores nothing. A stroke
   stands out of it.
4. Per 128-px tile, the fraction of pixels with z > 6. The score is the best tile.

> **Superseded 12-03:** z > 4 and kKeep 0.015, no station rule. See "The gate relaxed: a last-resort net" below. The
> calibration that follows is the 12-02 gate's.

Line-to-line correlation (the decoder's own chart test) was tried first. Steady stripes and periodic texture fool it,
because they continue from line to line too. Correlation with column means removed separated the four examples, but on
the whole gallery the thin-line charts and the noise overlapped. The "paper" fraction (pixels CRISP takes to white)
missed charts on streaky paper.

**Calibration.** The calibration set was all 708 WEFAX charts in Stuart's RX888 gallery (2026-11-30 … 12-02, copied to
`~/VibeSDR-test-audio/wefax-gallery-rx888-2026-12-02/`) plus the "almost flawless" Northwood reference. Every page was
checked by eye on contact sheets, and the borderline ones side by side at full resolution
(`~/Desktop/WEFAX-compare/noise-gate/`). **kKeep = 0.008.**

| best-tile score | charts | what they are |
|---|---|---|
| < 0.002 | 254 | all static, interference, bars or moiré. One is a barely visible Northwood (19:48, Stuart: drop). |
| 0.002 – 0.008 | 23 | static. Closest calls: Boston 20:35 (0.0046, white paper under the bars with strokes barely visible) and two 8105 kHz pages of streaks. |
| 0.008 – 0.03 | 23 | charts, except three false keeps: a dark moiré page (13918, 0.0132), slanted stripes (8040, 0.0144) and a horizontal bar band (13568, 0.0276). |
| ≥ 0.03 | 409 | charts |

Eyeball confusion at 0.008, with "keep" as positive: about 426 kept charts, 3–5 kept static pages, 275 dropped static
pages, and 0–2 dropped very faint charts (Boston 20:35 is arguable). Every chart with a stroke you can see scores
≥ 0.0107. Named examples:

| chart | score | verdict |
|---|---|---|
| Northwood 4610 17:00, the reference | 0.677 | keep |
| Boston 21:51, satellite picture upper-left | 0.445 | keep |
| Boston 21:38, isobars + text at −7 dB | 0.248 | keep |
| Boston 21:28, −12 dB static + bars | 0.0000 | drop |
| Northwood 4610 19:48, static | 0.0000 | drop |
| Northwood 8040 18:58 / 20:57, 3000-line runs | 0.0015 / 0.0007 | no picture; see "strong" below |

**Strong captures are never dropped.** If the capture's mean SNR (the tone meter, `cq.a`) read +5 dB or more, a
no-picture page is KEPT. Its title gets "· no picture found?" and the log says "kept for review". A strong signal with
no picture is more likely our bug than static. The two Northwood 8040 runs read +6.9 / +5.9 dB, so they would be kept
for review. They are not mis-decoded charts. Their hour had no start tone and no phasing (best 0/10, 0/20). An IQ
capture of 8040 at 22:22 UTC holds a steady carrier at 1424 Hz audio (8039.52 kHz, +38 dB), below black. It reads as
black with a wavy texture, and that texture correlates line to line. So the decoder starts "a chart out of the noise"
and runs it to the 3000-line cap. The in-band carrier also lifts the tone meter's SNR.

**Fixed at the source (`radiofax.cpp`, `kOutOfNoiseMean`).** A chart out of the noise (no start tone, no phasing) now
also needs its first line's mean grey to be at least 0.15. Charts are paper with ink, with line means of 0.5–0.95; a
satellite picture's are 0.3–0.6. Replaying the 8040 capture: 2 begun before, 0 after. Replaying Boston (30 min,
including a phased chart), Northwood 4610 (a whole chart, plus a late join with no start tone) and the NR reference:
the same charts and the same line counts. The one difference is a noise "chart" after a Boston stop tone, which began
4.5 s later. The new `test-wefax-phasing` case ("ten minutes of a wobbling carrier below black begins no chart") fails
on the old decoder and passes on the new one.

**Auditable.** Every dropped page writes one log line (the VFO's log for background decoding, stderr for a
listener's), for example: `background VFO 3 (Boston NMF 6340.5 kHz): WEFAX 6338.600 kHz · Boston NMF … 1809×869: no
picture found (structure 0.0000, keep ≥ 0.008; -12 dB SNR) — dropped, not saved [began 2026-12-02 21:28:18 UTC]`.

**Cost.** One pass per chart, on the decoder's thread: 30–260 ms on the M5 Pro for 373–3000 lines (mean 114 ms over the
gallery). The memory is the half-resolution chart as floats (2.7 MB at 3000 lines). The finisher's buffer has already
been freed by then.

**Tests.** `vibeserver/test-wefax-noise.cpp`:
- Synthetic pages: static, bars, moiré and fades are dropped. A chart, a partial chart, a satellite picture and a chart
  under bars are kept.
- The real labelled charts in `~/VibeSDR-test-audio/wefax-noise-gate/` (NOT RUN without them).
- The tap: a static page is not saved and is logged once. The same page at +14 dB is kept and flagged. (The station rule's tests are listed below.)
- `test-bgdecode`'s listener-rule checks now feed chart-like lines.

### Faint charts score like static: the station rule (b101, Stuart 12-03) — `vibe_wefax_history.h` (REMOVED later on 12-03)

> **Removed** with the relaxed gate below. `vibe_wefax_history.h` and its tests are gone. Existing galleries may still
> hold a stale `.wefax-stations` file (+ `.lock`), which nothing reads now and which is safe to delete. This section
> is kept as the record of what was tried.

**What the clean-up found.** On 2026-12-03, 292 static pages were deleted from the three galleries (a safety copy is in
`~/VibeSDR-test-audio/wefax-cleanup-2026-12-03/`). Eleven more pages scored below 0.008 but were kept by eye: six short
Northwood 4610 strips (373–402 lines), Boston 02:30 (header under the radar bars, −16 dB), Pinneberg 3855 11:37, two
Athens 8106.9 pages and Tokyo 13988.5 10:24. They score 0.000–0.006, in the middle of the static.

**Why they score ~0.** The strokes are thick (15–30 px), soft and low-contrast under heavy, horizontally streaky speckle.
The detector's 66-px segments at half resolution do not lift them above the per-band spread, and z > 6 is never reached.
Variants were tried on the eye-keeps, the 23 strong static pages and a quarter of the deleted set:
- coarser scales (4× and 8× blocks, 100–270 px segments);
- lower z;
- leaving out the vertical/horizontal orientations (bars, streaks);
- a three-part "both ends must agree" line detector.

None separated the two sets. At the best setting the eye-keeps ran 0.001–0.08 and the static ran up to 0.02–0.04. At a
coarse scale the static makes straight noise "needles" and blocks of brightness; drifting bars and partial bar blocks
make vertical strokes. **The measure is unchanged.** Every chart with a visible stroke still scores ≥ 0.0107, every
static page still scores below kKeep, and the labelled tests all pass.

**The rule instead (Stuart: "not too fussed about the tiny strips of Northwood, but Athens I am wanting, and Boston").**
A page with no picture found is judged by its STATION's history on this server: the gallery title's station, found
from the dial, kept in `<gallery>/.wefax-stations`.

| station is… | means | a page with no picture found |
|---|---|---|
| REGULAR | ≥ 5 strong charts (score ≥ 0.03 and capture ≥ +10 dB) in the last 14 days (decayed, half-life 7 d), and strong ≥ 25 % of its good charts | dropped (logged "received well here") |
| RARE | at least one good chart (≥ 0.03) in 14 days, not regular | **KEPT**, titled "· kept — Boston NMF is rarely received here" |
| NEVER HEARD | no good chart in 14 days | dropped (logged "no chart from … received here in 14 days") |
| not seeded yet | the first run is still reading the gallery | KEPT as rare |
| no listed station | a listener's dial off the list | dropped, unless a start tone or phasing was HEARD for it (then kept "for review") |

The +5 dB "kept for review" rule is unchanged and applies on top of these.

**Why strong charts, not a count of good ones.** Boston made 81 good charts on the RX888 in two nights, as many as
Northwood. Only 2 of them were strong (median −7 dB), against Northwood's 80 of 190 and Pinneberg's 102 of 146. A count
of good charts would call Boston regular; the strong rule does not. It also does not need the failed attempts, which the
seed cannot see: deleted pages leave the index when it is compacted.

**Seeded from the gallery as it stood on 2026-12-03** (decayed strong of good):

| server | REGULAR | rare | never heard |
|---|---|---|---|
| RX888 | Pinneberg (84.6/122.1), Northwood (67.7/163.3) | Boston (1.6/70.4), Athens (0/5.9), Bangkok (0/0.9), Guangzhou (0/0.9) | Charleville, Kodiak, Tokyo, Seoul |
| Lenovo | Pinneberg (22.6/28.1), Northwood (7.2/9.1) | — | Athens |
| Pi 500 | Pinneberg (13.1/18.0), Northwood (14.8/14.8) | — | — |

**Replaying the 292 deleted pages under the rule.**
- 74 would now be KEPT as rare: Boston 51, Guangzhou 17, Athens 6, all on the RX888. All of them were judged static by
  eye. That is the cost of keeping Boston's and Athens' faint charts.
- 218 would still be dropped: Northwood and Pinneberg (regular), the never-heard stations, and Lenovo's three Athens pages.
- Without the NEVER HEARD class the rule would have kept 246, including Charleville's 65 and Punta Arenas' 42.

Of the 11 eye-keeps:
- Kept as rare: Boston 99c6, Athens f8f6 and bd22 (RX888).
- Dropped as regular: the six Northwood strips and Pinneberg 022b (Stuart accepts this).
- Dropped as never heard: **Tokyo b7d9 is lost**. JMH has never put a good chart into the RX888 gallery. Its first good
  chart makes it rare.

**The start-tone safety rule.** The tap now records whether a start tone or phasing was actually HEARD for a chart
(`toned_`, from the decoder's 0x04 phase reports). Its `marked_` flag also counts a listener's 0x02 and older decoders.
The rule only decides pages on dials that are no listed station: a RARE station's page is kept whether or not a tone was
heard. Applying it to NEVER HEARD stations was considered and left out. The deleted set cannot show how many of
Charleville's or Kodiak's 160-odd static pages began on a start tone that noise tripped: 291 of the 292 were partial.

**The +5 dB rule is not carrier-robust.** The 23 strong static pages (8038.1 kHz Northwood, 8457.1 kHz Kodiak, +5 to
+9 dB) read high because a steady in-band carrier lifts the tone meter. A carrier-robust SNR would have to be measured
in the decoder (the fax band's level with a narrow steady line notched out). The tap only receives the meter's
signal/noise ticks. This change does not do it, and those pages are still kept for review.

**Storage.** The file is one text line per station per day, at most 14 days: about 25 stations × 14 lines. It is written
only when something changed, at most every 5 minutes, by temp file + rename under `.wefax-stations.lock`. A save reads
the file, adds this process's new counts and writes the sum, so the box's per-radio processes never overwrite each
other. The seed runs once, on its own nice-19 thread: RX888's 480 charts took 68 s on the Mac.

**Tests** (`test-wefax-noise`, 56 checks):
- RARE: the 11 eye-keeps in `~/VibeSDR-test-audio/wefax-noise-gate/` (labels.txt verdict `RARE`; 19:48 a984 relabelled
  from DROP) are each kept through the tap from a station heard but not regularly.
- Regular-station static drops.
- Rare-station static is kept with its title.
- Never-heard static drops even after a tone.
- Before the seed, everything is kept.
- An unlisted dial drops, unless a tone was heard.
- History: classify, 14-day decay, seeding from a gallery's own PNGs and index SNR, persistence across a restart, two
  processes' saves adding up, and the 5-minute write limit.

## Why static became charts — and the fix at the source (b101, Stuart 12-03)

Stuart: *"I don't like the dropping — we need to figure out why the decoder is triggering on static."* The noise gate
and the station rule above judge a page after it is finished, and lose some faint real charts doing it. This section
finds which START paths fire on static and fixes them in the decoder (`radiofax.cpp`) and the gallery tap.

### Which path started them

The 292 deleted static pages (`~/VibeSDR-test-audio/wefax-cleanup-2026-12-03/`) carry no start reason in their index
lines, but the tap's rules say what each one was:

| what the page was | pages | how it began |
|---|---|---|
| unmarked (no start tone or phasing reported before its 0x02), ≥ 600 lines | **286** | "a chart out of the noise" or "a chart after the stop tone": the toneless path |
| marked, under 600 lines (only a marked page that short is kept) | 5 | a start tone or phasing was reported (Boston ×3, Northwood 4610, Northwood 8040) |
| ended on a stop tone (not partial) | 1 | Charleville 5100, marked |

The RX888's hourly lines agree. Boston 6340.5, 00:46: "start tone at best 0 of 10 (strongest line 0.1) … phasing at best
0 of 20 … 3 chart(s) begun". Kodiak 4298: start tone best 0 of 10, phasing 0 of 20, 1 begun, both hours. Across every
static VFO, the strongest start-tone line was 0.1 to 0.7, against a tone line's 1.5. **Start-tone and phasing false
positives are not the cause.** Their detectors were left as they are.

**The mechanism.** The toneless path starts when 10 of the last 16 lines continue the line above (Pearson ≥ 0.30).
Patterns that repeat ALONG the line pass that test too:

- Boston's radar: a 4.7 ms pulse every 25 ms, 20 bars a line. Measured on the 30-minute IQ capture: **31 %** of the
  static lines read as chart (bins correlation median 0.24, p90 0.42).
- A carrier or heterodyne's wavy texture (Northwood 8040): **25 %** of lines, through the pixel correlation (median 0.27).
- Plain receiver static (Northwood 4610 after its chart): 0 %.

At 25–31 % per line, 10 of 16 happens by chance every few minutes. Once a picture had begun, the same lines kept the
chart verdict "on" often enough that the 360-line noise end rarely completed. Pages ran to 600–3000 lines: 124 were
600–999 lines, 107 were 1000–2999, and 55 hit the 3000-line cap. In the Boston capture the real NHC chart (toned and
phased) had no stop tone heard, and the bars held it open for **1190 more lines** of static. Two "chart after the stop
tone" false starts followed on the bars.

### The fix

1. **A chart line's likeness must peak at shift 0** (`LineInfo::psr`, `kChartPsr` 0.05). The bins of each line are
   correlated with the line above's at every circular shift (NB² = 40 000 multiply-adds a line). psr is the best value at
   ≤ 1 bin less the best at 4 … NB−4 bins. A chart's strokes run straight down, so they correlate at shift 0 only. Bars
   and textures correlate as well at their period. White noise gives psr ≈ −0.12, because the best of ~190 chance
   correlations is ~0.19. A line whose bins are too even to measure (detail finer than a bin) keeps the pixel test
   alone, as before. They still need psr lines around them to begin a chart: a start needs the psr mean of at least
   12 measured lines.
2. **Out of the noise needs the mean psr of the last 16 lines ≥ 0** (`kStartPsr`). A line that correlates (≥ 0.30) but
   fails psr counts as −0.15 (`kPeriodicPsr`), so a strong pure pattern cannot average up to a faint chart's ~0.
3. **Holding a picture**: the chart verdict, OR a mean psr ≥ −0.05 (`kHoldPsr`). A faint chart at −3 dB reads ~0.0,
   one at −6 dB −0.09, static −0.10 … −0.15. Static now reads as noise within ~15 lines, so the 360-line end completes.
   The count is leaky: a held line takes 2 off it rather than zeroing it, because a static window's mean strays over
   the line about 1 % of the time. The phase report (0x04 3/0) follows the same verdict.
4. **Probation** (`kProbation` 120 lines): a chart out of the noise that, in its first minute, has 20 noise lines in a
   row and fewer than 40 chart lines in all is **abandoned as static** at once. A real late join that fades after 20 s
   of chart keeps the full 360 lines.
5. **The gallery trims a background chart's static tail** (`GalleryImageTap::quietFrom_`). When a picture closes with no
   stop tone (the decoder gave up, or the next chart began), the rows after the decoder's last receiving → standing-by
   report (3 → 0) are cut. A chart that fades and comes back (0 → 3) is not cut, and nor is one that ended on its stop
   tone. Each trim writes one log line.
6. **Auditable**: the decoder's "new chart" diag now gives its evidence ("10 of the last 16 lines continue the line
   above; likeness peaked +0.25"). Every `wefax:` log line names its VFO and station. The hourly line adds "N begun out
   of the noise (no start tone or phasing), M of them abandoned as static".

### Measured

Replays through the real decoder, background options (`tools/wefax-bench/wefax_wav … bg`). The IQ captures were turned
into audio by `tools/wefax-bench/cu8_usb.cpp`, a streaming converter added for this work.

**Real captures (RX888 IQ):**

| capture | old | new |
|---|---|---|
| Boston 6338.6, 30 min (radar; one toned NHC chart, no stop tone heard) | 4 begun: a late join (real), "after the stop tone" at 112 s (**static**), the toned chart, "after the stop tone" at 1595 s (**static**); the chart drawn 2371 lines (≈ 1190 of static) | 2 begun: the late join and the toned chart. The chart ended 360 lines after its end (1335 lines drawn). Through the whole background path (`wefax_bg_runner`: channeliser, USB chain, host, gallery tap) the saved page is **976 lines**, the chart and nothing after it |
| Northwood 4610, 32 min (chart end, a whole toned chart, then empty) | late join at 5.4 s, chart 1290 lines, STOP | late join at 6.4 s, chart 1290 lines, STOP (identical) |
| Northwood 4610 NR-on reference (late join) | begun 5.9 s, 148 lines | begun 6.4 s, 148 lines |
| Northwood 8040, 30 min (carrier + texture) | 0 | 0 |
| Pinneberg 7880, 32 min (carrier) | 0 | 0 |
| Kodiak 4298, 10.5 min (12-03 02:00, static) | **1 begun** at 12.9 s, ran 410 lines | **0** |
| Charleville 13920, Punta Arenas 4322, 10.5 min each | 0 | 0 |
| Boston 6338.6, 20 min more (12-03 02:37) | 5 begun: a late join under the bars (real, 285 lines to its stop tone), "after the stop tone" at 158 s (**static**, 470 lines), a toned chart (845 lines, STOP), "after the stop tone" at 853 s (**static**), a toned chart | 4 begun: the same two toned charts, with the same line counts; **no static start**. The late join under the bars was begun at 49 s and 71 s and **abandoned both times** (see the limit below) |
| Kodiak 4298, 20 min (02:37) | **1 begun** (static), ran 488 lines | **0** |
| Guangzhou 4199.75, 20 min (02:37) | 0 | 0 |

**Synthetic late joins** (5 NOAA charts, no tone or phasing, `wefax_synth.py`) **in white noise** at +3 / 0 / −3 / −6 dB:
every chart begun and drawn exactly as before (300 / 300 / 247–294 where the old one began at −3 dB / none at −6 dB).
**Mixed into Boston's real radar static** at +3 … −20 dB: all 35 begun and drawn by both (284–300 of 300 lines). The old
decoder then began a **false "chart after the stop tone" on the radar static in 29 of the 35**; the new one in 0.

**Detection** (`wefax_synth.py`, background): toned charts (6 charts × +6 / +3 / 0 / −3 / −5 dB) and late joins (4 charts
× +10 / +6 / +3 / 0 / −3 dB). The result is identical, chart for chart: toned 6/6 down to −3 dB and 0/6 at −5. Joined
4/4 down to 0 dB and 2/4 at −3. Line counts are the same. Starts come up to 1 s (2 lines) later, and the backfill covers
that.

**The limit: a late join under strong radar bars.** On the second Boston capture the bars dominate the chart's lines.
Their correlation was 0.82, but 16-line mean psr was only −0.06 … +0.05 (static: −0.14 … −0.08), so only ~22 % of its
lines pass the per-line test. The old decoder began it on the bars' correlation and drew 285 lines to its stop tone.
The new one began it twice and abandoned it twice. **The gallery outcome is the same:** an unmarked strip under 600
lines is dropped by the tap (`kChartLines`), so the old decoder's strip was never saved either. A long late join this
deep under the bars (≥ 600 lines) would now be lost where it was kept before. The same chart on its start tone is
unaffected (the two toned Boston charts are identical). Taking the steady bar pattern out before measuring psr (a slow
column mean) was tried, and dropped. A frozen mean leaks its own pattern into every line, raising static's psr to
−0.03. A running mean learns the chart, and after the chart ends it makes the static look like the chart in negative.
Both broke tests that pass now.

**Not measurable on the deleted pages themselves.** The gallery PNGs are finished pages, and `finishChart` smooths
vertically: adjacent rows of a static page correlate 0.75–0.86. Re-modulating them makes every page look like a chart
to either decoder, so they cannot stand in for the air. The live captures of the same stations above are the evidence.

### Tests

- `test-wefax-phasing`, 6 new cases. Each fails on the old decoder and passes on the new one:
  - 10 min of 20-bar and of 25-bar radar pulses over receiver static begin no chart.
  - 10 min of a wavy heterodyne texture at mid grey begins no chart.
  - A chart under the bars, joined part-way, is begun and drawn (619 of 600 + backfill).
  - A toned chart with no stop tone that runs into the bars ends 360 lines on (773 drawn, against 1599).
  - 8 s of chart-like structure in the noise is abandoned at once (50 lines drawn, against 383).
- Every earlier case is unchanged and passes.
- `test-bgdecode`: three new tap checks:
  - A chart with no stop tone, then 360 static lines, is saved as its 700 chart lines.
  - A chart that fades and returns is kept whole.
  - A stop-tone chart is never trimmed.

### The post-hoc gate now

The gate (`vibe_wefax_noise.h` + the station rule) stays as a backstop. In the evidence here, the static it dropped no
longer becomes a page in the first place. The pages it still sees are real charts, plus the five marked static pages a
start tone or phasing began, which are rare. Relaxing it is now reasonable: for example, keep every page whose capture
had its START from a start tone or phasing, and let the gate judge only toneless ones. This
branch changes neither the gate nor the station rule. (Both were changed the same day: see the next section.)

## The gate relaxed: a last-resort net (b101, Stuart 12-03) — `vibe_wefax_noise.h`

Stuart: *"I don't like the dropping."* He wants faint real charts kept: Athens, Boston, Bangkok, and the grainy
Northwood 4608 charts. He does not want a gallery full of static, and is not fussed about tiny Northwood strips. The
decoder fix above means static should no longer reach the gate. On the RX888's first night with local15 it saved 30
charts, all of them real. So the gate is now a **last-resort net**: it drops a page only when it has no structure at
all.

**What changed**
- **The structure test counts z > 4, not z > 6** (`kZ`), and keeps at a best-tile fraction of **0.015** (`kKeep`, was
  0.008). Nothing else in the measure changed: column and row means are removed, the 33-px line detector runs at 12
  orientations, CFAR is per 32-row band, and the score is the best 128-px tile. The cost is the same, 255 ms for a
  1809 × 3000 page on the M5.
- **The station rule is gone** (`vibe_wefax_history.h`, the `.wefax-stations` file, its seeding thread and the
  `toned_` flag). It existed only because the z > 6 test could not see faint charts. The z > 4 test sees every one
  that a person kept, so history no longer has anything to add, and it was harmful both ways. It DROPPED faint charts
  from stations heard well here: six Northwood strips, Pinneberg 3855, and Tokyo as "never heard". It also KEPT
  static from stations heard badly: 74 of the 292 deleted pages, Boston 51 among them. It also cost a 68 s seed pass
  on the RX888's gallery (perhaps 20 minutes on a Pi 2) and a file written on the SD card. A gate that never drops for
  history can't be wrong about history.
- **Kept as before:** a page with no structure from a capture that averaged +5 dB or more is kept, titled "no picture
  found?", and logged "kept for review". Every drop writes one log line. Strips are still governed by the tap's own
  rules: under 50 lines dropped; unmarked under 600 lines dropped; a strip under 64 lines is never judged.

**Why z > 4.** The 12-03 note above says lower z "did not separate" faint charts from static. That is true, and it
still does not separate them completely. But the question has changed. It is no longer "drop every static page"; it is
"never drop a faint chart". At z > 4, every faint chart a person kept scores at least 0.0215, and most static pages
score lower. Lower z was measured with the same pipeline at segment lengths 33 and 65, z of 3.5 to 6, and with or
without the horizontal orientation and the dominant orientation. z > 4 with 33-px segments, all orientations, gave the
fewest static pages above the faintest kept chart. An extra orientation-diversity test cut the static kept from 56 to
about 40, but it needed a second threshold fitted to the same 18 charts, so it was left out.

**Measured** (best tile; the scorer is `~/VibeSDR-test-audio/wefax-cleanup-2026-12-03/wefax_score.cpp`, built
against this header):

| set | pages | old gate (z > 6, 0.008, + station rule as seeded 12-03) | new gate (z > 4, 0.015) |
|---|---|---|---|
| eye-keeps, `wefax-noise-gate` KEEP (7 + the 11 that were RARE) | 18 | kept 10 (7 + Boston 99c6, Athens ×2), dropped 8 (six Northwood strips, Pinneberg 022b, Tokyo b7d9) | **kept 18**, dropped 0 (lowest: Tokyo 0.0215; next 0.0376) |
| static labelled in `wefax-noise-gate` (DROP / STATIC) | 5 | dropped 3 (Boston 4057, 62e8, db7b); the two Northwood 8040 runs scored as static but were kept for review (+6 dB) | by structure, dropped 2 (8040 ×2: 0.009, 0.012), which are still kept for review at +6 dB; kept 3 (Boston 62e8 bars 0.034, 13072 db7b bars 0.028, Boston 4057 −12 dB bars 0.0173, which Stuart had marked "drop") |
| static deleted 12-03 (`wefax-cleanup-2026-12-03`, CSV) | 292 | kept 74 (rare stations: Boston 51, Guangzhou 17, Athens 6), dropped 218 | kept 56, dropped 236 |
| RX888 overnight on local15 (12-03 03:29–07:24) | 30 | kept 30 | **kept 30** (lowest 0.126; the 67-line 7878 strip scores 0.127 and is a real faint chart) |
| RX888 gallery 11-30…12-02 (the 12-02 calibration set) | 708 | kept 431 | kept 488. Every page the old test kept is still kept; 57 of its drops are now kept |

The 56 static pages that now pass are bars that start or stop part-way through the page, and moiré with a seam: Boston
13, Kodiak 8, Northwood 6, Guangzhou 5, Charleville 5, Pinneberg 5, and 14 more. All of them came from the old
decoder's toneless starts, which no longer happen. **The net's known give:** a texture STRONGER than the static (the
synthetic 0.45 moiré, which scores 0.022) reads as structure and is kept. The decoder's zero-shift test stops it
starting a chart in the first place.

**Tests** (`test-wefax-noise`, 57 checks):
- Synthetic pages:
  - Dropped: static, bars, moiré as strong as the speckle, fades and a blank page.
  - Kept: a chart, a **faint chart** (a third of the ink), a partial chart, a satellite picture and a chart under
    bars.
  - The stronger moiré is reported.
- Every KEEP page in `wefax-noise-gate` scores as kept AND is saved through the tap from its own dial at −5 dB,
  unmarked, with nothing logged. The DROP pages must drop. The STATIC pages (62e8, db7b, 4057) are reported, not
  failed. `labels.txt`: RARE became KEEP; those three became STATIC.
- The tap:
  - Static is dropped with one log line, from any station, after a tone or not; the same page at +14 dB is kept for
    review.
  - A faint chart from Northwood at −8 dB is saved (the station rule used to drop these).
  - A chart is saved.

`test-bgdecode` and `test-gallery-snr-taps` pass unchanged.

## The vertical bars on Boston (and 7793, 9108, 10128, 10553, 12748, 13072 kHz) — in the SIGNAL, not our processing

**Measured on the charts.** The bars sit at exactly **20 cycles a line** (90.45 px), with harmonics at 40/60/80/100.
Their drift is under 0.0003 cycles a line, so they do not move. At 120 LPM that is a disturbance at **exactly 40.000 Hz**
(25 ms). 9108/10128 kHz show 25 cycles a line (50 Hz). Northwood (2618.5/4610/8040), DWD 3855/7880 and NMF 4235 show
none. So the bars depend on frequency, which rules out a processing block glitch: a glitch would hit every channel of
the same VFO.

**IQ.** A silent listener session on the RX888 recorded 30 min, `~/VibeSDR-test-audio/wefax-boston/`. Boston's channel
carries a **comb of lines exactly 40 Hz apart, +34 dB over the floor**, about 20 kHz wide, centred near 6334.6 kHz. In
time it is a **4.7 ms pulse every 25 ms** (+20 dB over the WEFAX signal, with a decaying tail), and it holds its place in
the 1200-sample period. The 8040 channel, recorded at the same time, has none. This looks like an HF radar's 40 Hz
pulse train (50 Hz on 9108/10128). The pulse rate is an exact multiple of the 2 Hz line rate, so each pulse captures
the FM discriminator in the same columns on every line.

**Not CRISP.** The bars are in the raw lines when the IQ is replayed through `radiofax.cpp` without the finisher. One
chart was decoded from it, the NHC tropical danger graphic, phased, 1177 lines.

**No decoder change.** A pulse blanker that holds the grey through each pulse was prototyped on the capture. It made
the bars into streaks, not paper, because the pulse tails go on past the gate, and it loses 12 % of every line in fixed
columns. Removing column means in the picture would erase real vertical lines (margins, grids, borders) on good charts.
Neither passes "never harm a good chart". The noise gate ignores the bars (step 1), so a Boston chart under them is
still kept.

## A blank tail ends a chart (b101, 12-04) — `decoders/radiofax_blank.h`

**The fault.** RX888, Pinneberg (DWD) 7880.0 kHz, 12-04 08:17 UTC: a clean surface-pressure chart (SNR ~25 dB) ends at
line ~1330, then ~1670 rows of plain white to the 3000-line cap. DWD idles on an unmodulated carrier at 2320 Hz (whiter than
white) between charts — the 31-minute capture of 7880 on 12-02 (`~/VibeSDR-test-audio/nr-buzzer-wefax-2026-12-02`) holds
nothing else. A white line is FLAT to the decoder ("too little contrast to say chart or noise"), so it never reaches the
chart / noise verdict, the picture's last verdict ("chart") holds, and the 360-line noise rule never fires.

**How common.** Of the 216 Pinneberg pages in the RX888's gallery (12-01 … 12-04), 5 carried a blank tail of 425 … 1685
rows (3853 and 7878 kHz, all PARTIAL — no stop tone acted on). Many more Pinneberg pages are PARTIAL at ~1300 rows: the
same missed stop, ended by the noise rule on frequencies with no idle carrier.

**The missed stop tone — not yet explained.** On 4 of the 5 the stop signal is visibly in the saved picture: 7 to 11 rows
carrying 450 Hz (225 cycles a line; level up to 9.9 on the saved rows, 6 … 10 of 10 lines over 1.5), then ~20 rows of black, then
white. So it was on the air and the decoder read those lines as non-tone (fewer than 7 of 10 over kToneLevel). The decoder
fires on a synthetic 450 Hz stop of any swing (0 … 1 down to 0 … 0.15 grey), with noise, and through the FM tracking filter
forced on. The drawn stop rows read DARK (mean 15–45 % grey) with a weak ripple — not the half-grey of a black/white
alternation — so the real signal differs from the standard's in a way only a raw recording of a DWD stop will show. On the
12-04 08:17 chart the radar canceller was engaged over the chart's foot and the FM tracker over the stop (the gallery's `ca`
strip), but the 12-03 misses predate both. Unproven; the blank rule below ends such charts either way.

**The rule.** A row is blank when every bin (≈ 9 px) is within 20 grey of the row's median bin (white paper, a black hold, a
steady carrier). After ≥ 100 rows with content, 400 blank rows end a background chart (onEnd → 0x06, saved PARTIAL); ≤ 4
marked rows in a row (a click, a dash of static) do not break the run, a longer group or > 10 % marks does, and the run must
show no column structure (each bin's mean within 6 grey of the run's level — a faint meridian). The gallery cuts the same
rows the same way (`wefaxblank::cutAt`, the decoder's own Tail over the saved rows), keeping 8 blank rows under the chart.
400, not less: complete DWD charts carry up to 288 white rows at the foot before their stop tone (14:25 products); interior
blank bands reach 112 rows.

**Checked.** 1035 corpus charts + 216 Pinneberg pages: the rule ends 6 distinct pages, every one a blank tail (looked at);
0 where content follows. test-wefax-end: a synthetic chart + idle carrier with clicks (ended at 600 + 400, the next start
begins a new chart), three sparse charts (a 2-px frame round 900 empty rows, labels 350 rows apart, a lone 1-px meridian —
all drawn to their stop tones), the host + gallery path (saved 308 rows, not 700), and a chart with a stop tone untouched.

## The FM tracking filter removed (b101, Stuart 12-04)

`FmTracker` (`vibe_wefax_clean.h`) was an edge-preserving FM tracking filter on the decoder tap's analytic audio, between the
OTH-radar canceller and the WEFAX / SSTV demodulator, auto-engaging on weak signals. It was put on hold in local39
(`DecoderHost::trackerHeld()`) after Boston NMF 4235 charts looked smeared, then scored on real weak charts with the
simulcast bench (`tools/wefax-bench/simulcast-results-2026-12-04.md`): no measurable benefit — Northwood 11086.5 at
−2.8 dB, correlation 0.343 off / 0.348 auto with speckle up 370 → 433; Pinneberg 3855, 0.684 / 0.686; forced on at 11 dB,
slightly worse thin strokes. Removed: the class, the listener and background-decoder hooks (`track_`, `trackStep_`), the
`"tracking"` start key (an old client's is ignored), the hold and `VIBE_TRACKER`, and its test sweeps (test-wefax-clean,
test-sstv-snr §6, radar_cpu). The radar canceller and bad-line repair are unchanged.

The gallery's activity bar (`cq` `"ca"`) keeps its format: bit 0 the canceller; bit 1 was the tracker and is never set now.
Older items that carry bit 1 still render — teal, described as "the tracking filter (since removed)" — on the web page and
in the app. Git holds the code.
