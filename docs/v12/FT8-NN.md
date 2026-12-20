# FT8 soft-symbol network: phase 1 (12-10/11)

Stuart, 12-10: a neural accelerator for FT8 (later HFDL and others), to lift the PSK Reporter score — FT8 is ~93 % of
the reports. The agreed design: a small net gives per-symbol soft LLRs into our EXISTING LDPC + CRC. **Never a denoiser
in front.** Labels are free and exact: every decoded message is re-encoded to the 79 tones it was sent as. CRC-14, the
unpack check and the OSD plausibility guard stay exactly as they are, so a wrong guess cannot become a spot.

Branch `ft8-nn` (worktree `~/VibeSDR-ft8-nn`, off `cw-collect`), not pushed. Nothing here is deployed.

## The pipeline

1. **Tap.** `cwcollect.py live --ft8-tap SOCK`: the collector's existing three RSP1B raw IQ streams (80/40/30 m, 192 kHz
   each) are read by a pump thread that writes every byte to the skimmer's pipe (blocking — the skimmer sees exactly the
   bytes it saw before) and OFFERS the same bytes to a unix datagram socket, non-blocking: no reader, a full queue or any
   error drops that datagram. No new listener places, no new raw IQ slots. Off (no flag) = the old direct socket.
2. **ft8tap.py** (a separate process): per band, mix FT8 dial + 2 kHz to 0 Hz, one 2,049-tap Kaiser FIR by FFT
   overlap-save, every 16th sample, back up 2 kHz, real part = USB audio 50–4,000 Hz at 12 kHz, float32 into an hour file,
   each sample at its own UTC position. Time = the minimum over two minutes of (arrival − samples / rate): the server's
   least latency (live: median DT +0.1 s). Lost datagrams → zeros (silent slots are skipped). Raw IQ never stored.
   ~18 % of one Ryzen core for three bands.
