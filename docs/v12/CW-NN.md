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

## Next

- Keep training: the evening captures (v8e, `~/VibeSDR-ml/m9iq/pipeline8e.sh` → `~/VibeSDR-ml/v8e-score.txt`), and more
  context windows to cut the glue.
- Gate every new file with `gate.sh` and keep the best passing one.
- Measure the cost on a real Pi 2 / 4 / 5 and on an Android phone.
- Put the neural reader on the decoder load ladder, busiest signals first, stepping back when the box is behind (the plan's
  "deeper decode for FT8" rule), and make `nnMaxSignals` follow the benchmark.
