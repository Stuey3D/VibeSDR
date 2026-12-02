# VibeSDR's own SSTV receiver (`decoders/sstv_rx.{h,cpp}`, `sstv_kernels.h`) — b101 SSTV v2

Branch `b101-sstv-v2` (from `rx888-play` ac804e153), 2026-12-02. A rewrite of the SSTV decoder **for performance** —
weak-signal reception, line alignment and CPU — not for licence reasons (the old decoder derived from slowrx, ISC; see
`CLEAN-WEFAX-SSTV.md`). It was to replace the old one only if better; the measurements below are why it does.

| Was | Now |
|---|---|
| `decoders/sstv_decoder.{h,cpp}` (+ PFFFT, a video thread of its own) | **deleted** → `decoders/sstv_rx.h`, `sstv_rx.cpp`, `sstv_kernels.h` (synchronous, no FFT library) |
| `tools/sstv_bench.cpp` (its own transmitter) | `tools/sstv_synth.h` (every mode, mistuning, fading) + the bench (PSNR, bar-edge slant/offset, CPU) |
| — | `vibeserver/test-sstv-kernels.cpp`, `scripts/test-sstv-simd.sh` (NEON / SSE2 / scalar parity) |

Callers unchanged apart from the include (`vibe_decoder_host.h`, `local_sdr_shim.cpp`, `vibe_benchmark_decoders.h`, the
tools and `test-sstv-quality`); build lists: both CMakeLists, `build_ios.sh` (not run), `run-tests.sh`.

## Results

"Old" is the untouched rx888-play ac804e153 decoder (with its b101 fixes), run as a black box on the same audio.
Images: `~/Desktop/SSTV-compare/` — `real/` (OLD | NEW, 25 pairs), `synthetic/` (TRUTH | OLD | NEW, 90 conditions).

### Summary

| | old | new |
|---|---|---|
| Pictures started at **−6 dB** (VIS + first sixth, 10 draws; M1 / S2 / R36 / PD-120) | 4 / 5 / 4 / 5 | **9 / 10 / 9 / 9** |
| …at −3 dB | 10 / 9 / 10 / 10 | **10 / 10 / 10 / 10** |
| …at 0 dB with Watterson fading (M1 / R36) | 8 / 5 | **10 / 8** |
| SSIM at 10 dB (M1 / S2 / R36 / PD-120) | 0.56 / 0.56 / 0.44 / 0.33 | **0.69 / 0.62 / 0.52 / 0.41** |
| SSIM at 0 dB (M1 / S2 / R36 / PD-120) | 0.31 / 0.22 / 0.19 / 0.12 | **0.39 / 0.32 / 0.25 / 0.18** |
| Live picture's slant, sender ±300–500 ppm (test-sstv-quality, 38 cases) | up to 199 px, mean 40 | **up to 3.2 px, mean 0.4** |
| Finished picture's worst slant or offset (same) | 0.83 px | **0.30 px** |
| Joined part-way, sender +350 ppm (M1 / S2 / PD-120 at 15 dB, SSIM) | 0.33 / 0.31 / 0.20 (sheared 87–232 px) | **0.85 / 0.77 / 0.57** |
| Real 20 m recordings (15 + 90 min): the 15 whole transmissions | 14 (one shifted and wrapped) + 1 begun 82 lines late | **15** |
| False starts: band noise 20 min, NAVTEX 2 h, FT8 1 h, MSF, DCF77, 2 WEFAX | 0 | **0** |
| CPU, decoding (Mac M5, NEON) | 0.76 % of a core | **0.09 %** |
| CPU, decoding (Lenovo i5-11300H, SSE2 / scalar) | 1.66 % | **0.27 % / 0.34 %** |
| CPU, waiting on band noise (Mac / Lenovo) | 0.12 % / 0.36 % | **0.06 % / 0.20 %** |
| Peak memory, bench decoding M1 / P7 (whole process) | 89 / 277 MB | **68 / 232 MB** |

Where the old one is still ahead:
- **The slow modes at 0–6 dB by SSIM** (Scottie DX, Wraase SC-2 180, Scottie S1: e.g. SDX at 3 dB 0.81 → 0.64): the
  new leaves single-pixel speckle on flat colour where the old's longer windows give a smooth field; the new keeps the
  fine detail the old loses (the checker), and its PSNR is higher there (SDX 3 dB 15.5 → 18.3). The speckle is the
  choice Stuart made for SSTV in 2026-10 ("the eye reads through speckle, not streaks"); a per-mode minimum window is the
  knob if he wants it smoother (`extFor`).
- **PSNR at 0–3 dB on R36, R72, PD** (SSIM is higher for the new there).
- **Martin / Scottie under Watterson fading** (M1 at 15 dB SSIM 0.44 → 0.35; S2 at 6 dB 0.16 → 0.10): the new draws
  faded stretches toward mid-grey where the old leaves full-contrast speckle. Robot 36 and PD-120 are better under
  fading (0.21 → 0.25, 0.17 → 0.19).
- Bar colours at 20 dB (test-sstv-quality) read ~1 level further off for S2/M2/PD (noise near the clip points); its
  gate (mean < 8, max < 20) passes.

