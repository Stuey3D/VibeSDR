# HFDL decode gain on the Air's RX888 (12-11)

Stuart, 12-11: *"use the air for HFDL data and see if the same improvement translates to more aircraft, you can use IQ
from the air if needed"*. This is the FT8-NN idea (docs/v12/FT8-NN.md, branch `ft8-nn`) tried on HFDL. That work found a
classical gain (better soft values) and a small self-labelled net.

Branch `hfdl-gain` (worktree `~/VibeSDR-hfdl-gain`, off `air-1210`). Not pushed, nothing deployed.

## Answer

**Yes, there are more aircraft, but nearly all of the gain is classical. The net is not worth it.**

On two full held-out-style hours of the Air (3 HFDL bands at once), our decoder as shipped against the same decoder
with two classical changes:

| | CRC-good LPDUs / h | unique named aircraft / h |
|---|---|---|
| dumphfdl 1.7.0 (same IQ) | 1 209 | 262 |
| **ours as shipped** | 1 255 | 261 |
| **ours + gains** | **1 438 (+15 %)** | **282 (+21/h, +8 %)** |
| ours + gains ∪ dumphfdl (the headroom left) | 1 520 | 290 |

The two full hours were 07:55–08:55 and 08:55–09:55 UTC. Hour 2 was recorded **after** every threshold was fixed, so it
is held out: +201 LPDUs (+16 %) and +22 aircraft (+8.6 %) there. All three periods:

| period (UTC) | h | bands (kHz window) | dumphfdl | ours as shipped | ours + gains | shipped ∪ dumphfdl | gains ∪ dumphfdl |
|---|---|---|---|---|---|---|---|
| 07:29 | 0.43 | 10 000, 13 300, 17 900 | 182 / 62 | 192 / 69 | 225 / 78 | 209 / 72 | 234 / 78 |
| 07:55 | 1.00 | 5 600, 10 000, 17 900 | 1 243 / 274 | 1 266 / 265 | 1 431 / 286 | 1 414 / 290 | 1 520 / 295 |
| 08:55 | 1.00 | 5 600, 10 000, 17 900 | 1 175 / 249 | 1 243 / 256 | 1 444 / 278 | 1 378 / 270 | 1 519 / 284 |

Each cell is LPDUs / aircraft. Aircraft are unique within a period: an ICAO address, a flight id or a registration,
merged per (ground station, aircraft id).

- **False decodes: 0 found.** The extra decodes were checked three ways:
  - The 13.3 MHz recording (26 min, band closed, 3 591 detections) gave **0** LPDUs in every variant.
  - Of 414 extra LPDUs, 403 come from an aircraft that the shipped decoder or dumphfdl also decoded in the same
    recordings. Four more are in the Air's own live HFDL table, snapshotted every 10 min while recording.
  - The other 7 are logons whose ICAO address block matches the airline: 8963A9 ETD2NG (UAE), 896191 UAE21K, 15201D
    SU1356 (Russia), 75044A MAS4 (Malaysia), 780B7D CES229 (China) and two SU data frames. A random CRC pass cannot
    produce that pairing.
  - Implausible fields: 0. CRC is the judge throughout: the MPDU header CRC and each LPDU's own CRC-16. Nothing is
    salvaged past a failed header.
- **Synthetic** (`hfdlbench --sens`, 60 bursts a step): at 300 bit/s the 50 % point moves about 1 dB in AWGN and in
  AWGN + a −3 dB echo. It moves about 0.6 dB at 600 bit/s and 0.7 dB at 1200 bit/s. In test-hfdl, 8PSK at +4 dB goes from
  9 to 10 of 10.

## Where our losses were (shipped decoder against dumphfdl, 2.43 h)

dumphfdl decoded 300 LPDUs that we did not. By what our decoder did at that moment:

| class | shipped | after gains |
|---|---|---|
| not detected (no preamble found) | 59 | 9 |
| preamble rejected (A coherence low, M1 unclear, or the pre-key tone) | 108 | 124 |
| synced, then failed CRC | 106 | 28 |
| burst decoded, this LPDU not (parsing / multi-LPDU) | 27 | 12 |

