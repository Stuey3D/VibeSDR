# Clean-room RTTY and NAVTEX receivers (b101, 2026-12-02)

`decoders/fsk_decoder.{h,cpp}` was found by the 12-02 licence audit to be a translation of GPL code. VibeSDR ships on
the App Store under a GPLv3 §7 exception that covers only code Stuart owns, so it was removed and the two receivers
were written again from the standards and the general signal-processing literature.

## Clean-room procedure

The implementer (a Claude agent, branch `b101-clean-fsk`) worked from a written brief and was forbidden to open,
read, grep, diff or `git show` the old `fsk_decoder.{h,cpp}` in any version, or any other RTTY / NAVTEX / SITOR source
code (fldigi, ka9q-radio and its derivatives, KiwiSDR, JNX or any other), or the four VibeSDR documents that describe
the old internals. It did read the callers (to keep their API), the tests and benches (they define the behaviour),
and the brief, which described the old API and VibeSDR's own feature list in words. The old decoder was measured
only as a black box: compiled by the existing scripts before any change, run, its output and timings recorded. No
web search for other projects' decoder code was made. Every line of `fsk_common`, `rtty_rx`, `navtex_rx` and
`fsk_rx.h` was written for VibeSDR; the old files are deleted (`git rm`).

## Sources

- ITU-T S.2 (ITA2, five-unit code, LETTERS / FIGURES); asynchronous start-stop framing.
- ITU-R M.476 and M.625 (SITOR / CCIR 476: the 7-unit 4-of-7 code, mode B FEC, DX / RX copies five positions apart,
  phasing signals), ITU-R M.540 (NAVTEX: 518 / 490 / 4209.5 kHz, ZCZC … NNNN). The code table in
  `navtex_rx.cpp` was written from the ITU table and checked against the tests' own copy.
- Non-coherent FSK detection with matched filters and its Rician likelihoods (e.g. J. G. Proakis, *Digital
  Communications*, ch. 4–5); diversity / ratio combining of two independently fading tones (Kahn); "automatic
  threshold correction" as described in the amateur RTTY literature (in its exact log-likelihood form here).
- F. M. Gardner, "A BPSK/QPSK timing-error detector for sampled receivers" (IEEE Trans. Commun., 1986) — tried for
  NAVTEX's bit clock and replaced by the eye-maximum clock below (measured better at low SNR).
- Soft-decision maximum-likelihood decoding of a constant-weight code; time-diversity combining of repeated copies.

## Design

**Front end (`fsk_common`).** Input (int16 audio, or analytic complex audio from the decoder tap) → a
phase-continuous rotator to baseband → integrate-and-dump by D1 (its nulls fall on every multiple of the dump
rate; the band kept is a few hundred hertz) → a short Hann low-pass FIR decimating by D2 to ≈ 16–24 samples a bit →
per tone, a rotator to 0 Hz and the sum over exactly one bit (the matched filter). The dump never folds real
input's mirror image onto the band unless it is 40 dB down. Input arriving in long blocks is taken in pieces. The soft decision is the
log-likelihood ratio of the two non-coherent hypotheses with per-tone amplitudes and the noise tracked from the
decisions: `LLR = lnI0(2·a_u·|U|/σ²) − lnI0(2·a_l·|L|/σ²) − (a_u² − a_l²)/σ²`, lnI0(x) ≈ √(x²+4) − 2.
Every hot loop — rotators, dump, FIR dot products, bit-long sums, energies, the soft decision, the level meter —
has NEON (ARMv7 and AArch64), SSE2 and scalar bodies (`vibeserver/test-fsk-simd.cpp` checks them against each other).

**RTTY (`rtty_rx`).** UART on the soft decision: a start element is a MARK→SPACE crossing after a third of a bit of
mark; each frame is then read at the offset (±0.15 element) where its elements read most clearly; start must read
SPACE, the first stop MARK, the parity must agree; while hunting, a start must follow (stop − 0.3) elements of mark.
A framing error counts once something has framed (RTTY AUTO and the skimmer score on these counts). The per-tone
trackers learn from the plain energy comparison every sample, and the soft decision's constants are refreshed every
8 samples. Two good frames before printing (the first is held, not lost);
three framing errors or a quiet input lose the lock. ITA2 with VibeSDR's shift rules: after a short loss a kept
FIGURES is provisional until the first printing character (digit or / . - keeps it), a long loss is LETTERS,
unshift-on-space optional; nothing is held back, so a re-sync can drop nothing. AFC: the ON tone's rotation between
adjacent matched-filter samples over 1 s windows; it moves half the error only after four windows agree (sign, more
than 3 Hz) with ≥ 80 % good frames, never past ±shift/2. STRICT mode (`setRefine(false)`, RTTY AUTO's and the
skimmer's competing candidates): no timing refinement and every element must read clearly (a tenth of the frame's
median) — what keeps a wrong speed or stop length from passing frames.

