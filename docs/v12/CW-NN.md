# CW neural reader

A second reader for the CW skimmer: a small network of our own, run in integers inside `cw_skimmer`. It reads beside the
classical reader on every confirmed signal, and both go through the same rules. It is **off by default**: it is switched on
only once a weights file passes the gate below.

The memory note `cw_neural_decoder_plan` holds the history (v1–v8: data, labels, results).

## The pieces

| piece | what it does |
|---|---|
| `tools/cw-nn/cwgen.py` | Synthetic training data |
| `tools/cw-nn/spotlabel.py` | Real training data. Each M9PSY spot is aligned on our patch dump by the call's own Morse template. `--context` also keeps the words either side, but only when every word is explained. |
| `tools/cw-nn/train.py` | Training, on the Lenovo GTX 1650 only (nice, `--sleep-frac 0.5` duty cycle; never on the Mac) |
| `tools/cw-nn/avgckpt.py` | Averages a run's epochs (say 6–10). Single epochs vary too much to pick one. |
| `tools/cw-nn/export.py` | Turns a `.pt` into a **`.vcwn` weights file**. It is also the bit-exact integer reference and writes the golden vectors. |
| `decoders/cw_nn.h` | The engine. Header-only, NEON (ARMv7 and arm64, plus dotprod) / SSE2 / scalar, streaming. |
| `decoders/cw_skimmer.cpp` | Runs it as the second reader (`nnStep` → `nnEndWord` → `checkCall(s, 1)`) |
| `vibeserver/test-cw-nn.cpp` | Golden vectors: bit-exact or fail. Also checks the arch-hash refusal and measures cost. |
| `tools/cw-nn/gate.sh` | The gate: the contest recording through the real skimmer, then the score |
| `tools/cw-nn/eval_kiq.py`, `spotcheck.py`, `contest_score.py` | Offline scoring: the net with simplified rules; held-out sets; the contest judgement |

## Weights are data, not code

A `.vcwn` file holds:
- `VCWN`, then format 1;
- the **arch hash** (FNV-1a 64 of the architecture string, which is the same in `export.py` and `cw_nn.h`);
- a JSON header: version, training run, source checkpoint and its sha256, activation scales, calibration sets;
- the tensors.

The engine refuses a file whose arch hash differs from its own. As long as the architecture stays the same
(CwNet v2: 17→64→96→96 convs, GRU 128, 43 classes, about 175 k parameters), **retraining needs no code change.**

## The loop: train → export → gate → ship

1. **Train** on the Lenovo, starting from the current weights, with the new spot and context sets (`train.py --real a.npz@3,ctx.npz@8 …`).
   Keep every epoch (`--keep-epochs`) and average epochs 6–10 (`avgckpt.py`).
2. **Held-out**: run `spotcheck.py` on a recording that was never trained on. Use both the single-call crops and the context
   windows. Today's set is the 20 m capture of 12-02, 12:56–16:09 (302 calls, 2,569 crops, 747 context windows).
3. **Export**:
   ```
   python3 tools/cw-nn/export.py --model run.avg6-10.pt --out cw-<ver>.vcwn --version <ver> --run "<what it was trained on>" \
       --calib <training ctx npz>,<training spot npz> --check <held-out ctx npz>
   ```
   - `--check` prints the float and quantised exact-read rates; they should be within about a point.
   - To move the test's reference, add `--golden test/fixtures/cw-nn/golden-<ver>.bin --golden-patch <a patch dump>` and commit the pair.
4. **Gate**: `tools/cw-nn/gate.sh cw-<ver>.vcwn` (references in `~/VibeSDR-ml/gate`). It passes only when:
   - accuracy (references plus the weekend archive) is **≥ 99 %**, and
   - it finds **more of M9PSY's calls** than the classical reader alone.
5. **Ship**: put the file beside the server and name it in the skimmer config (`Skimmer::Config::nnWeights`), or set
   `VIBE_CW_NN=<file>` for the scoring tools and benches. Unset = off.

## The engine (`decoders/cw_nn.h`)

