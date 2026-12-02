# Clean-room rewrite: the last five (2026-12-02, branch b101-clean-final)

HFDL's message layer, the RS41 PTU maths, JS8's locator and callsign fields, WSPR's reported SNR, and the Chrysler
key fob. The 12-02 provenance audit (`docs/v12/PROVENANCE-REPORT.md` on b101-provenance) put each of them in its
review band or weaker. This branch replaces each one, unread, with code written from a facts-only specification.
This file records the sources, the procedure and every gate result.

Branch base: rx888-play `ac804e153`. Commits, one per item:

| item | commit |
|---|---|
| JS8 15-bit locator + 28-bit callsign | `9b61ef988` |
| WSPR reported SNR (calibration PROVISIONAL; superseded by §4b, constants 0 by decision) | `73fa0abcf`, `8eab92897` |
| RS41 PTU | `d4df1fc4c` |
| Chrysler / Jeep / Dodge fob | `7cbba0db2` |
| HFDL coding layers, PDUs, ground stations | `6fd02b558` |

## Sources

- **The facts-only specifications.** A separate agent wrote them for this job (`final-spec/1-hfdl.md`,
  `2-rs41-ptu.md` with its golden CSV and three calibration blocks, `3-js8-grid-and-call.md` with `golden/`,
  `4-wspr-snr.md`, `5-ism-chrysler-fob.md`, in the coordinator's scratchpad on 12-02). Each states protocol facts,
  observable behaviour and acceptance tests, and lists its own sources. They are summarised below.
- **Standards and papers cited in the code:**
  - HFDL: ITU-R M.1458; ICAO Annex 10 Vol III / Doc 9741 / ARINC 635 as restated in the spec; the reveng CRC
    catalogue (CRC-16/IBM-SDLC, CRC-16/KERMIT); ARINC 618 for the ACARS block.
  - RS41: DF9DQ's RS41 decoder in the Ra firmware (`einergehtnochrein/ra-firmware`, `src/rs41/`, BSD-3-Clause) for
    the sensor model and calibration layout only. It was not opened during the rewrite, and **no code was taken**, so
    there is no notice to carry. `scripts/gen-licences.mjs` does not exist on this branch; if a licences screen is
    added later, DF9DQ belongs in its acknowledgements. Also Hyland & Wexler (1983), ICAO Doc 7488 / ISO 2533, and
    Alduchov & Eskridge (1996).
  - JS8: K1JT, "The JT65 Communications Protocol", QEX 2005 (the 15-bit and 28-bit fields), the IARU Maidenhead
    definition, and the JS8Call user guide's group list (protocol data, in `js8_groups.h`).
  - WSPR: the WSJT-X User Guide's 2500 Hz reference bandwidth, and K1JT & AA6E's WSPR 2.0 User's Guide.
  - Chrysler fob: the rtl_433_tests corpus README and recordings (test data only), FCC ID GQ43VT7T, and timings we
    measured ourselves.
- **Black boxes.** Today's build (`ac804e153`) was archived unread into a scratch directory and compiled with small
  drivers. Those drivers call only the public functions (`packGrid15`, `temperature`, `parseMpdu`, `ism_replay`,
  `test-hfdl --cu8`, `wspr_bench` …). Their outputs are the parity references.
- **Our own code**, read to learn the interfaces: callers, structs (`vibehfdl::Message`, `vibers41::Calibration`,
  `WsprSpot`, `vibeism::Burst`/`Reading`), the demodulators around the replaced ranges, the tests and the benches.

## Procedure

1. **Never read**: dumphfdl, rs1729/RS, JS8Call, WSJT-X/wsprd, rtl_433, the scratch provenance, licence-audit and
   tools folders, or the replaced ranges themselves.
2. **Each target was found by name** with `grep -n`, to get line numbers. Its range was then confirmed from the first
   few characters of the boundary lines and replaced in place by a script, without reading its body.
3. **New code was written from the spec alone.** It was tested against the spec's vectors and golden files, then
   against today's build as a black box. Where the spec left something to measurement (an edge rule, a wording), the
   black box settled it, and each such case is listed below.
4. **One commit per item.** Each commit ran its own suites: test-js8, test-wspr, test-rs41, test-rs41-service,
   test-sondes-types, test-ism, test-ism-unknown, test-ism-gallery and test-hfdl (no args, and `--quick`).

### ⚠ Three accidental exposures (recorded so the provenance record stays honest)

Three `grep` commands printed source lines inside the replaced ranges:

- **RS41.** A name search printed the declaration line of the old coefficient-order table. That line holds the 18
  index values of `kPOrder`. The same search also printed parts of the comment block that describes the old
  humidity and pressure model.
- **WSPR.** A search for the old function names printed about ten single lines from the old reported-SNR function.
  They showed a sine window, a noise normalisation and a ±1-bin peak pick.
- **Chrysler.** A search for `fob("` printed the old unit's single reporting line. It showed family 43 and the
  "N (several)" button wording.

None of these shaped the new code:

- The RS41 pressure order comes from the spec's own table. It is written as a direct (coefficient, power) → s-index
  table, not a 4j + k permutation.
- The WSPR estimator was designed before that grep. It uses a Hann window, a low quantile of the band and
  non-coherent integration along the track, none of which appeared in those lines.
- Family 43 is required by the spec, which asks for the same family number as today. The button wording is new
  ("unlock", "lock + panic (several buttons)").

## Gate results

### 1. HFDL: bit-identical on the 30-minute six-band recording ✓

- **Procedure** (spec §10): the six `~/hfdl-rec/hfdl_<centre>_250k.u8` files were copied read-only from the RX888
  box. Today's `test-hfdl` (built from `ac804e153`, where vibe_hfdl.h last changed at `32183d3a3`) and the candidate
  were each run with `--cu8 … 250000 <centre> <spec dial list>`.
- **Output mode.** Both builds were run with **`HFDL_TYPECODE=1`**, a new switch in `test-hfdl.cpp`. It prints the
  LPDU type as its numeric code instead of its label. It also prints every other field of the record: assigned ID,
  the flight's raw bytes, and the whole ACARS block (mode, ack, block ID, message number, flight, raw bytes, BCS
  result).
