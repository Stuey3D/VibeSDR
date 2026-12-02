# Clean-room rewrite of 28 ISM device parsers (2026-12-02, branch b101-clean-ism)

The 12-02 provenance sweep (`docs/v12/PROVENANCE-REPORT.md` §4 on b101-provenance) flagged 28 ISM units as too close to
rtl_433 (GPL-2): 13 CLOSE, 15 PARTLY. This branch removes every one of them unread and rewrites it from a facts-only
specification. This file records the sources, the procedure, the measurements and the results.

## Sources

- **The facts-only specification**, written for this job by a separate agent: 17 unit files plus an index, and the
  Pi 500's full ISM log for 2026-12-01 (`ism-spec/00-README.md` … `17-x10-security.md`,
  `pi500-2026-12-01-every-reading.txt`, in the coordinator's scratchpad on 12-02). It states over-the-air facts only:
  framing, field layouts, checks, scalings, worked frames. It leaves out rtl_433's tolerances, gap limits, sanity
  heuristics, output key names and code structure. Its own sources are listed in its index: the Holtek
  HT600/HT680/HT6207 datasheet, US patent 5,761,206 (Interlogix / ITI), DEF CON 22 "Home Insecurity" (Honeywell 5800),
  the rtlamr protocol wiki (ERT, R900), the RAMSES II community wikis (evohome), the RadioHead RH_ASK documentation, the
  onsemi AX5042 datasheet and the EC3k write-ups, andreafabrizi/BresserWeatherCenter, the reveng CRC catalogue, the
  corpus's own READMEs / notes / codes_test files, and the spec writer's own demodulation of the corpus.
- **Public documents read directly during the rewrite**: the RAMSES II wiki pages for 3EF0 (zxdavb/ramses_protocol)
  and 3EF1 (Evsdd/The-Evohome-Protocol), fetched to settle the 3EF1 question below.
- **Our own measurements** of the corpus recordings through VibeSDR's real front end (below).
- **Our own framework**, read to learn the interfaces: `vibe_ism.h`, `vibe_ism_kit.h`, `vibe_ism_wxkit.h` (except
  the digests), `vibe_ism_service.h`, the unflagged decoders, `tools/ism-bench/ism_replay.cpp`, `scripts/ism-corpus.mjs`.

## Procedure (the clean-room rules as applied)

1. **Never read**: rtl_433 (anywhere), its conf files, the scratch provenance / licence-audit / tools folders, or the
   current implementations of the 28 units, on any branch or in history. From the provenance report only the unit
   list and function names were read, never its evidence column.
2. **Removal unread** (commit `2b6a13eaa`, deletions only). Each unit was found by name with `grep -n`, which gives line
   numbers only. Its range ran from the line after the previous unit's closing line to its own closing line, so the
   comment block above it went too. Gaps between units were checked with a filter that prints only non-comment code
   lines, or only a count of them, never the comments. Where a family comment described a flagged unit alongside
   unflagged siblings (`gateremote`: HT680 with iDo; `carfob`: Continental with 6SC2 / GM / Chrysler), a grep count
   showed the flagged name was in it. The whole comment was then removed and rewritten from the siblings' own code.
   Three file headers that named flagged units (security, weather10, weather15) were rewritten the same way. One
   boundary check printed too wide a range and was refused by the session's safety classifier before any output was
   shown. From then on the cuts were made first and only the remaining, unflagged code was read.
3. **Rewrite** (commit `9e2eda18a`, then `b832ea291`). Every line was written from the spec. New namespaces make the
   break obvious. Bench facts (`Reading::facts`, printed only by `ism_replay`) use VibeSDR's own names. The scorer
   translates the corpus answer keys into those names, one corpus model at a time (`KEY_VIEWS` in
   `scripts/ism-corpus.mjs`), so no decoder carries the corpus's output names. Shown text (`extra`, `button`) is our own
   wording, kept wherever the Pi 500's log shows what users already see ("relay 0 %", "heat demand 7 %",
   "zone 1 set 19.0 °C", "command 3EF1").
4. **Checked**: the spec's worked frames as unit tests (60 new checks in `vibeserver/test-ism.cpp`), the full corpus
   bench against `tools/ism-bench/baseline-2026-12-02.json`, the provenance checker, and x86.

