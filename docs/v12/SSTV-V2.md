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
Images: `~/Desktop/SSTV-compare/` — `real/` (OLD | NEW | NEW-v2, 25 rows), `synthetic/` (TRUTH | OLD | NEW-v2, 90 conditions); "new" in the tables is v2.

### Summary

| | old | new |
|---|---|---|
| Pictures started at **−6 dB** (VIS + first sixth, 10 draws; M1 / S2 / R36 / PD-120) | 4 / 5 / 4 / 5 | **9 / 10 / 9 / 9** |
| …at −3 dB | 10 / 9 / 10 / 10 | **10 / 10 / 10 / 10** |
| …at 0 dB with Watterson fading (M1 / R36) | 8 / 5 | **10 / 8** |
| SSIM at 10 dB (M1 / S2 / R36 / PD-120) | 0.56 / 0.56 / 0.44 / 0.33 | **0.71 / 0.64 / 0.52 / 0.42** |
| PSNR at 10 dB (same) | 12.9 / 13.9 / 12.4 / 11.5 dB | **19.5 / 16.2 / 14.8 / 13.3 dB** |
| SSIM at 0 dB (M1 / S2 / R36 / PD-120) | 0.31 / 0.22 / 0.19 / 0.12 | **0.38 / 0.31 / 0.26 / 0.18** |
| PSNR at 0 dB (same) | 10.3 / 9.7 / 8.9 / 8.8 dB | **11.7 / 11.1 / 9.2 / 8.2 dB** |
| Live picture's slant, sender ±300–500 ppm (test-sstv-quality, 38 cases) | up to 199 px, mean 40 | **up to 3.2 px, mean 0.4** |
| Finished picture's worst slant or offset (same) | 0.83 px | **0.30 px** |
| Joined part-way, sender +350 ppm (M1 / S2 at 15 dB, SSIM) | 0.33 / 0.31 (sheared ~90 px) | **0.86 / 0.78** |
| Real 20 m recordings (15 + 90 min): the 15 whole transmissions | 14 (one shifted and wrapped) + 1 begun 82 lines late | **15** |
| Real recordings: old picture, new none | — | 3, all pure noise strips (below) |
| False starts: band noise 20 min, NAVTEX 2 h, FT8 1 h, MSF, DCF77, 2 WEFAX | 0 | **0** |
| CPU, decoding (Mac M5, NEON) | 0.76 % of a core | **0.10 %** |
| CPU, decoding (Lenovo i5-11300H, SSE2 / scalar) | 1.66 % | **0.27 % / 0.34 %** |
| CPU, waiting on band noise (Mac / Lenovo) | 0.12 % / 0.36 % | **0.06 % / 0.20 %** |
| Peak memory, bench decoding M1 / P7 (whole process) | 89 / 277 MB | **68 / 231 MB** |

Where the old one is still ahead (66 quality rows: 57 better on both PSNR and SSIM; the 9 others below):
- **SSIM on the slow modes at 0–3 dB** (Scottie DX 3 dB 0.81 vs 0.75, 0 dB 0.54 vs 0.49; Martin M1 / Scottie S1 at
  3 dB 0.57 / 0.55 vs 0.52 / 0.52) — PSNR is higher for the new on every one of them (SDX 3 dB 15.5 → 18.7 dB): the old's
  long windows give smooth flat fields, the new keeps the fine detail and a little speckle.
- **PSNR on PD-120 at 0 dB** (8.8 vs 8.2 dB; SSIM 0.12 → 0.18) and **Wraase SC-2 180 at 10–30 dB** (0.6–1.7 dB; SSIM
  higher for the new).
- **Martin / Scottie under Watterson fading, by SSIM** (M1 15 dB 0.44 vs 0.37; S2 6 dB 0.16 vs 0.12; PSNR higher for
  the new on all four); Robot 36 and PD-120 under fading are better on SSIM.

### Picture noise, v2 (Stuart's review of the real side-by-sides, 12-02)