### Real recordings (Stuart's RX888 via UberSDR, 14.230 MHz USB, 12 kHz; 2026-10-05)

| recording | start | mode | old lines | new lines | image |
|---|---|---|---|---|---|
| sstv14230_1937 | 21 s | Scottie S2 | 256 | 256 | real_sstv14230_1937_00021_ScottieS2.png |
| sstv14230_1937 | 122 s | Scottie S2 | 256 | 256 | real_sstv14230_1937_00122_ScottieS2.png |
| sstv14230_1937 | 349 s | Scottie S2 | 256 | 256 | real_sstv14230_1937_00348_ScottieS2.png |
| sstv14230_1937 | 430 s | Scottie S2 | 256 | 256 | real_sstv14230_1937_00430_ScottieS2.png |
| sstv14230_1937 | 966 s | Robot 36 | 240 | 240 | real_sstv14230_1937_00966_Robot36.png |
| sstv14230_1937 | 1083 s | Robot 36 | 240 | 240 | real_sstv14230_1937_01082_Robot36.png |
| sstv14230_1937 | 1342 s | Scottie S1 | — | 68 | real_sstv14230_1937_01342_ScottieS1.png |
| sstv14230_1937 | 2572 s | Robot 36 | 74 | — | real_sstv14230_1937_02571_Robot36.png |
| sstv14230_1937 | 2582 s | Robot 36 | 240 | 240 | real_sstv14230_1937_02581_Robot36.png |
| sstv14230_1937 | 2641 s | Robot 36 | 240 | 240 | real_sstv14230_1937_02640_Robot36.png |
| sstv14230_1937 | 2920 s | Robot 36 | — | 240 | real_sstv14230_1937_02920_Robot36.png |
| sstv14230_1937 | 3050 s | Robot 36 | — | 114 | real_sstv14230_1937_03049_Robot36.png |
| sstv_14230_1638 | 20 s | Martin M2 | 46 | — | real_sstv_14230_1638_00019_MartinM2.png |
| sstv_14230_1638 | 32 s | Scottie S2 | 256 | 256 | real_sstv_14230_1638_00031_ScottieS2.png |
| sstv_14230_1638 | 115 s | PD-50 | 256 | 256 | real_sstv_14230_1638_00115_PD-50.png |
| sstv_14230_1638 | 306 s | Martin M2 | 256 | — | real_sstv_14230_1638_00305_MartinM2.png |
| sstv_14230_1638 | 306 s | Martin M2 | 256 | 256 | real_sstv_14230_1638_00306_MartinM2.png |
| sstv_14230_1638 | 374 s | PD-50 | 92 | 80 | real_sstv_14230_1638_00373_PD-50.png |
| sstv_14230_1638 | 503 s | Scottie DX | — | 15 | real_sstv_14230_1638_00503_ScottieDX.png |
| sstv_14230_1638 | 526 s | Scottie S1 | 70 | — | real_sstv_14230_1638_00526_ScottieS1.png |
| sstv_14230_1638 | 556 s | PD-50 | 174 | 256 | real_sstv_14230_1638_00556_PD-50.png |
| sstv_14230_1638 | 608 s | Scottie S2 | 256 | 254 | real_sstv_14230_1638_00607_ScottieS2.png |
| sstv_14230_1638 | 702 s | Scottie S2 | 256 | 256 | real_sstv_14230_1638_00702_ScottieS2.png |
| sstv_14230_1638 | 799 s | Scottie S2 | 256 | 256 | real_sstv_14230_1638_00799_ScottieS2.png |
| sstv_14230_1638 | 920 s | Pasokon P7 | — | 17 | real_sstv_14230_1638_00919_PasokonP7.png |

- **New only, whole:** PD-50 at 556 s (HA7BJ — the old began 174 lines late, so its picture is the bottom half drawn at
  the top); Scottie S2 at 702 s (the old's is shifted and wrapped). Every other whole picture both found; side by side
  the new is cleaner on the weak ones (less streaking, the colours held) and the same on the strong ones.
- **Short or faint, either decoder:** the old's M2 at 20 s (46 noise lines), S1 at 526 s (70), R36 at 2572 s (74 — a
  header whose picture never came) and a duplicate M2 at 306 s; the new's S1 at 1342 s (68 lines), R36 at 2920 s and
  3050 s (real headers, pictures too faint to show anything), and Scottie DX at 503 s / P7 at 920 s (15–17 lines, found by
  their sync trains, blank).
- The 2026-11-28 recording (90 min, band closing): no picture, either decoder.

### Synthetic (`tools/sstv_synth.h` → both decoders → `tools/sstv_bench.cpp`)

The default card (eight bars over a 2–6 px checker), 12 kHz, noise band-limited to 300–2700 Hz, SNR in 2500 Hz. The
bar-edge slant/offset columns are meaningful only above ~6 dB (below, the edge finder itself fails on both).

Pictures started (VIS + the first sixth of the frame), 10 draws each (started, right mode — old → new)