| removed unit | now |
|---|---|
| `pwmfam` (Clemsa, Clemsa MasterCode, Allstar Firefly, BETT, Elplast, Nice FLO, Ansonic, Linear MultiCode, Linear Delta-3, Roger, KeyFinder) | `gatecode` (vibe_ism_remotes.h) |
| `carfob::continental` | `carfob::continental` (new body) |
| `gateremote::ht680` | `holtek` (vibe_ism_fobs.h) |
| `honeywell`, `interlogix`, `x10sec` | `ademco`, `iti`, `x10security` (vibe_ism_security.h) |
| `funkbus`, `evohome`, `wattsvision` | `instafunk`, `ramses`, `wattsvis` (vibe_ism_homeauto.h) |
| `ert`, `r900`, `radiohead` | `chip32k` + `itron`, `neptune`, `rhask` (vibe_ism_meters.h) |
| `ec3k` | `energycount` (vibe_ism_meters2.h) |
| `wx10::bresser` (5-, 6-, 7-in-1) | `wx10::bresserfsk` |
| `wx15::esun`, `wx15::bresser3chV0` | new bodies, same names |
| `wx::lfsrDigest8 / 8Refl / 16` | `wx::keyedDigest<W>` / `keyedDigestRev8` behind the old names (callers unchanged) |

## Measurements (gate 2: tolerances derived by us)

A scratch tool (`runs_dump`, not committed) prints every burst the real `FrontEnd` finds in a recording, with its run
lengths for each smoothing. Fixed-code remotes, µs, our envelope (marks come out 12–40 µs wider than nominal, spaces
narrower by the same):

| format | marks short / long | spaces short / long | repeat gap | centre used (period) |
|---|---|---|---|---|
| Clemsa | 372–408 / 2680–2716 | 348–384 / 2656–2692 | 19.2–21.5 ms | 390 / 2698 (3064) |
| Clemsa MasterCode | 1064–1100 / 2152–2188 | 1040–1076 / 2128–2164 | 15.0–16.1 ms | 1082 / 2170 (3228) |
| Allstar Firefly | 604–640 / 3996–4032 | 580–616 / 3972–4012 | — | 622 / 4014 (4612) |
| BETT | 340–376 / 1988–2024 | 316–352 / 1964–2000 | 14.3–16.0 ms | 358 / 2006 (2340) |
| Elplast | 208–244 / 1560–1596 | 184–220 / 1536–1572 | 12.4 ms | 228 / 1578 (1780) |
| Nice FLO | 704–740 / 1396–1432 | 676–716 / 1368–1404 | (one message) | 722 / 1414 (2108) |
| Ansonic | 536–576 / 1096–1136 | 512–548 / 1072–1108 | 19.4 ms | 556 / 1118 (1648) |
| Linear MultiCode | 504–540 / 1492–1528 | 480–516 / 1472–1508 | 21.0–22.0 ms | 522 / 1510 (2008) |
| Linear Delta-3 | 504–540 / 1988–2024 | 1964–2000 / 3480–3516 | — | 522 / 2006 (4000) |
| Roger | 504–540 / 996–1036 | 480–516 / 976–1012 | (one message) | 522 / 1018 (1516) |
| KeyFinder | 404–440 / 1196–1232 | 380–420 / 1172–1208 | 3972–4012 µs | 422 / 1214 (1614) |

Windows chosen from these: a long mark ±9 %, a short mark ±max(70 µs, 16 %), mark + partner space within ±9 % of the
period. The spread inside one recording was ≤ 40 µs. The nearest look-alikes stay apart. Roger's 1018 µs long-mark
window (926–1110) and KeyFinder's 1214 µs (1105–1323) touch by only 5 µs, against a measured spread of ±20 µs; the
opposite bit sense, the periods and KeyFinder's fixed 1111 tail separate them as well. Elplast's 1578 µs (1436–1720)
and BETT's 2006 µs (1825–2187) do not overlap. A message ends at a space over 1.6× its longest in-message space. KeyFinder's 4 ms repeat gap is 2.5×
its long space; every other format's gap is 4–10×. KeyFinder's fixed 1111 tail is sent with short spaces, so its bits
do not keep the period: there each space need only be short or long. A message of one mark width only (BETT / Elplast
3FFFF) is believed only when it comes twice in the burst. Anything heard once is shown once heard twice
(`Reading::confirm`).