Stuart: the sync, slant and timing are the win; the weak pictures carried heavy colour speckle. v2 (the pixels only —
nothing about starting, timing or ending changed) smooths the COLOUR under 20 dB and keeps brightness sharp, as analogue
TV does: the colour-difference rows (R-Y/B-Y as Robot and PD send them; taken out of R, G, B by BT.601 weights for
Martin, Scottie, Pasokon and Wraase, then put back) get a triangle along the line (radius up to 4 px per 320) and half
of the line above, both growing as the SNR falls to 0 dB; under 10 dB a 3-point median along the line takes out the
single-pixel brightness spikes the FM threshold leaves, without moving an edge. Wraase now times its pulse whole (its
0.5 ms porch was too short to time by: 0.14 px off). Against v1, nearly every synthetic row at ≤ 10 dB improved on PSNR
(e.g. 6 dB: M1 16.6 → 17.2, S2 14.4 → 15.0, R36 11.8 → 13.0, PD-50 11.6 → 13.5 dB) and SSIM (SDX 3 dB 0.64 → 0.75); Scottie DX at 10 dB lost 1.4 dB PSNR (23.3 → 21.9, SSIM 0.85 → 0.86).
`~/Desktop/SSTV-compare/real/` shows OLD | NEW | NEW-v2.

**Old picture, new none** (every real recording): Martin M2 at 20 s (46 lines), Scottie S1 at 526 s (70) and Robot 36 at
2572 s (74, cut short by the next header) — all three pure noise strips, no picture in them (the new rejects their
headers: their sync trains never stand out). The M2 at 305 s that looked missing was the old decoder's own duplicate of
the 306 s picture; the new decodes that picture (both now shown against it).

### Real recordings (Stuart's RX888 via UberSDR, 14.230 MHz USB, 12 kHz; 2026-10-05)