| mode | SNR | shift | fade | old | new |
|---|---|---|---|---|---|
| M1 | 6 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| M1 | 3 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| M1 | 0 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| M1 | -3 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| M1 | -6 dB | 0 | 0 | 4/10 (4/10) | 9/10 (9/10) |
| M1 | -9 dB | 0 | 0 | 0/10 (0/10) | 0/10 (0/10) |
| S2 | 6 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| S2 | 3 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| S2 | 0 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| S2 | -3 dB | 0 | 0 | 9/10 (9/10) | 10/10 (10/10) |
| S2 | -6 dB | 0 | 0 | 5/10 (5/10) | 10/10 (10/10) |
| S2 | -9 dB | 0 | 0 | 0/10 (0/10) | 0/10 (0/10) |
| R36 | 6 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| R36 | 3 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| R36 | 0 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| R36 | -3 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| R36 | -6 dB | 0 | 0 | 4/10 (4/10) | 9/10 (9/10) |
| R36 | -9 dB | 0 | 0 | 0/10 (0/10) | 0/10 (0/10) |
| PD120 | 6 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| PD120 | 3 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| PD120 | 0 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| PD120 | -3 dB | 0 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| PD120 | -6 dB | 0 | 0 | 5/10 (5/10) | 9/10 (9/10) |
| PD120 | -9 dB | 0 | 0 | 0/10 (0/10) | 0/10 (0/10) |

…at 0 dB, receiver mistuned ±50 Hz (started, right mode — old → new)

| mode | SNR | shift | fade | old | new |
|---|---|---|---|---|---|
| M1 | 0 dB | -50 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| M1 | 0 dB | 50 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| S2 | 0 dB | -50 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| S2 | 0 dB | 50 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| R36 | 0 dB | -50 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| R36 | 0 dB | 50 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| PD120 | 0 dB | -50 | 0 | 10/10 (10/10) | 10/10 (10/10) |
| PD120 | 0 dB | 50 | 0 | 10/10 (10/10) | 10/10 (10/10) |

…two-path Watterson fading (0.5 Hz, 1 ms) (started, right mode — old → new)

| mode | SNR | shift | fade | old | new |
|---|---|---|---|---|---|
| M1 | 6 dB | 0 | 1 | 10/10 (10/10) | 10/10 (9/10) |
| M1 | 0 dB | 0 | 1 | 8/10 (8/10) | 10/10 (10/10) |
| S2 | 6 dB | 0 | 1 | 10/10 (10/10) | 10/10 (10/10) |
| S2 | 0 dB | 0 | 1 | 10/10 (10/10) | 10/10 (10/10) |
| R36 | 6 dB | 0 | 1 | 10/10 (10/10) | 10/10 (10/10) |
| R36 | 0 dB | 0 | 1 | 5/10 (5/10) | 8/10 (8/10) |
| PD120 | 6 dB | 0 | 1 | 10/10 (10/10) | 10/10 (10/10) |
| PD120 | 0 dB | 0 | 1 | 10/10 (10/10) | 10/10 (10/10) |

Picture quality vs SNR (in 2500 Hz), 0 ppm — PSNR dB / SSIM (luma) against the clean card after the best integer alignment; slant = the bar edge's lean over the frame, offset = where it sits (px); `—` = no picture or wrong size