Other measurements that shaped the decoders:
- **HT680**: words of 41 marks, ~13 ms apart. The first mark after each gap is clipped (88–176 µs). The next few are
  distorted while the envelope settles (a 596 µs long mark with an 832 µs space), later ones are 300–380 / 700–760 µs,
  and 16–36 µs glitches sit between words. So: fold runs under 60 µs, take bit 0 as the sync's 1, and split each word's
  marks into its own two clusters (1.5–3.5× apart, each mark within 35 % of its cluster, each period within 40 % of the
  word's median).
- **Honeywell 5816**: single marks ~176 µs, single spaces ~96 µs at a 136 µs half-bit, so a 216 µs single mark
  rounded to 2 chips. The half-bit and the widening are now estimated from the burst's own single runs.
- **ERT / R900 (32 768 chips/s)**: isolated marks 35–46 µs, spaces 16–27 µs. The widening is estimated per run list
  (median single mark − one chip) and taken off before counting. A row's final run gives it one chip (the last chip
  runs into the idle level): this was the difference between "miss" and "match" on SCM+ and IDM.
- **Bresser 868**: rain messages hold ~31-bit runs of 1s. A sensor clock 1–2 % off 124 µs slips a bit over such a run,
  so 124, 122, 126, 120.5 and 127.5 µs are tried and the two checks pick. This recovered five 6-in-1 recordings.
- **Watts Vision**: no whitening, so a 00 00 state gives zero runs of 18+ bits. The run limit is 48 bits.

## Results

### Corpus (gate 1), `node scripts/ism-corpus.mjs --jobs 2`, every recording

| whole corpus (3724 recordings) | match | decoded | WRONG | miss | false alarms | decoded-nokey |
|---|---|---|---|---|---|---|
| baseline 2026-12-02 | 2419 | 387 | 0 | 317 | 0 | 162 |
| this branch | **2428** | **397** | **0** | **298** | **0** | 180 |

| device | corpus folder | before (baseline 12-02) | after |
|---|---|---|---|
| Clemsa + MasterCode | `clemsa/` | 4 match | 4 match |
| Allstar Firefly | `allstar/` | 3 miss | 3 decoded |
| BETT | `bett/` | 2 decoded, 1 miss | 3 decoded |
| Elplast | `elplast/` | 2 decoded, 1 miss | 3 decoded |
| Nice FLO | `nice_flo/` | 1 decoded, 2 miss | 3 decoded |
| Ansonic | `ansonic/` | 3 match | 3 match |
| Linear MultiCode | `linear/01/multicode` | 2 decoded | 2 decoded |
| Linear Delta-3 | `linear/01/delta3` | 2 miss | 2 decoded |
| Roger | `roger/` | 1 match, 2 miss | 3 match |
| KeyFinder | `keyfinder/` | 3 match | 3 match |
| Neptune R900 | `r900/`, `Neptune-R900/` | 1 match, 3 miss | 1 match, 3 miss |
| Neptune R900 BCD | `Neptune-R900BCD/` | 2 miss | 2 miss |
| Holtek HT680 | `HT680_remote/` | 2 miss | **2 match** |
| Honeywell 5800 / 2GIG | `honeywell/` | 25 match | 25 match |
| Honeywell 5816 | `honeywell_5816/` | 2 match, 2 nokey | 2 match, 2 nokey |
| Honeywell 5890PI | `honeywell_5890PI/` | 2 miss, 5 nokey | 2 miss, 5 nokey |
| Funkbus | `funkbus/` | 5 match | 5 match |
| Continental KR5V2X | `continental/` | 7 match | 7 match |
| Bresser 6-in-1 | `bresser_6in1/` | 4 match, 6 miss | **9 match, 1 miss** |
| Bresser 5-in-1 | `bresser_5in1/` | 3 match | 3 match |
| Bresser 3CH V0 | `bresser_3ch/v0/` | 3 match | 3 match |
| Interlogix | `interlogix/` | 32 match, 6 miss | 32 match, 6 miss |
| Esun EN2053 | `esun_en2053/` | 4 match | 4 match |
| evohome (CM921) | `honeywell_cm921/` | 4 match | 4 match |
| Watts Vision | `watts_vision/` | 3 match | 3 match |
| ERT SCM | `ert/scm/` | 2 miss | 2 miss |
| ERT SCM+ | `scmplus/` | 2 match, 1 quiet | 2 match, 1 quiet |
| ERT IDM / NetIDM | `idm/` | 1 match, 2 decoded, 1 miss | 1 match, 3 decoded |
| RadioHead / Sensible Living | `radiohead_ask/` | 10 match, 1 decoded-nokey, 18 nokey | 10 match, 19 decoded-nokey |
| EC3k | `ec3k/` | 8 match | 8 match |
| X10 Security | `x10_sec/` | 5 match | 5 match |

