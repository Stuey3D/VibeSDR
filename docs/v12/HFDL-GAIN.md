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