| mode | snr | PSNR old → new | SSIM old → new | slant old / new | offset old / new |
|---|---|---|---|---|---|
| M1 | 30 | 18.6 → 23.9 | 0.878 → 0.957 | 0.02 / 0.09 | 0.23 / 0.06 |
| M1 | 20 | 13.0 → 22.4 | 0.699 → 0.876 | 0.04 / 0.01 | 0.24 / 0.04 |
| M1 | 10 | 12.9 → 19.2 | 0.562 → 0.687 | 0.05 / -0.06 | 0.27 / 0.07 |
| M1 | 6 | 13.0 → 16.6 | 0.558 → 0.589 | 0.18 / -2.17 | 0.26 / -5.81 |
| M1 | 3 | 13.8 → 13.4 | 0.566 → 0.496 | 16.23 / -6.35 | -7.94 / -34.64 |
| M1 | 0 | 10.3 → 10.1 | 0.310 → 0.392 | -8.43 / -7.90 | -27.23 / -66.47 |
| M2 | 30 | 13.5 → 17.4 | 0.710 → 0.874 | -0.65 / 0.05 | 0.72 / 0.13 |
| M2 | 20 | 13.4 → 16.9 | 0.662 → 0.762 | -0.57 / 0.14 | 0.72 / 0.14 |
| M2 | 10 | 12.7 → 14.7 | 0.497 → 0.575 | -0.53 / 0.18 | 0.75 / 0.08 |
| M2 | 6 | 12.2 → 13.4 | 0.453 → 0.474 | -0.02 / 2.12 | 1.21 / -4.95 |
| M2 | 3 | 11.2 → 11.6 | 0.368 → 0.382 | 15.49 / 35.44 | -3.71 / -25.83 |
| M2 | 0 | 9.4 → 9.2 | 0.165 → 0.276 | 5.15 / 23.29 | -20.14 / -57.03 |
| S1 | 30 | 20.6 → 23.1 | 0.902 → 0.953 | -0.01 / 0.15 | -0.08 / 0.04 |
| S1 | 20 | 20.2 → 21.8 | 0.846 → 0.867 | -0.01 / 0.21 | -0.08 / 0.04 |
| S1 | 10 | 17.5 → 18.8 | 0.683 → 0.673 | 0.19 / 0.02 | 0.09 / -0.03 |
| S1 | 6 | 15.4 → 16.4 | 0.641 → 0.582 | 0.12 / 10.15 | 0.07 / -5.99 |
| S1 | 3 | 13.5 → 13.7 | 0.545 → 0.498 | 4.89 / -10.58 | -10.88 / -34.04 |
| S1 | 0 | 10.2 → 10.5 | 0.296 → 0.403 | 2.23 / -2.94 | -33.69 / -64.23 |
| S2 | 30 | 15.3 → 18.9 | 0.785 → 0.904 | 0.05 / 0.03 | -0.15 / 0.14 |
| S2 | 20 | 15.2 → 18.4 | 0.735 → 0.800 | 0.12 / 0.09 | -0.15 / 0.12 |
| S2 | 10 | 13.9 → 15.9 | 0.557 → 0.617 | -0.06 / -0.13 | 0.18 / 0.18 |
| S2 | 6 | 12.8 → 14.4 | 0.514 → 0.521 | 0.14 / 1.10 | 0.20 / -4.04 |
| S2 | 3 | 11.7 → 12.4 | 0.417 → 0.429 | 26.20 / -1.78 | -4.94 / -28.67 |
| S2 | 0 | 9.7 → 9.7 | 0.215 → 0.326 | 18.52 / 3.10 | -18.25 / -58.94 |
| SDX | 30 | 27.7 → 31.6 | 0.970 → 0.989 | 0.00 / 0.01 | 0.04 / 0.02 |
| SDX | 20 | 25.7 → 27.7 | 0.917 → 0.962 | -0.01 / 0.01 | 0.06 / 0.00 |
| SDX | 10 | 21.8 → 23.3 | 0.829 → 0.847 | -0.08 / 0.20 | 0.19 / 0.03 |
| SDX | 6 | 18.9 → 21.8 | 0.831 → 0.764 | -0.00 / 0.07 | 0.18 / 0.00 |
| SDX | 3 | 15.5 → 18.3 | 0.807 → 0.639 | 0.15 / -6.33 | 0.28 / -14.34 |
| SDX | 0 | 10.7 → 11.6 | 0.542 → 0.453 | 7.06 / 3.43 | -10.07 / -66.70 |
| R36 | 30 | 15.3 → 18.6 | 0.787 → 0.876 | 0.59 / 0.49 | -0.27 / 0.10 |
| R36 | 20 | 14.8 → 17.6 | 0.662 → 0.715 | 0.60 / 0.58 | -0.25 / 0.13 |
| R36 | 10 | 12.4 → 13.9 | 0.443 → 0.517 | 0.53 / 0.26 | -0.45 / 0.15 |
| R36 | 6 | 11.1 → 11.8 | 0.347 → 0.428 | 0.83 / -11.81 | -16.30 / -22.77 |
| R36 | 3 | 10.7 → 9.4 | 0.318 → 0.347 | -3.58 / -7.20 | -13.19 / -53.19 |
| R36 | 0 | 8.9 → 7.8 | 0.190 → 0.251 | 19.21 / 6.49 | -29.12 / -67.25 |
| R72 | 30 | 20.1 → 22.4 | 0.885 → 0.927 | -0.82 / -0.78 | -0.24 / -0.03 |
| R72 | 20 | 18.2 → 20.7 | 0.750 → 0.786 | -2.08 / -0.87 | 0.31 / -0.03 |
| R72 | 10 | 14.7 → 16.1 | 0.563 → 0.573 | -1.95 / -1.09 | 0.20 / -0.02 |
| R72 | 6 | 12.7 → 13.3 | 0.470 → 0.496 | 6.53 / 42.83 | -13.99 / -25.01 |
| R72 | 3 | 11.8 → 10.3 | 0.416 → 0.416 | 12.40 / 15.47 | -17.81 / -57.61 |
| R72 | 0 | 9.7 → 8.5 | 0.286 → 0.327 | -39.84 / -8.50 | -40.09 / -69.76 |
| PD50 | 30 | 16.0 → 19.4 | 0.802 → 0.883 | -0.05 / -0.04 | -0.15 / 0.02 |
| PD50 | 20 | 15.2 → 18.1 | 0.663 → 0.718 | -0.07 / -0.07 | 0.14 / -0.01 |
| PD50 | 10 | 12.8 → 13.9 | 0.456 → 0.519 | -0.16 / -0.30 | 0.16 / -0.00 |
| PD50 | 6 | 11.1 → 11.6 | 0.341 → 0.433 | 5.67 / -12.26 | -9.95 / -24.06 |
| PD50 | 3 | 10.8 → 9.4 | 0.315 → 0.352 | 2.72 / 6.55 | -12.24 / -57.10 |
| PD50 | 0 | 9.1 → 7.5 | 0.188 → 0.220 | -19.80 / -7.22 | -43.01 / -69.30 |
| PD120 | 30 | 13.4 → 15.6 | 0.678 → 0.804 | 0.03 / 0.13 | -0.24 / 0.03 |
| PD120 | 20 | 13.0 → 15.1 | 0.537 → 0.629 | -0.04 / -0.00 | -0.22 / 0.01 |
| PD120 | 10 | 11.5 → 12.2 | 0.330 → 0.410 | 1.60 / 16.63 | -0.43 / -7.70 |
| PD120 | 6 | 10.4 → 10.5 | 0.236 → 0.323 | -14.40 / 13.62 | -41.42 / -72.30 |
| PD120 | 3 | 10.1 → 8.7 | 0.205 → 0.252 | -52.53 / -3.15 | -45.40 / -125.45 |
| PD120 | 0 | 8.8 → 7.1 | 0.120 → 0.176 | 21.91 / -2.06 | -92.96 / -146.39 |
| P3 | 30 | 13.8 → 16.4 | 0.715 → 0.857 | -0.01 / -0.03 | -0.00 / -0.05 |
| P3 | 20 | 13.7 → 16.2 | 0.660 → 0.752 | 0.01 / -0.00 | -0.00 / -0.05 |
| P3 | 10 | 12.2 → 14.3 | 0.439 → 0.541 | 0.11 / -0.03 | 0.52 / -0.06 |
| P3 | 6 | 11.9 → 13.1 | 0.412 → 0.440 | 1.19 / 1.55 | 0.48 / -18.09 |
| P3 | 3 | 11.0 → 11.2 | 0.328 → 0.344 | -10.46 / -13.45 | -20.99 / -75.73 |
| P3 | 0 | 9.6 → 8.9 | 0.161 → 0.244 | 2.87 / 2.11 | -52.41 / -135.02 |
| SC2-180 | 30 | 28.3 → 23.5 | 0.928 → 0.966 | -0.00 / 0.04 | 0.02 / 0.14 |
| SC2-180 | 20 | 26.6 → 22.2 | 0.874 → 0.918 | -0.04 / 0.06 | 0.02 / 0.15 |
| SC2-180 | 10 | 21.6 → 20.8 | 0.729 → 0.782 | -0.04 / 0.08 | 0.04 / 0.13 |
| SC2-180 | 6 | 19.0 → 18.6 | 0.724 → 0.672 | 0.03 / 0.04 | 0.07 / 0.20 |
| SC2-180 | 3 | 15.7 → 14.8 | 0.622 → 0.536 | -4.62 / -0.03 | -12.51 / -41.01 |
| SC2-180 | 0 | 12.1 → 11.7 | 0.453 → 0.456 | 31.38 / -4.25 | -34.12 / -66.09 |