| recording | start | mode | old | new | new-v2 | image |
|---|---|---|---|---|---|---|
| sstv14230_1937 | 21 s | Scottie S2 | 256 | 256 | 256 | real_sstv14230_1937_00021_ScottieS2.png |
| sstv14230_1937 | 122 s | Scottie S2 | 256 | 256 | 256 | real_sstv14230_1937_00122_ScottieS2.png |
| sstv14230_1937 | 349 s | Scottie S2 | 256 | 256 | 256 | real_sstv14230_1937_00348_ScottieS2.png |
| sstv14230_1937 | 430 s | Scottie S2 | 256 | 256 | 256 | real_sstv14230_1937_00430_ScottieS2.png |
| sstv14230_1937 | 966 s | Robot 36 | 240 | 240 | 240 | real_sstv14230_1937_00966_Robot36.png |
| sstv14230_1937 | 1083 s | Robot 36 | 240 | 240 | 240 | real_sstv14230_1937_01082_Robot36.png |
| sstv14230_1937 | 1342 s | Scottie S1 | — | 68 | 68 | real_sstv14230_1937_01342_ScottieS1.png |
| sstv14230_1937 | 2572 s | Robot 36 | 74 | — | — | real_sstv14230_1937_02571_Robot36.png |
| sstv14230_1937 | 2582 s | Robot 36 | 240 | 240 | 240 | real_sstv14230_1937_02581_Robot36.png |
| sstv14230_1937 | 2641 s | Robot 36 | 240 | 240 | 240 | real_sstv14230_1937_02640_Robot36.png |
| sstv14230_1937 | 2920 s | Robot 36 | — | 240 | 240 | real_sstv14230_1937_02920_Robot36.png |
| sstv14230_1937 | 3050 s | Robot 36 | — | 114 | 114 | real_sstv14230_1937_03049_Robot36.png |
| sstv_14230_1638 | 20 s | Martin M2 | 46 | — | — | real_sstv_14230_1638_00019_MartinM2.png |
| sstv_14230_1638 | 32 s | Scottie S2 | 256 | 256 | 256 | real_sstv_14230_1638_00031_ScottieS2.png |
| sstv_14230_1638 | 115 s | PD-50 | 256 | 256 | 256 | real_sstv_14230_1638_00115_PD-50.png |
| sstv_14230_1638 | 306 s | Martin M2 | 256 | 256 | 256 | real_sstv_14230_1638_00305_MartinM2.png |
| sstv_14230_1638 | 306 s | Martin M2 | 256 | 256 | 256 | real_sstv_14230_1638_00306_MartinM2.png |
| sstv_14230_1638 | 374 s | PD-50 | 92 | 80 | 80 | real_sstv_14230_1638_00373_PD-50.png |
| sstv_14230_1638 | 503 s | Scottie DX | — | 15 | 15 | real_sstv_14230_1638_00503_ScottieDX.png |
| sstv_14230_1638 | 526 s | Scottie S1 | 70 | — | — | real_sstv_14230_1638_00526_ScottieS1.png |
| sstv_14230_1638 | 556 s | PD-50 | 174 | 256 | 256 | real_sstv_14230_1638_00556_PD-50.png |
| sstv_14230_1638 | 608 s | Scottie S2 | 256 | 256 | 256 | real_sstv_14230_1638_00607_ScottieS2.png |
| sstv_14230_1638 | 702 s | Scottie S2 | 256 | 256 | 256 | real_sstv_14230_1638_00702_ScottieS2.png |
| sstv_14230_1638 | 799 s | Scottie S2 | 256 | 256 | 256 | real_sstv_14230_1638_00799_ScottieS2.png |
| sstv_14230_1638 | 920 s | Pasokon P7 | — | 17 | 17 | real_sstv_14230_1638_00919_PasokonP7.png |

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
| M1 | 10 | 12.9 → 19.5 | 0.562 → 0.708 | 0.05 / -0.01 | 0.27 / 0.11 |
| M1 | 6 | 13.0 → 17.2 | 0.558 → 0.666 | 0.18 / 0.58 | 0.26 / 0.24 |
| M1 | 3 | 13.8 → 14.7 | 0.566 → 0.523 | 16.23 / -8.75 | -7.94 / -7.72 |
| M1 | 0 | 10.3 → 11.7 | 0.310 → 0.376 | -8.43 / -40.15 | -27.23 / -41.40 |
| M2 | 30 | 13.5 → 17.4 | 0.710 → 0.874 | -0.65 / 0.05 | 0.72 / 0.13 |
| M2 | 20 | 13.4 → 17.0 | 0.662 → 0.762 | -0.57 / 0.14 | 0.72 / 0.14 |
| M2 | 10 | 12.7 → 15.0 | 0.497 → 0.595 | -0.53 / 0.16 | 0.75 / 0.10 |
| M2 | 6 | 12.2 → 13.8 | 0.453 → 0.492 | -0.02 / 0.97 | 1.21 / 0.17 |
| M2 | 3 | 11.2 → 12.5 | 0.368 → 0.386 | 15.49 / 27.09 | -3.71 / -14.74 |
| M2 | 0 | 9.4 → 10.4 | 0.165 → 0.269 | 5.15 / 27.58 | -20.14 / -48.52 |
| S1 | 30 | 20.6 → 23.1 | 0.902 → 0.953 | -0.01 / 0.15 | -0.08 / 0.04 |
| S1 | 20 | 20.2 → 21.8 | 0.846 → 0.867 | -0.01 / 0.21 | -0.08 / 0.04 |
| S1 | 10 | 17.5 → 19.2 | 0.683 → 0.693 | 0.19 / -0.03 | 0.09 / -0.03 |
| S1 | 6 | 15.4 → 16.9 | 0.641 → 0.650 | 0.12 / 1.04 | 0.07 / 0.01 |
| S1 | 3 | 13.5 → 14.9 | 0.545 → 0.516 | 4.89 / -12.14 | -10.88 / -13.57 |
| S1 | 0 | 10.2 → 12.1 | 0.296 → 0.386 | 2.23 / -6.72 | -33.69 / -46.40 |
| S2 | 30 | 15.3 → 18.9 | 0.785 → 0.904 | 0.05 / 0.03 | -0.15 / 0.14 |
| S2 | 20 | 15.2 → 18.5 | 0.735 → 0.800 | 0.12 / 0.09 | -0.15 / 0.12 |
| S2 | 10 | 13.9 → 16.2 | 0.557 → 0.637 | -0.06 / -0.01 | 0.18 / 0.24 |
| S2 | 6 | 12.8 → 14.7 | 0.514 → 0.547 | 0.14 / 0.16 | 0.20 / -0.10 |
| S2 | 3 | 11.7 → 13.3 | 0.417 → 0.429 | 26.20 / 12.57 | -4.94 / -14.76 |
| S2 | 0 | 9.7 → 11.1 | 0.215 → 0.314 | 18.52 / 19.03 | -18.25 / -44.24 |
| SDX | 30 | 27.7 → 31.6 | 0.970 → 0.989 | 0.00 / 0.01 | 0.04 / 0.02 |
| SDX | 20 | 25.7 → 27.7 | 0.917 → 0.962 | -0.01 / 0.01 | 0.06 / 0.00 |
| SDX | 10 | 21.8 → 21.9 | 0.829 → 0.857 | -0.08 / 0.23 | 0.19 / 0.04 |
| SDX | 6 | 18.9 → 20.5 | 0.831 → 0.855 | -0.00 / 0.05 | 0.18 / -0.03 |
| SDX | 3 | 15.5 → 18.7 | 0.807 → 0.751 | 0.15 / -0.08 | 0.28 / 0.06 |
| SDX | 0 | 10.7 → 12.9 | 0.542 → 0.486 | 7.06 / -2.35 | -10.07 / -15.08 |
| R36 | 30 | 15.3 → 18.6 | 0.787 → 0.876 | 0.59 / 0.49 | -0.27 / 0.10 |
| R36 | 20 | 14.8 → 17.6 | 0.662 → 0.715 | 0.60 / 0.58 | -0.25 / 0.13 |
| R36 | 10 | 12.4 → 14.8 | 0.443 → 0.522 | 0.53 / -0.09 | -0.45 / 0.14 |
| R36 | 6 | 11.1 → 13.0 | 0.347 → 0.434 | 0.83 / 3.74 | -16.30 / -1.48 |
| R36 | 3 | 10.7 → 10.8 | 0.318 → 0.351 | -3.58 / -15.60 | -13.19 / -22.20 |
| R36 | 0 | 8.9 → 9.2 | 0.190 → 0.255 | 19.21 / -7.37 | -29.12 / -50.54 |
| R72 | 30 | 20.1 → 22.4 | 0.885 → 0.927 | -0.82 / -0.78 | -0.24 / -0.03 |
| R72 | 20 | 18.2 → 20.7 | 0.750 → 0.786 | -2.08 / -0.87 | 0.31 / -0.03 |
| R72 | 10 | 14.7 → 17.1 | 0.563 → 0.576 | -1.95 / -0.76 | 0.20 / -0.03 |
| R72 | 6 | 12.7 → 14.8 | 0.470 → 0.534 | 6.53 / -0.29 | -13.99 / -0.04 |
| R72 | 3 | 11.8 → 11.9 | 0.416 → 0.425 | 12.40 / -8.12 | -17.81 / -22.10 |
| R72 | 0 | 9.7 → 10.3 | 0.286 → 0.325 | -39.84 / -52.92 | -40.09 / -48.30 |
| PD50 | 30 | 16.0 → 19.4 | 0.802 → 0.883 | -0.05 / -0.04 | -0.15 / 0.02 |
| PD50 | 20 | 15.2 → 18.1 | 0.663 → 0.718 | -0.07 / -0.07 | 0.14 / -0.01 |
| PD50 | 10 | 12.8 → 15.4 | 0.456 → 0.529 | -0.16 / -0.10 | 0.16 / -0.04 |
| PD50 | 6 | 11.1 → 13.5 | 0.341 → 0.443 | 5.67 / -0.41 | -9.95 / -0.23 |
| PD50 | 3 | 10.8 → 11.4 | 0.315 → 0.360 | 2.72 / -63.77 | -12.24 / -14.84 |
| PD50 | 0 | 9.1 → 9.1 | 0.188 → 0.226 | -19.80 / 9.67 | -43.01 / -49.78 |
| PD120 | 30 | 13.4 → 15.6 | 0.678 → 0.804 | 0.03 / 0.13 | -0.24 / 0.03 |
| PD120 | 20 | 13.0 → 15.1 | 0.537 → 0.629 | -0.04 / -0.00 | -0.22 / 0.01 |
| PD120 | 10 | 11.5 → 13.3 | 0.330 → 0.421 | 1.60 / 0.21 | -0.43 / -0.05 |
| PD120 | 6 | 10.4 → 12.1 | 0.236 → 0.332 | -14.40 / -8.94 | -41.42 / -18.74 |
| PD120 | 3 | 10.1 → 10.4 | 0.205 → 0.261 | -52.53 / -25.00 | -45.40 / -87.61 |
| PD120 | 0 | 8.8 → 8.2 | 0.120 → 0.182 | 21.91 / 21.40 | -92.96 / -135.58 |
| P3 | 30 | 13.8 → 16.4 | 0.715 → 0.857 | -0.01 / -0.03 | -0.00 / -0.05 |
| P3 | 20 | 13.7 → 16.3 | 0.660 → 0.752 | 0.01 / -0.00 | -0.00 / -0.05 |
| P3 | 10 | 12.2 → 14.7 | 0.439 → 0.564 | 0.11 / -0.03 | 0.52 / -0.03 |
| P3 | 6 | 11.9 → 13.5 | 0.412 → 0.460 | 1.19 / 1.17 | 0.48 / -0.44 |
| P3 | 3 | 11.0 → 12.1 | 0.328 → 0.355 | -10.46 / -10.62 | -20.99 / -49.94 |
| P3 | 0 | 9.6 → 10.2 | 0.161 → 0.239 | 2.87 / 5.52 | -52.41 / -121.80 |
| SC2-180 | 30 | 28.3 → 27.4 | 0.928 → 0.976 | -0.00 / -0.06 | 0.02 / 0.03 |
| SC2-180 | 20 | 26.6 → 24.9 | 0.874 → 0.928 | -0.04 / 0.02 | 0.02 / 0.03 |
| SC2-180 | 10 | 21.6 → 21.0 | 0.729 → 0.807 | -0.04 / -0.12 | 0.04 / 0.06 |
| SC2-180 | 6 | 19.0 → 19.3 | 0.724 → 0.783 | 0.03 / 0.30 | 0.07 / 0.19 |
| SC2-180 | 3 | 15.7 → 16.6 | 0.622 → 0.633 | -4.62 / 3.77 | -12.51 / -0.17 |
| SC2-180 | 0 | 12.1 → 12.2 | 0.453 → 0.425 | 31.38 / 45.55 | -34.12 / -30.68 |