- **Result:**

| centre kHz | records (today / new) | differing lines |
|---|---|---|
| 8 901 | 799 / 799 | 0 |
| 10 060 | 7 / 7 | 0 |
| 11 285.5 | 384 / 384 | 0 |
| 13 307.5 | 212 / 212 | 0 |
| 17 943 | 116 / 116 | 0 |
| 21 962.5 | 0 / 0 | 0 |
| **total** | **1 518 / 1 518** | **0**, aircraft tables included (5 / 58 / 0 / 105 / 79 / 101 aircraft) |

  The only line that differs is the CPU-time line. The type mix matches the spec exactly: 0x0D 479, 0x4F 317,
  0x9F 243, 0x1D 226, 0xBF 144, 0x3F 109. HFNPDUs: ACARS 519, frequency report 461, performance report 186.
- **Self-tests.** `test-hfdl` with no args and with `--quick` pass. The 6535 kHz fixture still gives KNE572 and
  CAL082 with their positions, and the synthetic digest is unchanged (`e8c1cb49aaa7c8db`). The only output that
  differs is the LPDU labels, which are now our own wording.
- **New unit checks:**
  - the scrambler's 72-bit vector and its restart;
  - all six deinterleaver sizes, which cover the eight modes;
  - CRC check value 0x906E;
  - bursts (a)–(e): the logon request from Frankfurt, the header CRC of (b), the eight-record uplink, ACARS JY-RBC
    with flight RJ0111, and the no-fix logon;
  - an SPDU gives nothing.

  ⚠ The spec quotes burst (c)'s registration as ".B-LXN". Our shared ACARS parser returns "B-LXN", for today's build
  and the new one alike, so the test pins "B-LXN".
- **Ground stations.** Now in `vibe_hfdl_stations.h`: ID, short name, site, position, and the active-frequency
  snapshot from the airframes.io API fetched 12-02.
  - There is still no system-table (0xD0) capture, so the full per-station frequency table cannot be rebuilt yet.
    Getting one needs a long listen on a busy frequency.
  - Two other tables were not in this scope and were not touched:
    - `vibe_avi_service.h`'s station position table, at about line 112;
    - `vibe_bg_everything.h`'s background frequency list.

    The provenance checker does not flag either. They could move into the stations file once a system table has
    been captured.

### 2. RS41: matches the golden set; pressure unverified on air ✓

- **Real frames.** All 180 frames (K1930308 ×120 and L1830070 ×60) match the golden CSV to 4 dp. The tolerances were
  0.01 °C, 0.1 % and 0.01 hPa. "Nothing" appears exactly where it should.