CPU (decoder only, process time): old 0.759 % of a core (decoder, process time over 8267 s of audio) · new 0.091 % of a core (decoder, process time over 8267 s of audio)

Mistuned ±50 Hz at 10 dB — PSNR dB / SSIM (luma) against the clean card after the best integer alignment; slant = the bar edge's lean over the frame, offset = where it sits (px); `—` = no picture or wrong size

| mode | snr | shift | PSNR old → new | SSIM old → new | slant old / new | offset old / new |
|---|---|---|---|---|---|---|
| M1 | 10 | -50 | 12.9 → 19.3 | 0.556 → 0.688 | 0.12 / 0.01 | 0.26 / 0.04 |
| M1 | 10 | 50 | 12.9 → 19.1 | 0.567 → 0.684 | 0.11 / 0.14 | 0.27 / 0.04 |
| S2 | 10 | -50 | 13.9 → 16.1 | 0.553 → 0.625 | 0.04 / 0.01 | 0.20 / 0.15 |
| S2 | 10 | 50 | 13.9 → 15.8 | 0.565 → 0.614 | 0.14 / 0.11 | 0.16 / 0.13 |
| R36 | 10 | -50 | 12.3 → 14.0 | 0.434 → 0.519 | -0.43 / -0.56 | -0.36 / 0.12 |
| R36 | 10 | 50 | 12.4 → 13.9 | 0.444 → 0.512 | 1.08 / 0.95 | -0.47 / 0.11 |
| PD120 | 10 | -50 | 11.5 → 12.3 | 0.330 → 0.413 | 0.21 / 2.38 | -0.24 / -0.52 |
| PD120 | 10 | 50 | 11.1 → 12.2 | 0.302 → 0.409 | -0.22 / 0.49 | 0.17 / -0.07 |

CPU (decoder only, process time): old 0.761 % of a core (decoder, process time over 758 s of audio) · new 0.117 % of a core (decoder, process time over 758 s of audio)

Sender's clock off −600 / +400 ppm at 10 dB — PSNR dB / SSIM (luma) against the clean card after the best integer alignment; slant = the bar edge's lean over the frame, offset = where it sits (px); `—` = no picture or wrong size