We already beat dumphfdl overall (+4 % LPDUs as shipped). We lose on a different set of bursts:

- **Synced-but-failed bursts** were about 12–15 % of real bursts. These sat at a probe SNR of 0–2 dB, at the code's
  threshold.
- **Detection misses.** The differential A detector needs A1 **and** A2 within a sample of exactly 508 apart, each with
  Q > 0.2. On HF, one of the pair often drops out of the differential correlator (noise × noise), while coherent
  correlation still shows both. A 21 dB burst on 10 084 kHz was missed this way, for example.
- **M1 unclear.** What remains is mostly weak bursts with A coherence 0.28–0.45, most of them 5 720 kHz uplinks.
  dumphfdl's symbol-tracking framer gets these.

## The levers (all measured on the same IQ; `tools/hfdl-gain/sweep.py`)

On the first 26 min, with 239 bursts and 192 LPDUs as shipped:

| variant | LPDUs | note |
|---|---|---|
| second look only (`HX_MULTI=3`) | +12 | backward+forward equaliser with data-aided passes (+6 alone), then equaliser frozen on data, then half step size |
| data-aided passes only (`HX_ITER=2`) | +1 | the Viterbi output re-encoded and used as the equaliser's reference |
| step size 0.03, 7 taps, LLR clip, per-burst σ | +2 to +3 each | inside the second look's own gain; not adopted separately |
| coherent detector 0.50 / 0.45 | +8 / +15 | 8-symbol segments × 16, A1/A2 pair ±2 samples |
| **coherent 0.45 + second look** | **+33 (+17 %)** | adopted |
| coherent 0.40, loose M1 (0.22 / 1.15), lower differential thresholds | worse (−7 to −13) | false bursts hold the channel while real ones pass |

**Cost.** The coherent detector is gated: it runs only where the differential Q ≥ 0.15. With the gate it costs +45 %
of the HFDL demodulator's CPU; without it, +200 %. Gating loses nothing (+33 vs +33). Measured per channel, it goes
from 0.056 % to about 0.08 % of an M5 core. test-hfdl's noise run goes from 0.046 % to 0.068 %. The second look runs
only on bursts that are not wholly good, so its CPU cost is negligible. The extra preambles analysed in noise (32 → 59
per 10 min in test-hfdl) give 0 messages.

**Known cost:** about 10 LPDUs an hour that the shipped decoder got are lost. A false detection's preamble holds the
channel while a real burst starts, and the net gain is still +201 an hour.

## The net (step 3)

Step 1 qualified: after the classical gains, about 12 % of real bursts still synced and failed. So the FT8-style
pipeline was built (`hfdlnn.py`, `hfdlnnlib.py`):

- **Labels.** `hfdlbench HX_DUMP` writes, per burst, the equaliser outputs, the noise per segment, the raw sample window
  and the decoded bits. Every wholly good burst's bits are re-encoded into the exact data symbols sent (`reencode` in
  hfdlx.h).
- **Chain check.** The numpy chain (descramble, deinterleave, Viterbi, CRC) reproduces the C++ verdict bit for bit on
  every BPSK burst (`check_chain`: 285/285).
- **Net.** An MLP over the equaliser outputs ±3 symbols, σ², the probe errors either side and position, optionally with
  the 11-tap raw window. Its output is the symbol's LLR, trained on good bursts with a noise augmentation, under 1.7 GB
  and about 10 s on MPS. It is calibrated better than the decoder's own LLRs (val BCE 0.145 vs 0.166), but max-log
  Viterbi does not care about a global scale.
- **Held out (train 07:29–08:55, test 08:55–09:55).** 479 failed BPSK bursts. The net made 19 of them CRC-good, but 16
  of those the classical second look already gets. **3 are new: +0.2 %.** That is not worth a net in the decoder, and
  those 3 were not counted above. The raw-window variant was worse; there are too few bursts per channel state.