CPU (decoder only, process time): old 0.759 % of a core (decoder, process time over 8267 s of audio) · new 0.095 % of a core (decoder, process time over 8267 s of audio)

Mistuned ±50 Hz at 10 dB — PSNR dB / SSIM (luma) against the clean card after the best integer alignment; slant = the bar edge's lean over the frame, offset = where it sits (px); `—` = no picture or wrong size

| mode | snr | shift | PSNR old → new | SSIM old → new | slant old / new | offset old / new |
|---|---|---|---|---|---|---|
| M1 | 10 | -50 | 12.9 → 19.6 | 0.556 → 0.709 | 0.12 / -0.01 | 0.26 / 0.06 |
| M1 | 10 | 50 | 12.9 → 19.4 | 0.567 → 0.704 | 0.11 / 0.19 | 0.27 / 0.06 |
| S2 | 10 | -50 | 13.9 → 16.4 | 0.553 → 0.645 | 0.04 / -0.05 | 0.20 / 0.20 |
| S2 | 10 | 50 | 13.9 → 16.2 | 0.565 → 0.633 | 0.14 / 0.06 | 0.16 / 0.18 |
| R36 | 10 | -50 | 12.3 → 14.9 | 0.434 → 0.524 | -0.43 / -0.78 | -0.36 / 0.19 |
| R36 | 10 | 50 | 12.4 → 14.8 | 0.444 → 0.517 | 1.08 / 1.12 | -0.47 / 0.10 |
| PD120 | 10 | -50 | 11.5 → 13.4 | 0.330 → 0.425 | 0.21 / 0.16 | -0.24 / -0.15 |
| PD120 | 10 | 50 | 11.1 → 13.3 | 0.302 → 0.420 | -0.22 / 0.30 | 0.17 / -0.03 |