| mode | snr | ppm | PSNR old → new | SSIM old → new | slant old / new | offset old / new |
|---|---|---|---|---|---|---|
| M1 | 10 | -600 | 17.5 → 19.1 | 0.689 → 0.686 | -0.19 / -0.14 | 0.28 / 0.05 |
| M1 | 10 | 400 | 16.8 → 19.2 | 0.678 → 0.686 | -0.13 / -0.00 | 0.33 / 0.07 |
| S2 | 10 | -600 | 13.9 → 16.0 | 0.561 → 0.619 | -0.31 / -0.24 | 0.23 / 0.10 |
| S2 | 10 | 400 | 12.6 → 16.0 | 0.503 → 0.622 | 0.17 / -0.04 | 0.16 / 0.08 |
| R36 | 10 | -600 | 11.3 → 13.9 | 0.376 → 0.515 | 1.88 / 0.24 | -0.56 / -0.05 |
| R36 | 10 | 400 | 12.2 → 13.8 | 0.425 → 0.512 | -1.02 / 0.46 | -0.19 / 0.06 |
| PD120 | 10 | -600 | 11.2 → 12.2 | 0.310 → 0.411 | 1.06 / 5.07 | -0.19 / -6.57 |
| PD120 | 10 | 400 | 11.3 → 12.2 | 0.318 → 0.410 | 0.31 / -2.36 | 0.20 / -0.36 |

CPU (decoder only, process time): old 0.755 % of a core (decoder, process time over 758 s of audio) · new 0.119 % of a core (decoder, process time over 758 s of audio)

Watterson fading at 15 and 6 dB — PSNR dB / SSIM (luma) against the clean card after the best integer alignment; slant = the bar edge's lean over the frame, offset = where it sits (px); `—` = no picture or wrong size

| mode | snr | fade | PSNR old → new | SSIM old → new | slant old / new | offset old / new |
|---|---|---|---|---|---|---|
| M1 | 15 | 1 | 10.5 → 10.1 | 0.436 → 0.345 | -3.23 / -2.52 | -0.68 / -1.15 |
| M1 | 6 | 1 | 9.7 → 9.0 | 0.292 → 0.240 | -2.68 / 24.97 | -16.88 / -33.39 |
| S2 | 15 | 1 | 9.7 → 9.5 | 0.313 → 0.263 | 4.19 / -0.37 | 0.00 / -1.14 |
| S2 | 6 | 1 | 8.9 → 8.3 | 0.160 → 0.102 | -12.01 / -10.77 | -8.74 / -26.76 |
| R36 | 15 | 1 | 8.9 → 8.6 | 0.211 → 0.245 | -25.90 / -17.99 | -7.99 / -5.48 |
| R36 | 6 | 1 | 7.8 → 7.1 | 0.090 → 0.133 | -13.65 / 28.58 | -33.37 / -48.10 |
| PD120 | 15 | 1 | 9.2 → 8.8 | 0.165 → 0.186 | -2.74 / -4.24 | -37.63 / -34.31 |
| PD120 | 6 | 1 | 8.0 → 7.5 | 0.071 → 0.100 | 64.36 / 84.37 | -74.03 / -105.17 |

CPU (decoder only, process time): old 0.768 % of a core (decoder, process time over 758 s of audio) · new 0.117 % of a core (decoder, process time over 758 s of audio)

Joined part-way (no VIS, the first 64 rows gone), 0 / 350 ppm — PSNR dB / SSIM (luma) against the clean card after the best integer alignment; slant = the bar edge's lean over the frame, offset = where it sits (px); `—` = no picture or wrong size

| mode | snr | ppm | PSNR old → new | SSIM old → new | slant old / new | offset old / new |
|---|---|---|---|---|---|---|
| M1 | 15 | 0 | 17.3 → 18.3 | 0.851 → 0.852 | 0.22 / 0.41 | 0.07 / 0.05 |
| M1 | 6 | 0 | 13.9 → 15.5 | 0.723 → 0.742 | -1.18 / -14.58 | 0.66 / 1.21 |
| M1 | 15 | 350 | 7.7 → 18.3 | 0.329 → 0.853 | -87.42 / 0.27 | -10.71 / 0.03 |
| M1 | 6 | 350 | 8.1 → 15.8 | 0.302 → 0.743 | -87.35 / 3.43 | -10.48 / -0.16 |
| S2 | 15 | 0 | 12.7 → 15.4 | 0.684 → 0.773 | 0.19 / 0.20 | -0.49 / 0.14 |
| S2 | 6 | 0 | 11.9 → 13.4 | 0.586 → 0.653 | -1.33 / -8.67 | 1.98 / -5.80 |
| S2 | 15 | 350 | 8.0 → 15.3 | 0.312 → 0.773 | -90.21 / -0.41 | -10.60 / 0.18 |
| S2 | 6 | 350 | 8.4 → 13.1 | 0.279 → 0.646 | -90.73 / -0.67 | -10.29 / 0.22 |
| PD120 | 15 | 0 | 11.8 → 13.3 | 0.477 → 0.574 | 0.22 / 0.32 | -0.18 / 0.02 |
| PD120 | 6 | 0 | 9.8 → 10.3 | 0.269 → 0.411 | 43.30 / 71.84 | -36.97 / -66.52 |
| PD120 | 15 | 350 | 7.1 → 13.3 | 0.203 → 0.573 | -232.10 / -0.03 | -40.39 / 0.08 |
| PD120 | 6 | 350 | 7.2 → 10.3 | 0.126 → 0.411 | -82.49 / -8.29 | -65.01 / -65.16 |

CPU (decoder only, process time): old 0.829 % of a core (decoder, process time over 1079 s of audio) · new 0.125 % of a core (decoder, process time over 1079 s of audio)