- **Input** is the skimmer's own patch: the 17 bins around the signal, as int8 `round(40·log10(P/μ))`, clamped below at −40.
  The skimmer already computes this spectrum, so the network needs no FFT of its own.
- **The integer pipeline**, all of which the Python reference reproduces exactly:
  - The three convs are int8 × int8, with BatchNorm folded in and per-row fixed-point requantisation (`(acc·M + B + 2²³) >> 24`), clamped to 0…127.
  - The GRU has int8 inputs and an int16 Q15 state, with gate sums in Q12. Sigmoid and tanh come from 4096-entry Q15 tables
    stored **in the file**, so no difference between maths libraries can creep in.
  - The logits are int64, then a greedy CTC decode.
- **Streaming**:
  - A fresh window starts every 562 hops from a zero state. The net was trained on 6-s windows and runs away on whole minutes.
  - A window's frames 140–420 are kept; the first window keeps frames 0–420. Two windows are alive at once, and a window stops
    after its last kept frame, so the work comes to about 1.5 windows per hop.
  - This matches `eval_kiq.py` frame for frame, except where a signal ends: eval re-reads the tail with the older window.
- **Per signal**: about 135 k multiply-adds per hop, which is about 25 M per second, and about 4 KB of state.

### Measured cost (one signal, one core; `test-cw-nn`)

| machine | kernels | hops/s | share of a core per signal |
|---|---|---|---|
| Mac (M5 Pro) | neon+dotprod | ≈ 290–360 k | 0.05–0.07 % |
| Mac (M5 Pro) | neon (ARMv8.0) | ≈ 290 k | 0.07 % |
| Lenovo i5-11300H | sse2 | 94 k | **0.20 %** |
| Lenovo i5-11300H | scalar | 16 k | 1.2 % |
| Pi 2 (Cortex-A7 900 MHz) | neon, ARMv7 | — | **estimate 2–5 %** |