CPU (decoder only, process time): old 0.761 % of a core (decoder, process time over 758 s of audio) · new 0.122 % of a core (decoder, process time over 758 s of audio)

Sender's clock off −600 / +400 ppm at 10 dB — PSNR dB / SSIM (luma) against the clean card after the best integer alignment; slant = the bar edge's lean over the frame, offset = where it sits (px); `—` = no picture or wrong size

| mode | snr | ppm | PSNR old → new | SSIM old → new | slant old / new | offset old / new |
|---|---|---|---|---|---|---|
| M1 | 10 | -600 | 17.5 → 19.4 | 0.689 → 0.706 | -0.19 / -0.17 | 0.28 / 0.10 |
| M1 | 10 | 400 | 16.8 → 19.6 | 0.678 → 0.707 | -0.13 / -0.01 | 0.33 / 0.09 |
| S2 | 10 | -600 | 13.9 → 16.4 | 0.561 → 0.638 | -0.31 / -0.26 | 0.23 / 0.11 |
| S2 | 10 | 400 | 12.6 → 16.4 | 0.503 → 0.640 | 0.17 / -0.05 | 0.16 / 0.14 |
| R36 | 10 | -600 | 11.3 → 14.9 | 0.376 → 0.520 | 1.88 / -0.04 | -0.56 / -0.14 |
| R36 | 10 | 400 | 12.2 → 14.8 | 0.425 → 0.516 | -1.02 / 0.66 | -0.19 / 0.03 |
| PD120 | 10 | -600 | 11.2 → 13.4 | 0.310 → 0.422 | 1.06 / 0.58 | -0.19 / -0.05 |
| PD120 | 10 | 400 | 11.3 → 13.3 | 0.318 → 0.423 | 0.31 / -0.05 | 0.20 / 0.12 |

