# WEFAX simulcast scorer

Northwood GYA (2618.5 / 4610 / 8040 / 11086.5 kHz), Pinneberg DWD (3855 / 7880 / 13882.5 kHz) and Boston NMF
(4235 / 6340.5 / 9110 / 12750 kHz) send **the same chart on several frequencies at the same moment**. The strongest copy
is the ground truth for the weaker ones, which come through a different path and different noise. So any change to the
WEFAX chain (tracking filter — removed 12-04 on this bench's evidence —, radar canceller, bad-line repair, bar alignment, blank-tail trim, anything later) can be
scored objectively: closer to the strong copy is better.

numpy + PIL only. Nothing to install.

## Score one picture against a reference

```sh
python3 tools/wefax-bench/simulcast_score.py REF.png TEST.png [--band 64] [--json out.json] [--csv bands.csv] [--png sbs.png]
```

- `REF` and `TEST` can be PNG or PGM, 8 or 16 bit. A TEST of a different width is resampled to the reference's width.
  **A raw decode works as it is.** It does not need phasing, the same start line or the same length: the horizontal shift
  wraps round the line, and any vertical offset is found.
- It prints a JSON summary, then one line for each band of reference lines. `--png` writes the reference, the aligned
  test and their difference side by side (mid-grey = they agree).

From Python:

```python
import sys; sys.path.insert(0, "tools/wefax-bench")
import simulcast_score as S
r = S.score(S.load_grey("ref.png"), S.load_grey("my_decode.pgm"))   # None = no alignment found
r.summary()          # overall: corr, mae, speckle_ppm, dropouts, edge_f1, thin, dy0, dx0, slant, coverage, same_chart …
r.bands(64)          # the same, for each band of 64 reference lines
r.pooled(mask)       # the same, over any reference rows you choose (a bool array, or a slice)
r.test_row           # for each reference row, the test row drawn there (−1 = none)
```

### What the numbers mean (each is measured after alignment)

| key | meaning | better |
|---|---|---|
| `corr` | Pearson correlation of the aligned test with the reference | ↑ |
| `mae` | mean absolute grey error ÷ 255, after mapping the test's 2nd/98th percentiles onto the reference's | ↓ |
| `edge_f1` | binarised edges (at the reference's mid-grey) that agree within 1 px. **This is the main structural score**: it rewards keeping thin lines and text and penalises noise edges (`edge_p` is precision, `edge_r` is recall) | ↑ |
| `thin` | contrast of the reference's thin strokes (≤ 4 px across) against the paper within 3 px, in the test ÷ the same in the reference. 1 = as plain as in the reference | ↑ |
| `thin_recall` | thin strokes that are dark in the test within 1 px. ⚠ Noise darkens everything, so this goes **up** on a worse copy. Do not use it on its own | — |
| `speckle_ppm` | isolated dark pixels in the test where the reference is light all round, per million light pixels. ⚠ On a very noisy copy few dark pixels are *isolated*, so this goes back down. Read it beside `corr` | ↓ |
| `dropouts` | reference lines in the test's span with no test line, or with a test line that does not match (flat, or corr < ¼ of the local median) | ↓ |
| `dy0` / `dx0` / `slant_px_per_1000` | the test's vertical offset, horizontal shift (wrapping) and slant relative to the reference | — |
| `path` | lines dropped (`skip`) and doubled (`repeat`) in the test, followed line by line (Viterbi) | — |
| `same_chart` | false when the median block match is under 0.15 (a different chart, or no chart) | — |

## A/B of two decodes of the same IQ (for example tracker or canceller on and off)

Score **both** decodes against **one** reference copy received on another frequency, then compare. Use the same `REF`
and the same band rows:

```sh
for v in off on; do python3 tools/wefax-bench/simulcast_score.py REF.png decode_$v.pgm --json $v.json --quiet; done
```

`corr`, `edge_f1`, `thin` going up and `dropouts` going down means the change helped. To score only the rows where
something was active (a canceller engagement, say), build a bool mask over the **reference** rows. Map your decode's rows
with `r.test_row`, then call `r.pooled(mask)`.

The reference must be a different-frequency copy, never a decode of the same IQ: the same noise would agree with itself.

## The corpus and the bench

- **Corpus:** `~/VibeSDR-test-audio/wefax-simulcast-2026-12/`. It holds:
  - `png/`: every copy, from the RX888 server's gallery, 2026-11-30 to 12-04
  - `manifest.json`: the sets, each with its reference, its copies and their alignment
  - `gallery-wefax-listing-2026-12-04.json`: the listing it was made from (the `cq` strip SNR and `ca` clean-up bits for
    each item)
- `simulcast_bench.py manifest --listing L --png DIR --out manifest.json` groups a listing into sets and checks each set
  by alignment.
- `simulcast_bench.py score --manifest M --png DIR --out OUT [--since YYYYMMDD]` writes `pairs.csv` (one row for each
  copy) and `bands.csv` (32 reference lines a row, with the copy's and the reference's strip SNR and `ca` bits: `rad` is
  the radar canceller, `trk` the tracking filter).
- `simulcast_steps.py run …` re-runs the image-domain steps offline (bad-line repair at the shipping constants and looser
  ones, and the blank-tail cut from b101-wefax-white-tail) and scores them on and off against the reference.
- Test: `tools/wefax-bench/test_simulcast_score.py`, registered in `scripts/run-tests.sh`. It runs a synthetic check
  every time. The corpus check exits 3 (NOT RUN) when the folder is not there.

A whole-corpus run takes about 2 s per copy (about 15 min for all 274 sets) on one core. On Stuart's Mac, run it as
`nice -n 15 /Users/stuey3d/VibeSDR/.claude/build-lock.sh python3 …`, so only one heavy job runs at a time.

## Limits

- Gallery PNGs are **finished** pictures. Repair, alignment and crisp were applied on the server, so an image step that
  ran before saving can only be re-run, not undone. The tracker and the canceller act on the IQ, so their on/off A/B
  needs the IQ (`.claude/worktrees/b101-tracker-ab`). From the gallery, only their engaged rows can be compared with the
  same rows of another copy.
- The reference copy is noisy too. On sets where both copies are weak, scores are a floor, not an absolute.