The Pi 2 figure is an estimate, not a measurement. It is 25 M multiply-adds a second against about 0.5–1.5 G a second
sustained for A7 NEON int8 (a 64-bit datapath: `vmull_s8` and `vpadal`), plus the per-frame overhead. Our ARMv7 build
(`-marm -mfpu=neon-vfpv4`, the Pi 2 server's flags) is bit-exact under qemu. **Measure it on a Pi before relying on the
estimate** (`test-cw-nn` prints the cost).

On the whole contest replay (42 min, 90 kHz, up to 32 signals on the neural reader) the Mac's user time went from 57.7 s to
96.8 s. That is about 1.5 % of a core added for the whole segment.

## The second reader inside the skimmer

- It runs on **confirmed** signals only, the first `nnMaxSignals` of them (default 32).
- Each finished word goes through the same handling as the classical reader's:
  1. a neural-only unglue (`N1URNN` → `N1UR NN`, onto a MASTER.SCP call only);
  2. the classical `deglue`;
  3. `checkCall(s, 1)`, with the same `identify`, caller (`RPT`) rules, two-runner rule, run-on trim, one-element repair,
     copies by call likelihood, busted and partial rules, and respot timer.
- **Dedupe**: both readers share the signal's "already spotted" record (`callSpotted`) and the call book's spotted, known and
  busted state. A call is sent once, whichever reader got it first.
- **Separate copy counts**: the neural reader keeps its own per-signal counts, its own signed calls, and its own per-frequency
  copy scope (top bit set). Two readers of the same audio are not independent copies. `VIBE_CW_NN_SHARE=1` merges them, as an
  experiment.
- **Lane evidence**: lane agreement and the classical reader's beam alternatives are classical-only.
- **Tagging**: spots carry `Spot::reader` (0 classical, 1 neural). `kiq-cw-replay` prints it as its `reader` column (`cl`/`nn`).
- **Scoring switches**:
  - `VIBE_CW_NN_ONLY=1` runs the neural reader alone through the rules.
  - `VIBE_CW_WORDLOG` logs its words as `WN,…`.
  - `VIBE_CW_IDLOG` prefixes its identified copies with `IDN`.
- **The classical reader is byte-identical with the neural reader off**: same 818-line output on the contest.

## Gate results (12-02, the real skimmer)

All on the contest recording, through `kiq-cw-replay` with every rule; 412 M9PSY calls in the window.

| run | calls | ok refs | + archive | busts | wrong | accuracy | M9PSY found | gate |
|---|---|---|---|---|---|---|---|---|
| classical | 249 | 246 | 2 | 1 | 0 | 99.6 % | 148 (36 %) | — |
| **classical + v8c** (avg 6–10) | **421** | 399 | 18 | 3 | 1 | **99.0 %** | **184 (45 %)** | **PASS** (just) |
| classical + v8d (avg 6–10) | 419 | 399 | 14 | 3 | 3 | 98.6 % | 184 (45 %) | FAIL (accuracy) |
| **classical + v7** | **368** | 355 | 12 | 1 | 0 | **99.7 %** | **172 (42 %)** | **PASS** (comfortably) |
| v8c alone | 339 | 321 | 16 | 1 | 1 | 99.4 % | 147 (36 %) | — |
| v8d alone | 344 | 327 | 11 | 3 | 3 | 98.3 % | 153 (37 %) | — |

**v7 or v8c first?** Through the real rules, v7 passes with the most room: 99.7 %, and still 42 % coverage. That is
surprising, since v7 reads only one word per window. It reads fewer calls but makes almost no mistakes, and the classical
reader's rules supply the context. v8c finds 12 more of M9PSY's calls but sits right on the 99 % line. **v7 is the safer first
file to switch on; v8c is the one to improve** (glue, busts) and re-gate.

**The "+ archive" column.** These are calls outside the 42-minute 20 m references but seen at least 3 times in the
whole-weekend cluster archive (all bands, bust-flagged spots excluded): SP9IHP, DL3NAA, DJ9CN, MW0IDX and others.
- They are mostly callers (`RPT`) heard hundreds of times that weekend.
- Counted strictly (references only), classical + v8c is 399 / 421 = 94.8 %, against classical's 246 / 249 = 98.8 %.

**The remaining errors** are busts of a nearby call (K8DXQ for K8DX, DR3W) and a few untraced calls (N1ETR, R4MCQ, G3TQF).

## Low SNR: where the weak calls are lost (12-03)

Stuart asked for spotting down to M9PSY's ~3 dB floor instead of our ~11 dB. Measured on two recordings, bucketed by
**M9PSY's own SNR** for each call (`tools/cw-nn/snr_funnel.py`, `tools/cw-nn/heldout_score.py`; the replay logs with
`VIBE_CW_SIGLOG=1 VIBE_CW_WORDLOG=1 VIBE_CW_IDLOG=1`).

**The "11 dB floor" is mostly a scale.** Our SNR read 6 dB above M9PSY's for the same spots; the reported figure was moved
on 12-01 (`kReportRefDb`). On the CQ WW recording, coverage barely depends on SNR: classical 35 % of M9PSY's calls at
≤ 3 dB, 36 % overall; classical + v8c 39 % and 45 %.

**On weekday traffic there is a slope.** On the held-out 20 m day (12-02, 170 min, 445 calls), classical + v8c covers about
14 % of the calls at ≤ 6 dB and about 46 % above 9 dB. The ≤ 6 dB calls: 57 of 71 had a confirmed signal, 44 were read as a
word, 31 were identified, 12 were spotted. So the loss is the copies gate and the context, not detection.

**In the contest, the weak-signal loss is confirmation.** 38 % of the ≤ 3 dB calls had only a TENTATIVE signal under them
(10 % above 12 dB). These are callers sending their call once and stopping, which never reaches the 20 marks / 8
characters that confirmation asks for (the SIGLOG drop reasons).
- Reading those tentatives at their drop (the WT lines) finds only 26 of the lost calls.
- Their SCP calls are 87 % right.
- Rejected as a spotting path.

**Single-copy precision does not fall at low SNR.** Two NN copies of an SCP call were 16/16 right at < 6 dB. The misreads
cluster at 6–18 dB, in QRM. A per-SNR copies rule would aim at the wrong place: rejected.