CPU (decoder only, process time): old 0.755 % of a core (decoder, process time over 758 s of audio) · new 0.121 % of a core (decoder, process time over 758 s of audio)

Watterson fading at 15 and 6 dB — PSNR dB / SSIM (luma) against the clean card after the best integer alignment; slant = the bar edge's lean over the frame, offset = where it sits (px); `—` = no picture or wrong size

| mode | snr | fade | PSNR old → new | SSIM old → new | slant old / new | offset old / new |
|---|---|---|---|---|---|---|
| M1 | 15 | 1 | 10.5 → 10.9 | 0.436 → 0.368 | -3.23 / -3.68 | -0.68 / -1.10 |
| M1 | 6 | 1 | 9.7 → 10.3 | 0.292 → 0.249 | -2.68 / 13.66 | -16.88 / -21.80 |
| S2 | 15 | 1 | 9.7 → 9.9 | 0.313 → 0.281 | 4.19 / 7.27 | 0.00 / -0.03 |
| S2 | 6 | 1 | 8.9 → 9.2 | 0.160 → 0.122 | -12.01 / -2.11 | -8.74 / -22.51 |
| R36 | 15 | 1 | 8.9 → 8.9 | 0.211 → 0.248 | -25.90 / 1.16 | -7.99 / -0.33 |
| R36 | 6 | 1 | 7.8 → 7.7 | 0.090 → 0.134 | -13.65 / 11.33 | -33.37 / -34.86 |
| PD120 | 15 | 1 | 9.2 → 9.3 | 0.165 → 0.197 | -2.74 / -5.88 | -37.63 / -15.29 |
| PD120 | 6 | 1 | 8.0 → 8.5 | 0.071 → 0.101 | 64.36 / 130.30 | -74.03 / -73.33 |