No recording outside these folders changed status: the keyed digest's callers (TFA Drop, Marbella, TX141, TX606,
F007TH, AFT77B2, ThermoPro) read exactly as before. RadioHead folder 01 (500 bit/s, no answer key) now decodes, as the
spec asked: real RadioHead packets, CRC-16/X-25 valid. EC3k now reports every distinct packet in a burst: `gfile007`
holds two plugs, 22084 and 58027.

### evohome (gate 3)

The Pi 500's 2026-12-01 log has 189 evohome readings of four kinds: relay N % (96), heat demand N % (72), command 3EF1
(20), zone 1 set 19.0 °C (1). Every kind is a unit test now, built from the spec's frames, and produces the same text:
0008 `00 00` → "heat demand 0 %", 0008 `FC C8` → "heat demand 100 %", 3EF0 relay form → "relay 0 %", 3150 raw 14 →
"zone 0 heat demand 7 %", 3150 raw 198 → "zone 0 heat demand 99 %", 2309 0x076C → "zone 1 set 19.0 °C", 2309 0x7EFF →
"zone 1 set not set", any 3EF1 → "command 3EF1". The four corpus recordings still match.
- ★★ **REGRESSION FIXED 12-02 (b101-ism-evohome): 0008 is "heat demand", not "relay".** As first written this section
  said 0008 → "relay N %". Live on the Pi 500 from 13:41 UTC the controller's call for heat every 10 min ("heat demand
  16–18 %" for months) then read "relay 18 %", and heat-demand readings went from 133 to 0. The public 0008 page ("Relay
  Heat Demand") describes it as the controller's call for heat to the boiler relay. The same bytes, modulated and fed to
  the pre-rewrite build as a black box, read "heat demand N %" for 0008, "zone N heat demand N %" for a single-entry 3150
  and "relay N %" only for 3EF0. The wording is restored to match, with F9 / FA / FC named as heating / hot water / boiler
  in 3150 (the old build printed "zone 252"). Half-percent values now show ".5" where the old build rounded. Unit tests:
  test-ism `testCleanIsm`, by bytes and over the air.
- **3EF1**: the public pages (Evsdd wiki "3EF1: Actuator Unknown") describe its payload as mostly unknown. They name
  byte 0 domain, bytes 1–2 and 3–4 unknown counters, byte 5 "state (%?)", byte 6 always FF. That does not support a
  proper reading, so it stays a named command id. Nothing was added.
- **3EF0 from an OpenTherm bridge (6 or 9 bytes)**: modulation in **whole-percent** steps, per the zxdavb wiki
  ("RelModLevel … 1% steps"), plus flame / hot-water flags and the CH set point. The old decoder could not be read, so
  whether its display used the same scale is unknown. The Pi 500 sends no bridge form (its log shows none), so nothing
  visible changes there.
- **Display of odd half-percent values**: 0008 / 3150 / 3EF0 relay values are 0–200 (half-percent steps). An odd raw
  value now shows as e.g. "7.5 %". The log's values are all whole numbers, so how the old display rounded odd values is
  unknown.
