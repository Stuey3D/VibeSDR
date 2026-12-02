# Licence-provenance check — `scripts/check-provenance.mjs`

**A required pre-release step** (2026-12-02). VibeSDR is GPL-3 and reaches the App Store under a §7 exception
(`APPSTORE-EXCEPTION.md`) that covers **only code Stuart owns**. On 2026-12-02 an audit found code too close to GPL/AGPL
upstreams — some of it written *after* the "read for facts, never copy" rule, with headers saying so. A header records
intent, not the result; this tool checks the result. Findings of the first sweep: `docs/v12/PROVENANCE-REPORT.md`.

## Running it

```sh
node --max-old-space-size=2048 scripts/check-provenance.mjs                  # fetch if needed, scan, gate (exit 1 on a flag)
node scripts/check-provenance.mjs --report-only --out /tmp/prov              # never fails; writes /tmp/prov.md + .json
node scripts/check-provenance.mjs --only rtl_433 --ours android/app/src/main/cpp/vibe_ism --min-report 1 --regions 400
node scripts/provenance-ism-sweep.mjs --json /tmp/prov.json                  # per-DEVICE ISM table from such a run
node scripts/check-provenance.mjs --update-pins                              # move every pin to its upstream's HEAD
node scripts/check-provenance.mjs --report-only --ours-root ~/.cache/vibesdr-provenance/repos/ka9q_ubersdr \
     --ours audio_extensions/wefax --skip ka9q_ubersdr                       # where did an UPSTREAM's file come from?
```

* First run: shallow clones of 66 upstreams (~3 GB) into `~/.cache/vibesdr-provenance/repos` — **never into this repo** —
  (a few minutes on first run) and their fingerprints into `.../fp` (under a minute). Every later run reads the cache: **~5 s** for the whole tree on the M5.
* Niced, ≤ 4 workers, ~1 GB peak. Default output `docs/v12/PROVENANCE-SCAN.md/.json` (the ranked list).
* Files: `scripts/check-provenance.mjs` (driver), `scripts/provenance-lexer.mjs` (tokeniser),
  `scripts/provenance-upstreams.json` (upstreams, pins, licences, thresholds, our-side filter),
  `scripts/provenance-allowlist.json` (standards and reviewed pairs, each with its reason),
  `scripts/provenance-ism-sweep.mjs` (per-device ISM view).

## Where it is wired

| release | gate |
|---|---|
| App Store (Xcode Cloud) | `scripts/asc.py trigger ios\|jr` runs it first and refuses to start a cloud build on a flag |
| apt (VibeServer) | `scripts/publish-apt-remote.sh` runs it in the gates block, before any build |
| override | `VIBE_PROVENANCE_SKIP="<reason>"` (printed). Never to ship a flagged pair — only e.g. no network |

Deliberately **not** in `scripts/run-tests.sh`: it needs the network (first run) and the upstream cache, and a flag is a
licence question, not a test failure. `scripts/check-versions.mjs` is only run from run-tests.sh, so there was no
release script to put it beside; the two release entry points above are where it belongs.

## How it matches

1. **One vocabulary for every language** (`provenance-lexer.mjs`). C, C++, ObjC, Go, JS/TS, Swift, Kotlin, Java, C#,
   Python are lexed (comments, includes/imports, licence headers dropped; C++ raw strings and JS template literals are
   one string) and normalised: identifiers → `I`, strings → `S`, numbers keep their **value** (`1.0f` = `1` = `0x1`,
   floats to 6 significant figures), types / declaration keywords / casts / parentheses / braces / semicolons dropped,
   `Math.`/`math.`/`std::`/`this.`/`self.` prefixes dropped, member access collapsed (`d.baudRate` ≡ `baudRate`, which is
   how a Go receiver port lines up with C++), `a[i]` ≡ scalar, `sinf`/`Math.sin`/`math.Sin` → `sin`, `+= 1` → `++`,
   `:=` → `=`, `===` → `==`, `elif`/`guard`/`when` mapped.