The remaining headroom (about +80 LPDUs/h, gains ∪ dumphfdl) is mostly the **M1-unclear weak uplinks and downlinks**.
That is a framer problem (dumphfdl-style symbol tracking before M1), not a soft-value one. The next lever, if anyone
wants it: decode an M1-unclear burst with both top modes **without** holding the channel. The loose-M1 run showed that
holding is the whole cost.

## In the decoder

Commit `0b0fd1627` ports the adopted pair into `android/app/src/main/cpp/vibe_hfdl.h`:

- `vibehfdl::gain()` is new: `cohDet` with 0.45 / gate 0.15, and `multi = 3`.
- Setting `cohDet = false, multi = 0` gives the old decoder bit for bit.
- test-hfdl 85/0. Its digest changes (9d34ff → b620e7) because 8PSK now decodes more; nothing pins it.
- On real IQ the port gives the same messages as hfdlbench's `detm3` (17.9 MHz, 26 min: 104 = 104).
- **Not pushed, not released.** It needs Stuart's OK.

## 2. The frequency rescue (branch `hfdl-gain2`, 12-11)

Stuart, 12-11: *"if there is another hfdl improvement to be had keep them and start working on it please"*. Branch
`hfdl-gain2` (worktree `~/VibeSDR-hfdl-gain2`, off `air-1210` d00aa78a0). Not pushed, nothing deployed.

**Answer: yes. +92 LPDUs an hour (+7 %) and +11 aircraft an hour (+4 %) over the merged decoder, with nothing lost.**
On the held-out hour alone it is +97 LPDUs and +10 aircraft. It recovers 97 of dumphfdl's 124 "M1 unclear" LPDUs, and
we now decode more than the merged decoder and dumphfdl put together.

### What the 124 really were

The M1-unclear misses were **not** a mode-decision problem. Logging all eight M1 scores showed the true mode (from
dumphfdl) ranked at random, 0 to 7, under the shipped segment metric and also under a coherent M1+M2 metric with the
phase interpolated from A2 to the T probes. The A coherence was 0.28–0.45, about the noise level of the 16-symbol metric
(~0.22). The burst was found at the right moment (our burst times sit a constant 0.24 s after dumphfdl's), but the
analysis looked at it with the **wrong carrier**:

- the segments are derotated by the step the *differential* correlator measured (`coarseW_`);
- on a weak burst that phase is noise: on the M1-unclear preambles it read anything up to ±260 Hz, while the aircraft
  were within ±10 Hz;
- 16-symbol segments then lose coherence, and A coherence and M1 both look like noise.

Example: 5 720 kHz at 352.4 s in the 07:55 recording. That burst is about 4 dB above our channel floor. An 8-symbol
coherent correlation shows A1 and A2 plainly (0.69, 0.73, exactly 508 samples apart). An FFT over A1+A2 puts the carrier
at −1.8 Hz, and at that carrier the shipped 16-symbol metric reads **0.69**. With `coarseW_` it read 0.36, and M1 was
"unclear".

So trial decodes per mode, soft-combining the mode symbols, or the 300/600/1200 rate patterns would not have helped: the
mode symbols were being read at the wrong frequency.

### The change

`vibehfdl::gain().freqRescue` (on by default). When the shipped analysis rejects a preamble (A coherence low, carrier >
250 Hz, or M1 unclear), the analysis runs **once more**. This time, at each timing candidate, the carrier is the
strongest line of a 512-point FFT of A1+A2 with the A sequence stripped (±260 Hz). The segment-slope refinement and the
M1 decision are then the same as before.

- **Its own gate.** The FFT search maximises over noise too, so a rescue is accepted only if the carrier is within
  ±80 Hz, A coherence ≥ 0.40 and M1 ≥ 0.40.
  - The gate was chosen on 07:29 + 07:55 only.
  - Without it there are +224 / −15 LPDUs: false rescues hold the channel while real bursts pass, the same trap as the
    loose-M1 runs.
  - With it there are +224 / −0.
  - On the tuning period it kept 148 of 149 good rescues.
- **Only failures are touched.** Every preamble that passes today passes the same way, so every burst we decode today is
  decoded identically.
- **Off = the merged decoder, bit for bit.** `freqRescue = false` gives the same messages and the same Stats as
  d00aa78a0 on four recordings (17.9, 13.3, 10.0 and 5.6 MHz).
- **Port = harness.** With the rescue on, the port gives the same message count as the harness's `fresg` variant:
  110 / 0 / 140 / 829.

### Numbers (same IQ, 2.43 h × 3 bands; base = the merged decoder)

| period (UTC) | h | dumphfdl | merged | **+ rescue** | merged ∪ dumphfdl | rescue ∪ dumphfdl |
|---|---|---|---|---|---|---|
| 07:29 | 0.43 | 182 / 62 | 225 / 78 | **250 / 81** | 234 / 78 | 253 / 81 |
| 07:55 | 1.00 | 1 243 / 274 | 1 431 / 286 | **1 533 / 300** | 1 520 / 295 | 1 568 / 303 |
| 08:55 (held out) | 1.00 | 1 175 / 249 | 1 444 / 278 | **1 541 / 288** | 1 519 / 284 | 1 579 / 291 |
| per hour | | 1 071 / 241 | 1 277 / 264 | **1 369 / 276** | 1 348 / 271 | 1 400 / 278 |

Cells are CRC-good LPDUs / unique named aircraft. Totals: +224 LPDUs, **0 lost**, +27 aircraft-period rows.

**dumphfdl's 124 "preamble rejected" LPDUs:** 97 are recovered (60 of 73 in the tuning period, 37 of 51 in the held-out
hour). Of the other 27, 20 are still rejected and 7 now sync but fail CRC. dumphfdl-only LPDUs overall: 173 → 76.