**NAVTEX (`navtex_rx`).** A bank of five tone-filter pairs a quarter-baud apart (±50 Hz of mistuning, the pair the
signal sits in chosen on a few seconds of energy — not an AFC loop). Bit clock: the soft decision's magnitude
averaged at 16 positions across the bit period; the strobe is steered to the widest opening. At the strobe the soft
value is recomputed with that bit's own noise when the tones carry more energy than expected (impulses). ★ 12-02: 25 such bits in
a row (250 ms; a crash is 20-200 ms) are a new level, not an impulse — the trackers start afresh on it. Without that,
a station keying up out of the noise (live 518 kHz, between slots) left the trackers on the noise for good: soft bits
~0, no lock, nothing filed on Stuart's RX888 from the first clean-room build (vibeserver/test-bgdecode §6a). Character
phase: 7 phases × DX/RX parity × 2 polarities, each scored with soft evidence — log-likelihood that a word repeats
the VALID word 35 elements back, or that phasing-1 / α sit in the right positions — and a small penalty per invalid
word; lock at a score of 16 and 6 clear of the rest; another phase takes over only when 8 ahead. FEC at the RX copy:
agreeing valid copies; a copy that reads as phasing next to a real character is a misread; otherwise the most likely
of the 35 words (plus the phasing pair while phasing) over the summed soft values, '_' on a tie, nothing in phasing.
A quality gate (the share of agreeing pairs, < 7 %) stops printing guesswork. Counts, onMessageEnd, 5 s shift reset,
FIGS-bell → apostrophe, backfill at a mid-message lock, as before. SNR: per bit, the ON tone (and its mirror image
for real input) is fitted by least squares over a window inside the bit; the fit gives the tone and the residual the
noise, both calibrated exactly from the actual filters (±0.2 dB from −8 to +60 dB in 3 kHz).

## Measured (same Mac, old decoder as a black box; tools/rtty-bench)

NAVTEX CER %, mean of seeds 0 1 2 (`navtex_bench.sh`):

| condition | old | new |
|---|---|---|
| clean 15 dB | 0.2 | 0.3 |
| SNR 0 dB | 0.2 | 0.3 |
| SNR −3 dB | 0.5 | 0.3 |
| SNR −6 dB | 28.1 | 16.2 |
| SNR −9 dB | 99.8 | 100.0 |
| bursts 20/min +20 dB, 15 dB | 0.6 | 0.4 |
| fade 12 dB + bursts, 15 dB | 0.3 | 0.6 |
| fade 20 dB, 6 dB | 6.0 | 1.8 |
| mistune +15 Hz, 3 dB | 0.2 | 0.3 |
| mistune −30 Hz, 6 dB | 0.2 | 0.3 |
| mistune +50 Hz, −3 dB | 8.8 | 0.3 |
| mistune −50 Hz, −3 dB | 8.8 | 0.3 |
| clock +0.05 %, 3 dB | 0.2 | 0.2 |
| join mid-message, 6 dB | 0.4 | 0.7 |
| inverted tones, 10 dB | 0.2 | 0.3 |

The 0.1-point rows are the end of the file: the new receiver prints the last character, whose RX copy the synth's
reference leaves out; join mid-message loses one character more before the lock.

Real air:

| recording | measure | old | new |
|---|---|---|---|
| NAVTEX 518 kHz (250 s) | CER against a hand reference | 5.0 % | 2.0 % |
| | headers / IA91 lines (test-navtex.sh) | 6/6, 4/4 | 6/6, 4/4 |
| DWD 4582 kHz, fixed 50/450/rev | edits / decoded | 4.5 % | 1.4 % |
| DWD, AUTO | edits / decoded; full frequency lines | 8.2 %; 4 | 4.6 %; 6 |
| PBB 2474 kHz, AUTO | complete "02A … 26Y" lines | 7 | 7 |

RTTY synthetic (synth_rtty.py, edits / decoded, seeds 0 / 1): DWD 1 dB 1.3/1.9 → 1.3/0.9; DWD 20 dB fades at 15 dB
0.9/1.3 → 0.7/0.9; at 8 dB 62/60 → 21/11; ham 45/170 20 dB fades at 10 dB 17/14 → 7.3/2.7; the clean rows equal.
ASCII (synth_ascii.py at 48 kHz, edits / decoded): 8N2 600 Bd 850 Hz 10.5 → 0.3 %, 7N1 300 Bd 5.6 → 0.3 %.
Server suites: test-rtty-skimmer's bench windows 10/10, 30/30, 10/10, 30/30 (as before); test-balloon 134/134;
test-bench-decoders dec_rtty 0.078 → 0.005 %, dec_navtex 0.184 → 0.012 %, dec_rttyauto 0.577 → 0.12 %, dec_balloon
0.551 → 0.44 % of a core.

The −9 dB row is no copy for either (the new one prints a few characters); fade + bursts is 0.3 points worse on
one seed of three.

CPU, % of one core (process loop only, real recordings):

| decoder | old, M5 | new, M5 NEON | new, M5 scalar | new, i5-11300H SSE2 | new, i5 scalar |
|---|---|---|---|---|---|
| NAVTEX 48 kHz | 0.084 | 0.013 | 0.023 | 0.052 | 0.059 |
| RTTY 50/450 fixed | 0.053 | 0.005 | 0.011 | 0.013 | 0.019 |
| RTTY AUTO (12 candidates, DWD) | 0.56 | 0.097 | 0.167 | 0.28 | 0.34 |
| ASCII 8N1 300 Bd @ 12 kHz | 0.015 | 0.012 | 0.016 | 0.056 | 0.060 |

(The old decoder could not be built on the Lenovo without its source, which the clean room forbids; RTTY AUTO's own
spectrum and synchronous-FSK check, unchanged, are part of its figure.)

SIMD: the NEON (AArch64 on the Mac; ARMv7 `-mfpu=neon-vfpv4` under qemu-arm, Cortex-A7), SSE2 (Lenovo) and scalar
bodies agree within float tolerance, and the whole decoders print byte-identical text on all three recordings on
arm64 NEON, ARMv7 NEON and scalar, x86-64 SSE2 and scalar. Also compiled with the NDK for armeabi-v7a, arm64-v8a,
x86 and x86_64. The iOS prebuilt library needs `modules/vibe-local-sdr/build_ios.sh` to pick up the new sources.