CPU (decoder only, process time): old 0.768 % of a core (decoder, process time over 758 s of audio) · new 0.118 % of a core (decoder, process time over 758 s of audio)

Joined part-way (no VIS, the first 64 rows gone), 0 / 350 ppm — PSNR dB / SSIM (luma) against the clean card after the best integer alignment; slant = the bar edge's lean over the frame, offset = where it sits (px); `—` = no picture or wrong size

| mode | snr | ppm | PSNR old → new | SSIM old → new | slant old / new | offset old / new |
|---|---|---|---|---|---|---|
| M1 | 15 | 0 | 17.3 → 18.9 | 0.851 → 0.861 | 0.22 / 0.32 | 0.07 / 0.06 |
| M1 | 6 | 0 | 13.9 → 16.3 | 0.723 → 0.779 | -1.18 / 1.61 | 0.66 / 0.35 |
| M1 | 15 | 350 | 7.7 → 19.0 | 0.329 → 0.862 | -87.42 / 0.39 | -10.71 / 0.04 |
| M1 | 6 | 350 | 8.1 → 16.7 | 0.302 → 0.772 | -87.35 / 0.58 | -10.48 / 0.17 |
| S2 | 15 | 0 | 12.7 → 16.0 | 0.684 → 0.782 | 0.19 / 0.44 | -0.49 / 0.17 |
| S2 | 6 | 0 | 11.9 → 13.9 | 0.586 → 0.654 | -1.33 / 0.62 | 1.98 / -0.26 |
| S2 | 15 | 350 | 8.0 → 15.9 | 0.312 → 0.782 | -90.21 / -0.45 | -10.60 / 0.21 |
| S2 | 6 | 350 | 8.4 → 13.7 | 0.279 → 0.646 | -90.73 / -0.32 | -10.29 / 0.23 |
| PD120 | 15 | 0 | 11.8 → 14.0 | 0.477 → 0.585 | 0.22 / 0.33 | -0.18 / 0.03 |
| PD120 | 6 | 0 | 9.8 → 11.8 | 0.269 → 0.417 | 43.30 / 4.76 | -36.97 / -11.86 |
| PD120 | 15 | 350 | 7.1 → 14.0 | 0.203 → 0.583 | -232.10 / -0.04 | -40.39 / 0.08 |
| PD120 | 6 | 350 | 7.2 → 11.8 | 0.126 → 0.417 | -82.49 / -12.08 | -65.01 / -16.27 |

CPU (decoder only, process time): old 0.829 % of a core (decoder, process time over 1079 s of audio) · new 0.126 % of a core (decoder, process time over 1079 s of audio)

Band noise alone, old: 0 picture starts in 1200 s (0.00 / hour); 0 decodes begun, 0 dropped as no picture; CPU 0.120 % of a core

Band noise alone, new: 0 picture starts in 1200 s (0.00 / hour); 0 decodes begun, 0 dropped as no picture; CPU 0.058 % of a core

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
under 0.33 ms (PD-120 and P3 send pixels shorter than an SSB channel carries as FM). Under 20 dB the colour is smoothed and
brightness spikes are removed (see *Picture noise, v2*). Mistuning is followed from the sync pulses' own frequency. Colour: GBR / RGB as sent; Robot and PD by BT.601 (Barber's Appendix B scaling); Robot 36's chroma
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