3. **ft8label.py**: each closed hour → `ft8nn decode --profile live` (the server's `Ft8Decoder::liveOptions` for an
   unloaded box, deep tier on, one book across the hour) → `dec.txt` + `labels.txt` (each decode's 79 re-encoded tones).
   Slots with a decode are kept as s16 WAVs [slot − 0.5 s, slot + 15 s). Held-out = every 7th UTC day
   (days since 1970 % 7 == 0). Disk: --max-gb 20 (oldest train hours go first), nothing below 15 GB free. The first nine
   hour files are kept whole in `full/` for the headroom and scorer runs.
4. **ft8nn** (C++, the server's own decoder sources):
   - `decode` — ft8_wav's output + `--labels`, `--labfeat` (features of each decode on the original audio), `--fails`
     (features of every candidate the second look could not decode, as that pass saw the audio).
   - `feat` — features at each label's place from a labels file (the hour's AP decodes included).
   - `llr` — N × 174 LLRs → our BP (25, stall 5) → OSD (24 errors, pairs over 40, near misses ≤ 12) → CRC-14 → unpack →
     `ft8OsdPlausible` for OSD.
   Features = `FtxFine`'s matched filter, 79 symbols × 8 tones complex, phase-referenced to the slot. Decoder change:
   `FtxFine::symRe/symIm/tones` accessors and `Ft8SlotOptions::onFineFail` (empty = unchanged: ft8_wav output identical).
5. **train.py** (Mac MPS): tiny dilated 1-D conv net (90 k params) → 8 tone logits a symbol → bit LLRs by log-sum-exp.
   Pass-1 decodes only (see the label check). Feature-domain augmentation of real decodes: fading (Rician/Rayleigh,
   ~0.02–1.5 Hz), drift (phase ramp), QRM (another real signal shifted in time and tone), noise to near threshold.
6. **score.py**: the failed candidates of held-out hours → classical one-symbol LLRs (a control) and the net's →
   `ft8nn llr` → EXTRA = a valid message our live decoder did not get in that slot; corroborated = jt9 decoded it in the
   same slot, or every call in it was heard in the hour.
7. **headroom.sh / headroom.py**: the same hour through ours (live / noap / max) and jt9 -d 3 (Debian's WSJT-X 2.6.1 in
   Docker, no mycall, AP-tagged lines dropped = AP off).

## Results

### 1. Headroom — the same audio, ours vs WSJT-X (hour 2026-12-11 00 UTC, RSP1B via the tap)

jt9 = Debian's WSJT-X 2.6.1 `jt9 -8 -d 3`, no mycall, its AP-tagged lines dropped (= AP off). "ours live" = the server's
`liveOptions` for an unloaded box, deep tier on (what the Lenovo runs); "noap" = the same without the a-priori book;
"max" = everything turned up (300 candidates, minScore 6, no BP stall, fine sync 6 of 21, wider AP/OSD gates).
Matched message for message within a slot; a hashed call matches resolved or not. CPU: one M5 core.

| 80 m (240 slots) | decodes | /slot | both | ours-only | jt9-only | senders | ms/slot |
|---|---|---|---|---|---|---|---|
| jt9 -d 3, AP off | 7,358 | 30.7 | | | | 292 | 2,063 |
| ours live | 7,438 | 31.0 | 7,059 | 379 | 299 | 287 | 16.7 |
| ours no AP | 6,896 | 28.7 | 6,802 | 94 | 556 | 279 | 13.5 |
| ours max | 7,561 | 31.5 | 7,128 | 433 | 230 | 291 | 88.1 |

| 40 m (240 slots) | decodes | /slot | both | ours-only | jt9-only | senders | ms/slot |
|---|---|---|---|---|---|---|---|
| jt9 -d 3, AP off | 5,810 | 24.2 | | | | 256 | 2,020 |
| ours live | 6,037 | 25.2 | 5,468 | 569 | 342 | 249 | 16.5 |
| ours no AP | 5,324 | 22.2 | 5,186 | 138 | 624 | 234 | 12.2 |
| ours max | 6,220 | 25.9 | 5,551 | 669 | 259 | 263 | 98.4 |

30 m (quiet): jt9 224, ours live 225 (both 209), max 233.

jt9's AP lines dropped: 461 (80 m), 844 (40 m) — with its AP on it would be ~7,800 / ~6,650.

- **Our live decoder already matches jt9 -d 3 with AP off** (+1 % on 80 m, +4 % on 40 m) at ~1/120 of its CPU — but
  only WITH our a-priori book. Book off, we are 6-8 % behind jt9-without-AP. Senders: within 2-3 %.
- **What either decoder found, the other missed: 4-6 %.** jt9-only vs live by jt9's SNR: 80 m median −13 dB (107 at
  −20…−15, 28 at 0 dB or better); 40 m median −16 dB (165 at −20…−15).
- **"max" buys +1.7 % (80 m) / +3.0 % (40 m) for 5-6× the CPU** — the classical levers are nearly spent.
- **Where a net can reach:** 72 % (80 m) / 69 % (40 m) of the jt9-only decodes are among OUR FAILED CANDIDATES within
  4 Hz / 0.4 s, with median 15 of 21 Costas symbols right (≥ 12: 168 / 194). Found and synced; the LDPC failed on our
  LLRs. That is the soft-symbol net's ground (overlap, fading, QRM) — ~3.4 % of our decodes an hour on these bands.
  The other ~30 % were never candidates: the search, not the LLRs (a sync net, phase 2).