2. **Winnowed k-gram fingerprints** (MOSS; k = 12 normalised tokens, window 8 — any shared run ≥ 19 tokens is found).
   Low-information k-grams (argument/initialiser lists, `case N: return "…"` ladders, < 5 distinct tokens) are never
   fingerprints. A fingerprint present in > 6 upstream projects, > 40 upstream files or > 12 of our files is
   boilerplate. Matches are merged into **regions** on our side; a region's size is the **smaller** of the two sides'
   coverage (a repetitive switch of ours hitting the same two upstream lines is two lines of similarity, not forty);
   regions < 20 tokens are ignored; numeric-heavy regions are reported separately as **tables**.
3. **Constant sets** — ≥ N rare numeric constants inside one ~40-line chunk on both sides. "Rare" = in ≤ 30 upstream
   files and ≤ 12 of ours, not a trivial value (small integers, powers of two, π…), and not a round "plan" number
   (multiples of 5 ≥ 1000: band edges, sample rates, channel plans).
4. **Verbatim strings** ≥ 20 characters found in ≤ 2 upstream projects; **output keys** (snake_case literals like
   `boiler_modulation_level`, in ≤ 3 upstream files — report only); **colour palettes** (a 256-entry `#rrggbb` list in an
   upstream JSON vs a hex palette string of ours, ≥ 80 % entries within ±2).
5. **Allowlist** (`scripts/provenance-allowlist.json`): standard constants (CRC polynomials, IMA ADPCM, A&S Bessel,
   ISA atmosphere, SELCAL, MID, FX.25, Golay, DEFLATE, DAB channel plan, USB IDs, R820T gains, SSTV timings…),
   code-region **signatures** (Hinnant's date algorithms, SGP4 resonance terms, SHA-256), reviewed **pairs** (FIPS
   crypto, ETSI/ITU/ISO tables, regulation texts, wire-protocol names) and upstream files that are themselves
   third-party copies. Each entry says why. **Never allowlist to ship** — a pair is allowlisted only when a person has
   read both sides and found a standard/wire fact or an algorithm the spec dictates.
6. **Report** per our-file ↔ upstream-file pair: code tokens, longest region, table tokens, constant set, strings,
   keys, palette, with line ranges on both sides; the surface (`ios-lib` = in `libvibelocalsdr_ios.a`, found from
   `build_ios.sh` + `vibedsp/SOURCES` + the `#include` closure; `app-js`; `ios-swift`; `android`; `server-web`).
   Permissive upstreams (MIT/ISC: libacars, slowrx, dsd, AbracaDABra, redsea, MeteorDemod) are reported, never gated —
   but MIT/ISC still need their notice kept.

## Thresholds (calibrated 2026-12-02 — `provenance-upstreams.json` → `thresholds`)

A pair **flags** when any one holds: longest region ≥ **80** tokens · code ≥ **250** tokens with a region ≥ 40 ·
table ≥ **300** tokens · constant set ≥ **8** · verbatim strings ≥ **6** · a palette match. Output keys are report-only.

Why there and not lower: at "longest ≥ 45" the gate would list 135 our-file × project groups, almost all generic idioms
(JSON escaping, argument parsing, FFT butterflies, BCD nibble maths) — a gate nobody can clear is a gate nobody runs.
Everything below the threshold is still in the scan report, ranked: **read the top of the below-threshold list** when a
decoder is new or was written from GPL notes. Calibration detail: PROVENANCE-REPORT.md §2.

## What it cannot see (by design — read the report's §2)

* A port that keeps the ALGORITHM but rewrites every expression (different decomposition, scalar temporaries instead of
  state arrays, other control flow). The 12-02 human review found several of these "CLOSE"; the tool scores them in the
  review band (35–80) or not at all. Clean-room rewriting (facts-only spec → separate implementer) is the remedy, not
  a lower threshold.
* Fortran (WSJT-X/JS8Call's Fortran is not tokenised), binary assets, data files other than colour palettes.
* Direction. A match says two texts are close, not who copied whom: madpsy's newer repos (ubersdr_navtex, kiwi-offload,
  ubersdr_ndb) share snippets with VibeSDR that VibeSDR wrote first. `git log` both sides before calling a copy.
* Upstreams not in the list. Add any project a decoder was read against to `provenance-upstreams.json` (then
  `--update-pins`) — the corpus is the tool's eyes.