- **Synthetic RS41-SGP block.** It gives **112.5157 hPa** (spec: 112.52 ± 0.01).
- **Behaviour rules.** 21 142 seeded probes were compared with today's build as a black box, with **0 differences**:
  - 1 000 random pressure triples and module temperatures;
  - 20 000 temperature, Tu and humidity cases near the references and at the window edges;
  - the ISA layer edges, the dew-point limits and eₛ;
  - each of the 51 fragments missing in turn;
  - the model-name test.
- **Rule settled by the black box.** The 3-count reference guard also applies to the humidity sensor's own
  temperature (counts 6–8). The spec states it only for the air sensor.
- **Where it lives.** `vibeserver/testdata-rs41/` and test-rs41 section 4c run all of this permanently.
  test-rs41-service and test-sondes-types pass.
- ⚠ **Pressure is still unverified on air.** No RS41-SGP has been recorded. When the Pi 500 next hears one, record
  at least 60 s of IQ and add its frames to the golden set.

### 3. JS8: byte-identical ✓

- `js8-grid-pack.txt` (32 400 locators) and `js8-grid-unpack.txt` (all values 0–32 767) are reproduced byte for byte.
- The 30 callsign cases are identical. The five invalid locators give 32 767.
- **Random comparison.** 1 200 000 random 1–7-character strings over [0-9A-Z /@Pa-z] (two seeds), plus a sweep of
  values, plus every group name with and without /P, were compared with today's build: **0 differences**.
- **Edge settled by the black box.** "/P" on its own is not a portable suffix. The suffix needs at least one
  character before it.
- **Bench not run.** The JS8 end-to-end bench (`tools/js8-bench`) needs recordings in `~/VibeSDR-test-audio/js8/`,
  which is not on this Mac. test-js8 passes; its real-signal section reports NOT RUN for the same reason.

### 4. WSPR: estimator and harness built; calibration PROVISIONAL ⚠

- **The rewrite:**
  - **S.** Integrated non-coherently along the decode's own tone track, one symbol at a time.
  - **N₀.** Every pass's frames are taken through a Hann window, applied as a 3-term kernel on the search's existing
    FFT, and averaged over the slot. N₀ is the 10th percentile of that spectrum over ±100 Hz, divided by its Gaussian
    expectation. It is measured on the residual that each pass searches.
  - **Reported figure.** measured + kCal0 + kCal1·busy, where *busy* is the fraction of the band 3 dB above the floor.
- **Synthetic (set C):**
  - **Sweep, −10 to −28 dB** (12 trials a step). The mean reported error is 0.0 dB at every step except −28 dB
    (+0.2). Today's ranges from −0.1 to +0.1.
  - **Crowded band.** 25 stations over 8 slots gave 160 spots, the **same spots as today**. Reported minus truth:
    mean −0.25 dB, sd 0.66, worst 2.7 dB. Today: mean +0.26, sd 1.15, worst 4.3.
  - **New against today, per spot.** 86 % agree within 1 dB and 99 % within 3 dB. Where they differ, the new figure
    is the one closer to the truth.
  - **The definition figure on the same crowd reads 5 dB low.** That is the same direction as the
    community-versus-definition gap on real busy bands. The new floor removes that bias without any calibration.
- **New test.** test-wspr has a new section, "reported SNR on a crowded band": mean within ±1 dB of the truth, none
  outside ±3 dB, and the occupancy term in range.
- **Missing data.** The October recordings and their reference spots are not on this Mac or on the RX888 box (sets
  A and B). The real-band agreement is therefore **unmeasured**, and **kCal0 = kCal1 = 0 are provisional**.
- **Harness, ready for when they arrive:**
  1. `wspr_bench wav FILE START DIAL --ref SPOTS.jsonl --cal` prints one `C …` line per spot.
  2. `tools/wspr-bench/fit-cal.py --fit A.cal B.cal --hold C.cal` fits the two constants on some files and reports
     held-out files. The reference is either the `--ref` receiver or, with `--wsprlive LAT LON`, the median of
     WSPRnet reporters within 300 km, taken from wspr.live.

  The fitter was checked on synthetic data, and the wspr.live query was checked live.
- ⚠ **Risk on real bands until calibrated.** Today's figure was tuned to agree with STUEY3D within ±1 dB on average.
  The new one is uncalibrated, so on a busy real band it may read a few dB away from today's figure until the
  constants are fitted. Shipping before that fit means spots to PSK Reporter and WSPRnet may carry that offset.

### 4b. WSPR reported SNR: second clean-room rewrite by a fresh implementer (branch b101-wspr-snr2) ✓ synthetic, ✓ decided (Stuart 12-02)

