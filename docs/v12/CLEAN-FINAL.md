# Clean-room rewrite: the last five (2026-12-02, branch b101-clean-final)

HFDL's message layer, the RS41 PTU maths, JS8's locator and callsign fields, WSPR's reported SNR, and the Chrysler
key fob. The 12-02 provenance audit (`docs/v12/PROVENANCE-REPORT.md` on b101-provenance) put each of them in its
review band or weaker. This branch replaces each one, unread, with code written from a facts-only specification.
This file records the sources, the procedure and every gate result.

Branch base: rx888-play `ac804e153`. Commits, one per item:

| item | commit |
|---|---|
| JS8 15-bit locator + 28-bit callsign | `9b61ef988` |
| WSPR reported SNR (calibration PROVISIONAL) | `73fa0abcf` |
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