**Kept: the net's own confidence** (`cw_nn.h takeWordConf`, the least sure character's posterior). An SCP call read in
CQ / TEST / DE at ≥ 0.9 counts one copy more (`VIBE_CW_NNCONF`, default 0.9; 0 = off). Results:

| | CQ WW: calls / acc / M9PSY's 412 | held-out: M9PSY's 445 / acc (verified) |
|---|---|---|
| classical | 249 / 99.6 % / 148 (36 %) | 117 (26 %) / 99.2 % |
| + v8c | 421 / 99.0 % / 184 (45 %) | 160 (36 %) / 98.3 % |
| + v8c + confident copies | **424 / 99.3 % / 188 (46 %)** | **179 (40 %) / 98.5 %**, no new error |

Measured and rejected:
- One echo enough at confidence ≥ 0.995 (`VIBE_CW_NNRPT`): 98.7 %.
- One confident read is a spot (`VIBE_CW_NNONE`): on the held-out day, 2 busts and 2 unverified calls.

★ On the held-out day, classical + v8c itself is at 98.3 % (verified against M9PSY's whole day plus the archive), below the
99 % floor. The unverified calls are H3GU, DEE1EYL (a glued DE) and R2MMG (classical reads that one too). A stricter
check of the live v8c is owed.

## v9 (12-03): the successor to v8c — **v9b passes the full gate**

Stuart (12-03): "keep the model as it is for now but train the next one on the Lenovo and then switch the model."

**The full gate** (`tools/cw-nn/gate_full.sh`): both benches go through the real skimmer, with the net's confident copies
on (`VIBE_CW_NNCONF` 0.9) and off (0).
- (a) CQ WW 20 m: `contest_score.py`, plus `snr_funnel.py` by M9PSY's SNR.
- (b) The held-out weekday 20 m capture (12-02 13:19, 170 min, never trained on): `heldout_score.py`.
- The held-out verdicts are judged against a **frozen** spots copy (`~/VibeSDR-ml/gate/heldout-spots.json`). The
  comparer's `spots.json` rolls about 48 h, and SM5D flipped to a "bust" once 12-01 rolled out of it.

**Runs.** All start from v8c (avg 6–10) at lr 1e-4 for 8 epochs, averaged over epochs 5–8. Training ran on the Lenovo GTX
1650 at nice 19, with 3 threads and a 0.5 duty cycle (about 4–6½ min an epoch).

| run | data | outcome |
|---|---|---|
| v9a | every labelled capture so far (`v8/wide`: 12-01, 12-02 night, day 40 m, evening 80/40 m): spot ×3, context ×8 | reads more (held-out context 73 → 81 %), but glues CQ/TEST onto calls (W1AW/4CQ, SP5DU/MCQ, A8VCQ, F5CQT): CQ WW 98.8 %, held-out 97.1 %. **FAIL** |
| **v9b** | v9a + 40 k synthetic **QRM-heavy** windows (`cwgen --heavy`) ×1 | **PASS** (below) |
| v9c | v8c's own sets ×8 + 12-03 day 20/40 m + 40 k runner sends (`cwgen --runs`), no 12-02 evening sets | held-out context read 74 % (no gain); CQ WW 99.0 %, held-out 96.9 %. FAIL |
| v9d | v9b + 12-03 day sets (3 pieces) + runner sends; epochs 3–8 resumed after an OOM kill (half synthetic, mmap, 3.5 GB cgroup) | CQ WW 425/99.3 %/185 (0.9); held-out 210 calls 97.6 %, 189 of 445, with errors H3GU DG1H DEE1E OH6KDP. **FAIL**: v9b stays |

`cwgen --heavy` adds strong neighbours 50–250 Hz off (up to +20 dB, half of them inside 120 Hz), a weaker co-channel caller,
SNR 4–24 dB and 30 % tight keyers. It targets the 12-03 finding that misreads cluster at 6–18 dB in QRM.

**One rule went with it** (`cw_skimmer.cpp isCallsign`): a part after a portable call must be a modifier — /P /M /MM /AM
/QRP /A /LH, a figure, or a prefix ending in its figure.
- Why: v9b's remaining held-out errors were faithful reads of gapless CQ macros ("CQ CWT W1AW/4CQ CWT…").
- Classical output is byte-identical on both benches, and v8c's scores are unchanged.
- Covered by `test-cw`.

**Scores** (the real skimmer, with the rule; NNCONF 0.9 / 0):

| | CQ WW: calls / acc / M9PSY's 412 | held-out: M9PSY's 445 / our calls / acc |
|---|---|---|
| classical | 249 / 99.6 % / 148 (36 %) | 117 (26 %) / 127 / 99.2 % |
| + v8c, NNCONF 0.9 | 424 / 99.3 % / 188 (46 %) | 179 (40 %) / 194 / 98.5 % |
| **+ v9b, NNCONF 0.9** | **428 / 99.5 % / 190 (46 %)** | **186 (42 %) / 199 / 99.5 %** |
| + v8c, NNCONF 0 | 421 / 99.0 % / 184 (45 %) | 160 (36 %) / 174 / 98.3 % |
| **+ v9b, NNCONF 0** | **422 / 99.5 % / 185 (45 %)** | **164 (37 %) / 175 / 99.4 %** |

By M9PSY's SNR (≤3, 3–6, 6–9, 9–12, 12–15, >15 dB):
- **v9b, CQ WW:** every bucket is 100 % except >15 dB at 98.3 % (OM3CUG, which classical spots too; N1ETR).
- **v9b, held-out:** every bucket is 100 % except >15 dB at 99.1 %. The one unverified call is R2MMG, which classical reads too.
- **v8c for comparison:** 6–9 dB was 94.4 % on the held-out, with H3GU and DEE1EYL gone in v9b.

**Engine and cost:**
- The architecture is unchanged (arch 98e5b70702d5d8c8), so there is **no engine change**.
- Golden vectors `test/fixtures/cw-nn/golden-v9b.bin` are bit-exact on neon+dotprod, neon and SSE2.
- Export check: float 80.7 % vs quantised 81.1 % exact reads on the held-out context windows.
- CPU on the 42-min contest replay (Mac, user time): classical 49.3 s, + v8c 94.9 s, + v9b 94.3 s. That is **1.0× v8c**.

**The Lenovo's RAM** (16 GB, a live server):
- v9d held train3 (3.4 GB) plus two 40 k synthetic sets in RAM, and was OOM-killed beside a deb build.
- `train.py --mmap` now reads every set's features through a memory map (`<set>.feat.npy`), and `--start-epoch` resumes.
- `run9.sh` runs the trainer in a 3.5 GB cgroup (systemd-run MemoryMax).
- `health.sh` now **kills** the trainer under any pressure: a build, MemAvailable < 4 GB, load > 7, or IQ drops. SIGSTOP
  had kept its RAM resident. `run9.sh` resumes the run after 10 clear minutes.

### Switching to v9b

1. Put `cw-v9b.vcwn` beside the server: `/usr/share/vibeserver/cw-nn/cw-v9b.vcwn` in the debs, or the RX888 Docker's
   `COPY cw-v9b.vcwn /usr/share/vibeserver/cw-nn/cw-v9b.vcwn`.
2. Point `VIBE_CW_NN` (or `Skimmer::Config::nnWeights`) at that file.
3. Ship the server with the `isCallsign` modifier rule (ff91314dc). Without the rule, v9b's held-out score is 98.5 %.

## Next

- Keep training: the evening captures (v8e, `~/VibeSDR-ml/m9iq/pipeline8e.sh` → `~/VibeSDR-ml/v8e-score.txt`), and more
  context windows to cut the glue.
- Gate every new file with `gate.sh` and keep the best passing one.
- Measure the cost on a real Pi 2 / 4 / 5 and on an Android phone.
- Put the neural reader on the decoder load ladder, busiest signals first, stepping back when the box is behind (the plan's
  "deeper decode for FT8" rule), and make `nnMaxSignals` follow the benchmark.