**Synthetic** (`hfdlbench --sens`, 60 bursts a step, 300 bit/s):

| condition | SNR | rescue off | rescue on |
|---|---|---|---|
| AWGN | −8 dB | 36 | 57 |
| AWGN | −7 dB | 46 | 60 |
| −3 dB echo | −7 dB | 31 | 57 |
| −3 dB echo | −6 dB | 40 | 60 |

The 50 % point moves 1–2 dB. At 600 bit/s the gain is smaller (with the echo at −6 dB: 31 → 48).

### False decodes: 0

- **Closed band.** The 13.3 MHz recording gives 0 LPDUs. 2 noise preambles were rescued in 26 min × 11 channels; both
  failed CRC.
- **Corroboration.** Of the 224 extra LPDUs:
  - 217 come from an aircraft the merged decoder or dumphfdl also decoded in the same recordings;
  - 4 are in the Air's live HFDL table;
  - 3 are logons whose ICAO block matches the airline: 152018 SU1294 and 15202A SU1148 (Russia, Aeroflot), 78926A
    CPA239 (Hong Kong, Cathay).
- **Implausible fields:** 0.

### Cost

The rescue runs only on a rejected preamble: 66 timing candidates × a 512-point FFT, about 0.2 ms on an M5.

- **Real IQ.** On the 5.6 MHz held-out hour (7 channels, about 2 950 rejected preambles), the whole run goes from 21.84
  to 22.46 s user. That is +0.6 s an hour, extra bursts decoded included: about **0.0025 % of an M5 core per channel**,
  roughly 3 % of the HFDL demodulator's own cost. A Pi, at about 8× slower, comes to about 0.02 % of a core per channel.
- **Noise.** test-hfdl's noise run reads 0.073 % of a core, against 0.068 % before. Detections there are rare, so the
  difference is mostly run-to-run noise.

### Tried and not adopted

- **The FFT carrier FIRST for every preamble** (`HX_FRESFIRST`): +16 / −12 against the rescue, a reshuffle. It would
  also change bursts that decode today. Rejected.

### Tests

`VIBE_TESTS="test-hfdl" bash scripts/run-tests.sh`: **88 passed, 0 failed.**

- New: 30 weak 300 bit/s bursts at −7 dB decode 22 with the rescue off and 30 with it on (8 preambles rescued). At
  −5 dB it is 27 → 30.