Band noise alone, old: 0 picture starts in 1200 s (0.00 / hour); 0 decodes begun, 0 dropped as no picture; CPU 0.120 % of a core

Band noise alone, new: 0 picture starts in 1200 s (0.00 / hour); 0 decodes begun, 0 dropped as no picture; CPU 0.060 % of a core

### SIMD

| check | result |
|---|---|
| `test-sstv-kernels` (Mac, NEON): lagProduct / syncScore / pixelValues / toneBank / expNeg vs double references | ≤ 5e-7 / 5e-6 / 1.3e-3 grey / 6e-5 relative / 9e-5 relative |
| `scripts/test-sstv-simd.sh`, Mac (NEON vs scalar build), S2 at 6 dB + PD-120 at 20 dB | events identical; 164 of 1 198 080 pixels differ, by 1 |
| the same on the Lenovo (SSE2 vs scalar, x86-64) | events identical; 128 of 1 198 080 differ, by 1 |
| armv7 (32-bit NEON via `neon_compat.h`) | `sstv_rx.cpp` and the test compile (`-fsyntax-only`, Xcode clang, iOS SDK); not run |

### Tests

`VIBE_TESTS="test-sstv-quality test-sstv-kernels test-decoder-hosts test-decoder-hardening test-bgdecode
test-gallery-snr-taps test-bench-decoders" scripts/run-tests.sh`: 7 passed (the benchmark's `dec_sstv` row 0.10 % of a
core), plus `scripts/test-sstv-simd.sh`. test-sstv-quality passes unchanged (227 assertions: geometry, colour, ONE
`complete` with the corrected picture, the live picture's start). The full suite was not run (the brief: a quick test
build).


## Design

**Front end.** int16 → float → a Kaiser-windowed (β 6, 4 ms) analytic band-pass, 600–2800 Hz, evaluated at every D-th
input sample (D = round(fs / 12 kHz)) → z at ~12 kHz, normalised by a power average that rises in 20 ms and falls over
3 s (a picture out of quiet band noise is 20–30 dB up on it; a slow average let the int16 store clip for seconds). z is
**stored** (int16 pairs, 4 bytes a sample) for the whole picture, so it can be re-laid at any time on any line clock.

**The noise's own lag product.** Band-passed noise is correlated sample to sample; its lag product averages to N·r
(r = the filter's normalised autocorrelation at that lag, ≈ 0.9 e^{jω₁₇₀₀}) and pulls every frequency reading toward
1700 Hz — at 10 dB a picture lost ~7 % of its contrast, a sync pulse read hundreds of Hz high at 0 dB. The noise power
is measured as the signal comes in (the M2M4 moment estimator for a constant-envelope signal in Gaussian noise, per
128 samples, kept in input units so it survives the AGC's jumps) and N·r is subtracted from every window sum before its
angle.

**VIS (the mode header).** Every 1 ms frame, the signal is mixed down 1500 Hz, summed by four, and taken into the DFT
of 57 tones (940–2060 Hz, 20 Hz apart), cumulatively — any element's share of energy at any tone is two look-ups. For a
start bit at each 1 ms step, at each mistuning on the grid (±140 Hz), the header scores the **weakest** of: the leader's
share at 1900 Hz (nine 30 ms blocks), the start and stop bits' at 1200 Hz, and the bits' at 1100 or 1300 Hz — each the
matched filter of its tone over the element. A leader alone (the header read nine bits early) scores nothing. The
mistuning is refined by a parabola through the leader's energy. Soft bits (share at 1100 − share at 1300) are decoded
by **maximum likelihood over the valid codes** (every mode, both parities for Robot 12 B/W), and must spell a mode with
≥ 70 % of their weight (a steady 1100/1300 Hz tone reads "all zeros"). The candidates within reach go to the sync
train, which settles a bit read wrong (the b98 Robot-24-read-as-6 case) and same-clock pairs fall to the header.

**Sync score q.** Lag-4 products (1200 vs 1500 Hz are 0.63 rad apart at lag 4, 0.16 at lag 1), noise-debiased, summed
over 2 ms (detection) and 1 ms (timing — inside Martin's 0.572 ms of porch either side, so the picture's own pixels never
move an edge); q = ρ²·clamp((1350 + Δ − f)/150, −1, 1), ρ the coherence: +1 on sync, −1 on porch and picture, ~0 on
noise. Each is kept as an int32 prefix sum by 4-sample cells, so a pulse's score anywhere is two interpolated look-ups.

**The line clock: the straight line through the whole sync train.** `fit()` is a grid search over (phase at the middle
line, period) of the mean pulse score over all lines so far — a Hough transform of the train — at steps that move the
outermost line by a quarter pulse, refined by halving; then, on the 1 ms score, the same around the best on a template
that times the pulse by its **trailing edge** (pulse's second half against the 1500 Hz porch after it) wherever there is
a porch: the leading edge follows the picture's last pixel, and how fast the estimate crosses from white or from black
differs by a sample — on the bar card enough to read a 3 ppm slant into a picture with none. During the picture the clock
is re-fitted every 8–16 lines and later lines follow it; at the end it is fitted once more over all lines (±2000 ppm),
and the picture is re-laid if any line moves by more than 0.3 px. A clock error under half a pixel over the frame is
not applied (the picture is shifted, never sheared — the ca092485 gate).

**Starting, holding, ending.** A picture starts when its first lines' train stands out from the same lines read at 24
other phases: z ≥ 6 (line 0, the header's end, is every mode's and is left out). Its lines are held while a weak train
builds — up to ~18 s — so a picture begun on less never fades into a black frame. With no header, a picture is found by
folding the last 14 s of q at each long-line mode's period (±1200 ppm): z ≥ 7.5, 3 above the next peak, and ≥ 75 % of
the lines' signal in the picture band; never for Robot 36/24 or the B/W modes (NAVTEX's characters and FT8's symbols fold
into 67–200 ms trains). It ends when its pulses stop (~3 s for a picture whose pulses stood clear; ~8 s of nothing or
~16 s of too little for a weak one, which otherwise splits into pieces), at a new header (unless its own train runs
straight through it), or at the end of the frame.

**Pixels.** Each pixel is the angle of Σ lag-1 products over exactly its own slice of the line where the fitted clock
puts it (integrate-and-dump at a fractional pixel clock, weighted by signal power — no click where |z| passes near 0).
**Under ~18 dB** each pixel's window is also read against a bank of 20 tones (1400–2350 Hz, 50 Hz apart; a SIMD running
DFT): |C(f)|²/(nN) is the log-likelihood of a tone at f of unknown phase, and the pixel is the **posterior mean** over the
bank, with the lag-product value kept within ±50 Hz of it — the full resolution where the likelihood is sharp, no jump
to full black or white where it is broad (the FM threshold). The window widens a little as the SNR falls, and is never
under 0.33 ms (PD-120 and P3 send pixels shorter than an SSB channel carries as FM). Mistuning is followed from the sync
pulses' own frequency. Colour: GBR / RGB as sent; Robot and PD by BT.601 (Barber's Appendix B scaling); Robot 36's chroma
pairing by its separator tone, voted over the picture.

