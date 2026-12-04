# V12 — Synchronous AM, ECSS, AM Stereo (C-QUAM compatible), AM AUTO BW and AUTO bandwidth in every mode (§11)

Branch `v12-am-sync` (off `v12-experimental`). VibeServer's own DSP (`vibedsp/amsync.cpp`, class `SyncAm`), so it
reaches every VibeServer platform, the Android app's local-hardware server and (after `build_ios.sh`) iOS.
Original code throughout, written from the published descriptions of each technique; no GPL source was copied.
"C-QUAM" is Motorola's trademark: everywhere in the product this is **"AM Stereo (C-QUAM compatible)"**.

Stuart's brief, in his words: *"actually make SAM do something — whenever I've enabled it on other servers it either
makes no difference or makes the signal worse."* Everything below was built and then judged against that sentence —
on synthetic signals where the truth is known, and on real night-time skywave recorded tonight.

---

## 1. What a listener gets

| key | wire id | what it is |
|---|---|---|
| **SAM** | `sam` | carrier-locked AM, both sidebands coherently; weighted toward the cleaner sideband where a neighbour dirties one |
| **SAM-U / SAM-L** | `sau` / `sal` | the same lock, ONE sideband (the other one's splatter rejected 48 dB at 400 Hz, 88+ dB above 1.5 kHz) |
| **ECSS-U / ECSS-L** | `ecssu` / `ecssl` | the same lock and detector with an **SSB-shaped, one-sided passband** (default 50–4500 Hz) |
| **AM-ST** | `amst` | AM stereo, C-QUAM compatible — stereo only while the 25 Hz pilot is received |
| **DSB** | `dsb` | (b101) double sideband with the carrier recovered **from the sidebands** — for a carrier that is faded, weak, notched or absent (DSB-SC). See §DSB below |
| AM AUTO BW | (the `autobw` switch) | narrows the AM family's passband against a neighbour; widens again by itself |

- **Offered only where the server lists them.** The six ids are in `/vibeserver.json` `modes` (never on an Icom, whose
  radio demodulates). An older VibeServer accepted `sam` and played it as plain AM — a key that changes nothing — so
  clients draw the keys only from that list (`src/services/amSync.ts amSyncOffered`). Kiwi, OpenWebRX and UberSDR keep
  offering only their own modes. Owners can switch each one off on the setup page.
- **ECSS vs SAM-U/L — why both exist (Stuart chose both).** The DSP is the same detector. The difference is the
  filter the listener drives: SAM-U/L keep AM's symmetric ±width passband and pick a side; ECSS-U/L give the SSB
  slider a DXer expects when zero-beating a carrier and taking one sideband (lo/hi edges, one-sided width, SSB's 12 kHz
  ceiling and its chain ladder). The PLL does the zero-beating, so there is no manual BFO to hold.
- **The AM sync line** (web: beside the frequency, in the airband channel line's style; app: the AM SYNC row in the
  audio sheet, standard font): `SYNC +3.2 Hz` (the carrier's offset from the dial — a DX tool in its own right),
  `SYNC …` while acquiring, then `AUTO BW L 5.0k · U 3.9k` when auto bandwidth has cut, `NOTCH 1004 Hz` for a
  heterodyne. Carried by a new additive `{"type":"amsync"}` message (once a second, on change, only in the AM family).
- **AM-ST's light** is the existing stereo rings (web `#mStereo`, app mode box), lit by the 25 Hz pilot via the
  existing `rds` message's `stereo` flag.
- **AM AUTO BW** is the same switch as FM's A-BW. ★ **Superseded by §11**: its rows in the web audio menu and the app
  audio sheet are gone; the switch is now the AUTO key above SYNC by the passband sliders, per listener, in every mode
  that has an automatic width. **Manual + auto:** the listener's width is always the ceiling; auto only
  ever narrows inside it (per sideband in SAM/ECSS), and a retune clears every verdict.

## 2. The design (vibedsp `SyncAm`)

One carrier tracker, six detectors. The channel is rotated by a PLL until the carrier sits at 0 Hz / 0°: y = I + jQ.

**Tracker.** A coarse FFT search (±1 kHz, a line ≥15 dB over the median) puts the oscillator on the carrier; a 20 Hz
natural-frequency loop pulls in for 0.5 s, then narrows to 5 Hz (2.5 Hz for AM stereo, so it cannot follow the 25 Hz
pilot or the bass of L−R). The loop runs once per 32 samples on a two-pole low-pass of y (120 Hz pulling, 30 Hz
tracking, 10 Hz stereo) — **it hears the carrier, never the sidebands**, which is the first reason SAM elsewhere
"sounds worse": a loop that hears modulation turns it into phase noise.

The things that decide whether SAM is better or worse, and what each one does here:

1. **Flywheel through carrier fades.** The phase error is weighted by (carrier ÷ its 0.5 s average)²: when selective
   fading takes the carrier down, the loop coasts on its frequency integrator instead of chasing noise.
2. **Lock quality** = the amplitude-weighted mean of cos 2φ over 0.3 s (faded moments barely count, so a fade does not
   read as lost lock). Under 0.3 for 2 s = lost → re-acquire.
3. **Safety net.** Lock quality drives a blend (0.15 s up, 0.3 s down) between the coherent output and the shipping
   envelope detector, both levelled the same way — poor lock eases to plain AM, never to garbage, never a squeal (the
   oscillator only rotates; it is never heard).
4. **Carrier-referenced level.** Audio is divided by the received level (rises in 0.3 s, falls over 2 s), and the
   pipeline's AGC behind it is held to 12 dB of lift (`Agc::setMaxGain(4)`; envelope AM/SSB/CW keep 256, unchanged),
   so the noise is not lifted into every pause.
5. **Overmodulation** (1+m < 0) is demodulated correctly by the coherent path; the envelope detector cannot.

**Detectors** (y after DC removal = the 30 Hz carrier estimate, interpolated across each 32-sample block):

- **SAM**: I. U = I − H{Q}, L = I + H{Q} (H = Hilbert). With no neighbour SAM is exactly I and the Hilbert is not even
  computed. With one, the band is split where the neighbour starts and each region combines the sidebands with
  maximum-ratio weights from their own measured noise: `out = aHi·U + (1−aHi)·L − 2(aLo−aHi)·H_low{Q}`, where H_low
  is the Hilbert band-limited to the split, (1 − cos ω_s m)/(π m) — **linear phase, the full Hilbert's own delay**.
- **SAM-U/L, ECSS-U/L**: U or L, then an 8th-order low-pass at auto bandwidth's edge for that side (above the
  listener's edge when auto has not cut).
- **AM stereo (C-QUAM compatible)**, from the published description (envelope = 1+L+R, tan φ = (L−R+pilot)/(1+L+R)):
  L+R = |y| − carrier; L−R = |y|·Q/I (the 1/cos φ correction; I floored at |y|/4, i.e. ±76°); the 25 Hz pilot is
  detected synchronously at the loop rate (two-pole 0.25 s average, its phase must stand still against our 25 Hz:
  a real pilot is crystal), declared after 0.3 s over 0.015 of the carrier (off under 0.008), and **subtracted
  exactly** (its reconstructed phasor), not notched. L = S + b·D, R = S − b·D, b ramping 0→1 over 0.3 s only while the
  pilot is present AND the lock is good; one linked AGC for both channels (per-channel AGC would pan the image).
- **ENV** (plain AM): the shipping `AmDemod`, sample for sample, when auto bandwidth is off; with it on, the same
  detector on the rotated signal after the RF cut.

**AM auto bandwidth.** A 512/1024-point FFT of y about 10 times a second, **on the uncut signal, always** — so a cut can
never confirm itself ([[never_limit_permanently]]). DSB AM's two sidebands are mirror images, so Re(Y(f)·Y(−f))
averages to the programme power S(f) while noise and a neighbour average to zero; each side's own noise+interference
is N±(f) = |Y(±f)|² − S(f). Per 250 Hz band, over a 4 s average:

- **interference arm** (ON): a side is dirty from the lowest band ≥ 1.5 kHz from which most (≥ 60 %) bands up to the
  edge have N_side ≥ 16 × N_other AND ≥ 4 × S. SAM weighs that region down (above); SAM-U/L/ECSS cut that side;
  envelope AM and AM stereo cut the RF symmetrically (`AdaptiveIf`, centred on the tracked carrier).
- **heterodyne notch** (ON): a steady line on ONE side only (≥ 16 dB over its neighbourhood and 10 dB over the other
  side), seen on two decisions running, gets a notch (Q = f/40).
- **noise arm** (OFF — measured harmful, §4): "narrow to where the programme stops being above the noise".
- **spurs are a wall** (b101, Stuart 12-03 — 630 kHz on the RX888: a ±4.85 kHz pair took the wide AUTO to 5–5.5 kHz,
  4.5 was right): a line a few bins wide (≥ 7 dB over its shoulders 200–600 Hz out, ≥ 8 dB down 3 bins away), at a FIXED
  frequency (a leaky count of decisions at its bin: ~7.5 s as a mirrored pair, ~20 s on one side), and NOT in the
  modulation (its mirror coherence |U·L|/√(|U|²|L|²) never ≥ 0.35 — a held programme tone's is, at least now and then,
  even on skywave) stops the scan 300 Hz short of it. Level is not asked: the 630 spurs swung −10…+16 dB over 10–30 s.
  Proven unchanged where there is no such line: test-auto-bw's AM cases, test-am-sync, and per-second widths on every
  AM capture (630, 648, 693, 1053, 1089, 6130 ×2, 6150 ×2 kHz; SAM and AM, from 5 and 7 kHz) identical but SAM on the 6130 kHz pm capture,
  whose 5 kHz-spaced neighbours' carriers (6125/6135) are such lines: 5.25 → 4.75 kHz there. `VIBE_AMAUTO_NOSPUR=1`
  turns it off for an A/B. ~/VibeSDR-test-audio/am-autobw-spikes-630 holds the capture and Stuart's recording.
- **an adjacent channel is a wall on its own side** (b101, Stuart 12-03 — 549 kHz SAM at night beside Panjab Radio on
  558, far stronger: AUTO sat at 5 kHz in its skirt, "I'd cut the upper to 4.5"): per side, on a ~30 s mean of that
  side's excess over its own mirror (the other side = the wanted station's reference), the lowest band b* ≥ 1.5 kHz from
  which ≥ 75 % of the bands out to 8.5 kHz stand ≥ 6 dB over the mirror and over the floor (60 % when a neighbour
  carrier sits on the 9 / 10 / 5 kHz raster on that side — supporting only) is the neighbour's skirt; that edge goes
  250 Hz under b* (the crossover is in the band below it). HELD: set after 1.5 s of agreement, moved only by a
  candidate ≥ 500 Hz away for 10 s, removed only after 20 s with no skirt at all (~40 s after a neighbour really goes —
  never in its pauses). SAM plays the edges apart (the cut at the wider, the region split weighing the narrower side
  out above its edge); envelope AM / AM stereo play one symmetric cut at the narrower; SAM-U/L, ECSS only their own
  side's wall. `VIBE_AMAUTO_NONBR=1` turns it off. Proven: per-second BOTH edges (tools/am-sync/am_autobw_edges) byte-
  identical on every capture without a neighbour skirt (630 spurs, 648, 693, 1053, 1089, 6130 ×2, 6150 ×2; SAM, AM,
  SAM-U; from 5 and 7 kHz). On the 549 capture (~/VibeSDR-test-audio/am-autobw-adjacent-549, 480 s): where AUTO went
  5.25 / 5.25 into the skirt (107–153 s) it now plays lower 5.25 / upper 4.5, steady; the drops to 2.5–3.75 kHz either
  side of that are the wanted station's OWN weak 1.6–3.1 kHz programme (the scan's 750 Hz mean under its bar), the
  night behaviour left as it is (am_autobw_behaviour), not the neighbour.
