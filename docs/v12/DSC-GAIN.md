# DSC decode gain on the Air's RX888 (12-11)

> **Superseded in part by docs/v12/DSC-FALSE.md (12-11):** the shipped receiver's wrong calls are now withheld by a strict
> gate (Stuart: accuracy first). Under it GRAM + selfOk still add 15 calls on the Air (both periods together), and 0 wrong in
> 105,145 held-out bench calls; the numbers below are before the gate.

Stuart, 12-11: try the HFDL decode-gain lessons (docs/v12/HFDL-GAIN.md) on DSC first; NAVTEX is not touched. Branch
`dsc-gain` (worktree `~/VibeSDR-dsc-gain`, off `air-1210` ea30e0056). Not pushed, nothing deployed.

## Answer

**The shipped DSC receiver is already close to its limit on this antenna.** Every classical lever that paid on HFDL was
tried and measured; three gave nothing. What does pay is small:

- **GRAM**, a second reading of a call that failed its check, by its fields: about **+1 % calls**.
- **Clean self-calls shown**: about **+3 % calls**. This one is a policy change for Stuart.

Together: about **+5 % calls and +5 % unique MMSIs an hour**, nothing lost, 0 calls on 27 h of real band noise and
interference, no measurable CPU. The held-out period (never looked at while tuning) gave the same +10.

## Data