- **Still to do on the live box**: a day on the Pi 500 compared with 584 readings a day and with the old build's
  per-kind values (the spec's acceptance step). It needs this build deployed.

### Provenance (gate 5): b101-provenance's checker on this tree

`check-provenance.mjs --report-only --only rtl_433 --ours android/app/src/main/cpp/vibe_ism` and then
`provenance-ism-sweep.mjs`, run on the base commit and on this branch:

| | provisional CLOSE? | PARTLY? | CLEAN | file-gate pairs |
|---|---|---|---|---|
| base d8cce08cb | 15 | 58 | 109 | 1 (vibe_ism_remotes.h LightwaveRF table ↔ lightwave_rf.c, constants) |
| this branch | 1 (`carfob::chrysler`, untouched) | 43 | 138 | the same 1, unchanged |

All 28 rows of the original list (`pwmfam` and its 11 table rows, `ht680`, `evohome`, `wattsvision`, `funkbus`, `ert`,
`r900`, `radiohead`, `ec3k`, `carfob::continental`, `interlogix`, `honeywell`, `x10sec`, `wx10::bresser`, `wx15::esun`,
`wx15::bresser3chV0`, `wx`) are gone or now CLEAN. The new units' only remaining notes are pulse widths, which are
protocol facts (e.g. "Interlogix widths 122/244", "Bresser widths 124/124").

On the first run five new units still drew provisional leads, all from facts or a common idiom. Each was rewritten
the way the spec states it (commit `b832ea291`):
- EC3k fields by bit offset rather than nibble number;
- the Continental all-0 / all-1 guard over byte ranges;
- the X10 code byte read by its structure;
- the soil probe's 16 moisture steps as round((step − 1) × 100 / 15) capped at 99, which gives the same values;
- our own 3.5 ms copy-gap split for the 3CH V0;
- the keyed digest as one loop over the message bit index;
- the wx kit's generic `addBytes / xorBytes / addNibbles` one-liners via `std::accumulate`. That loop shape matched
  several unrelated upstream files.

`test-ism.cpp`'s Funkbus encoder (from 11-12) built its check nibble with the XOR ladder the report flagged. It now
uses the spec's rule. On `test-ism.cpp` the checker flags only the LightwaveRF symbol table, which predates this work.

### Tests and platforms (gate 4)

- `test-ism`: 1130 checks, 0 failed (1070 before plus 60 from the spec's worked examples: digest vectors, the evohome
  kinds, the published Bresser 7-in-1 frame, Watts status reports and a bad CRC B, Esun check bytes, the Funkbus check
  nibble with a flipped bit).
- x86 (the Lenovo, g++ 13, `nice -n 19`, a scratch directory): `test-ism` 1130 / 0. `ism_replay` over the 31 affected
  corpus folders gives output byte-identical to the Mac's (690 lines, 484 readings).
- SIMD: none. These parsers work on bits and run lists, tens to hundreds of elements a burst. The hot per-sample code
  is the front end, which is unchanged.
- Full suite (`VIBE_RADE_PREFIX=… scripts/run-tests.sh`, Mac, shared with other jobs): 686 passed, 3 failed, 184 not
  run. None of the three involves ISM. `test-passband-cost` is a CPU-cost ratio benchmark; it failed under load and
  passes when run alone. The other two need `web/dist/vibesdr.html`, which this fresh worktree has not built. Every ISM
  suite passed: test-ism, test-ism-unknown, test-ism-gallery, ism app (260 / 0) and test_ism_channels (101 / 0). The
  server-side ISM page tests are "not run" (no `VIBESERVER_BIN`).

## Behaviour a user may notice

- Names: "Holtek HT680 remote" (was "HT680 remote"). The 2GIG family (CRC poly 0x8050) shows as "2GIG sensor"; it
  read as "Honeywell 5800 series" before. Gate remotes are kind `doorbell` ("Doorbell / remote #n · Clemsa gate
  remote · button 1").
- Interlogix lines say which inputs are open ("input 1 open", "inputs closed"). X10 Security lines say "closed · min
  delay", "motion", "lights B off" and so on.
- The secret-ID family tags changed (0x101…0x312), so nicknames are reassigned once after the update. They are kept
  only in memory anyway.
- RadioHead hobby packets at 500 bit/s now show ("12-byte message"; never the bytes).

## Left unresolved (none of it in a parser's reach)

- **Interlogix 05/*, 06/***: the front end finds no burst at all in these recordings, even with the DC guard off.
  The signal is probably present from the first sample (the replay's documented noise-floor seeding; `--lead` is the
  diagnostic). **04/gfile005** reaches us only as a −16 dB noise burst.
- **Honeywell 5890PI 01/g005, 02/g001**: the front end delivers ~20 ms solid carriers with no modulation resolved.
- **R900 at 1000 / 1024 k**: the 7 ms frame arrives in 54–60 runs, where ≥ 120 are needed. The front end's slices
  cannot resolve 30 µs chips at that rate.
- **ERT SCM (2400 k)**: `ism_replay` slices the bursts as 2-run blocks at −287 / +68 kHz. A minimal harness that feeds
  the same samples to the same `FrontEnd` finds the burst at −398 kHz, and `itron::decode` reads the spec's exact frame
  `F95306F008951840EA0C101A` (CRC valid) from it. Something in the replay path or the front end differs. It is outside
  the parsers and worth a look on its own.
- **Bresser 6-in-1 02/g022 (915 MHz)**: the row breaks 7 bytes after the sync.
- **No recording exists** for the Bresser 7-in-1 family (one published frame is tested), Interlogix key fobs (their
  button bits are provisional) or the Interlogix mod-8 count tail.
- **Sensible Living** is told from plain RadioHead only by its 1000 µs bit rate and 13-byte length, per the spec.

### Row keys restored to the pre-rewrite build's (12-02, b101-ism-evohome)
The old and new `ism_replay` builds ran over the whole corpus (the old one as a black box). On recordings where both
decode the same make and model, the rewrite had changed the device key for 13 families. Trackers, nicknames and day
logs follow that key, so a new key splits each device across the upgrade.
- **Restored to the old key:**
  - evohome: hex `3255C1`, with `TT:NNNNNN` kept as the `device` fact.
  - Voltcraft EC3k: hex `E2AB`, not decimal.
  - Honeywell 5800 / 2GIG: the 20-bit serial; the channel nibble is now only a fact.
  - Watts Vision: the sender. The rewrite keyed a central unit's commands by the thermostat they were addressed to,
    so the same unit got a new key with each thermostat.
  - RadioHead ASK: the sender's address. The rewrite gave no ID.
  - Nice FLO 12-bit: the code with its start mark as a leading 1. The 24-bit form had no old key.
- **Kept as the rewrite has them:** Ansonic, Clemsa, Clemsa MasterCode, KeyFinder and Roger. The old build put the
  pressed button inside the key, so one remote showed as one row per button. Example: KeyFinder `1a2b3` buttons b1
  and b2 read `1a2b31f` and `1a2b32f`. The rewrite keys the remote without its button field.
- **Keys detected (Stuart's decision, 12-02):** the five button-remote families keep one row per remote, keyed without
  the button. Once a remote or key fob has sent two or more different buttons, its line lists every button heard so far,
  in the order first heard: "button 2 · key 1 · key 2 detected". A button that is a number or a single letter reads
  "key N"; a named button keeps its name ("lock · unlock detected"). The latest press is still the reading.
  `Tracker::accept` does this for every secret key-fob or doorbell reading that has a button, so every remote family is
  covered, including KeeLoq, car fobs, Nice and Insteon. The list is kept per remote next to its nickname and dropped
  with it, so it lasts past the row's 15-minute life on the list. The ISM list and the day log both show it, because
  both carry the line. A gallery summary card is keyed by nickname, so it shows the latest line.

### TPMS cross-family accuracy (12-02, b101-ism-evohome; Stuart: "accuracy and detection are king")
Method: 2000 random frames from each of 32 TPMS families, built from their own encoders in test-ism, were run through
the whole decoder chain.
- **Fixed:**
  - **Frame-end rule.** Every `eachMc` family, plus Steelmate, Renault and the Audi alert, now refuses a frame that
    has 8 or more further valid Manchester bits after its own length. Those bits mean it is the head of a longer frame
    from another family. Jansite TY02S is exempt, because its own frame runs on past its trailer.
  - **Interlogix.** A message must stop by bit 64 and follow its 12 sync 0s. Before this, 25 % of Schrader EG53MA4
    frames and about 20 % of GM-aftermarket and Gear Hive frames read as "smoke", "motion" and so on. The security
    families run before TPMS, so those tyres were also lost. In the corpus, 16 false "smoke" readings on the Schrader
    SMD3MA4 learn recordings now read as Schrader EG53MA4.
  - **Order.** Truck runs before Abarth, which removes 13 % of truck frames read as Abarth. TRW and Airpuxem run
    before Hyundai/Kia VDO, which removes 0.7 % of Airpuxem frames read as Hyundai.
  - **Abarth** refuses the Jansite TY02S trailer (7F FF), which removes 1 % of Jansite frames read as Abarth.
  - **Car limits.** OE passenger-car and motorcycle families accept only 0–6 bar and −40…+125 °C (`carPlausible`).
    The aftermarket, van and truck families keep the generic limits.
- **Remaining collisions** (each about 1 % or less; listed so they are not forgotten):
  - Abarth 124 → Renault 0435R (1.5 %). Both have weak checks, so both need confirming.
  - 9-byte XOR-checked VDO frames (Abarth, 0435R, Truck, TY02S) → Renault (0.1–0.7 %). Nothing in the bits separates
    them, and a real Renault frame can also have an XOR of 0 (corpus `gfile070`).
  - EG53MA4 / GM aftermarket → Interlogix or 5800 (about 1 %).
  - SmarTire → TX141TH (0.15 %), EGQ Q85 → Abarth (0.15 %), Airpuxem → TRW (0.05 %).
- **continental_tpms is not a cross-family error.** The folder README says these are BMW OE Continental sensors on a
  bench at 0.05–0.10 bar, read by an Autel tool, so "BMW Gen4/Gen5 · 5 kPa" is right. Our temperature reads about
  2 °C below the tool's; the README warns that the tool's conversion may not match the bits.