- **time rules**: 2.5 s of evidence before any cut; narrowing needs 4 decisions (2 s) and goes to the widest of them;
  widening needs 2 (1 s); a lost lock widens at once; a retune clears everything.

**CPU / SIMD.** NEON (both ARMs, `-marm` armv7 included) / SSE2 (x86-64 and the 32-bit i386 build) / scalar:
the rotator (`rotateBlockIlv`), magnitudes, the block sums and ramps, the sideband split and the blend, the C-QUAM
decode, both Hilbert kernels (four outputs per tap, contiguous loads), the measurement FFT (pffft). Not vectorised:
the loop (once per 32 samples — nothing to gain), the 8th-order sideband low-passes and notches (recursive biquads;
only SAM-U/L/ECSS and a heterodyne use them), the pilot loop (scalar, per sample). The AM family's channel runs at
2× its band top instead of 3× (envelope AM keeps 3×), because the Hilbert's length is set by its lowest audio
frequency and its cost goes as the channel rate squared.

## 3. Synthetic tests — `vibeserver/test-am-sync.cpp` (against truth)

Programme = 18 tones on exact FFT bins, so SINAD (tone power ÷ everything else in 150–4500 Hz) is a pure
distortion+noise figure, blind to filter phase and level. All pass (39/39) — numbers from the final run:

| test | result |
|---|---|
| **Acquire** a carrier 0 / 7 / 42 / −310 / +880 Hz off | locked at 0.72 s in every case; offset read to ±0.01 Hz |
| **Selective fading**, two-path ρ 0.90, τ 0.3 ms, CNR 40 (carrier notch every 4 s) | worst second: AM −0.5 dB → **SAM +7.9** (raw), −0.6 → **+9.9** (through the AGC); median 23.5 → **28.1** |
| … ρ 0.97 (−30 dB carrier notches) | worst AM −6.5 → **SAM +2.1** (raw) / **+4.9** (AGC); median 23.5 → **28.3** |
| … ρ 0.90, τ 1.0 ms, CNR 30 | worst AM −2.4 → **SAM +6.0** / **+7.6**; median 15.4 → **16.7** |
| **Clean**, no fading, CNR 45 / 25 / 15 | AM 32.8 / 12.8 / 2.7 — SAM 32.8 / 12.8 / 2.9 (never worse) |
| **Sideband rejection** SAM-U/L, ECSS-U/L (wanted vs other side) | 48–53 dB at 300–400 Hz, 88–89 dB at 1.2–1.5 kHz, 106 dB at 2.5–3.2 kHz |
| **AM stereo**: pilot, separation | pilot found at 1.33 s; separation **L 63.7 / R 62.6 dB** (target ≥ 25) |
| … the pilot in the audio | removed: 44.8 dB under the programme |
| … mono compatibility | an envelope (ordinary AM) receiver hears L and R equally (41.6 / 41.6 dB) |
| … no pilot | never stereo; L = R exactly |
| … 25 dB CNR + 60 % flat fading | stereo held 100 % of the time, separation 40.8 dB |
| **Auto BW**, neighbour +5 kHz at −6 dB (SW spacing) | AM −1.4 → **+10.9** dB; SAM −0.2 → **+15.2** (U side weighted to 0.08 above 2.15 kHz, top end kept) |
| … neighbour −9 kHz at +6 dB, width 16 kHz | AM −7.1 → **+10.8**; SAM 7.2 → **15.3** |
| … no neighbour, CNR 20 / CNR 45 | unchanged: 4.0 → 4.0, 28.8 → 28.8 (no cut taken) |
| **Retune** after a cut | the upper edge 1900 Hz → back to the listener's 5000 at once |
| **Station vanishes** (carrier gone, noise left) | no burst: peak 0.50 vs programme 0.43; the blend eases to envelope (0.00) |

## 4. Real signals — tonight's UberSDR captures

Stuart's UberSDR (RX888), iq192 (192 kHz I/Q), recorded 2026-10-31: 49 m (6.050 MHz) and 41 m (7.350 MHz) together
at 01:49 UTC, 150 s; MW (1.000 MHz, 904–1096 kHz, European skywave at night) and 31 m together at 02:15 UTC, 300 s.
Kept in `~/VibeSDR-test-audio/amsync/` (broadcast audio — **not in git**).

**The score.** No clean original exists on air, so each station is judged against **the same programme off another
transmitter recorded at the same moment** (found by audio cross-correlation, `tools/am-sync/pairs.cpp`): an
independent path with its own fading and noise. Magnitude-squared coherence between the two audios over 300–3500 Hz,
γ²/(1−γ²) in dB, per 2 s window, is a S/N figure that needs no original and is blind to level, AGC setpoint and filter
phase; the SAME reference scores every mode of a station, and the modes are compared **paired, window by window**
against envelope AM (mean ± standard error, and the share of windows won). `tools/am-sync/am_replay.cpp`.

| station (kHz) | reference | SAM | AM + AUTO BW | SAM + AUTO BW | SAM-U | SAM-L |
|---|---|---|---|---|---|---|
| 963 | 972 (143 × 2 s, 0 fade) | +0.17 ± 0.01 | +0.00 ± 0.00 | +0.17 ± 0.01 | −0.78 ± 0.04 | −1.12 ± 0.04 |
| 972 | 963 (143 × 2 s, 0 fade) | +0.83 ± 0.02 | +0.08 ± 0.01 | +0.70 ± 0.02 | −0.53 ± 0.03 | −0.65 ± 0.03 |
| 990 | 1080 (143 × 2 s, 0 fade) | +0.10 ± 0.02 | −0.00 ± 0.00 | +0.10 ± 0.02 | −0.60 ± 0.05 | −0.55 ± 0.05 |
| 1080 | 990 (143 × 2 s, 0 fade) | +0.78 ± 0.10 | +0.69 ± 0.12 | +0.81 ± 0.11 | −0.28 ± 0.11 | −0.33 ± 0.12 |
| 1044 | 1080 (143 × 2 s, 0 fade) | +0.21 ± 0.03 | +0.03 ± 0.05 | +0.11 ± 0.03 | −0.53 ± 0.05 | −0.98 ± 0.06 |
| 1071 | 1053 (143 × 2 s, 20 fade) | +0.24 ± 0.04 (**fades +1.12**) | 0.00 | +0.24 ± 0.04 (fades +1.12) | −1.07 ± 0.13 | −0.95 ± 0.13 |
| 1053 | 1071 (143 × 2 s, 0 fade) | +0.04 ± 0.01 | +0.00 ± 0.00 | +0.03 ± 0.02 | −0.19 ± 0.02 | −0.23 ± 0.02 |
| 7350 | 7335 (68 × 2 s, 0 fade) | +0.30 ± 0.05 | −0.07 ± 0.03 | +0.21 ± 0.06 | +0.02 ± 0.11 | +0.38 ± 0.10 |
| 6060 | 7355 (68 × 2 s, 3 fade) | +0.24 ± 0.08 | 0.00 | +0.24 ± 0.08 | +0.07 ± 0.13 | +0.21 ± 0.11 |
| 7355 (5 kHz neighbour) | 6060 (68 × 2 s, 6 fade) | **+1.98 ± 0.37** (fades +7.70) | +1.40 ± 0.37 | **+3.05 ± 0.49** (fades +9.50) | **+3.68 ± 0.56** | +1.13 ± 0.32 |
| 7335 | 7350 (68 × 2 s, 6 fade) | **+1.39 ± 0.11** (fades +2.50) | 0.00 | +1.39 ± 0.11 | +0.62 ± 0.15 | +1.26 ± 0.19 |
| 6000 | 7280 (68 × 2 s, 6 fade) | −0.11 ± 0.07 (fades −0.49) | −0.01 ± 0.01 | −0.11 ± 0.07 | −0.18 ± 0.10 | −0.09 ± 0.08 |