- **A free classical find:** the one-symbol likelihood set on ft8_lib's scale, through OSD, recovers 3 (80 m) / 11
  (40 m) more of the failed candidates, every one corroborated (13 of 14 in jt9's list) — the live decoder runs OSD
  only on the two- and three-symbol sets.

### 2. Data rate

The tap costs the collector nothing visible (raw IQ drops 0, sessions unchanged). Hour 00: 80 m 7,435 decodes in 240
slots, 40 m 6,034, 30 m 226 — ~13.7 k labelled decodes an hour at night. Kept: s16 slot WAVs (372 KB a slot, every slot
with a decode tonight: `--cap 240`) + labfeat.bin (5 KB a decode) ≈ 0.25 GB an hour → the 20 GB cap rolls after ~3 days.
Long-term: `--cap 80` and labfeat only (~0.1 GB an hour).

### 3. Labels

Every label's sync symbols are the Costas pattern (974 / 974: the re-encode and alignment are right). Measured on the
audio as the finding pass saw it, symbol error of the hard decision against the label: pass 1 median 1.7 % (0 of 413
misplaced), pass 2 8.6 % (1 of 109), pass 3 22 %. (On the ORIGINAL audio, pass 2 was 104 of 183 misplaced: the fine
sync lands on the stronger signal a pass-2 decode lies under — hence `onDecode`.)

### 4. First net and the scorer (net1, 12-11 02:10)

net1: 90 k params (5 dilated conv layers, width 64, a ±31-symbol view), trained 20 × 400 batches of 256 on the Mac's GPU
(MPS, ~5 s an epoch, < 0.5 GB) on hour 01 only (14,503 decodes, 80 % of each batch augmented). Validation: the held-out
12-10 23:55 slots (540 decodes). Symbol error rate of the hard decision:

| | val (real) | val augmented (fixed hard set) |
|---|---|---|
| classical one-symbol detector | 8.65 % | 43.4 % |
| net1 | 8.10 % | 41.6 % |

Scored on hour 00 (never trained on): every candidate the live decoder's second look could NOT decode, its features → LLRs
→ our BP + OSD + CRC-14 + unpack + plausibility, unchanged. A lower bound: no subtraction of what the net finds, no AP on
its LLRs.

| hour 00 | failed candidates | classical 1-sym (ft8_lib scale) | **net1 (ft8_lib scale)** | of which in jt9's list | uncorroborated |
|---|---|---|---|---|---|
| 80 m (7,436 ours) | 19,914 | +3 | **+60 (+0.8 %)** | 46 | 0 |
| 40 m (6,032 ours) | 21,801 | +11 | **+59 (+1.0 %)** | 56 | 0 |
| 30 m (226 ours) | 3,848 | +2 | **+2** | 2 | 0 |

Raw net LLRs (not rescaled): +45 / +20; ×2: +58 / +52; ×0.5: +13 / +8 — ft8_lib's variance-24 scale is the right one.
106 of the 119 extras came from candidates with ≥ 12 of 21 Costas symbols right — ~22 such candidates a slot, 7.1 M MACs
each: ~156 M MACs a slot, batched once per slot (Core ML / CUDA), or NEON on a fast ARM; too much for a Pi 2 as is.

**False decodes:** one hour of pure noise through the MAX profile (300 candidates, minScore 6) — 72,000 failed
candidates × six LLR sets (classical, net, scales) → **0 decodes**. On the real hour, 0 uncorroborated.

Longer training (40 epochs, same hour of data): val SER 7.5 % (classical 8.65 %), augmented 40.5 % → **+89 (80 m, +1.2 %)
/ +76 (40 m, +1.3 %)**, every one corroborated (68 / 63 in jt9's list in the same slot; the rest are QSO steps between
decodes ours or jt9 made at the same frequency — e.g. ours `M7SSC UA4FKT LO23` → net `UA4FKT M7SSC R IO92` → ours
`M7SSC UA4FKT RR73`, all at 1115.6 Hz). Width 32 (~23 k params) ≈ width 64 at 20 epochs (+62 / +57): the cheap net is viable.

**net2 (hours 01 + 02, 31,926 decodes, 60 epochs, width 64; ~5 min on MPS):** val SER 7.2 % (classical 8.65 %),
augmented 39.9 %. Hour 00: **+92 (80 m, +1.2 %) / +107 (40 m, +1.8 %) / +4 (30 m)** — 203 extras, 162 in jt9's list in
the same slot, the rest QSO steps (one, `KC5UZI W8GLL EL88`, has only W8GLL's real grid to vouch for it: he sends EL88 in
all 101 of his other decodes). More data is still paying (80 + 40 m): 1 h at 40 epochs → +165, 2 h at 60 → +199 on the same test hour. Width 32 at the
same learning rate diverged (SER stuck at 83 %) — needs its own LR.

**A second unseen hour (03 UTC, busier):**

| hour 03 | ours live | jt9 -d 3 AP off | jt9-only (of jt9) | ours max | net2 extra | in jt9 same slot | unproven |
|---|---|---|---|---|---|---|---|
| 80 m | 8,492 | 8,442 | 425 (5.0 %) | 8,649 (+1.8 %, 4.8× CPU) | **+99 (+1.2 %)** | 66 | 0 |
| 40 m | 10,058 | 9,508 | 589 (6.2 %) | 10,401 (+3.4 %, 3.9× CPU) | **+204 (+2.0 %)** | 145 | 1 (`VA3BHY KG0ED R-04`: KG0ED very active, a normal reply) |

Across both test hours: **+506 extra decodes (+1.2 to +2.0 %) at no change to the live decoder's own work, 1 of 506
not provable, 0 on noise.** The gain grows with how busy the band is (overlap and QRM are what the net reads better).

## Phase 2 — recommended

1. **Into the live decoder, batched per pass:** after each pass, the second look's failed candidates with ≥ 12 Costas hits
   (~22 a slot) → one batch through the net (Core ML on Macs — ANE; CUDA on the PCs; int8 NEON like `cw_nn.h` on fast ARM)
   → our BP/OSD/CRC/guards → accepted decodes are SUBTRACTED before the next pass and feed the book (this run's numbers
   are a lower bound: no subtraction, no AP on the net's LLRs). Off on a Pi 2 (cost), on by benchmark like the deep tier.
2. **The free classical lever now:** OSD on the one-symbol set at ft8_lib's scale (+3 / +11 / +2 here, all real) — no net.
3. **More data, then a held-out DAY:** the tap is ~14 k decodes an hour; train on a week, score on 12-17 (the next
   held-out day). Add the Air's RX888 (20 m by day, 16-bit, a different front end) — check listeners first.
4. **Labels for the overlapped:** train with the residual-audio (pass) features already in labfeat.bin, plus QRM made
   from real neighbours; score per pass so the net's own subtraction is counted.
5. **The other 30 %:** jt9-only decodes that were never our candidates — a sync/candidate net over the waterfall
   (same labels: re-encoded decodes give the true time/frequency), batched per slot.
6. **FT4 / FT2** reuse everything (FtxFine's frame, 4 tones): a second head or a second small net.

## HFDL and the others

The pipeline is mode-agnostic where it matters: tap (any band, any rate) → audio/IQ hours → our decoder → re-encode the
decoded frames to their symbols (labels) → matched-filter features → net → OUR FEC/CRC → extras counted with the CRC as the
judge. HFDL fits: PSK (1800 Bd, 2/4/8-PSK), Viterbi + CRC on every frame, frames re-encodable → exact symbol labels; the
net's job there is the multipath/fading EQUALISER (soft symbols into the Viterbi), so its input is the complex baseband
around each symbol, not tone powers. Needs an HFDL band in a tap window (the RSP1B's 2.8–10.8 MHz holds 8.9/10.0/
6.6/5.5 MHz HFDL) and a re-encoder for our HFDL frames. DSC/NAVTEX (no strong CRC on NAVTEX) gain less.

## 12-20 — inside the decoder, against UberSDR on the same antenna (branch ft8-boost)

Method: one IQ recording of 40 m and of 80 m (48 kHz, half-hours from 00:26 UTC) decoded by our `Ft8SlotDecoder` (ft8nn) and by
UberSDR's skimmer (deep, its neural option on — a black-box reference: its decodes are only ever compared, never trained on).
`ab.py` = the comparison, `false.py` = false decodes, `probe.cpp` = what a missed message looks like in the audio.

Why clear, strong stations were missed: 50-69 of their 79 symbols were perfect and the rest ruined (a burst, a tune-up, a late start
or an early stop); the ruined ones are LOUDER, and max-log likelihoods have no ceiling, so they outvoted the good ones.

Half-hour 12200056 (not trained on; some settings were chosen on it), share of UberSDR's decodes and ms a slot on an M5 Pro:

| | 40 m | 80 m |
|---|---|---|
| live today | 78.5 % · 27 | 87.1 % · 16 |
| + `combine 3` (the same message sent again: likelihoods added) | 80.8 % · 26 | 87.7 % · 15 |
| + `refit 1` | 82.5 % · 37 | 88.3 % · 19 |
| + `robust 11 roberr 20`, 4 passes, 200 cands, minscore 8, finesync 8 | 85.8 % · 80 | 90.2 % · 44 |
| combine + refit 1 + net n2, 3 passes, 200 cands | 90.0 % · 127 | 91.7 % · 69 |
| combine + refit 2 + robust 11 + net n2, 5 passes, 300 cands | 91.6 % · 207 | 92.2 % · 100 |
| the same, robust 15, 400 cands, minscore 7, finesync 7 | 92.8 % · 358 | 93.0 % · 227 |

Distinct stations in the half-hour on 40 m (what PSK Reporter credits): live 252, refit + robust + net n1 276, UberSDR 295.
False decodes: 0 — noise, the band played backwards, and (EVERY=2) empty slots straight after real ones. With every option off the
output is bit-identical to before.

In `liveOptions` (this branch): `combine` at full depth everywhere; with "Dig deeper" also refit 1, robust 11, a fourth pass, the wider
search, and the net if `deepNet()` is set. 40 m 85.8 % · 87 ms without a net, 91.0 % · 160 ms with n2; 80 m 90.2 % · 47 and 92.1 % · 85.
None of it on a loaded slot; the deep half goes at the load ladder's first step.

Nets: n1 = width 64, n2 = width 96, trained on 12200026 + 12200126 (16,564 of OUR decodes, 30 % of the augmented ones damaged).

### WSPR on the same recordings (80 m, 3568.6 kHz, four half-hours, 56 slots)

Ours 377 decodes, `wsprd -C 500 -o 4 -d` (the decoder UberSDR builds in) 412 on the same audio; about half of the difference is hashed calls
neither can name. Ours finds ~96 % of what can be spotted. So the 14 % fewer WSPR stations seen live is mostly NOT the decoder: look at the
live path and the bands / FST4W first.

## 12-20 morning: the net the server carries (n4)

`decoders/ft8_nn_weights.cpp` = n4, width 96, a byte a weight (200 KB), from `tools/ft8-nn/embed.py`. Trained on OUR decodes of ten half-hours of 40 m
and 80 m (00:26–05:56 UTC, 12-20); 00:56 chose nothing but the epoch curve, 03:56 and 06:26 were never trained on. Scored against UberSDR (its net on,
same aerial) with exactly the live options of `deepPlus()`:

| unseen | | live today | n3 (6 half-hours) | **n4 (10)** |
|---|---|---|---|---|
| 03:56 | 40 m | 79.5 % | 93.0 % | **93.4 %** |
| | 80 m | 82.8 % | 92.9 % | **93.4 %** |
| 06:26 | 40 m | 80.9 % · 278 stations | 94.0 % · 296 | **94.7 % · 295 of 302** |
| | 80 m | 85.7 % · 226 stations | 93.3 % · 230 | **94.0 % · 231 of 233** |

0 false in noise and in the same audio reversed, every other slot. 40 m ~125 ms a slot on an M5 Pro (24 ms today).

**The gate.** Those extras cost up to 6–7 × the dig-deeper tier, so `ft8deep::plus()` runs them only where the box's stored dig-deeper figure × 7 is
under 25 % of a core. Everywhere else the tier is what it was.

## 12-20: the net on the chip's matrix unit (Mac), not the Neural Engine

Each layer is one matrix product, given to Accelerate on Apple Silicon (`ft8_nn.h`): a candidate 0.57 -> 0.057 ms, the same
numbers bit for bit; a 40 m half-hour (n40-12200626) 114.5 -> 77.2 ms/slot, all 5 290 decodes
identical. Elsewhere the plain loop keeps its sums in registers: ~20 % faster, also bit for bit the same.
Not the Neural Engine or a GPU: the net is now ~5 of those 77 ms, and candidates come one at a time (each decode is
subtracted before the next is read), so there is nothing left to win by handing them over. The rest is FFTs, search and LDPC.