**Why a second rewrite.** While working, the first implementer accidentally saw about 10 lines of the old
reported-SNR function. Stuart's rule is that the implementer never sees the original, so a fresh implementer rewrote
the estimator from the specification alone.

**Fresh-implementer statement.** I wrote `symbolPower`, `cellFloor`, `measurePass` and `reportSlot` in
`decoders/digimodes/wspr_decoder.cpp`, together with the calibration constants. My only sources were:
- the clean-room specification `4-wspr-snr.md`;
- the public definition of SNR in a 2500 Hz reference bandwidth (WSJT-X User Guide, WSPR 2.0 User's Guide);
- general spectral-estimation facts: a rectangular window's sidelobes fall as 1/(πΔfT)², and noise power in a DFT cell
  is exponential on Gaussian noise, so a quantile q estimates the mean as x_q / −ln(1 − q).

I did not open, grep or diff wsprd, WSJT-X or any K1JT code, or any earlier version of `wspr_decoder.cpp`. I did not
read the body of the first rewrite (`73fa0abcf`). I found its line range by function name, with line numbers only,
and deleted the range unread.

I did read the rest of `wspr_decoder.cpp` to learn the interface: the decode loop, `track`, `bandNoise` and `search`.
`search` still held a Hann-window per-bin accumulation that fed the old floor; I saw it there and removed it. The new
floor does not use a Hann window. I also read `tools/wspr-bench/fit-cal.py`, as the task asked. It named the old
model's form (an intercept plus an occupancy slope). I rewrote that script and chose my own terms. The comments cite
only the specification and the literature.

**The method** (the comment above `symbolPower` gives the full detail):
- **S, the signal.** For each of the 162 symbols, a one-symbol rectangular DFT at the tone that was sent, along the
  decode's own frequency, start and drift. On average E|X|² = 256²·A² + μ. The 162 values are averaged, and each is
  measured on the residual its own pass searched.
- **N₀, the noise.** Taken from the last residual of the slot, the one with the most signals subtracted. It uses the
  spectrogram cells over ±100 Hz; these are the same rectangular one-symbol DFTs, so μ is in the same units as S.
  - Every decoded signal's span is masked. The margin is 2.2 Hz plus a leakage margin √(ρ/0.05)/(πT), capped at 30 Hz,
    where ρ is the signal's peak cell SNR.
  - The floor is the 20th percentile of the unmasked cells divided by −ln 0.8.
  - If less than 24 Hz of band is left unmasked, the leakage margins shrink first.
- **The figure.** SNR = 10·log₁₀((S − μ)/(256·μ) · 375/2500), then rounded and clamped to [−40, +30].
- **Moved to the end of the slot.** The reported figure is now filled in when the slot ends, not inside
  `refineAndDecode`. This lets every decode be masked out of the floor. The decodes do not change.
- **`snrTrue` is unchanged.** It still uses pass 1's floor: `search` caches `bandNoise` before a later pass overwrites
  the spectrogram.
- **Cost.** About 41 k multiply-adds per spot, plus three `nth_element` calls per slot. The bench's CPU per slot is
  unchanged (40 m 481 vs 484 ms, 20 m 157 vs 157 ms), so the code stays scalar.

**Two measured features** feed the calibration. Both are exposed in `WsprSpot` and in the bench's `--cal` lines:
- `busy`: the share of the band that the decoded signals cover.
- `spread`: the floor cells' median over their 10th percentile, each scaled to an exponential's mean. It is 0 dB on
  Gaussian noise.

**Results: synthetic** (test-wspr; Mac arm64 and Lenovo x86_64 give identical output).

| test | result | bar |
|---|---|---|
| sweep −10 … −28 dB, 2 dB steps, 6 slots each (frequency, DT, drift varied; fading on alternate steps): worst step mean | +0.17 dB (−0.28 before rounding) | ±0.3 dB |
| same sweep, worst single unfaded spot | 1.0 dB | ±1.5 dB |
| crowded band (25 stations, 4 slots, 77 spots): mean / sd / worst | −0.12 / 0.56 / 2.0 dB | −0.25 / 0.66 / 2.7 (first rewrite) |
| one station on an empty band | −22 reported for −22, busy 0.044 | ±1 |
| the rest of test-wspr (protocol, synthetic decodes, hashes, noise, subtraction, live) | all pass | — |

**Results: real recordings.** RX888 box, 2026-12-02 from 15:54 to 16:24 UTC, 16 slots each on 40 m and 20 m,
recorded at the same time. Files, method and references are in `~/VibeSDR-test-audio/wspr-2026-12-02/README.md`.
- **Decodes (gate 3).** The decodes are identical to b101-clean-final's on both recordings (254 + 55 spots): every
  field except `snr` is the same.
- **The reference.** WSPRnet reporters within 300 km of IO92nh, from wspr.live; a station counts only if at least 3
  of them heard it. A receiver is not the median receiver, though. Over 17 days in the same 15:54–16:30 window,
  STUEY3D (this RX888 and antenna, running wsprd) read **+3.08 dB** above that median on 40 m and **−2.26 dB** below
  it on 20 m. So the table shows both the raw difference and the difference against "the median plus STUEY3D's
  offset", which is what a WSPRnet reporter on this antenna would have said.

| band | matched | new − nearby median (mean / median / sd) | old − nearby median | new − STUEY3D-equivalent (mean) | old − STUEY3D-equivalent (mean) |
|---|---|---|---|---|---|
| 40 m (busy) | 251 | +3.75 / +4.0 / 5.9 | +4.32 / +4.0 / 5.8 | **+0.67** | +1.24 |
| 20 m (quieter) | 53 | −4.77 / −5.5 / 6.2 | −4.70 / −5.0 / 5.9 | **−2.51** | −2.44 |

- **Spread.** The per-spot spread (sd ≈ 6 dB) is the spread between receivers, and the old estimator shows the same.
  STUEY3D's own history against its neighbours has sd 4.9–6.0 dB.
- **20 m.** Both estimators read about 2.5 dB under STUEY3D-equivalent there. That is the receiver chain (VibeServer's
  listener audio and AGC versus UberSDR's wsprd) or the day's propagation, not the estimator.

**Calibration: all three constants stay 0**, on the evidence:
- Without any calibration, the masked-band definition already sits at +0.7 dB on busy 40 m, closer than the old figure.
- Within a band, the spread term's fitted slope is −0.07 dB/dB, which is nothing.
- Across the two bands, `busy` only separates 40 m from 20 m. The fit gave +2.24 dB + (−4.45)·busy, which models the
  antenna's per-band advantage, not the estimator. It would also put a lone station on white noise 2 dB high, which
  the community scale does not do (spec §3.2).
- On held-out odd slots the fitted model's sd was no better (5.6 vs 5.9 dB in-sample, 6.3 vs 6.1 overall).
- Refit with `fit-cal.py` once recordings from other sites and times exist.

**New against old (spec criterion 2).**
- **20 m.** Mean −0.09 dB; 100 % of spots within ±1 dB and 100 % within ±3 dB.
- **40 m.** Mean −0.58 dB, but only 79 % of spots within ±1 dB and 95 % within ±3 dB.
  - The differences are offsets across whole slots, not single spots. For example, every spot in 15:56 reads 4 dB
    under the old figure, and 16:00 reads +1.3.
  - These are the first slots, where the noise was not Gaussian (spread 1.9–4.5 dB, against under 0.9 later).
  - One spot, DK2OH (pass 2, the old figure −29), reads −38: on the residual its track holds almost no power, and the
    definition figure (`snrTrue`) reads −40 too.
- This is the risk the spec flagged for busy 40 m. The aim is agreement with WSPRnet, not with the old figure, so I did
  not tune towards the old numbers. Against WSPRnet the new figure is as close as the old one on 40 m and 20 m.
- **The bar to keep.** If the ±1 dB-per-spot bar against the old estimator matters, it needs Stuart's call.
- ✓ **Decided (Stuart, 12-02).** The per-spot "±1 dB against the old estimator" bar is **dropped**. The goal is
  agreement with WSPRnet, not with the old figure, and against WSPRnet the new figure is as close as the old one.
  **The calibration constants stay 0**, as above. Merged into the local6 test build (b101-local3). Refit with
  `fit-cal.py` only when recordings from other sites and times show a real offset.

**Provenance.** `check-provenance.mjs --report-only` (from origin/b101-provenance) on `wspr_decoder.cpp` flagged
nothing. The 25 reported pairs all sit at lines 64–70, 132–167 (Bob Jenkins' lookup3, public domain), 521–526 and 641.
None is in the new estimator (lines 702–862).

**Tools.** `tools/wspr-bench/fit-cal.py` was rewritten with three subcommands:
- `fetch` saves the wspr.live reference for a set of slots;
- `history` gives a reporter's usual offset from its neighbours;
- `fit` takes `--terms`, `--offset`, `--hold-odd-slots`, `--today` and `--no-fit`.

`wspr_bench --cal` now also prints `spread` and the reported figure.

### 5. Chrysler fob: corpus gate ✓

- **Folder.** All 7 `chrysler_car_remote` recordings match, with today's IDs and buttons: 401A7FED lock, panic and
  unlock; 40FC4ACD, 40E8CA2E, 40C58F03 and 403F7033 panic.
- **Full corpus.** All 3 724 recordings were run through `ism_replay` (new build) and compared, file by file, with
  today's build's result list: **identical** in status and readings. Totals: match 2428, WRONG 0, false alarms 0.
  There is no Chrysler reading outside its own folder.
- **Baseline file.** Against `tools/ism-bench/baseline-2026-12-02.json` (taken at 90351ded8), 43 files differ. All 43
  come from decoders that improved since that baseline (HT680, Allstar, Bresser 6-in-1 …), and none involves
  Chrysler.
- **Guards added:**
  - the button bits must agree with the several-buttons bit;
  - the bit period must stay within 10 % of the row's own median;
  - a frame heard once gets `confirm`, so it is shown only after a repeat; one heard twice alike in a burst stands.

  The period window was widened to 0.9–6 ms because test-ism's synthetic Chrysler case uses a 1.05 ms period. The
  real fobs measure 3.98–4.20 ms. The corpus was re-run after the change: still identical, with 0 false alarms.

### Provenance

`scripts/check-provenance.mjs --report-only` (from b101-provenance) was scoped to the five files and run on today's
tree (`ac804e153`) and on this branch. The table shows each file's strongest pair with its named upstream:

| file | before | after |
|---|---|---|
| vibe_hfdl.h ↔ dumphfdl | lpdu.c: **3 verbatim strings** (score 90) | lpdu.c: **nothing**. What remains is hfdl.c table 30 (score 15), at our line 53: the A-sequence octets, which belong to the demodulator and are out of scope. |
| js8_message.cpp ↔ JS8Call varicode.cpp | **region 25** + 1 string (80) | region **0** + 1 string (30). The string is our line 13, the frame alphabet `kAlnum`, which is outside the replaced ranges. |
| vibe_rs41.h ↔ rs1729 | table 137 / code 45 (159) | unchanged. Both regions are outside PTU: lines 36–44 are the whitening mask and lines 229–233 are `ecefToLla` (frame layer and GPS, out of scope). No pair touches the new PTU lines. |
| wspr_decoder.cpp ↔ wsjtx | `nhash` 130 (202) | unchanged. This is Bob Jenkins' lookup3 (public domain), outside the SNR code. The old SNR region was already "not seen". |
| vibe_ism_remotes.h ↔ rtl_433 | no pair reported | no pair reported |
| vibe_hfdl_stations.h, js8_groups.h | — | no pair reported |

No pair is flagged under the checker's thresholds, before or after.

### x86

The new code adds no SIMD. Every routine rewritten here is scalar: a bit-level layer, or a once-a-pass loop in WSPR.
The x86-64 run on the Lenovo (nice -n 19, run serially after the Lenovo's own build had finished):

- **test-hfdl.** Today's build and the candidate both pass `--quick`, with the same digest `e8c1cb49aaa7c8db`.
- **8901 kHz replay.** The candidate on x86 is byte-identical to today's build on x86, and also to the candidate on
  arm64: 799 records.
- **JS8.** The three golden files are reproduced byte for byte.
- **RS41.** The golden CSV is reproduced exactly.
- **Suites.** test-js8, test-wspr, test-rs41, test-rs41-service, test-ism and test-hfdl all pass.
- **Bug found and fixed in our own probe generator.** At first, 19 of the 21 142 RS41 rule probes differed on x86.
  The cause was the generator, not the decoder: it converted a negative double to uint32, which is undefined
  behaviour (arm64 gives 0, x86 wraps), so the two machines probed different count triples. On x86, today's build
  and the new one still agreed on all 21 142 probes. The generator now makes that conversion explicit, and both
  architectures pass with 0 differences.

### ⚠ iOS prebuilt library

`modules/vibe-local-sdr/libs/libvibelocalsdr_ios.a` is a prebuilt binary, and it still holds the OLD
implementations. iOS gets the clean code only after `build_ios.sh` rebuilds it. That is a release step, not done
here.