dB of coherence-S/N against envelope AM on the same station, paired per window: mean ± standard error ("fades" = the
same over the windows where the station's carrier was ≥ 6 dB under its median). Final code (commit 5e8671cdb).

**Read plainly:**
- **SAM vs AM: better on 11 of 12 stations, never significantly worse.** +0.04 … +1.98 dB, most by many standard
  errors (972: +0.83 ± 0.02; 7335: +1.39 ± 0.11, won 67 of 68 windows). **In the carrier fades the gain grows**:
  7355 +7.7 dB, 7335 +2.5, 1071 kHz MW skywave +1.1 — the case SAM exists for. Tonight's captures had few deep fades
  (0–20 windows per station), so the synthetic two-path test (§3) is where the fade benefit is shown in full.
- **Where SAM does NOT win: 6000 kHz**, −0.11 ± 0.07 (1.6 SE — not significant) and −0.49 in its 6 fade windows. It
  locked solidly (offset +5.5 Hz) with no neighbour; I could not find a cause in the time available and say so
  plainly. **1044 kHz shows a real limitation:** its carrier readout jumped between ~0 and ~+3 Hz and lock quality sat
  at 0.3–0.9 — two co-channel transmitters a few hertz apart (a synchronous network). A PLL cannot lock to two
  carriers; the safety net eased it toward envelope AM for long stretches, and SAM still came out +0.21.
- **SAM-U / SAM-L** are the manual tools: +3.7 dB on 7355 (the side away from the neighbour; +10.8 in its fades), but
  −0.2 to −1.1 dB on clean stations, because one sideband carries half the signal of two. Offer, never default.
- **AM AUTO BW** (envelope AM): never worse than −0.07 dB, +1.40 on 7355, +0.69 on 1080. **SAM + AUTO BW**: +3.05 on
  7355 (+1.1 over plain SAM), +0.81 on 1080, and within 0.13 dB of plain SAM everywhere else.
- **Default ON**, like FM's: measured not to hurt anywhere tonight once the dead ends below were fixed.

**Dead ends, kept on the record** (each one is a commit):
1. *SAM 0.4–0.7 dB worse than AM on clean stations* — the tool reused one cross-correlation lag (the first mode's) for
   every mode, and SAM carries the Hilbert's ~10 ms. Per-mode lag fixed it.
2. *The noise arm* — "narrow to where the programme is no longer above the noise" — cut a healthy 6060 kHz to 2 kHz
   (−1.8 dB) and 7350 (−1.3 dB): on skywave the two sidebands lose their mirror coherence (selective fading makes H(f)
   and H(−f) differ), so the estimator under-reads the programme. **Off by default.**
3. *The interference arm's first version* took the first dirty band and chattered 1.5 ↔ 4.4 kHz on 7350 under 7355
   (−0.9 dB). Now 16× / 4× S / contiguous-to-the-edge / 2 s to narrow.
4. *SAM's hard cut* of the dirty side threw away the second copy of the programme (−1.9 dB on 972 kHz) → two-region
   maximum-ratio weighting.
5. *…whose region split was an 8th-order IIR* — its phase mixed the sidebands with complex weights (−0.9 dB on 1044,
   −1.2 on 1080). The band-limited Hilbert (linear phase, same delay) fixed it.

## 5. CPU per listener

The whole listener chain (channel filter, demodulator, AGC, resampler) through the real `RxPipeline`, on a 48 kHz
listener channel (`tools/am-sync/bench.cpp`; synthetic AM with a 5 kHz neighbour). **Pi 2** = the server's armhf build
(`-O3 -marm -march=armv7-a -mfpu=neon-vfpv4`) cross-compiled in `vibeserver-cross:bookworm-armhf`, run under
`qemu-arm` with the instruction-counting plugin (`tools/ft8-bench/qemu/insncount.c`), signal generation subtracted;
instructions → % of one 900 MHz Cortex-A7 at 0.6–0.8 instructions per cycle — **an estimate, not a measurement on a
Pi** (the same convention as DIGITAL-SPOTS.md).

| mode | Mac M5 (SIMD) | Pi 2 SIMD, M instr/s | Pi 2 SIMD, % core | Pi 2 SCALAR, M instr/s | scalar ÷ SIMD |
|---|---|---|---|---|---|
| AM (shipping) | 0.124 % | 56.2 | 7.8–10.4 | 146.6 | 2.6× |
| AM + AUTO BW | 0.140 % | 62.8 | 8.7–11.6 | 157.8 | 2.5× |
| **SAM** | 0.068 % | 39.1 | 5.4–7.2 | 89.7 | 2.3× |
| SAM + AUTO BW | 0.070 % | 39.7 | 5.5–7.4 | 90.4 | 2.3× |
| SAM-U | 0.131 % | 55.6 | 7.7–10.3 | 150.0 | 2.7× |
| SAM-L + AUTO BW | 0.134 % | 56.2 | 7.8–10.4 | 150.7 | 2.7× |
| ECSS-U | 0.057 % | 31.6 | 4.4–5.9 | 61.0 | 1.9× |
| ECSS-L + AUTO BW | 0.061 % | 32.4 | 4.5–6.0 | 61.7 | 1.9× |
| AM stereo | 0.085 % | 55.6 | 7.7–10.3 | 108.8 | 2.0× |
| AM stereo + AUTO BW | 0.086 % | 56.2 | 7.8–10.4 | 109.5 | 1.9× |
| USB (reference) | 0.116 % | 69.1 | 9.6–12.8 | 153.0 | 2.2× |

- **Every new mode costs a Pi 2 listener no more than plain AM does** (SAM and ECSS less, because their channel runs at
  2× the band top). AM AUTO BW adds ~6 M instr/s (≈ 1 % of a Pi 2 core) to envelope AM — the carrier tracker and the
  measurement FFT it needs — and ~1 M/s to the synchronous modes, which already track the carrier.
- **SIMD paid**: 1.9–2.7× fewer instructions than the scalar build on the Pi 2's own flags. **Where it did not pay**
  (so it was not done): the loop update (once per 32 samples), the measurement's bin arithmetic (10 frames a second
  × 512 bins), the recursive sideband low-passes and notches, and the AM-stereo pilot loop — together a small part of
  each mode, and none of it is vectorisable along time without changing the answer.
- **The first version was 10 % of a Pi 2 core for SAM-U** at a 48 kHz channel (+68 M instr/s over AM): the Hilbert's
  length is set by its lowest audio frequency (~150 Hz), so its cost goes as the channel rate squared. The family's
  channel now runs at 2× its band top; the audio is resampled to 48 kHz afterwards as always.
- **Scalar vs SIMD output**: the scalar fallback is the reference. The vector kernels give the same answers to float
  rounding (not bit-identical: the four-lane rotator recurrence and the C-QUAM decode's Newton-refined reciprocals
  round differently), and the `-DVIBE_FORCE_SCALAR` build passes the same 39/39 test-am-sync checks at the same
  thresholds. Mac, SIMD vs scalar, SyncAm alone at 36 kHz: SAM-U 0.138 % vs 0.274 % of a core.
- **One-pipeline radio** (2.4 MS/s RTL, Mac): AM 0.347 %, SAM 0.298 %, SAM-U 0.347 %, ECSS 0.280 %, AM stereo
  0.305 %, AM + AUTO BW 0.369 % of one core — the capture-rate channel filter dominates and the AM family adds nothing
  measurable on top of it.

## 6. Clients

- **VibeServer web client**: done (keys from `modes`, labels, a11y names, the AM sync line, AM AUTO BW row, tutorial
  card; page header rebuilt). Checked: the TypeScript of every changed file (a `tsc` subset), the bundle builds.
- **React Native app**: done in code (mode keys with VoiceOver names, AM AUTO BW row + live line, AM-ST rings, tour
  card, V12 release note). Type-checked as a subset; the full app `tsc` needs > 1 GB of RAM, over tonight's limit.
  **Not looked at on a device or simulator** — the faceplate/width/transparency visual check is owed (§8).
- **Android local hardware**: the same native DSP; the keys appear from its own server's `modes` list.
- **iOS**: the prebuilt DSP library is rebuilt and committed (`build_ios.sh`: link check clean, FAAD2-free).
- **Watches**: **deliberately not offered.** Both watch apps' Demod lists are fixed per backend and nothing on the
  phone↔watch link (or in the standalone watch's VibeServer client) says which demodulators THIS server has — adding
  them would put keys on watches facing older servers. They now NAME the mode properly (SAM-U, AM-ST …) when the dial is
  put there by the phone or another listener. To offer them: forward `modes` from vibeserver.json over the link.

## 7. AM stereo on air — where to test (research, not guesswork)

- **Europe: no confirmed C-QUAM station tonight.** Undated references name a handful in France, Italy and Greece, and a
  2011 forum post names Broadcast Italia on 1485 kHz (Rome); none is confirmed current. Europe's AM is closing down.
- **North America:** a Radio World engineer's column counts ~100 US stations still in C-QUAM; the FCC keeps no list.
  A July 2025 report has KBMR showing a 25 Hz pilot on the Valley City, ND KiwiSDR. Japan adopted C-QUAM in 1992 and
  most have reverted to mono; JOUF was recorded in full C-QUAM in 2021.
- **How:** a North American KiwiSDR at night (Kiwi has its own C-QUAM decoder, "QAM", useful as a cross-check), its IQ
  recorded and replayed through `am_replay` in `amst`. Not done tonight; the stereo decoder is proven only on our own
  synthetic C-QUAM modulator (§3).

## 8. Owed / untested

- The visual check of the new chrome on default / silver / black faceplates, transparency on/off, phone and iPad widths
  (app mode grid with six more keys; the audio sheet row; the web pill line). Code follows the existing rows' patterns.
- A real C-QUAM station (§7).
- ~~VFO B does not follow the AUTO BW switch~~ — it does now (§11).
- The app's full type-check and run-tests suite (not run tonight: CPU and memory limits). Run tonight instead: the
  vibedsp pipeline / demod / passband / NaN-recovery tests, test-am-sync (SIMD and scalar), test_am_sync.ts, and the
  four faceplate suites that compose mode legends (segfield, dotfield, meters, landscape) — all pass.
- An Android (gradle/NDK) compile was not run; the same sources compiled for macOS arm64, iOS arm64 and armhf (gcc).
- The shim compiles (worktree server build); the new `amsync` message and the server-side mode list were not exercised
  against a running server — no live server was touched tonight.

## 9. Questions for Stuart

1. ECSS-U/L and SAM-U/L share a detector; ECSS differs by its SSB-style one-sided passband. Is that the ECSS you want,
   or should ECSS also keep the carrier audible (a true "exalted carrier" with a faint beat at zero offset)?
2. ~~AM AUTO BW rides the FM A-BW switch~~ — answered by Stuart's AUTO key (§11): one switch, by the sliders.
3. The noise arm (narrow to the station's own programme width when that buys S/N) is built but OFF — it misreads
   skywave. Keep it as an experiment, or remove it?
4. Default the six keys on for owners, or let owners opt in on the setup page?
5. The sync line shows `SYNC +3.2 Hz` — the carrier offset to 0.1 Hz. Wanted in the main pill on the app too (as on
   the web), or is the audio sheet enough?

## 10. Server sessions tonight

| time (UTC) | server | what | restored |
|---|---|---|---|
| 01:48–01:51 | Stuart's UberSDR 192.168.86.11:8080 | iq192 recordings, 6.050 + 7.350 MHz, 150 s (own channels) | n/a — read-only, own session |
| 02:15–02:20 | Stuart's UberSDR | iq192 recordings, 1.000 + 9.600 MHz, 300 s | n/a |

No VibeServer (Pi 500, Lenovo, Pi 2) was connected to, tuned or touched.

Sources (§7): [AM stereo — Wikipedia](https://en.wikipedia.org/wiki/AM_stereo) ·
[C-QUAM — Wikipedia](https://en.wikipedia.org/wiki/C-QUAM) · [AM Stereo – Current Status](https://www.liquisearch.com/am_stereo/current_status) ·
[radiodiscussions.com (KBMR, 2025)](https://radiodiscussions.com/goto/post?id=6891810) ·
[HFUnderground wiki: C-QUAM](https://hfunderground.com/wiki/index.php/C-QUAM) ·
[Radio World](https://www.radioworld.com/?p=105432) · [JOUF-AM 2021](https://shortwavearchive.com/archive/tag/JOUF)

---

## 11. AUTO above SYNC — automatic bandwidth in every mode that can use it (2026-10-31, afternoon)

Stuart: *"as for bandwidth simply add an auto button above the sync button between the upper and lower sideband sliders
in the app and make auto work for any mode we can, and when in a mode that we cant use auto bandwidth on simply revert
to the layout we have now with just the sync button."*

### 11.1 What a listener gets

| mode | what AUTO does | where it lives |
|---|---|---|
| WFM | narrows a weak station toward its own occupied width (the shipping TEF-style A-BW) | shim, `g_autoBwOn` → rxBwHz |
| AM, SAM, SAM-U/L, ECSS-U/L, AM-ST | narrows the side a neighbour splatters into (§2–§4) | vibedsp `SyncAm` |
| **USB, LSB** | **fits the passband to the voice actually being sent** — new | vibedsp `AutoPassband` (`autobw.cpp`) |
| **CWU, CWL** | **±150 Hz round the keyed tone nearest the beat note** — new | vibedsp `AutoPassband` |
| NFM | **not offered** — §11.4 | — |
| DRM, DAB, ADS-B, ISM, NDB, AIS, decoders | no passband to fit (the row is hidden or the width is the decoder's) | — |

- **The key** (app `ModeSelector`, web bandwidth row): AUTO stacked ABOVE SYNC in the middle column, in both of the
  app's styles (PopupKey on silver/black, the bordered key on the default). It is drawn only when the server lists the
  current mode in hwinfo **`autoBwModes`**; otherwise the column is SYNC alone — the row exactly as it was. Nothing in
  either client knows which modes have AUTO ([[feedback_app_no_hardcoded_settings]]); `src/services/bwAuto.ts` holds
  the shared rules, pinned by `scripts/test_bw_auto.ts`.
- **While AUTO is on and cutting, the sliders show the width AUTO chose** — from `{"type":"bwauto","on","cut","lo","hi"}`,
  in the sliders' own coordinates (Hz from the dial; `null` = that edge is the listener's own). Display only: a client
  never sends those edges back as a bandwidth.
- **★ Behaviour chosen for a slider move: AUTO switches OFF for the session — a manual override, and your width wins.**
  The client sends `autobw off` first (once per drag), then the edge, starting from what the sliders showed. Reasons:
  it is what a TEF668x radio does when a bandwidth is picked by hand, and the other choice (AUTO stays on with the drag
  as its new ceiling) leaves a listener dragging a slider whose effect they cannot see. Turning AUTO back on is one tap.
- **★★★ b101 (Stuart 12-04) — except SSB's voice top.** In USB/LSB with the edges unlinked, a drag of the OUTER edge (USB's
  high slider, LSB's low) keeps AUTO ON and makes the dragged width its ceiling — the bandwidth message reaches
  `AutoPassband::setUserHi`, which restarts its verdicts under the new top (3 s of evidence). The old working sequence
  was drag then press AUTO; this is that in one step. No `autobw` message is sent, the key, its 4-s press guard and the
  remembered `autoBwPass` are untouched, and the clients drop AUTO's old cut from the drawing at once
  (`bwAuto.ts` `dragKeepsAuto` / `ceilingMoved`; web `dragEdge`, app `ModeSelector.dragBw` + `onCeiling`). The inner
  edge, CW, the AM family, WFM: unchanged (manual override). Stuart: SSB AUTO's own decisions do not change (the fade
  hold measured 12-04 stays off — `setFadeHold`, bench only).
- **★★★ b101 (Stuart 12-04) — SSB AUTO may open past the listener's top, anywhere but the amateur bands.** (First
  broadcast bands only; revised ~12:00: maritime and aero have no contest-weekend wall of SSB — the 6.2–6.4 MHz pirates
  sit in the maritime band, and VOLMET opening to 3.5–3.8 kHz is accepted.) The server decides per dial
  (`vibebands::ssbAutoMayOpen`: not inside an "amateur" band of `vibe_bands.h`'s table for this region — so R2's 3.9–4.0
  and 7.2–7.3 MHz stay capped — nor 2200 m / 630 m, which that table does not name) and tells the pipeline
  (`RxPipeline::setAutoPassbandOpen(AutoPassband::kOpenHz = 4500)`; on retune, on a listener's retune, and on the meta
  cadence for a replaced pipeline). While AUTO is on in USB/LSB there and the listener is narrower, the SSB chain
  demodulates to 4.5 kHz and `AutoPassband::setBase` keeps the listener's top: it starts there, falls back there with
  nothing to fit to, and goes above it only when the correlation rule keeps the bands above — confirmed on four decisions
  (2 s) and with the first 0.5 s after a (re)start kept out of the statistics (noise alone opened to 4.5 kHz for 12 s
  without either: the start-up rise from silence correlates every band). Amateur bands, CW, the AM family, AUTO off:
  bit-identical (test-auto-bw-open; the replays in the commits). The readouts are unchanged: the edge labels show the
  width AUTO chose. ★ Never while a decoder reads the listener (its IQ tap or its audio): the wider chain runs at another
  channel rate (NAVTEX 518: 12 → 16 kS/s) and the tap would differ (2450 → 2429 characters) — data modes keep today's
  chain bit for bit (`ssbChainBw_`).
  The server never infers it from a bandwidth frame, because a mode change carries edges too and is not a drag.
- **The AM AUTO BW rows are gone** (web audio menu, app audio sheet — both unreleased); the app keeps the AM SYNC
  readout line. FM's A-BW button stays where FM-DX listeners know it, in step with AUTO (the same switch).

### 11.2 One switch, per listener; the shared dial

- `{"type":"autobw","on":bool}` — the existing message, so FM's A-BW, AUTO and an older client all drive the same thing.
- **★★ OFF BY DEFAULT on every passband mode (Stuart, 2026-10-31: "a new untested option and I didn't even realise we
  could get it working on SSB").** AM, the AM family, SSB and CW start with AUTO off — `vibedsp::RxPipeline`'s
  `amAutoBw_`, `ClientDsp::autoBwOn`, VFO B's `WatchChannel::autoBw_` and the shared pipeline's own `g_autoBwPassOn` all
  default false. The AUTO key is still drawn wherever the server lists the mode (`autoBwModes`), so a listener can switch it
  on. FM's TEF-style A-BW keeps its own flag (`g_autoBwOn`) and its default (on): on the shared pipeline the one
  `autobw` message sets whichever of the two the dial's current mode uses, and the state report carries that one. The
  app states its remembered A-BW only when a connection starts in WFM.
- **Per-listener DSP** (a locked range with several VFOs): it is THIS listener's (`ClientDsp::autoBwOn`, OFF for a new
  listener — a joiner inherits nobody's choice), applied to their pipeline and re-applied when it is rebuilt. Nobody
  else's audio moves.
- **One pipeline** (a single listener, or a shared dial): it is the dial's, exactly as the passband is — in the
  ask-before-tuning gated list, broadcast to the room in hwinfo, adopted by a joiner, and never sent by a client except
  on a person's tap or drag ([[shared_dial_contract]]: the server states its full state, the client has no vote).
- **The owner's A-BW switch does not exist** — the brief assumed one. `autobw` has always been a listener control
  (server-wide on a single pipeline), default OFF at start outside WFM (above). So there is no owner "offer AUTO" setting; the server offers
  AUTO by mode. If Stuart wants an owner switch (offer it at all / its default for new listeners), it is a small
  addition: a config key read where `autoBwModes` is built and where `ClientDsp::autoBwOn` is initialised (§11.8 Q1).
- **VFO B follows its listener's AUTO** (`vibe_watch.h WatchChannel::setAutoBw`, set when B is created and whenever the
  listener switches AUTO) — the AM family, SSB and CW autos in B's own pipeline. B has no WFM.
- Fixed on the way: on a shared dial the AM sync line reached only the first listener (one shared "last sent" stamp,
  the bug the `sendFmMetaAll` note already describes); it is now built once and sent to everybody.

### 11.3 The design (vibedsp `AutoPassband`)

USB/LSB/CW are demodulated to audio that is a linear image of the RF passband (0 Hz = the dial's zero beat; CW's tone
at the middle of its 1200 Hz filter). So the cut is made on that audio, **before the AGC** (so the AGC no longer levels
on what was cut), with a linear-phase FIR (`RealFir`: the NEON / SSE2 / scalar kernel the Weaver pair uses, retuned in
place). **Measured on the uncut audio, always** — a cut can never confirm itself. While AUTO is on and not cutting the
FIR is a pure delay (11 ms at a 12 kHz channel), so the audio does not jump in time as cuts come and go.

- **SSB — envelope correlation.** Per 100 Hz band, the correlation over ~5 s of that band's log power with the log
  power of the voice's core (500–1500 Hz). A band carrying THIS talker rises and falls with the core syllable by
  syllable; a band of noise, another talker splattering in, or a steady heterodyne does not. Trimmed from each edge to
  the outermost band that correlates (≥ 0.15, it and its inner neighbour both — a three-band average leaked the voice
  outward), with a 75 Hz margin; the top never under 2 kHz, the bottom never over 300 Hz; nothing cut when there is no
  voice (the core's log power barely moves).
- **CW — the tone nearest the beat note.** An 11.7 Hz-resolution spectrum averaged over 1.5 s; the significant peak
  (≥ 6 dB over the median bin) NEAREST the beat note, confirmed on two decisions, gets ±150 Hz — narrower when another
  signal is closer (never under ±60). A cut tone is HELD while it is there (±40 Hz); gone for 3 s → full width, and only
  then is a new tone taken.
- **Time rules** (as the AM auto): 3 s of evidence first (CW 2 s); narrowing needs four decisions running (2 s) and
  takes the widest; widening is at once; a retune clears every verdict (`RxPipeline` `tuneReq_`, as `SyncAm::retune`).
- **Default ON**, like FM's and AM's — measured never worse on the test set below.

### 11.4 Measured — the score, synthetic, and off air

**The score** (`vibeserver/autobw_score.h`). AM-SYNC §4 used per-frequency coherence, but for USB/LSB/CW a filter after
the detector is linear: it scales programme and noise at each frequency alike, so a per-frequency S/N cannot move — that
score is blind by construction to what a passband does. What a passband changes is the broadband picture: per 2 s
window, C(f) = the output coherent with the reference (the wanted signal), N(f) = the rest; each run normalised on the
core band; **score = Σ C ÷ Σ (N + any wanted signal the fixed passband kept and AUTO did not)** — cutting a band that
held only noise raises it, cutting the voice lowers it. Paired per window against the fixed passband on the same signal.

**Synthetic, through the real pipeline** (`vibeserver/test-auto-bw.cpp`, 20/20 SIMD and `VIBE_FORCE_SCALAR`):
a pseudo-voice (wandering 95–190 Hz pitch, harmonics under moving formants, ~4 Hz syllables with pauses), a Morse keyed
tone (20 WPM), in white noise; the known programme is the truth. dB over the fixed passband, mean ± SE (windows won):

| case | AUTO gain | voice kept (worst window) | AUTO's passband |
|---|---|---|---|
| USB, TX 300–2700, RX 2.7 k, S/N 6 / 15 / 25 dB | +0.13 ± 0.02 / +0.07 ± 0.01 / +0.01 ± 0.01 | ≥ 99.8 % | 125–2675/2700 |
| USB, TX 300–2400 (narrow transmitter), RX 2.7 k, S/N 10 | +0.18 ± 0.03 | 99.9 % | 125–2475 |
| USB, TX 300–2700, **RX opened to 4.0 k**, S/N 10 / S/N 0 | **+0.89 ± 0.12** / **+1.03 ± 0.20** | 99.4 % / 90.7 % | 125–2775 / 300–2775 |
| USB, WIDE TX 100–3500, RX 4.0 k (must keep it all) | +0.10 ± 0.01 | 100 % | 0–3675 |
| LSB, RX opened to 4.0 k, S/N 10 | +0.79 ± 0.13 | 99.5 % | 125–2775 |
| USB + a 2nd talker 2.2 kHz up, equal / **+6 dB** | +0.50 ± 0.21 / **+3.81 ± 1.01** | 99.6 % / 96.4 % | cut some of the time |
| USB TX 300–2400 + heterodyne at 2.6 kHz (−10 dB) | **+2.24 ± 0.37** | 99.5 % | 0–2575 |
| noise only | — | — | not cut |
| CW on the beat note, S/N −6 / +6 / +20 dB (in 1.2 kHz) | **+5.63 ± 0.07** / +5.63 ± 0.07 / +2.94 ± 0.05 | ≥ 97.1 % | 450–750 |
| CW 100 Hz off the beat note, S/N 0 | +5.67 ± 0.07 | 99.2 % | 549–849 (centred on 700) |
| CW + a neighbour 250 Hz up, +6 dB louder | **+16.07 ± 0.21** | 94.8 % | 451–751 |
| CW + a neighbour 150 Hz down, equal | **+14.12 ± 0.16** | 98.2 % | 525–675 |
| CW noise only | — | — | not cut |

**Off air** (`tools/auto-bw/ab_replay.cpp`; recordings in `~/VibeSDR-test-audio/autobw/` and `cw/`, not in git):
- **SSB: Shannon VOLMET on 3413 and 5505 kHz, recorded together** (UberSDR iq48, 240 s, 12:17 UTC): the same programme
  on two paths, one the reference for the other. ★ Their SSB audio drifts in phase (a fraction of a hertz apart), so a
  Welch cross-spectrum averages to nothing (waveform correlation 0.09; envelopes 0.54) — the reference is used by
  POWER: per 100 Hz band, the output's power regressed on the reference's, segment by segment (`abscore::cnPower`).

  | judged (reference) | RX 2.7 k | RX opened to 4.0 k |
  |---|---|---|
  | 3413 kHz, weak (5505) | +0.06 ± 0.05 (won 27/57) | **+1.03 ± 0.11** (won 46/57) |
  | 5505 kHz, strong (3413) | +0.00 ± 0.00 (no cut) | +0.05 ± 0.01 (won 56/57) |

  Never significantly worse. On the weak station AUTO sometimes pulled the top to 2.0–2.2 kHz; the estimated voice kept
  was median 92–96 % (worst windows 74–79 % — the per-band power regression is itself noisy on a −4 dB signal), and the
  score, which charges every lost band, still came out level or ahead.
- **CW: four night/evening recordings** (40 m 7.020 MHz iq192, 20 m 14.035 iq192, 80 m 3.550 iq48), eight signals. No
  second path exists for CW, so the score is the tone (±40 Hz round the tone AUTO centred on) against the rest of
  0–1400 Hz, fixed vs AUTO: **+5.1 to +13.9 dB** (40 m: +13.9 ± 1.0, +9.9 ± 0.6, +11.5 ± 0.5; 20 m: +5.1 ± 0.5,
  +11.4 ± 0.1; 80 m: +7.2 ± 0.4, +8.6 ± 0.5, +6.7 ± 0.8), every signal winning 98–100 % of its windows (final code). ★ This proxy measures round the tone AUTO picked, so it cannot see a WRONG pick; the
  pick itself is what the synthetic neighbour cases pin (nearest the beat note, held through pauses).

**Read plainly:**
- **CW is the big win** — the 1200 Hz CW passband narrowed round the signal: ~+5.6 dB against noise, +14–16 dB
  against a neighbour 150–250 Hz away, +5 to +14 dB on real bands.
- **SSB at the default 2.7 kHz on a standard transmitter: essentially neutral** (+0.0 to +0.2 dB) — the default
  passband already fits a standard voice; AUTO trims the empty 0–125 Hz and little else. **It earns its place when the
  passband does not fit**: a listener who opened it wide (+0.8 to +1.0 dB, synthetic and off air), a narrow transmitter
  (+0.2), and a louder neighbour or a whistle above the voice (+2.2 to +3.8 dB).
- **Dead ends kept on the record** (found while building, before the first commit, so they are recorded here and in
  the commit messages rather than as separate commits; the NFM probe is its own commit): CW "strongest tone in reach" locked onto a louder neighbour
  (−17.5 dB) → nearest the beat note; CW re-centred on a neighbour in the wanted signal's pauses (40 m) → hold the tone;
  SSB three-band smoothing leaked the voice outward (kept 200–300 Hz for a 300 Hz transmitter, kept a louder second
  talker's band) → two-in-a-row; SSB fitted a passband to pure noise → "no voice, no cut"; the off-air coherence score
  read nothing because two SSB paths drift in phase → the power regression.

**NFM — not offered, and why.** `tools/auto-bw/nfm_probe.cpp` asked first whether ANY fixed narrower IF helps (if none
does, no automatic one can): pseudo-voice FM through the real pipeline, coherence score vs truth (FM's detector is not
linear, so here it is the right score), 12.5 / 11 / 9 / 7 kHz:

| signal | 12.5 k | 11 k | 9 k | 7 k |
|---|---|---|---|---|
| ±2.5 kHz, CNR 20 dB | 4.76 | 4.75 | 4.69 | 4.30 |
| ±2.5 kHz, CNR 10 dB | −0.73 | −0.72 | −0.72 | −0.85 |
| ±2.5 kHz, CNR 6 dB | −4.29 | −3.60 | −2.90 | −2.72 |
| ±2.5 kHz, CNR 3 dB | −10.67 | −9.24 | −7.29 | −5.45 |
| ±2.5 kHz, CNR 15, a neighbour one channel up, +20 dB | 2.65 | 2.65 | 2.59 | 2.24 |
| ±5 kHz, CNR 10 dB | 2.62 | 2.56 | 2.28 | 1.59 |

A narrower IF helps NFM **only below the FM threshold** (+1.4 to +5 dB at CNR 3–6) and costs up to 1 dB above it or on
a wide-deviation signal; the channel filter already rejects a neighbour one channel away. So an NFM AUTO would have to
know the CNR — and narrowing changes the very noise it would measure it by (a cut confirming itself), and the NFM
demodulator's gain is tied to its width (a level jump on every change). Not built in this session; NFM is left out of
`autoBwModes`, so its row is SYNC alone. The probe says what a correct one would be worth (§11.8 Q3).

### 11.5 CPU per listener (Pi 2 estimate, same method as §5)

`tools/auto-bw/bench.cpp`, a 48 kHz listener channel with a pseudo-voice USB signal and a keyed CW tone; the server's
armhf flags in `vibeserver-cross:bookworm-armhf`, `qemu-arm` + `insncount`, 10 s, signal generation subtracted;
% of a 900 MHz Cortex-A7 at 0.6–0.8 IPC — **an estimate, not a measurement on a Pi.**

| mode | Mac M5 (SIMD) | Pi 2 SIMD, M instr/s | Pi 2 SIMD, % core | Pi 2 SCALAR, M instr/s |
|---|---|---|---|---|
| USB (passband opened to 4 k) | 0.174 % | 45.9 | 6.4–8.5 | 107.1 |
| USB + AUTO | 0.210 % | 57.1 | 7.9–10.6 | 131.6 |
| CW | 0.248 % | 60.0 | 8.3–11.1 | 172.3 |
| CW + AUTO | 0.281 % | 69.1 | 9.6–12.8 | 192.7 |

- **AUTO adds ~11 M instr/s to SSB and ~9 M/s to CW — 1.3–2.1 % of a Pi 2 core per listener**, almost all of it the
  FIR (423 taps at this chain's 19.2 kHz channel for SSB, 397 at 12 kHz for CW); the measurement (a 256/512- or
  1024-point real FFT, 12–47 a second) is small. SIMD: 2.2× fewer instructions than scalar for AUTO's share.
- **Not vectorised**, and why: the per-band moments and the CW peak search (once per FFT frame, ≤ 60 bands / ≤ 103
  bins — nothing to gain). The FIR is the hot loop and runs on the existing NEON / SSE2 kernel; `test-fir-simd` checks
  that kernel against the direct convolution sample for sample. Scalar vs SIMD output: equal to float rounding (the dot
  product's summation order differs), and the `VIBE_FORCE_SCALAR` build passes test-auto-bw's same 20 checks.
- A cheaper SSB filter is available if wanted: a 250 Hz transition instead of 150 Hz is ~40 % fewer taps, for a softer
  cut edge (§11.8 Q4).

### 11.6 ECSS — "does it need a carrier, and would that make the signal better?" (Stuart)

**No, and ECSS stays as built.** Our ECSS-U/L lock a PLL to the station's own carrier and demodulate the chosen sideband
against a clean, noise-free local copy of it — the ideal limit of "exalting" the carrier (an exalted-carrier receiver
boosts the received carrier before an envelope detector precisely so that detector behaves like this). Re-inserting
an audible carrier on top of that adds one term: the carrier itself at 0 Hz in the detector's output — DC, a zero beat —
which carries no programme, cannot raise the programme's S/N, and is removed by the audio chain's own low edge and DC
handling anyway. Agreeing with the analysis, nothing was measured.

### 11.7 Checked, and not

- Run: test-auto-bw (SIMD and scalar), test-am-sync, test_am_sync.ts, test_bw_auto.ts, the vibedsp pipeline / demod /
  passband / NaN-recovery / adjacent tests, the vibeserver build (Mac), `build-web` (page header rebuilt and committed,
  as this branch already does); a local VibeServer (this Mac, loopback, a noise rtl_tcp) over its WebSocket: hwinfo
  lists the modes, `bwauto` on / off / per mode.
- **Seen**: the web bandwidth row in headless Edge (`--mute-audio`) at phone (390 px) and iPad (820 px) widths: LSB
  with AUTO above SYNC, cutting a 4 kHz passband to 3.5 kHz with the edges shown; NFM with SYNC alone. The web client
  has one look (no faceplates).
- **NOT seen**: the app. No simulator or device run under this session's CPU limits — the AUTO key on the default,
  silver and black faceplates, transparency on/off, phone and iPad, is code-reviewed and type-checked
  (`ModeSelector.tsx` clean) but not looked at. `SDRScreen.tsx` itself could not be type-checked (tsc runs out of
  memory at 512 MB on it); its changes are a few lines of state and props.
- The iOS prebuilt DSP library is rebuilt and committed (`build_ios.sh`: link check clean, FAAD2-free).
- Not run: an Android NDK build, the full run-tests.sh, a real C-QUAM station (§7), any of Stuart's VibeServers.
- RN Slider: a programmatic value change (AUTO's edge moving the thumb) must not count as a drag; both sliders ignore a
  value equal to the one drawn. Whether `@react-native-community/slider` raises onValueChange for a prop change on
  Android has not been checked on a device.

### 11.8 Questions for Stuart

1. An owner switch for AUTO (offer it at all, and its default for new listeners)? There is none today — `autobw` was
   always a listener control.
2. ~~SSB/CW AUTO default ON for everybody after the update, or default OFF until heard?~~ **Answered 2026-10-31: OFF on
   every passband mode (AM included); the key stays, so a listener can switch it on.** FM's A-BW is unchanged (on).
3. NFM: worth building the CNR-steered narrowing (it would need its own noise measure outside the cut, and a width
   change that does not move the level)? Gains only on weak signals below the FM threshold.
4. SSB AUTO costs ~1.6–2.1 % of a Pi 2 core per listener; a softer cut edge would cost ~40 % less. Keep the sharp one?
5. Fine tuning SSB clears AUTO's verdict on every step (the "a limit must never travel with the dial" rule), so AUTO
   re-fits ~5 s after the last tune step. Keep, or let steps under ~100 Hz keep the verdict?

### 11.9 Server sessions (this afternoon)

| time (UTC) | server | what | restored |
|---|---|---|---|
| 12:06–12:11 | Stuart's UberSDR 192.168.86.11:8080 | iq48 8.957 + 13.264 MHz, 240 s (own channels) — 13.264 was empty by day; deleted | n/a — read-only |
| 12:15–12:17 | Stuart's UberSDR | 10–20 s iq48 probes of 5.450, 11.253, 5.505, 3.413 MHz (which VOLMETs are audible) | n/a |
| 12:17–12:22 | Stuart's UberSDR | iq48 3.413 + 5.505 MHz together, 240 s (the SSB two-path pair) | n/a |
| 12:25–12:45 | this Mac only | a local VibeServer on loopback with a noise / recorded rtl_tcp (protocol check, web pictures) | stopped |

No VibeServer of Stuart's (Pi 500, Lenovo, Pi 2) and no Android server was connected to, tuned or touched; no adb.

## 12. The setup benchmark rates every new demodulator and AUTO (2026-10-31)

Stuart: *"all these decoders need their own lines in the initial setup benchmark too"*. The benchmark already rated
demodulators (the scenario rows and the four "Locked range, per … listener" rows), so these join that section, in the
same style — the listener's whole chain (its channel extract, demodulator, AGC, resampler, Opus encode where the build
has it) through `runListener`, with the server's own widths (`paramsFor`):

- **Per listener**: `lk_sam`, `lk_sau`, `lk_sal`, `lk_ecssu`, `lk_ecssl`, `lk_amst`, and `lk_cw` (CW had no row). AUTO as a
  new listener gets it (ON). Fed an AM signal WITH a carrier (programme at 700 / 1700 Hz, a 25 Hz tone for AM stereo's
  pilot detector, a neighbour 5 kHz up for AUTO to act on); CW gets the carrier 700 Hz above its dial. The four old rows
  keep the FM station they always had, so their figures do not move.
- **AUTO bandwidth's own cost**: `auto_am`, `auto_ssb`, `auto_cw`, `auto_wfm` — the same listener chain with AUTO on minus
  AUTO off (WFM: the IF narrowed to 110 kHz by `setAutoBandwidth` against wide open, since the shim decides WFM's AUTO and
  applies it as a narrower IF). A difference of two measurements; under the noise it reads 0.
- **Defaults**: each of SAM, SAM-U, SAM-L, ECSS-U, ECSS-L and AM stereo is an owner switch; a row below green starts its
  mode OFF on a fresh setup, with the reason beside it — offered, never hidden (`benchApplyDefaults` on the setup page,
  `applyBench` in the app — the app's switch list gains the six modes, not on an Icom, which demodulates itself). AUTO
  has no owner switch (§11.2), so its rows set nothing: they say what it costs. CW's row sets nothing either (CW-U/L
  stay as they were).
- The progress bar's step count was short (it counted 6 decoder rows after 8 existed); it now counts every row.

**Mac (M-series), `vibeserver-bench 6` offline, no ADS-B clip: 26.2 s before, 27.0 s after.** Every new row reads
0.0–0.2 % of a core there (the table rounds to 0.1 %); the Pi 2 figures will be far higher (`PI2-REAL-CPU.md`: the
Cortex-A7 runs this NEON code at 0.35–0.48 IPC) — the benchmark measures the box it runs on, so nothing is scaled. **Not
run on a Pi or a phone.** The decoder rows (every decoder its own line) are on `v12-decoders-wave2`
(DECODERS-WAVE2.md section 22); the two branches meet in `vibe_benchmark.h`'s step count and the readers' rule blocks.


## 13. AM-family AUTO chooses the width (b101, 2026-12-02)

Stuart, RX888 web client, SAM on a weak 6130 kHz: the edges read "Lower Auto 7 kHz / Upper Auto 7 kHz" and nothing
adapted. It could not: AM-family AUTO (§2, §11) only ever narrowed UNDER the listener's width, and only against a
one-sided neighbour — the noise arm was off (§4: on skywave the mirror cross-spectrum under-reads the programme).
**This supersedes "the listener's width is always the ceiling" for the AM family.** SSB/CW AUTO (§11.3) is unchanged.

### 13.1 What a listener gets
- With AUTO on, each side's audio width is chosen in **2.5…9 kHz** (ECSS 2.5…6 kHz, its slider's range), starting
  from the listener's own width. ★ Since 12-03 (§13.5) it stays WIDE unless someone else's signal is there: a spur or
  carrier, or an adjacent channel's skirt. (Before: a strong station opened to its own audio limit, a weak one closed.)
- The edge labels and sliders show the width PLAYING ("Lower Auto 5.2 kHz"): the `bwauto` message now always carries
  AUTO's edges in the AM family while AUTO is on (SAM-U/L drawn on both edges, as their symmetric slider is). The AM
  sync line reads `AUTO BW ±5.2k`. No client change was needed (`shownEdges` already drew the server's edges).
- A drag still turns AUTO off (§11.1). Switching AUTO on or off **rebuilds the chain** — one short audio gap, as a
  mode change: on = AUTO's own channel, off = the listener's width again.

### 13.2 The design (vibedsp `SyncAm::setAutoRange`, `decideWide_`)
- **The channel is AUTO's**: ±10 kHz (ECSS ±6.5 kHz), at 2.6× that edge (≈26 kHz; the Hilbert's cost goes as the rate²)
  — wide enough to SEE a neighbour 9/10 kHz away; the cut is SyncAm's own: an 8th-order low-pass on I and Q (a
  symmetric RF cut) for envelope AM and AM stereo, on the output for the coherent family (envelope fallback included).
- **Measured in carrier-referenced units** (what the listener hears — the detector levels on the carrier), so a gain
  step or a capture's level ramp moves nothing. Per 250 Hz band and side, power only (no mirror coherence):
  noise = the quietest band's long-term power (1.5…9.5 kHz, both sides), capped by each band's 6 s minimum of 0.3 s
  averages × 2 (minimum statistics); programme S = what stands above it, the mean of the sides when within 6 dB, else
  the cleaner side's; interference = the dirtier side's excess. Band S/N per detector: envelope/stereo 4S/ΣN, SAM the
  maximum-ratio sum, one sideband S/N.
- **The edge**: the top of the last band from 1.5 kHz up whose 750 Hz running mean stands within 10 dB of the
  programme's own core (300–2000 Hz median), the bar clamped to 5…10 dB, the band itself within 3 dB of the bar; one
  hopeless band (a whistle, a carrier) stops it alone.
- **Calm**: ~8 s long-term average; 4 s of evidence before the first verdict; a change needs ≥ 500 Hz / 8 % and six
  decisions running (3 s; first verdict three), moves to the most cautious of them, then 4 s hold; the applied edge
  glides at 1.5 kHz/s with the filter redesigned in place (no click); no vote in a programme pause or deep fade; a
  retune clears the evidence but keeps the width playing (no snap back on a fine-tuning step).
- SAM still weighs a dirty side down (§2's maximum-ratio regions) rather than cut it.

### 13.3 Measured (`tools/am-sync/am_autobw.cpp`, real pipeline, SAM, from 7 kHz)
Scores: in-passband S/N from the IQ's own whole-capture per-band S and N; "kept" = programme under the edge ÷ under
9 kHz; audio 5.5–9 kHz vs 300–3000 Hz (noise + splatter only, on stations whose audio stops ~5 kHz).

| capture | AUTO width | S/N fixed 7 k → AUTO | kept | 5.5–9 k audio, fixed 7 → AUTO |
|---|---|---|---|---|
| 6130 kHz, 12-02 morning, 180 s | median 5.25 (5.0–6.25), 5 changes | 17.4 → 19.9 dB | 99.3 % | −18.9 → −31.9 dB |
| 6150 kHz, 12-02 morning, 180 s | median 4.5 (3.0–4.5), 9 changes (first minute, fading) | 13.0 → 15.4 dB | 91.6 % | −14.7 → −48.3 dB |
| 693 kHz 5 Live, 14:05 UTC, 90 s | 6.5 | 30.6 → 30.9 | 100 % | — |
| 1089 talkSPORT | 5.5 | 25.4 → 26.4 | 100 % | — |
| 1053 talkSPORT | 5.5 | 24.0 → 25.0 | 99.9 % | — |
| 648 Radio Caroline | 7.0 (its audio stops ~7.1 kHz) | 14.1 → 14.1 | 99.2 % | — |
| 6130 kHz, afternoon | 5.25 (4.75–7.0) | 16.5 → 18.5 | 98.9 % | — |
| 6150 kHz, afternoon (very weak) | 2.5–3.5 | — (truth unreliable this weak) | | |

Envelope AM on the morning grabs: 6130 median 5.0, 6150 4.5. Synthetic (`test-auto-bw`, 37/37): a 4.5 kHz broadcast
closes to 4.75–5.0 (SAM, AM, ECSS-U); audio to 8.5 kHz strong opens to 9.0, weak closes to 2.75; AM under a 9 kHz
neighbour 6 dB up narrows to 4.75; SAM-U with the neighbour on the other side keeps 6.25; retune keeps the width; AUTO
off restores the listener's 7 kHz. `test-am-sync` 39/39 (the legacy narrow-only mode, still used when no range is set).

Dead ends on the way (each its own commit): an absolute 10 dB bar (weak 6150 on 2.5 kHz for 70 s); a 3 dB floor
(bands 5–7 dB clear kept to 8.5 kHz); per-band judging (6150 flipping 2.5 ↔ 4.2 kHz); a 4 s average (followed fading);
absolute units (lagged the captures' 20 dB level ramp: 6150 opened to 9 kHz for 7 s); the mean alone (5 Live's 6.2 kHz
band carried the empty one above it: 6.65, inside the hysteresis of 7).

Live captures were taken as an ordinary listener (own VFO, the public raw-IQ tap) from the RX888 VibeServer
(192.168.86.11:48000 — :48001 was closed) with no other listeners on; nothing was changed on the server. IQ kept in
`~/VibeSDR-test-audio/offair-2026-12-02-pm/` (broadcast audio, not in git).

### 13.4 Owed / questions
- The 2.5 kHz floor on weak broadcast music (afternoon 6150): keep, or ~4 kHz for the AM family?
- Neighbours on BOTH sides at the same level (MW 9 kHz raster) mirror each other and can read as programme; seen
  harmless here (the scan stops where the station's own audio ends first) but not proven on a crowded night band.
- Not seen on a device: the app's sliders/labels following AUTO's width (the code path is the one §11 already uses).
- CPU: AUTO's channel (≈26 kHz) is smaller than plain AM's default (36 kHz) and equal to SAM's; the added work is the
  band statistics (once per 0.1 s frame) and two/one biquad cascades.

### 13.5 Wide by default (b101-autobw-wide, Stuart 12-03)
"Try and keep the bandwidth as wide as possible to preserve audio fidelity." On 549 kHz (CNR5, Panjab Radio on 558)
AUTO hunted 5 → 2.5/3.3 → 5 kHz, minutes apart, on CNR5's OWN weak treble. So the S/N scan (the bar from the
programme's core, §13.2's "edge" bullet) no longer sets the edge. Each side runs to AUTO's ceiling (9 kHz; ECSS 6)
unless something narrows it, and only these do:
- **a spur or carrier** (`findSpurs_`): 300 Hz short of a spur, as before (630: 4.5 kHz). A line on the 5/9/10 kHz
  raster (within 60 Hz), or above −16 dBc, is a **carrier** and gets 16 % of its frequency: the audio cut is an
  8th-order Butterworth, so a 9 kHz carrier 250 Hz past the edge is only ~4 dB down — a whistle. 0.84 × f puts it
  ≥ 12 dB down (549's lower side: 540's carrier at −9 kHz → 7.5 kHz). A found line is **held** 20 s after it was last
  counted, and for as long as its mirror is still counted (630 SAM-U had sat at 9 kHz with the spur in for 16 s).
- **an adjacent channel's skirt** (`findNeighbours_`), unchanged in what it detects, steadier in how it moves: a held
  wall moves IN only for a skirt ≥ 12 dB over its mirror across the whole gap for 30 s (549's candidate crept 4.65 →
  3.9 kHz after ~190 s because CNR5's own 3.7–4.5 kHz content faded, not because Panjab moved); OUT only over a clean
  gap; either way to the most cautious candidate of a run. **Neighbours on both sides** (they mirror each other):
  superseded in §13.6 by the whose-band test.
- For 20 s of decisions after a tune AUTO may narrow at once but not widen past what is playing: the walls need that
  long to be found (630: 9 kHz with the spurs in for the first 9 s otherwise).

KEPT from the noise-led scan, and why: the pause / deep-fade no-vote, the CALM, the 2.5 kHz floor, SAM's per-side
weights (they still use S, N and I). GONE: the bar itself — it only ever narrowed on the station's own programme. What
it used to catch besides is covered above (a carrier in one band → findSpurs_; one-sided splatter → findNeighbours_).
Accepted (the owner's choice): a weak station at night plays wide, hiss and all. `setAutoKeepDb` / `AMA_KEEPDB` are
gone with the bar.

Measured (`tools/am-sync/am_autobw_edges`, per-second edges, local15 → this):

| capture | local15 | wide by default |
|---|---|---|
| 549 SAM from 5/5 kHz, 480 s | 2.5 for 368 s, 3.25, 3.75, 4.5, 5.25/4.5 — 7 changes | upper **4.5 from 9 s to 480 s, 0 changes**; lower 5 → 7.5 (1 change) |
| 549 AM / AM-stereo from 7 | 2.5 for 373 s … 4.5 (6 changes) | **4.5 / 4.5** from 9 s, 0 changes |
| 549 SAM-U / SAM-L | 2.5–4.5 (6 changes) / 2.5–5.0 (6) | 4.5, 0 changes / 7.0 (listener's), 0 |
| 630 SAM / AM / SAM-U / SAM-L, 120 s | 2.5–3.75, 9 changes (weak by then) | **4.5** from 15 s on all four, 0 changes |
| 6130 / 6150 SAM (12-02 pm) | 4.75 / 2.5–3.5 | 4.25 / 4.25 (the 5 kHz-raster neighbours' carriers) |
| 648 / 693 SAM | 7.0 / 6.5 | 9.0 / 9.0 |
| 1053 / 1089 SAM | 5.5 / 5.5 | 7.0 (listener's; 9 kHz carriers wall at 7.5) |

`test-auto-bw` 61/61: the synthetic cases now pin "wide" (a 4.5 kHz broadcast and the weak one ≥ 8.5 kHz, ECSS-U
6 kHz), the 549 and 630 captures above (run when `~/VibeSDR-test-audio` or `VIBE_TEST_AUDIO` is there), and
neighbours 9 kHz either side 6 dB up (3.75 kHz both edges, 0 moves; 9 kHz without the wall). `test-am-sync` 39/39,
`test-dsb` 30/30.

(The owed same-level case is built in §13.6.)

### 13.6 In between: gentle on the station's own treble, firm on everyone else (b101-autobw-wide, Stuart 12-03 08:20)
"The narrowing when weak treble helped with noise, but … when a DJ would speak between songs it would often drop to 2.5k
when 3.5k would have been the better choice … the narrowing doesn't have to be TOO aggressive." And: "that station that
had Panjab just above and another super strong one below it — the 2.5 really isolated it well." So two rules:
**another station's signal → narrow as far as needed (to 2.5 kHz); the station's own weak treble → gently, to 3.5.**

**The gentle noise edge** (`SyncAm::noiseEdgeOf_`), under the walls, never over them:
- per 250 Hz band, the programme's S/N at every decision for the last **60 s**, and its **90th percentile**: a band is
  the station's treble if it stood clear for 6 s of the last minute, so one song keeps it through a minute of talk;
- an **absolute** bar — "above this the band is only noise": p90 ≥ 0 dB to stay, ≥ 3 dB to come back out
  (hysteresis: between the two it does not move). Measured p90 on bands above a station's audio: −1…−8 dB (549
  5.4–8 kHz, 693 above 6.5, 1089 above 5.5); real treble +3…+27 dB;
- scan from 3.5 kHz, stop at 750 Hz of failures; **floor 3.5 kHz**;
- only where the hiss is **audible**: the noise in the bands it would cut against the programme kept (medians) must be
  above −25 dB. 693 (5 Live) −29 dB and 1089 (talkSPORT) −27 dB stay wide; 648's would-be cut sits at its 9 kHz
  carrier guard anyway (Caroline's audio ends at 7.1 kHz).
Slow by construction (a band leaves after ~54 s of failing), prompt back (6 s of treble + the 8 s band average).

**The whose-band test** (`measureBands_` → `findNeighbours_`), for neighbours the mirror test cannot see (one each side
at the same level; a side splattered by a far stronger station while the other side has Panjab): the station's own
programme moves BOTH sidebands' power together, frame by frame, even on skywave (selective fading turns the mirror's
phase, not each side's gain, quickly); another station and noise do not. Per band, in 2 s blocks averaged over ~16 s
(blocks, so a level step — a neighbour going off — spoils one block, not minutes): the correlation of the two sides'
0.1 s powers, and each side's spread (var/mean²). A band is **someone else's** when the correlation is < 0.25, its
spread says modulated (> 0.6), and this side is not the much quieter one (within 6 dB of its mirror). Measured:
| | correlation | spread |
|---|---|---|
| CNR5's own programme (549, 1.6–3.4 kHz, night skywave) | 0.51–0.70 | 0.5–2.2 |
| 693 / 648 / 6130 own programme | 0.8–1.0 / 0.53–0.95 / 0.32–0.91 | 0.7–5.9 |
| Panjab's skirt on 549 | 0.09–0.19 | 0.65–2.6 |
| 6130's 5 kHz-raster neighbours (above 5.6 kHz) | −0.03–0.11 | 1.1–3.7 |
| noise-only bands (549, 693, 648) | ±0.1 | 0.22–0.44 |
Used where the mirror test finds nothing, the same 75 % share to 8.5 kHz, a run starting with two such bands; the wall
goes as low as AUTO's 2.5 kHz floor. A wall comes in only for a skirt that dominates the gap (≥ 12 dB over its mirror,
or whose-band) for 30 s; goes out over a clean gap, to the most cautious candidate of the run.

**549's lower side, checked** (Stuart's question): in the 02:25 capture 540 kHz carried almost no sideband into
2.5–7.5 kHz — the lower side sits at the floor from 5.25 kHz, the 1.6–3.4 kHz bands correlate 0.5–0.97 with the upper
(CNR5's own), and the whose-band test finds 540 only at 8.15–8.65 kHz (its own low audio), behind its carrier's guard.
So local15's 2.5 kHz there was the weak-treble scan, not isolation. The night of the 19:48 reference recording (WAV
only — no IQ) may have been different; the synthetic sandwich below shows the walls go to 2.5 when the interference is
there. An IQ grab of that night's situation would prove it on the air.

Per-second edges (`am_autobw_edges`, SAM unless noted; "wide" = 9dde9aab3):
| capture | local15 | wide | now |
|---|---|---|---|
| 549 from 5/5 kHz, 480 s | 2.5 for 368 s, 7 changes | upper 4.5 from 9 s, 0 changes; lower 5 → 7.5 | **upper 4.5 from 9 s, 0 changes; lower 5.0, 0 changes** |
| 549 AM from 7 | 2.5 for 373 s, 6 changes | 4.5, 0 | **4.5, 0** |
| 549 SAM-L | 2.5–5.0, 6 changes | 7.0, 0 | 5.5 → 5.0 (1 change) |
| 630, 120 s | 2.5–3.75, 9 changes | 4.5 from 15 s | 4.5 → 4.0 (weak by then; spurs out) |
| 6130 am 12-02 09:15, 180 s | 5.0–6.25 → 5.25, 5 changes | — | lower 9.0 / upper 6.25 → 5.25 (SW neighbours above) |
| 6150 am 12-02 09:15, 180 s | 3.0–4.5, 9 changes | — | 4.75 (2 changes) |
| 6130 / 6150 pm | 4.75 / 2.5–3.5 | 4.25 / 4.25 | 4.25 / 4.25 lower, 4.5 upper |
| 648 / 693 | 7.0 / 6.5 | 9.0 / 9.0 | 7.0 (its carrier guard) / **9.0** |
| 1053 / 1089 | 5.5 / 5.5 | 7.0 | 7.0 (hiss −27 dB: inaudible) |

Synthetic (`test-auto-bw`, 66/66): a weak station (~10 dB) playing music (to 5 kHz) with 30 s and 45 s DJ links (to
3 kHz): local15 3.25–3.5 kHz in every link and lagging back into the next song (7 moves from 30 s to 220 s); now **5.25 kHz
throughout, 0 moves**; a talk-only weak station comes in to 3.5 kHz (local15 3.25). Neighbours both sides at the
station's own level: 4.25–4.5 kHz (wide: 9.0); 12 dB up with audio to 6.5 kHz: **2.5 / 2.5 kHz**.

**Adaptive NR**: no loop is possible. AUTO measures inside SyncAm on the detector's input; the NR runs after, on the
audio (VoiceNR in the server's per-listener path, or the client's), and Adaptive NR's strength follows the channel SNR
(`RxPipeline::snrPk_`), which is measured over the LISTENER's width (`bwHz_`), not AUTO's edges — so AUTO moving does not
move the NR, and the NR cannot move AUTO. Not heard together on the air yet.

### 13.7 A weak station comes in to ~3 kHz, promptly (Stuart 12-03 11:52, 540 kHz by day)
"Auto bw went the wrong way here, a signal this weak should drop to say 3K" — local17 showed 7.5 / 7.5 kHz on 540
(walled only by 531/549's carriers), programme barely over the noise. IQ: `~/VibeSDR-test-audio/am-autobw-weak-540`.
- **Why:** replayed, local17's code did narrow (to 3.5 kHz) — but only after 20 s of decisions + 4 s of evidence from a
  tune. A retune keeps the width that was playing (7.5 from the station before), and every tuning step restarts the
  clock; the gate, the bar and the window were not the cause (hiss +4 dB, far over −25; 1.5–3.5 kHz p90 −1…−3 dB).
- **Fix:** when the whole sideband is weak — the median 90th-percentile band S/N over 1.5–3.5 kHz under 6 dB — there is
  no treble to protect from a DJ's talk, so the noise edge acts after 5 s (10 decisions) instead of 20. Stations with
  songs keep the minute's protection (the DJ-link synthetic is unchanged: 5.25 kHz, 0 moves). Noise-only floor
  **3.0 kHz** (was 3.5); walls keep 2.5. Measured "mid" p90: 540 −3…−1 dB, 549 +2…+6, 630 +3…+5, 6150 pm +4…+5,
  6150 am +4…+16, 648 +9…+11.

| capture (SAM from 7 kHz) | local15 | local17 | now |
|---|---|---|---|
| 540 weak, day, 240 s | 2.5 from 6 s | 7.0 for 26 s, then 3.5 | **3.0 from 12 s, 0 moves** |
| 549 from 5/5 | 2.5 for 368 s | upper 4.5 / lower 5.0, 0 moves | same |
| 549 SAM-L | 2.5–5.0 | 5.5 → 5.0 | 5.25, 0 moves |
| 630 | 2.5–3.75 | 4.5 → 4.0 | 4.0 from 11 s (spurs out) |
| 6150 am | 3.0–4.5 | 4.75 | 4.75 from 11 s |
| 693 / 1089 | 6.5 / 5.5 | 9.0 / 7.0 | 9.0 / 7.0 |
Talk-only weak synthetic 3.25 kHz (was 3.5); sandwiched 2.5 / 2.5; same-level both sides 4.5. `test-auto-bw` 67/67.

### 13.8 Walls at once, widening only when confirmed, talk gently, crosstalk in the quiet (Stuart 12-03 12:44–13:00)
Live on local19: 6160 kHz just tuned showed 6165's carrier at +5 kHz on a 5 kHz edge ("still catching an edge spike");
"it widened up to 7.5K before dropping to 4.5K … it should've dropped without widening first"; the narrowing "just a
touch slow". Then the talk rule: "I don't mind it narrowing on a DJ talking, it just needs to be less aggressive — if a
song kept it at say 6K, a DJ shouldn't drop it to 2.5K, it should drop to maybe 3.5–4K, and only really if the signal
is weak … A strong signal like BBC R5 should stay wide", "the DJ talking is where you hear [crosstalk] creeping in", and
549 wedged between strong 540 and 558 at 2.5 kHz "was right … and stay there" (the 19:48 recording: Luther Vandross,
harmonies intact at 2.5 kHz + NR75). IQ: `~/VibeSDR-test-audio/am-autobw-edge-6160`.
- **Why 6160 was late:** a one-sided line needed ~16 s of decisions (after 4 s of evidence) to count as a spur, then the
  CALM's votes. **Now:** a line on the 5/9/10 kHz raster counts ×12 (2 decisions), lines are looked for from 1 s after a
  tune, and a spur/carrier wall narrows AT ONCE, past the CALM. 6160: walled at 3 s (local19: 27 s).
- **No overshoot:** widening waits until every test that could take it back has looked — the walls (6 decisions), the
  whose-band test (7 blocks, 14 s), and the noise edge's first verdict; narrowing at any time. (Before: a flat 20 s,
  after which the walls alone could open it to the carriers' guard and the noise edge took it back.) No capture now
  widens in its first 40 s (6160, 549, 540, 630 tested).
- **A touch quicker narrowing:** CALM narrows on 4 votes (2 s; widening 6), 3 s hold after a move; the noise edge's long
  window 48 s (was 60), first verdict after 15 s for a station with treble (was 20), 5 s for a weak one.
- **Talk, gently, by weakness:** the long window gives the songs' width; a 6 s window of SHORT-term band powers (~0.3 s
  averages — the 8 s ones took ~25 s to forget a song) gives the programme now. Talk mode = now ≤ 80 % of the songs'
  width for 4 s (out at ≥ 90 % for 5 s, not before 15 s in talk). In talk the edge sits at max(3.5 kHz, 0.62 × the
  songs' width) — 6 kHz songs → 3.75 — scaled by how weak the station is (1.5–3.5 kHz p90: full at ≤ 10 dB, none at
  ≥ 20 dB). Two states, no following the short window's swings.
- **Crosstalk in the quiet:** in talk, on a station that isn't strong, a side where a band stands ≥ 6 dB over its mirror
  and over the noise (short-term, 2 bands running, a leaky count) comes in to just under it — past the talk floor, to
  2.5 kHz. Back out with the songs.
- **Sandwiched → 2.5 and HOLD:** walls are not the talk rule's to open; the synthetic pair 12 dB up holds 2.5 kHz through
  songs and talk. The whose-band test now also asks that the band be within 30 dB of the station's own core (a strong
  station's own leakage, modulated and uncorrelated, walled a lone station at 6.9 kHz).

| capture (SAM) | local19 (f9e831ce7) | now |
|---|---|---|
| 6160 from 5 / 7 kHz | 5.0 for 27 s / 7.0 → 6.0 → 4.25 at 28 s (overshoot +1.75) | **4.25 from 3 s**, never wider; 3.75 in the DJ's talk later |
| 549 from 5/5, 480 s | upper 4.5 / lower 5.0, steady | 4.5/5.0 for 228 s (CNR5 with treble), then two-state with its talk: 5.0/4.5 ↔ 3.5/3.5, spells ≥ 15 s (14 changes) |
| 630 | 4.0 from 12 s | 4.0 from 11 s (spurs out) |
| 540 day | 3.0 from 12 s | 3.0 from 11 s |
| 693 / 1089 / 648 | 9.0 / 7.0 / 7.0 | 9.0 / 7.0 / 7.0 |
| 6150 am | 4.75 | 4.75 → 3.5 (talk, 25 s) → 4.5 |

Synthetic (`test-auto-bw` 76/76): DJ links, weak — songs 6.25, talk 3.75, 4 moves; strong — 9.0, 0 moves; neighbour
heard in the talk — its side 3.5 in talk, songs 6.25; talk-only weak 3.25; sandwiched 2.5 held through songs and talk;
same-level both sides 4.5.

**Owed on the air:** 549 in the evening (~18:00–22:00 UTC) with 540 and 558 strong — must reach 2.5 kHz and hold through
songs (the 19:48 WAV is the target; its audio is cut at 2.5 kHz, so it cannot show the neighbours' levels above it).
Grab to `~/VibeSDR-test-audio/am-autobw-549-evening/`.

### 13.9 100 Hz steps, a cut as steep as the listener's own, large jumps start afresh (Stuart 12-03 14:43–15:00, 6130 kHz)
IQ: `~/VibeSDR-test-audio/am-autobw-6130-fine` (Xizang RTV, the 5 kHz-raster carriers at ±5.004 kHz).
- **"It remembered 3.8 from the previous station and never changed it":** a 300 Hz difference sat under the 500 Hz move
  threshold. Now edges are at **100 Hz** (spur/carrier walls, the CALM's rounding, the neighbour wall at its interpolated
  start − 200 Hz, held unless it moves > 200 Hz); a small difference moves one 100 Hz step after 3 s of agreement; large
  ones jump as before. And a **large jump** (> 20 kHz — a typed frequency, a bookmark, a band change; the server's
  per-listener retune decides, `RxPipeline::amAutoNewStation`) starts AUTO afresh at ±5 kHz (ECSS: the listener's
  own); tuning keys through neighbours keep the width.
- **"It's saying 4.3 but the audio hasn't changed" / "4.3 manually set is avoiding it too":** not frozen — the filter
  WAS applied (status now reports the applied cut too; the test checks they meet), and AUTO toggled off/on/off/on in
  one block changes nothing. But AUTO's cut was an 8th-order Butterworth, the manual width the chain's FIR: measured in
  the audio, the carrier's whistle sat −7.5 dB under the programme with AUTO at 4.0 kHz, −31.5 dB with the manual 4.3.
  AUTO's cut is now a **12th-order Chebyshev type I** (0.1 dB ripple, flat to the label; ~37 dB down at 1.16 × the
  edge): AUTO at 4.4 kHz −32.9 dB. A carrier's wall is where the cut puts it 30 dB down (0.88 × its frequency): 4.4 kHz
  on 6130 — wider than the 4.0–4.2 Stuart chose by ear with the old cut, and as clean as his manual 4.3. Six biquads at
  ~26 kS/s: ~0.3 M multiply-adds a second a listener more than before. No click as it glides (a steady 1 kHz tone: largest
  20 ms step 0.22 dB while the edge went 7 → 4.4 kHz).
- **The web page:** the readout follows the SERVER's report, never this page's key (`shownEdges` ignores the key; "Auto /
  Manual" from the report); every AUTO message goes through one sender — a burst (on/off/on in a second in the server
  log) becomes ONE message with the last value, none if unchanged (`autoBwSender`, scripts/test_bw_auto.ts).

| capture (SAM) | 576bcf0a9 | now |
|---|---|---|
| 6130 from 7 kHz | 4.25 (whistle −7.5 dB), 3.75 in talk | **4.4** from 1 s (whistle −32.9 dB), 3.7 in talk (19 s), 4.4 |
| 6130 from 3.8 (carried over) | 3.8 for 180 s | 3.8 → 4.4 at 17 s; a large jump: 5.0 at 2 s, 4.4 |
| 6160 | 4.25 from 3 s | 4.4 from 3 s; 3.6–3.7 in the DJ's talk |
| 549 | 4.5 / 5.0 then talk spells | 4.4 / 5.0–5.4 in 100 Hz steps, then the same talk spells |
| 630 / 540 / 693 | 4.0 / 3.0 / 9.0 | 3.9 / 3.0 / 9.0 |
| 1089 | 7.0 | 7.9 (its 9 kHz carrier 30 dB down) |
`test-auto-bw` 82/82, `test-am-sync` 39/39, `test-dsb` 30/30, `test_bw_auto.ts` 52/52.

## DSB — the carrier recovered from the sidebands (b101, Stuart 12-02)

"SAM and ECSS rely on a carrier, and if the carrier is damaged that is where DSB mode comes in." `SyncAm::Det::DSB`
(amsync.cpp `acquireDsb_`, `loopDsb_`), `RxPipeline::Mode::DSB`, wire id `dsb`, mode generation 101 (new-modes rule).

- **Loop.** A squaring loop (Costas-equivalent): y² of a double-sideband signal is m(t)²·e^{j2φ}, and m² has a DC term
  whatever the programme, so the angle of a two-pole low-pass (30 Hz) of y², halved, is the phase error — with no
  self-noise from the modulation. A carrier adds to the same line. Flywheel weight |LP y²| / its 0.5 s mean. Pull-in at
  20 Hz natural frequency, tracking at **2 Hz** (5 Hz wandered ±2.5 Hz on skywave; 2 Hz ±1.3 Hz). The 180° ambiguity
  only inverts the audio.
- **Acquisition.** The FFT of y² has its line at 2·Δf (y² = Σ Y(Δf+f)·Y(Δf−f): the sideband symmetry). Three ~0.17 s
  spectra averaged, ±250 Hz of the dial, 10 dB over the median. Lock in ~1.1 s. Noise alone never locks (20 s test).
- **Detector.** The in-phase arm (both sidebands; the quadrature noise discarded), carrier DC removed, levelled like
  SAM; auto bandwidth cuts it symmetrically like AM; heterodyne notches apply. No envelope fallback (the envelope of
  DSB-SC is |m|). Lost lock: back to the search while demodulating at the last good frequency — never muted.
- **Cost.** 0.035 % of an M-series core per listener vs SAM 0.05 % (no Hilbert); y² sums and the output pass NEON/SSE2/scalar.
- **Measured.** `vibeserver/test-dsb.cpp` (synthetic, 30 checks) and `tools/am-sync/dsb_replay.cpp` (6130/6150 kHz off
  air, carrier digitally removed / −20 dB): with the carrier removed DSB 24.9 / 17.0 dB vs SAM −14 / −16 (SAM locked 32 % /
  6 %); with the carrier 20 dB down on 6130 SAM's worst 10 % falls to −10 dB, DSB's 11 dB. On a HEALTHY carrier SAM is
  better (DSB's phase comes from sidebands that selective fading makes disagree): DSB is the tool for a damaged carrier.