- Checked: on ≥ N − 1, on ≥ off + N/10 at −7 dB, and rescues counted.
- Noise: 0 messages, 0 rescued.
- The digest changes (it hashes decoded flights; more decode now).

### What is left (rescue ∪ dumphfdl − rescue ≈ +31 LPDUs/h, +2 %)

dumphfdl-only LPDUs, 2.43 h:

| class | LPDUs |
|---|---|
| synced, then failed CRC (mostly 300 bit/s; probe SNR around 0 dB) | 34 |
| still rejected at the preamble | 20 |
| decoded, LPDU differs (multi-LPDU parsing) | 13 |
| not detected | 9 |

The headroom against dumphfdl is now small.

The next most promising lever is the **"decoded, LPDU differs" 13**. They are cheap to look at, because the burst
already passes CRC and they point at parsing. After that comes the 489 header-bad bursts a 2.4 h run still works.
Most of them are real but below threshold; that is a soft-value problem, and the net already showed it pays little.

### Tools (additions)

- **`hfdlx.h` / `hfdlbench.cpp`:**
  - `HX_FRES`, `HX_FRESHZ`, `HX_FRESCOH`, `HX_FRESM1`, `HX_FRESFIRST`;
  - the eight M1 scores per preamble (`seg`, `cm`) and `resc` in the JSONL;
  - `HX_TAP=chan,t0,t1,path`, which dumps a channel's 7200 S/s stream.
- **`report.py`:** `--base` / `--sw` (here `--sw sw2 --base detm3 --var fresg`).
- **Results:** in `~/vibesdr-ml/hfdl/results/sw2/` (`detm3`, `fres`, `fresg`, `ffirst`).

## Data and tools

- **Air.** IQ came only through a listener session's raw IQ out: 3 sessions at 192 kHz u8, each on its own VFO on the
  locked 0–32 MHz RX888. The radio was not retuned, nothing was configured or restarted, and no ssh was used. Listeners
  were 0 at the start; the sessions left cleanly (listeners 0, rawIqActive 0 at the end).
  - Note: the u8 stream's slow normaliser makes ±10 dB level steps inside a channel when something else in the 192 kHz
    window peaks. The server's own HFDL decoder sees float IQ without them, so these numbers are if anything pessimistic
    for both decoders.
- **Recordings.** `~/vibesdr-ml/hfdl/iq/` holds 10.6 GB of cu8 + json sidecars (centre, rate, start):
  - 07:29–07:55: 10 000 / 13 300 / 17 900 kHz windows;
  - 07:55–09:55: 5 600 / 10 000 / 17 900 kHz windows;
  - three 7-minute 09:55 stubs (unused);
  - `iq-trial/`: the 3-minute probes.
- **Other stores.**
  - `~/vibesdr-ml/hfdl/airtable/`: the Air's HFDL table every 10 min.
  - `~/vibesdr-ml/hfdl/results/`: dumphfdl JSON and our JSONL per variant.
  - `~/vibesdr-ml/hfdl/dumps/`: the NN dumps.
- **dumphfdl 1.7.0.** Built from source in the scratch dir (libacars 2.2.3; brew liquid-dsp, libconfig, pkgconf). It
  carries one local patch: bursts are stamped with the **sample** time instead of the wall clock, so the two decoders
  can be matched burst by burst.
- **Tools** (`tools/hfdl-gain/`):

| file | what it does |
|---|---|
| `hfdlrec.py` | recorder |
| `hfdlx.h` | vibe_hfdl.h + experiment switches |
| `hfdlbench.cpp` | switches through `HX_*`; `--sens` synthetic |
| `build.sh` | builds hfdlbench |
| `rundh.sh` | runs dumphfdl on one recording |
| `process.sh` | per finished recording: dumphfdl, the variants, the NN dump |
| `sweep.py` | runs variants over the recordings |
| `compare.py` | timed matching, and why we missed each LPDU |
| `newcheck.py` | corroboration |
| `report.py` | the table above |
| `hfdlnn.py`, `hfdlnnlib.py` | the net |