**Contract kept.** The constructor, `process()`, `pendingSamples()`/`aheadWantedSamples()` (now 0: synchronous), the
seven callbacks, ONE `onComplete` per picture sent **after** any redraw (b101 9817b9739: the gallery saves the corrected
picture), the live picture starting on its sync pulses (the Scottie wrap fix), the status phrases callers and tests look
for, and the 25 modes, names, sizes and indices the old one offered (found by a black-box probe of every VIS code).

## Clean-room statement

- `decoders/sstv_decoder.*` was never opened, read, grepped or diffed. It was copied from git into a scratch folder by
  `git show … > file` (never displayed), compiled with warnings off and used only as a black box: a probe of all 128 VIS
  codes (names, sizes, statuses), `test-sstv-quality --report`, `sstv_bench` and `sstv_harness` on the same audio. **One
  incident:** a first black-box compile lacked an include path and the compiler printed one line of the old header, an
  `#include "fft/kiss_fftr.h"` directive. It informs nothing here.
- No UberSDR, ka9q, QSSTV or MMSSTV source was read. slowrx's `modespec.c` (ISC) was read for the mode list; no value
  was taken from it — every timing here is Barber's or the Handbook's (where they differ from it: Robot 8 B/W 900 lpm,
  Martin M3 = M1's line), and nothing else of slowrx was opened.
- The b101 fix 9817b9739: its commit message was read (`git log`, not the diff) as the contract; its test (ours) runs.
- Interface learned from the callers and tests only (`vibe_decoder_host.h`, `vibe_bgdecode.h` GalleryImageTap,
  `vibe_benchmark_decoders.h`, `DecoderClient.ts`, `tools/sstv_*`, `test-sstv-quality`).

### Sources

- JL Barber (N7CXI), *Proposal for SSTV Mode Specifications*, Dayton SSTV forum, 20 May 2000 — the header, VIS, and the
  Scottie, Martin, Robot 36/72, Wraase SC2-180, Pasokon and PD timings; the BT.601 Y/R-Y/B-Y scaling (Appendix B).
- M. Bruchanov (OK2MNM), *Image Communication on Short Waves* (the SSTV Handbook, 2012), ch. 4 — Martin M3/M4, Robot 24
  colour, Robot B/W 8/12/24, Wraase SC-2 120 (126.175 lpm, R:G:B 2:4:2).
- Textbook DSP: Kaiser windows; the lag-product (autocorrelation) frequency estimator; the M2M4 SNR estimator
  (Matzner 1993; Pauluzzi & Beaulieu, IEEE Trans. Commun. 48(10), 2000); ML decoding over a code book; the likelihood of a
  sinusoid of unknown phase in white noise (Rife & Boorstyn, IEEE Trans. Inf. Theory 20(5), 1974) and its posterior mean;
  the Hough transform (a line fitted by voting over a parameter grid).
- Image metrics: SSIM, Wang, Bovik, Sheikh & Simoncelli, IEEE Trans. Image Proc. 13(4), 2004.
- Project code reused: `vibedsp/simd_internal.h` (dotReal, fastAtan2/fastAtan2q, convI16ToF32 — NEON, SSE2, scalar).