- **Recordings.** The Air (192.168.86.73:48000, RX888, 0–30 MHz), recorded as three ordinary listener sessions
  (`tools/dsc-gain/dscrec.py`, from HFDL's recorder):
  - 48 kS/s IQ centred on 2187.5, 8414.5 and 12577 kHz, the three busiest in the Air's own DSC log that morning;
  - from 12:57 UTC, rotated hourly;
  - with the Air's live DSC log snapshotted every 10 min;
  - 0.35 GB an hour a channel. Data in `~/vibesdr-ml/dsc/` (IQ in `iq/`, live log snapshots in `iq/live/`, reference
    build in `ref/`).
- **Restarts.** The Air's server was restarted several times (14:45, 15:00, 15:11, 15:21, 15:26 UTC — engine swaps).
  The recorder reconnected each time, so the held-out period is 1.30 h a channel of fragments (13:57–15:21). It was
  never decoded until every lever was fixed. Recording was stopped at 15:35 when the drops continued; files under a
  few minutes were discarded.
- **Bench.** `tools/dsc-gain/dscgain.cpp` brings the IQ to the server's decoder tap (vibe_hf_iq.h):
  - +1700 Hz;
  - ±3.2 kHz flat;
  - 12 kS/s analytic audio into `dsc::Receiver::processIq`, exactly as `vibe_dsc_run.h` feeds it.
  - With `--off`, it cuts a DSC channel out of a wider recording (the HFDL IQ, for noise).
- **Reference.** OpenWebRX+'s DSC chain (luarvique/csdr: AGC → FM demod → lowpass → Gardner timing → CCIR493 → DSC).
  - It was built on the Mac from source as a black box and run on the same IQ (`tools/dsc-gain/reffeed.cpp`,
    `runref.sh`).
  - The build drops libsamplerate (stub), exec and SSTV, and ports the mirrored ring buffer to mach `vm_remap`. Nothing
    was installed.
  - Its decoder source was not read, and nothing of it is in ours (DSC.md's clean-room note still holds).
  - It decodes about 40 % of what ours does: hour 1, 83 clean calls against our 205, and every one of them is ours too,
    or a self-call (below). So it corroborates; it does not find our losses.

## Where the shipped receiver loses (hour 1, 3 channels)

- **Decoded:** 205 calls.
- **Candidates that read a format specifier but made no call:**
  - **143 "too long"**: nearly all noise syncs that never found an EOS.
  - **47 failed the check at an EOS the DX repeats confirm.** About 30 of these are real calls with no copy decoded
    elsewhere; the rest are a second, misaligned candidate on a call that decoded anyway.
    - Of the 30, most have **3–8 symbols wrong in both copies**: a fade or a burst. A second look that trusts the copy
      that is itself a valid word could not help: positions with *neither* copy valid were 2–8 per call.
    - A handful are 1–2 symbols short of a check.
  - **15 "signal lost"** mid-call.
- **10 "failed" at emit:**
  - **8 are a ship calling its own MMSI**, clean (check as received, nothing in doubt). The shipped rule "no station
    calls itself — a misread" drops them.
  - 2 are calls in doubt.
- **What frequency, sync and copies are not.**
  - Decoded calls sat within ±15 Hz but one (−52 Hz). Shifting the IQ ±25 / ±50 Hz and taking the union added **no**
    call.
  - Lowering the phasing / keep / format thresholds (0.55/0.45/0.40 → 0.40/0.35/0.35) changed **nothing**, not even the
    false-sync count.
  - Triggering the phasing search one bit from an RX phasing word changed nothing either: every phasing that clears the
    soft 0.55 gate already has an exact register match.

## The levers measured

| lever | idea (from HFDL) | result on the Air | kept |
|---|---|---|---|
| `sync1`: phasing trigger one bit from an RX word | second sync detector for faded preambles | 0 calls | no |
| sync / keep / format thresholds lowered | — | 0 calls | no |
| frequency rescue (bench: IQ shifted ±25/±50 Hz, union) | FFT carrier rescue | 0 calls | no |
| `look2`: every symbol from a copy that is a valid word, ECC + parse, unique | soft second look | 0 calls (failures have 2–8 positions with no valid copy) | no |
| `softN`: bounded per-bit soft value (lo−hi)/(lo+hi+noise) | burst-robust soft values | 0 gained, 1 lost (12 min) | no |
| **GRAM**: each symbol restricted to what its field allows, ECC exact as received | second look on check failures | **+2 calls/h** | **yes** |
| GRAM + coast-station dictionary for MMSI fields | — | +3 more/h, but **4 wrong** on the bench | no |
| **selfOk**: a clean self-call shown | — | **+8 calls/h** (2187.5) | **yes** (Stuart's call) |

### GRAM

**When it runs.** Only on a call whose check failed at an EOS that the DX repeats confirm, so only on calls the shipped
receiver drops. The call is read again with each symbol the best word **its field allows**:
- address / self-ID: four symbols 0–99 and a last that is a multiple of 10;
- category, tc1, tc2: their tables;
- a frequency field: `126 126 126` or three digit symbols, decided jointly.

It covers the plain layout (F, [5], category, self-ID, tc1, tc2, two frequency fields, EOS) of formats 120, 123, 114, 102
and 116: every test call and acknowledgement on HF.

**Accepted only if all of these hold:**
- the ECC, **read as received and never changed**, matches exactly. It stays an independent 7-bit check, unlike the
  shipped correction, where the ECC both finds and fixes;
- ≤ 8 symbols changed;
- `parse()` passes;
- **one of the ECC's own copies is itself a valid word equal to the check, or ≤ 5 positions are in doubt**.

**Bench** (`DSC_GAIN=… dsc_bench snr 100`: 16 formats × 100 draws a point, MF/HF AWGN, Rayleigh 0.5 Hz and VHF, 27 200
calls a run):
- Ungated, GRAM made 195 calls, 2 wrong (doubt 7 and 12).
- With the gate: **171 more calls, 0 wrong.**

| condition | shipped | + GRAM |
|---|---|---|
| MF/HF AWGN −8 dB | 95.6 % | 96.2 % |
| MF/HF AWGN −10 dB | 25.1 % | 28.0 % |
| MF/HF Rayleigh −3 dB | 75.6 % | 77.7 % |
| MF/HF Rayleigh −6 dB | 36.0 % | 38.6 % |
| VHF 0 dB | 4.2 % | 4.9 % |

**Wrong calls on the bench.** The shipped paths themselves let **31 wrong calls** through in the same 27 200 trials, all
at the decode edge:
- MF/HF AWGN −10 dB: 7;
- Rayleigh −3 dB: 3; −6 dB: 10; −9 dB: 9; −12 dB: 1;
- VHF 0 dB: 1.

GRAM adds none. DSC.md's "0 wrong in 5 440" was a 20-draw run. This is the shipped correction's (k ≤ 2 symbols) residual
and was not changed here. It is worth a look of its own.

**Coast dictionary (rejected).** Reading an MMSI field as the best-matching coast station of the master plan
(vibe_dsc_coast_table.h) recovered 3 more calls an hour on the Air, but made 4 wrong calls on the bench. That is a
dictionary choosing a near miss. Rejected.

### Self-calls (selfOk)

**What they are.** On 2187.5 kHz ships send test calls **addressed to their own MMSI**, about 8 an hour, all clean. For
example: 257139000 three times in 30 s; 235109337, 244010871, 538011082, 250014107, 273295230, 220529000, 255805557. On
13:57–15:21 Spain's 002241022 sent a SAFETY call to itself on 2187.5, 8414.5 and 12577 at once.

**Evidence they are real:**
- OpenWebRX+'s independent decoder read 235109337, 257139000 and 538011082 off the same IQ with **its** check passing;
- 235109337 is also called by Norway's coast station on 8414.5.

**The change.** The shipped rule (DSC.md, 10-26) drops every self-call as a misread; the misreads it was made for had
symbols in doubt. `selfOk` shows a self-call **only when it passed exactly as received with no position in doubt**.

**Uncorroborated.** Four of the self-calls on the Air (250014107, 273295230, 255805557, 220529000) were heard once and
are not in the reference, the live log or any other call.

This reverses a rule of Stuart's, so it is one flag (`RxGain::selfOk`, set in `dsc::gain()`) to take out again.

## Results (calls / unique MMSIs in the period, caller and called; the same IQ)

| period (UTC) | h per channel | shipped | + gain | extra | lost |
|---|---|---|---|---|---|
| 12:57–13:57 (tuning) | 1.00 | 205 / 139 | 215 / 146 | +10 (GRAM 2, self 8) | 0 |
| **HELD-OUT** 13:57–15:21 (fragments) | 1.30 | 214 / 138 (165 calls/h) | 224 / 146 (172 calls/h) | +10 (GRAM 4, self 6) | 0 |

**Corroboration of the extras** (both periods).
- GRAM, 6 calls: 4 have both MMSIs in the Air's own live DSC log (the shipped decoder, other hours) or in other calls
  (Curaçao 003061000 ← Malta 249693000, Madeira 002550100 ← 255916274, Greece 002371000 → 538005202, Australia 005030001
  ← 441822000). 2 have one side only: 636093378 → 212365000, and 477345900 → 538007530.
- Self-calls, 14 calls: 10 corroborated (the reference decoder, other calls, or Spain's on three bands at once); 4 not
  (250014107, 273295230, 255805557, 220529000).

## False decodes

- **Real noise and interference: 0 calls**, shipped and with every lever on. That is 97 603 s (27 h) of DSC channels cut
  from the Air's HFDL recordings: the closed 13.3 MHz band (8.1 h) and the 10 MHz HFDL band full of 1 800 Bd bursts
  (19 h), 19 offsets each. Formats read: 114 either way. False syncs: 6 766 either way.
- **Synthetic noise:** test-dsc's 10 min with the levers on: 0.
- **Bench:** GRAM gated, 0 wrong in 27 200 calls.
- **On air:** every extra is error-checked. GRAM's ECC is exact as received. A self-call passes its check as received
  with nothing in doubt. All are valid DSC calls (`parse()`). None is uncheckable. The five without outside corroboration
  are listed above.

## CPU

- GRAM runs only on check failures (about 50 an hour a channel). Receiver CPU per channel on the Air's IQ: **0.00817 %
  shipped vs 0.00817 %** with the levers, of an M5 core.
- `dsc_bench cpu 600`, a call every ~10 s: MF/HF 0.026 → 0.027 %, VHF 0.037 → 0.038 % (run-to-run noise).
- No new state, no new RAM.

## In the decoder

- `dsc::RxGain` (dsc_decoder.h): off = the shipped receiver.
  - With it off, the decoder builds the same calls as before; the only additions are `#ifdef DSC_DIAG` prints and a
    `why` field.
  - test-dsc checks that with the levers on, every call the shipped receiver makes is made the same (32/32, clean and at
    −8 dB).
- `dsc::gain()` = GRAM (8, ECC copy or doubt ≤ 5) + selfOk. It is on in `vibe_dsc_run.h`, for both the audio and the IQ
  receivers.
- `Receiver::Stats::rescued` counts the calls only the levers made.
- `DSC_DIAG` (bench builds): why each candidate died, GRAM's verdicts, the calls withheld.
- **NAVTEX untouched:** the SITOR-B / NAVTEX decoder does not include dsc_decoder. All NAVTEX suites pass unchanged.
- **Tests** (test-dsc, new):
  - GRAM reads a call with four symbols gone in both copies, which the shipped receiver drops;
  - levers on change no shipped call;
  - a clean self-call is shown;
  - 10 min of noise with the levers on → 0.
- `VIBE_TESTS="test-dsc test-dsc-coast test-maritime-combo test-navtex test-navtex-fec test-navtex-quality
  test-navtex-snr test-navtex-warm test-navtex-warn test-navtex-map test-navtex-met test-sitora"`: all pass.

## Tools (`tools/dsc-gain/`)

- `dscrec.py`: the recorder. One listener session per channel, 48 kS/s IQ, clean leave, live-log snapshots.
- `dscgain.cpp`: the bench. Calls as TSV, stats, CPU. Options `--gain`, `--set k=v`, `--off`, `--shift`, `--noise`.
- `compare.py`: shipped vs variant per period. Extras, losses, and the corroboration of each.
- `offsets.py`: each decoded call's carrier offset from the IQ.
- `reffeed.cpp`, `runref.sh`: the reference chain's input, and a run of it.
- `tools/dsc-bench`: `DSC_GAIN="gram=8,…"` runs the synthetic bench with levers on.

## Not done / next

- **The 30-odd real calls an hour that fail with 3–8 symbols wrong in both copies** are the headroom left (about 15 %).
  - No safe single-call rule reaches them.
  - What could: **combining a call's repeats**. A ship retries an unanswered test call, a coast station sends its
    acknowledgement three times, and a distress alert comes five times. The same call failed twice in hour 1 with
    different symbols wrong each time (to Egypt 006221111, from 219027923, 322 s apart).
  - That needs failed candidates matched by their soft words and a strict gate. It was not built.
- The shipped correction's 31 wrong calls in 27 200 edge trials deserve their own look (DSC.md says 0).
