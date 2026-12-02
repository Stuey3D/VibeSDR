# Provenance report — first full sweep (2026-12-02)

Tree: `rx888-play` at 5023d2c0f (branch `b101-provenance`) — the OLD fsk_decoder / audio_nr / VibeDSP NR / OWRX ADPCM,
on purpose (other branches are rewriting them). 3 024 of our source files against 66 pinned upstreams
(`scripts/provenance-upstreams.json`). Tool and method: `docs/v12/PROVENANCE.md`. Full ranked machine output:
`docs/v12/PROVENANCE-SCAN.md` / `.json`. This report's data: `docs/v12/PROVENANCE-REPORT.json`.

**Every verdict below marked "read" was checked by reading both sides; a score alone is never a verdict.**

---

## 0. M9PSY's UberSDR code — his own, or itself derived? (asked 12-02)

M9PSY (madpsy) OK'd VibeSDR using his UberSDR decoders. That covers code that is **his**; it cannot cover what he
took from others. Method: `check-provenance --ours-root <his repo> --skip <all madpsy repos>` against the other 45
upstreams (fldigi, KiwiSDR incl. its FAX/SSTV/FSK/timecode extensions, wdsp 2.11, Teensy-ConvolutionSDR, SDR++ /
Brown, slowrx, QSSTV, OpenWebRX/+, csdr …), then reading every hit and each file's own header.

| his file | verdict | evidence |
|---|---|---|
| `ka9q_ubersdr/audio_extensions/wefax/decoder.go` (and the identical `ubersdr_wefax/decoder.go`) | **DERIVED — KiwiSDR FAX extension = OpenCPN weatherfax_pi (Sean D'Epagnier, GPL-3) ← ACfax / hamfax** | read: `lpfCoeff` "Low pass filter coefficients from ACfax" = KiwiSDR `FaxDecoder.cpp` 58–64 `lpfcoeff` (same three 17-tap rows); the start/stop line counter is FaxDecoder.cpp 179–208 transcribed (`typecount` ±, `leewaylines = 4`, `m_StartStopLength*m_lpm/60 − leeway`, `m_bIncludeHeadersInImages` → `includeHeadersInImages`, `phasingLinesLeft`, `phasingSkipData`, `have_phasing`, `m_autostopped`). Tool: table 113 tok + code regions vs FaxDecoder.cpp. **His permission does not cover it; our wefax_decoder.cpp (a port of his) needs the clean-room rewrite.** |
| `audio_extensions/sstv/*.go` | **DERIVED — slowrx (Oona Räisänen, ISC)**; his own Go structure on top | his headers say "Based on / Ported from slowrx"; tool: sync.go ↔ slowrx sync.c (54), video_demod.go ↔ slowrx video.c (42), KiwiSDR SSTV (itself slowrx) 37–42. No QSSTV/MMSSTV match. ISC is permissive: **usable with his permission for his port + slowrx's ISC notice kept** (AboutOverlay credits slowrx and the source header says "port of ka9q → slowrx", but slowrx's ISC copyright + permission text is not shipped — add it). |
| `static/nr2.js` | **ORIGINAL** | textbook Berouti/Boll magnitude spectral subtraction ("similar to Hermes-Lite2 NR2" — the idea, not WDSP's code: WDSP's NR2 is an MMSE/EMNR, nothing alike). No hit > 32 tokens against wdsp, KiwiSDR, Teensy, SDR++/Brown, fldigi. |
| `static/noise-blanker.js` | **ORIGINAL** | FFT click detector; no hit against wdsp `nob.c`/`anb.c`, KiwiSDR, SDR++ or fldigi. |
| `static/spectrum-display.js` `updateAutoRange` | **ORIGINAL** | 10th-percentile floor + absolute max, 2 s/5 s history averaging, 75/25 min-span split with 3 dB hysteresis; no match anywhere in the corpus (KiwiSDR/OWRX auto-range are different). |
| `static/websdr-nr.js` | **NOT HIS** — "Copyright 2026 joshuah.rainstar@gmail.com", MIT with a commercial caveat | outside his permission; our VibeDSP.swift/.kt carry it (see §3, finding 3). |
| `ubersdr-ntp/src/clock/*` (WWV, WWVB, DCF77, MSF, ALLOUIS, TimeFrameVoter) | **ORIGINAL** | WwvDecoder.cpp: "Ports the MATH of the gate-passed reference chain (research/wwv_decode_proto.py) … per NIST SP 432" — his own prototype; best corpus hit 27 tokens (GPS nav maths, unrelated). KiwiSDR `extensions/timecode` no hit. (`CivilTime.h` = Hinnant's public-domain date algorithm.) |
| `ubersdr_ndb` (src/*) | **ORIGINAL** (+ ggmorse, MIT, vendored) | only hit: `main.cpp` argument parsing ↔ SDR++ Brown tinycw CLI (136 tok of `else if (a == "--x") o.y = atof(next(...))` — an idiom, read). DSP (channelizer, keying/fold decoders) no hit > 30. |
| `audio_extensions/fsk/*.go`, `navtex/*.go` (for completeness) | **DERIVED — KiwiSDR FSK extension (Paul Lutus JNX, GPL-2+)** | biquad.go ↔ KiwiSDR `BiQuadraticFilter.js` (129-token region), ccir476.go ↔ `CCIR476.js` (57), fsk_demod.go ↔ `JNX.js`, ita2.go ↔ `FSK_async.js`. Confirms the 12-02 audit. |

So of the UberSDR code VibeSDR carries: **NR2, noise blanker, auto-range, WWV: his — the permission covers them.
SSTV: his port of ISC slowrx — covered with the ISC notice. WEFAX and RTTY/NAVTEX FSK: NOT his — rewrite.
websdr-nr: not his.**

---

## 1. The gate result on this tree

15 flagged pairs = **6 distinct findings**, all genuine (read), all already known or queued except SSTV:

| # | surface | ours | upstream (licence) | what matched (read) |
|---|---|---|---|---|
| 1 | **ios-lib** | `decoders/sstv_decoder.cpp` L326–339, 520–532, 43–48 | ka9q_ubersdr `audio_extensions/sstv/vis.go` 174–204, `video_demod.go` 678–693 (GPL-3, his port of slowrx ISC); KiwiSDR `sstv_modespec.cpp` (table) | the VIS search is the Go line for line (`tol = sampleRate > 40000 ? 25 : 50`, the six `checkRange(k*3+i, ref±tol)` with the −700 start/stop bits, `6*3+i+3*k`); header "C++ port of ka9q audio_extensions/sstv → slowrx". **Covered by M9PSY's OK + slowrx ISC notice** (§0) — not a rewrite, a notice fix. |
| 2 | **ios-lib** | `decoders/wefax_decoder.cpp` L205–215 (+ 115-token filter table) | ka9q_ubersdr / ubersdr_wefax `decoder.go` 461–509 (← KiwiSDR/OpenCPN, GPL-3) | known CLOSE; **§0 shows it is not M9PSY's** → clean-room rewrite (queued). |
| 3 | **ios-lib** | `decoders/fsk_decoder.cpp` L448–471 | ka9q_ubersdr `fsk/fsk_demod.go` 279–326, `navtex/fsk.go` 241–288 (← Lutus JNX) | the zero-crossing sync (`bestIndex*divisor`, `% bitSampleCount − half`, `/8`) — known; rewrite on b101 branch. |
| 4 | ios-swift + android | `ios/VibeSDR/VibeDSP.swift` (791 tok, 19 % of the file), `VibeDSP.kt` (505 tok) | ka9q_ubersdr `static/websdr-nr.js` (joshuah.rainstar, MIT + "impoverished author" commercial caveat) | known MEDIUM; dropped by b101-clean-nr. |
| 5 | app-js | `src/services/imaAdpcm.ts` L213–235 (+164-token table) | openwebrx / openwebrxplus `htdocs/lib/AudioEngine.js` (AGPL-3) | known; replaced by b101-clean-owrx `owrxAdpcm.ts`. |
| 6 | app-js | `src/assets/colormaps.ts` `gqrx` palette | SDR++ / Brown `root/res/colormaps/gqrx.json` (GPL-3) = the output of gqrx `plotter.cpp` 2928–2950's formula (GPL-3, csete) | 100 % of informative entries within ±2 — known. |

---

## 2. Calibration (known positives / negatives from the 12-02 audit)

| known CLOSE | gate? | best evidence the tool gives |
|---|---|---|
| fsk_decoder ↔ ka9q fsk_demod.go | **FLAG** | longest 89, code 129 |
| fsk_decoder ↔ fldigi navtex.cxx | review band | longest 46 (+ fldigi's ATC `decayavg` lines found via Teensy's copy, 70) |
| wefax_decoder ↔ ka9q wefax/decoder.go | **FLAG** | code 257, table 115 |
| audio_nr ↔ KiwiSDR Teensy NR_spectral.cpp | review band | longest 35 (the MMSE gain + musical-noise lines; restructured into scalars) |
| VibeDSP.swift ↔ nr2.js / noise-blanker.js | **FLAG** (file, via websdr-nr) | nr2 49, NB 41/54 — review band on their own |
| vibe_rs41 PTU ↔ rs1729 rs41mod.c | review band | table 125, code 56; its constant set (10) is **ISA atmosphere + Hyland–Wexler** — published constants, now allowlisted |
| vibe_hfdl PDU ↔ dumphfdl | review band | 3 verbatim strings (ARINC 753 message names) |
| js8_message grid ↔ JS8Call varicode.cpp | weak | region 25 + 1 string |
| wspr_decoder SNR ↔ wsprd.c | **not seen** | the match is the 26.3 dB WSPRnet convention + a description — no shared expression |
| ISM evohome ↔ honeywell_cm921.c | ISM sweep | 4 rare output keys + 1 key string (sweep: PARTLY) |
| ISM Neptune R900 ↔ neptune_r900.c | ISM sweep + read | table 32 tok; reading: CLOSE |
| ISM gate-remote PWM table ↔ rtl_433 conf | **ISM sweep CLOSE** | every row = conf short/long **and** rtl_433's own gap/tolerance |
| time_decoder WWV tracker ↔ ubersdr-ntp | review band | longest 51 vs `WwvDecoder.cpp` (CivilTime.h date maths allowlisted: Hinnant, public domain) |
| signalProcessor auto-range ↔ spectrum-display.js | **not seen** | rewritten expression of a short percentile/history idea |
| colormaps GQRX | **FLAG** | palette pass |

| known CLEAN | flagged? |
|---|---|
| DSC, SITOR-A, SAME, VDL2, ACARS, AIS, APRS, LoRa, DAB, DRM, RDS, FT8 outside ft8_lib, vibedsp ImpulseBlanker/NoiseBlanker, auto_notch | **none flagged** (16/16). Their highest raw scores were standards, now allowlisted with reasons: SAME event names (47 CFR §11.31), AIS ASM texts (IMO SN.1/Circ.289), DAB EBU charset / channel plan / MP2 tables, DRM pilot tables (ES 201 980), LoRa SHA-256/AES (FIPS). |

* **Gate precision: 6/6 findings genuine** (15/15 pairs). **Specificity on the known-clean list: 16/16.**
* **Gate recall on the 15 calibration positives: 4/15** (fsk↔ka9q, wefax, VibeDSP, colormaps). **11/15 with the
  review band and the ISM sweep** (+ fsk↔fldigi 46, audio_nr 35, rs41 table 125, hfdl 3 strings, time_decoder 51,
  evohome keys, PWM table CLOSE); Neptune R900 only on reading (table 32 tok); js8 weak (25 + 1 string);
  **2/15 not seen** (WSPR SNR convention, signalProcessor auto-range).
* What the misses have in common: the 12-02 reviewers judged them CLOSE on **algorithm + constants + order**, with the
  expression rewritten. Token similarity cannot see that, by construction. The tool reliably catches **ports**
  (Go→C++, JS→Swift/Kotlin, C→C++) and tables; it does not replace the clean-room rule for "read GPL, then wrote".
* Threshold choice: longest region ≥ 80 · code ≥ 250 (with a region ≥ 40) · table ≥ 300 · constant set ≥ 8 ·
  strings ≥ 6 · palette. Lowering "longest" to 45 adds 135 our-file × project groups to the gate, nearly all idioms
  (JSON escaping, CLI parsing, radix-2 butterflies, BCD nibble maths, mach thread-CPU boilerplate).

---

## 3. New findings beyond the known list (read; ranked by risk, iOS static lib first)

| risk | surface | ours | upstream | finding |
|---|---|---|---|---|
| **HIGH (licence notice)** | **ios-lib** | `decoders/sstv_decoder.cpp` | ka9q_ubersdr sstv (M9PSY, his port of slowrx ISC) | CLOSE port (gate, §1 #1). OK under M9PSY's permission **if** slowrx's ISC copyright + permission notice is carried in the app's notices — today it is credited by name (AboutOverlay) without the licence text. |
| **MEDIUM** | **ios-lib** | `vibe_ism_remotes.h` `pwmfam` table (L344–354, 11 rows) | rtl_433 `conf/{Clemsa,Allstar-Firefly,BETT,Elplast,Nice-FLO,Ansonic,Linear-MultiCode,Roger,KeyFinder}.conf` (GPL-2+) | every row carries the conf file's short/long **and** its gap and tolerance (rtl_433 contributors' choices, not protocol facts) and the button field offsets (`@16:{2}`, `@10:{2}`, `@20:{4}`). A data compilation from GPL files → re-derive the limits by measurement. |
| **MEDIUM** | **ios-lib** | `vibe_ism_meters.h` `r900` (L403–442) | rtl_433 `neptune_r900.c` 74–160 | CLOSE (known) — confirmed by reading; detail in the ISM table. |
| **MEDIUM** | **ios-lib** | 9 ISM device decoders (ISM table: honeywell, ht680, funkbus, continental, bresser 7-in-1, bresser 3CH V0, interlogix, esun, `lfsrDigest8/16`) | rtl_433 device files | PARTLY: 3–10-line transcriptions of rtl_433's sanity checks / parity folds / field unpacks / xor ladders. Each small; together a pattern — the same agent read and wrote. Rewrite each snippet from the protocol description. |
| LOW | **ios-lib** | `vibe_navtex_map.h` L157–163, `vibe_ndb_suspect.h` | ubersdr_navtex `navtex_ident_bayes.h` 88–95 (M9PSY, 2026-10-23; ours 11-01) | the solar-position block is his line for line (the USNO low-precision formula — published, and his code is under his permission). Fine; credit him. |
| LOW | **ios-lib** | `vibe_rx888_caps.h` L60–68 | SDR++ / SatDump libsddc `usb_interface.h` 47–58 | FX3 GPIO bit assignments in the same order — hardware register facts. No action. |
| LOW | **ios-lib** | `vibe_sat_orbit.h` | SatDump `libs/predict/sdp4.c` (276-token region) | SGP4/SDP4 deep-space terms — the published model (STR#3 / Vallado 2006), our naming follows Vallado's unrestricted reference code. Allowlisted with that reason. |
| LOW | **ios-lib** | `decoders/digimodes/wspr_decoder.cpp`, `jtty_decoder.cpp` | wsjtx/KiwiSDR/SDR++ `nhash` (130 tok) | Bob Jenkins' lookup3 `hashlittle` (public domain), as WSJT-X uses for callsign hashes. No action. |
| LOW | ios-swift | `spike/WristSDR/WristSDR/CpuMeter.swift`, `ios/VibeSDRWatch/CpuMeter.swift`, `Vitals.swift` | ka9q_ubersdr capacitor `AppLoad.swift` (75 tok) | `task_threads` + `thread_basic_info` per-thread CPU — Apple-API boilerplate; **ours is older** (07-15 vs 08-15). No action. |
| LOW | ios-swift | `ios/VibeSDR/VibePowerModule.swift` L3549 | ka9q_ubersdr `OnDeviceSpeechAnalyzer.swift` | AVAudioConverter one-shot input-block pattern (Apple docs idiom). No action. |
| LOW | ios-lib | `vibe_m17_fec.h` sync symbols, Golay rows | libm17 (GPL-2) | M17 spec values. Allowlisted (Golay) / standard. |

Nothing else in the iOS static library reaches the review band against a copyleft upstream except the ISM rows in the
table below and the known rewrites (fsk/NAVTEX, WEFAX, audio_nr).

---

## 4. ISM sweep — every device decoder vs rtl_433 (and its conf/*.conf)

`scripts/provenance-ism-sweep.mjs` split the 31 ISM headers + `vibe_wmbus.h` into **182 units** (one per device
decoder function, per namespace, and per row of a make/model timing table) and gathered for each: code regions
(check-provenance, `--only rtl_433,wmbusmeters --regions 400`), rare rtl_433 output keys, verbatim strings, and timing
sets — rtl_433 `r_device` / `conf` short/long/sync widths that ALL appear in the unit, from a decoder of the **same
device family** (a make/model word in common). Pulse widths are protocol facts; rtl_433's reset/gap/tolerance values
are its own choices.

**Result: 13 CLOSE · 15 PARTLY · 154 CLEAN.** Verdict rules: CLOSE = read and found transcribed, or a table row
carrying rtl_433's own gap + tolerance; PARTLY = read and found a short transcription, or ≥ 3 rare rtl_433 output keys,
or rtl_433-specific strings; CLEAN = nothing, protocol widths only, or a single rtl_433 limit value (noted).

| file | device decoder (unit) | lines | verdict | evidence |
|---|---|---|---|---|
| vibe_ism_fobs.h | ford | 49–72 | **CLEAN** | timing = src/devices/fordremote.c widths 250/500 + one rtl_433 limit 4000 (facts) |
| vibe_ism_fobs.h | caralarm::codeAlarm | 99–125 | **CLEAN** | no match |
| vibe_ism_fobs.h | caralarm::astrostart | 126–159 | **CLEAN** | no match |
| vibe_ism_fobs.h | caralarm::compustar | 160–175 | **CLEAN** | no match |
| vibe_ism_fobs.h | caralarm::audiovox | 176–204 | **CLEAN** | no match |
| vibe_ism_fobs.h | honda | 213–235 | **CLEAN** | timing = src/devices/hondaremote.c widths 250/500 + one rtl_433 limit 2000 (facts) |
| vibe_ism_fobs.h | secplusv2 | 246–275 | **CLEAN** | pulse widths = src/devices/jasco.c (protocol facts) |
| vibe_ism_fobs.h | chamberlaindip | 286–336 | **CLEAN** | timing = src/devices/megacode.c widths 1000/1000 + one rtl_433 limit 20000 (facts) |
| vibe_ism_fobs.h | hcs362 | 347–409 | **CLEAN** | no match |
| vibe_ism_fobs.h | twogigkey | 418–437 | **CLEAN** | pulse widths = src/devices/twogig_key2e.c (protocol facts) |
| vibe_ism_fobs.h | alps | 459–480 | **CLEAN** | no match |
| vibe_ism_fobs.h | tvremote::directv | 495–528 | **CLEAN** | pulse widths = src/devices/directv.c (protocol facts); short region 21 tok |
| vibe_ism_fobs.h | tvremote::dish | 529–544 | **CLEAN** | timing = src/devices/dish_remote_6_3.c widths 1692/2812 + one rtl_433 limit 4500 (facts) |
| vibe_ism_fobs.h | alarmremote::gangqi | 560–581 | **CLEAN** | timing = src/devices/gangqi.c widths 500/1200 + one rtl_433 limit 2000 (facts) |
| vibe_ism_fobs.h | alarmremote::hollarm | 582–602 | **CLEAN** | timing = src/devices/hollarm.c widths 1000/1600 + one rtl_433 limit 2000 (facts) |
| vibe_ism_fobs.h | alarmremote::kinggates | 603–641 | **CLEAN** | pulse widths = src/devices/kinggates.c (protocol facts) |
| vibe_ism_fobs.h | gateremote::ido | 654–683 | **CLEAN** | no match |
| vibe_ism_fobs.h | gateremote::ht680 | 684–704 | **PARTLY** | read both sides: the four "always open" mask tests are rtl_433 ht680.c 37–41 verbatim (the address/button unpack is ours) |
| vibe_ism_fobs.h | revers | 711–732 | **CLEAN** | pulse widths = conf/Revers-RB2.conf (protocol facts) |
| vibe_ism_gallery.h | ismgal | 51–870 | **CLEAN** | timing = src/devices/govee_h5059.c widths 100/100 + one rtl_433 limit 2000 (facts) |
| vibe_ism_homeauto.h | insteon | 56–114 | **CLEAN** | no match |
| vibe_ism_homeauto.h | adlm | 126–165 | **CLEAN** | no match |
| vibe_ism_homeauto.h | danfoss | 175–212 | **CLEAN** | pulse widths = src/devices/danfoss.c (protocol facts) |
| vibe_ism_homeauto.h | evohome | 225–318 | **PARTLY** | read both sides: header 33 55 53 / footer 35 / Manchester framing and the opcode scalings are protocol facts; the decode is structured differently, but 4 rare output keys and the /200, /100, /4 scalings follow honeywell_cm921.c |
| vibe_ism_homeauto.h | wattsrf | 329–366 | **CLEAN** | no match |
| vibe_ism_homeauto.h | wattslcd | 377–405 | **CLEAN** | no match |
| vibe_ism_homeauto.h | wattsvision | 416–464 | **PARTLY** | 3 rare rtl_433 output keys: association_id (watts_vision.c), flags_raw (watts_vision.c), mode_setpoint_F (watts_vision.c) |
| vibe_ism_homeauto.h | funkbus | 477–517 | **PARTLY** | read both sides: the check nibble fold and the 0x8C/0x32/0xC8/0x23 xor ladder follow funkbus.c 79–92 line for line (protocol arithmetic, rtl_433's expression) |
| vibe_ism_homeauto.h | feron | 542–563 | **CLEAN** | timing = src/devices/feron.c widths 350/750 + one rtl_433 limit 150 (facts) |
| vibe_ism_homeauto.h | powersmart | 572–594 | **CLEAN** | pulse widths = src/devices/power_smart.c (protocol facts) |
| vibe_ism_homeauto.h | martec | 602–626 | **CLEAN** | no match |
| vibe_ism_homeauto.h | fsl | 635–664 | **CLEAN** | pulse widths = src/devices/fsl_scoreboard.c (protocol facts) |
| vibe_ism_kit.h | kit | 8–185 | **CLEAN** | region = one-line byte sum/xor helpers (generic); note the helper NAMES mirror rtl_433 bit_util (add_bytes/xor_bytes/add_nibbles) |
| vibe_ism_meters.h | oiltank::sonic | 47–73 | **CLEAN** | pulse widths = src/devices/oil_watchman.c (protocol facts) |
| vibe_ism_meters.h | oiltank::smart | 74–136 | **CLEAN** | pulse widths = src/devices/oil_smart.c (protocol facts) |
| vibe_ism_meters.h | oiltank::standard | 137–141 | **CLEAN** | pulse widths = src/devices/oil_standard.c (protocol facts) |
| vibe_ism_meters.h | oiltank::advanced | 142–172 | **CLEAN** | pulse widths = src/devices/oil_watchman_advanced.c (protocol facts) |
| vibe_ism_meters.h | emontx | 182–217 | **CLEAN** | no match |
| vibe_ism_meters.h | efergy | 231–296 | **CLEAN** | no match |
| vibe_ism_meters.h | ert | 309–393 | **PARTLY** | 4 rare rtl_433 output keys: physical_tamper (ert_scm.c), ert_type (ert_scm.c), encoder_tamper (ert_scm.c), consumption_data (ert_scm.c) |
| vibe_ism_meters.h | r900 | 403–442 | **CLOSE** | read both sides: map16to6 table identical (incl. every -1), same 21×(6·hi+lo) unpacking and +168 length guard, rtl_433's idiosyncratic `((b[9] >> 1) & 0x0F) >> 1` leak expression copied verbatim, output keys metertype/leaknow/backflow = rtl_433's |
| vibe_ism_meters.h | radiohead | 453–502 | **PARTLY** | 3 rare rtl_433 output keys: house_id (radiohead_ask.c), module_id (radiohead_ask.c), sensor_value (radiohead_ask.c) |
| vibe_ism_meters.h | vaillant | 511–550 | **CLEAN** | pulse widths = src/devices/eberle_instat868r1.c (protocol facts) |
| vibe_ism_meters2.h | sparsnas | 30–70 | **CLEAN** | no match |
| vibe_ism_meters2.h | owl | 89–172 | **CLEAN** | short region 23 tok |
| vibe_ism_meters2.h | ec3k | 186–240 | **PARTLY** | 3 rare rtl_433 output keys: power_max (ec3k.c), time_total (ec3k.c), reset_counter (ec3k.c) |
| vibe_ism_meters2.h | emt7110 | 250–280 | **CLEAN** | pulse widths = src/devices/current_cost.c (protocol facts); keys: current_A (revolt_nc5462.c) |
| vibe_ism_meters2.h | rfxmeter | 291–336 | **CLEAN** | no match |
| vibe_ism_meters2.h | revolt | 345–384 | **CLEAN** | timing = src/devices/current_cost.c widths 250/250 + one rtl_433 limit 8000 (facts); keys: frequency_Hz (revolt_nc5462.c) |
| vibe_ism_meters2.h | flowis | 393–422 | **CLEAN** | no match |
| vibe_ism_protocols.h | wmbus | 27–71 | **CLEAN** | no match |
| vibe_ism_protocols.h | oregon | 72–221 | **CLEAN** | no match |
| vibe_ism_protocols.h | oregon: 1D20 THGR122NX / THGN123N | 81–81 | **CLEAN** | no match |
| vibe_ism_protocols.h | oregon: F024 THGR810 / THGN801 | 82–82 | **CLEAN** | no match |
| vibe_ism_protocols.h | oregon: 1D30 THGR968 | 83–83 | **CLEAN** | no match |
| vibe_ism_protocols.h | oregon: EC40 THN132N / THR238NF | 84–84 | **CLEAN** | no match |
| vibe_ism_protocols.h | oregon: CC43 THN129 | 85–85 | **CLEAN** | no match |
| vibe_ism_protocols.h | oregon: EC70 UVR128 | 86–86 | **CLEAN** | no match |
| vibe_ism_protocols.h | oregon: 1984 WGR800 | 87–87 | **CLEAN** | no match |
| vibe_ism_protocols.h | oregon: 2914 PCR800 | 88–88 | **CLEAN** | no match |
| vibe_ism_protocols.h | oregon: 5D60 BTHR968 | 89–89 | **CLEAN** | no match |
| vibe_ism_protocols.h | fixedcode | 232–284 | **CLEAN** | short region 20 tok |
| vibe_ism_protocols.h | keeloq | 293–343 | **CLEAN** | no match |
| vibe_ism_protocols.h | tpms | 352–366 | **CLEAN** | no match |
| vibe_ism_protocols2.h | fineoffset::decodeWh1080 | 155–185 | **CLEAN** | pulse widths = src/devices/fineoffset.c (protocol facts) |
| vibe_ism_protocols2.h | fineoffset::decodeWh2 | 186–213 | **CLEAN** | pulse widths = src/devices/fineoffset.c (protocol facts) |
| vibe_ism_protocols2.h | nexus | 222–249 | **CLEAN** | timing = src/devices/nexus.c widths 1000/2000 + one rtl_433 limit 3000 (facts) |
| vibe_ism_protocols2.h | lacrosse | 258–302 | **CLEAN** | pulse widths = src/devices/lacrosse_tx35.c (protocol facts) |
| vibe_ism_protocols2.h | acurite::decodePwm | 319–368 | **CLEAN** | pulse widths = src/devices/en2058.c (protocol facts) |
| vibe_ism_protocols2.h | acurite::decode782 | 369–388 | **CLEAN** | no match |
| vibe_ism_protocols2.h | currentcost | 402–449 | **CLEAN** | no match |
| vibe_ism_remotes.h | lightwave | 29–77 | **CLEAN** | pulse widths = src/devices/lightwave_rf.c (protocol facts); constants 111,119,123,125,183,187,189,221,222 |
| vibe_ism_remotes.h | gecolor | 85–113 | **CLEAN** | pulse widths = src/devices/ge_coloreffects.c (protocol facts) |
| vibe_ism_remotes.h | hcs361 | 122–184 | **CLEAN** | no match |
| vibe_ism_remotes.h | nexa | 195–235 | **CLEAN** | no match |
| vibe_ism_remotes.h | x10 | 245–280 | **CLEAN** | no match |
| vibe_ism_remotes.h | somfy | 290–326 | **CLEAN** | no match |
| vibe_ism_remotes.h | pwmfam | 336–405 | **CLOSE** | the gate/garage-remote PWM TABLE: every row short/long AND rtl_433 own gap + tolerance choices from rtl_433 conf/*.conf (rows below) |
| vibe_ism_remotes.h | pwmfam: Clemsa gate remote | 344–344 | **CLOSE** | row = rtl_433 conf/Clemsa.conf "Clemsa": short/long 385/2695 AND rtl_433's own gap/tolerance 4000/450 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | pwmfam: Clemsa MasterCode remote | 345–345 | **CLOSE** | row = rtl_433 conf/Clemsa.conf "Clemsa-MasterCode": short/long 1072/2145 AND rtl_433's own gap/tolerance 4000/200 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | pwmfam: Allstar Firefly garage remote | 346–346 | **CLOSE** | row = rtl_433 conf/Allstar-Firefly.conf "Allstar-Firefly": short/long 600/4000 AND rtl_433's own gap/tolerance 10000/800 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | pwmfam: BETT gate remote | 347–347 | **CLOSE** | row = rtl_433 conf/BETT.conf "BETT": short/long 340/2000 AND rtl_433's own gap/tolerance 3000/300 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | pwmfam: Elplast gate remote | 348–348 | **CLOSE** | row = rtl_433 conf/Elplast.conf "Elplast": short/long 230/1550 AND rtl_433's own gap/tolerance 2500/300 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | pwmfam: Nice FLO gate remote | 349–349 | **CLOSE** | row = rtl_433 conf/Nice-FLO.conf "Nice-FLO": short/long 700/1400 AND rtl_433's own gap/tolerance 3000/150 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | pwmfam: Ansonic gate remote | 350–350 | **CLOSE** | row = rtl_433 conf/Ansonic.conf "Ansonic": short/long 555/1111 AND rtl_433's own gap/tolerance 1400/150 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | pwmfam: Linear MultiCode remote | 351–351 | **CLOSE** | row = rtl_433 conf/Linear-MultiCode.conf "Linear-MultiCode": short/long 450/1500 AND rtl_433's own gap/tolerance 2000/300 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | pwmfam: Linear Delta-3 remote | 352–352 | **CLOSE** | row = rtl_433 conf/Linear-MultiCode.conf "Linear-Delta3": short/long 500/2000 AND rtl_433's own gap/tolerance 4500/200 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | pwmfam: Roger gate remote | 353–353 | **CLOSE** | row = rtl_433 conf/Roger.conf "Roger-Remote": short/long 450/1000 AND rtl_433's own gap/tolerance 6000/300 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | pwmfam: KeyFinder key finder tag | 354–354 | **CLOSE** | row = rtl_433 conf/KeyFinder.conf "KeyFinder": short/long 400/1300 AND rtl_433's own gap/tolerance 2500/250 (a table compiled from GPL conf files) |
| vibe_ism_remotes.h | carfob::continental | 426–444 | **PARTLY** | read both sides: id/button/sequence unpack and the zero/all-ones sanity list follow continental_car_remote.c 66–77 |
| vibe_ism_remotes.h | carfob::sixsc2 | 445–474 | **CLEAN** | no match |
| vibe_ism_remotes.h | carfob::gm | 475–499 | **CLEAN** | no match |
| vibe_ism_remotes.h | carfob::chrysler | 500–527 | **CLEAN** | weak: rtl_433 chrysler_car_remote.c uses 350 for every width/limit and so does the protocol TE — a coincidence of one value |
| vibe_ism_security.h | interlogix | 32–79 | **PARTLY** | read both sides: the parity fold (xor of 5 bytes → nibble → 2 bits, ^ m[5]>>6) is interlogix.c 148–154 step for step |
| vibe_ism_security.h | honeywell | 89–121 | **PARTLY** | read both sides: same field unpack, same `id == 0 && crc == 0` collision reject and the same 2GIG channel set {2,4,9,A,C} choosing the CRC poly (rtl_433 honeywell.c 86–99) |
| vibe_ism_security.h | dsc | 130–160 | **CLEAN** | no match |
| vibe_ism_security.h | simplisafe | 168–190 | **CLEAN** | pulse widths = src/devices/simplisafe.c (protocol facts) |
| vibe_ism_security.h | genericmotion | 198–242 | **CLEAN** | constants 134,136,152,194,198,76 |
| vibe_ism_security.h | x10sec | 251–294 | **PARTLY** | verbatim strings: SH624 SEC-REMOTE DISARM (x10_sec.c) · KEY-FOB LIGHTS A OFF (x10_sec.c) · KEY-FOB LIGHTS B OFF (x10_sec.c) |
| vibe_ism_security.h | paradox | 303–341 | **CLEAN** | no match |
| vibe_ism_security.h | activlink | 349–392 | **CLEAN** | no match |
| vibe_ism_security2.h | vivint | 25–52 | **CLEAN** | no match |
| vibe_ism_security2.h | secplus2 | 64–89 | **CLEAN** | no match |
| vibe_ism_security2.h | cwpirc | 98–128 | **CLEAN** | short region 20 tok |
| vibe_ism_security2.h | visonic | 136–164 | **CLEAN** | timing = src/devices/visonic_powercode.c widths 400/800 + one rtl_433 limit 900 (facts) |
| vibe_ism_security2.h | cavius | 175–216 | **CLEAN** | pulse widths = src/devices/cavius.c (protocol facts) |
| vibe_ism_tpms.h | tyre | 26–1123 | **CLEAN** | regions are the shared kit helpers only (see wx/kit) |
| vibe_ism_unknown.h | unk | 59–67 | **CLEAN** | no match |
| vibe_ism_weather10.h | wx10::bresser | 16–139 | **PARTLY** | read both sides: 7-in-1 fields extracted in rtl_433's order with its BCD formulas and its `temp > 600 → (t − 1000)` sign rule; the LFSR-16 gen/key 0x8810/0xBA95 → 0x6DF1 are rtl_433's published constants. The formulas are what the bit layout dictates, but the transcription is close |
| vibe_ism_weather10.h | wx10::maverick | 140–163 | **CLEAN** | no match |
| vibe_ism_weather10.h | wx10::companion | 164–194 | **CLEAN** | timing = src/devices/companion_wtr001.c widths 732/2196/1464 + one rtl_433 limit 4000 (facts); short region 20 tok |
| vibe_ism_weather11.h | wx11::tfaDrop | 10–27 | **CLEAN** | timing = src/devices/tfa_drop_30.3233.c widths 255/510/750 + one rtl_433 limit 1300 (facts) |
| vibe_ism_weather11.h | wx11::inkbird | 28–60 | **CLEAN** | pulse widths = src/devices/inkbird_ith20r.c (protocol facts) |
| vibe_ism_weather12.h | wx12::ltv | 111–143 | **CLEAN** | no match |
| vibe_ism_weather12.h | wx12::garden | 144–193 | **CLEAN** | pulse widths = src/devices/govee_h5059.c (protocol facts) |
| vibe_ism_weather13.h | wx13::fskSync | 16–42 | **CLEAN** | region ↔ bit_util.c is a generic preamble search idiom |
| vibe_ism_weather13.h | wx13::tx7b | 43–72 | **CLEAN** | pulse widths = src/devices/thermopro_tp211b.c (protocol facts) |
| vibe_ism_weather13.h | wx13::tp211b | 73–92 | **CLEAN** | pulse widths = src/devices/thermopro_tp211b.c (protocol facts) |
| vibe_ism_weather13.h | wx13::tp28b | 93–109 | **CLEAN** | pulse widths = src/devices/thermopro_tp211b.c (protocol facts) |
| vibe_ism_weather13.h | wx13::tempSpike | 110–133 | **CLEAN** | pulse widths = src/devices/thermopro_tp86xb.c (protocol facts); keys: temperature_int_C (thermopro_tp86xb.c), temperature_amb_C (thermopro_tp86xb.c) |
| vibe_ism_weather13.h | wx13::wgpb12 | 134–154 | **CLEAN** | timing = src/devices/wg_pb12v1.c widths 564/1476 + one rtl_433 limit 2500 (facts) |
| vibe_ism_weather13.h | wx13::thermorA6n | 155–183 | **CLEAN** | timing = src/devices/thermor_a6n_132tx.c widths 1000/2000 + one rtl_433 limit 2000 (facts) |
| vibe_ism_weather13.h | wx13::dg950 | 184–238 | **CLEAN** | no match |
| vibe_ism_weather13.h | wx13::et73 | 239–276 | **CLEAN** | pulse widths = src/devices/maverick_et73.c (protocol facts) |
| vibe_ism_weather13.h | wx13::decodeWeak | 277–283 | **CLEAN** | no match |
| vibe_ism_weather14.h | wx14::aokPcm | 21–67 | **CLEAN** | pulse widths = src/devices/holman_ws5029.c (protocol facts) |
| vibe_ism_weather14.h | wx14::holmanPwm | 68–92 | **CLEAN** | timing = src/devices/holman_ws5029.c widths 488/976 + one rtl_433 limit 2000 (facts) |
| vibe_ism_weather14.h | wx14::tsft002 | 93–128 | **CLEAN** | pulse widths = src/devices/oil_smart.c (protocol facts) |
| vibe_ism_weather14.h | wx14::ttx201 | 129–166 | **CLEAN** | no match |
| vibe_ism_weather14.h | wx14::wsSenzor | 167–194 | **CLEAN** | no match |
| vibe_ism_weather14.h | wx14::decodeWeak | 195–200 | **CLEAN** | no match |
| vibe_ism_weather15.h | wx15::infactory | 17–57 | **CLEAN** | pulse widths = src/devices/infactory.c (protocol facts) |
| vibe_ism_weather15.h | wx15::esun | 58–79 | **PARTLY** | code region 30 tokens ↔ esun_en2053.c 74–78 and rtl_433's widths + reset 3000 |
| vibe_ism_weather15.h | wx15::en2058 | 80–111 | **CLEAN** | pulse widths = src/devices/en2058.c (protocol facts); keys: temperature_3_F (en2058.c), temperature_4_F (en2058.c) |
| vibe_ism_weather15.h | wx15::marbella | 112–134 | **CLEAN** | pulse widths = src/devices/lacrosse_tx35.c (protocol facts) |
| vibe_ism_weather15.h | wx15::emax | 135–192 | **CLEAN** | pulse widths = src/devices/emax.c (protocol facts); short region 22 tok |
| vibe_ism_weather15.h | wx15::eurochron | 193–205 | **CLEAN** | pulse widths = src/devices/eurochron.c (protocol facts) |
| vibe_ism_weather15.h | wx15::baldr | 206–219 | **CLEAN** | timing = src/devices/baldr_rain.c widths 1000/2000 + one rtl_433 limit 3000 (facts) |
| vibe_ism_weather15.h | wx15::missil | 220–240 | **CLEAN** | pulse widths = src/devices/missil_ml0757.c (protocol facts) |
| vibe_ism_weather15.h | wx15::rubicsonPool | 241–264 | **CLEAN** | no match |
| vibe_ism_weather15.h | wx15::bresser3chV0 | 265–295 | **PARTLY** | read both sides: the channel bit-shuffle `((f>>3)&1) \| ((f>>2)&1)<<1` and the reject list (id 0/0xFF, channel 0, humidity > 100) are bresser_3ch.c 163–172 |
| vibe_ism_weather15.h | wx15::decodeWeak | 296–304 | **CLEAN** | no match |
| vibe_ism_weather2.h | sl109h | 22–48 | **CLEAN** | pulse widths = src/devices/alecto.c (protocol facts) |
| vibe_ism_weather2.h | fofsk | 67–237 | **CLEAN** | pulse widths = src/devices/fineoffset_wh55.c (protocol facts); constants 2017,2761,3512,3918,4277,5029,851 |
| vibe_ism_weather3.h | lacrosse::tx141 | 47–88 | **CLEAN** | timing = src/devices/lacrosse_tx141x.c widths 208/417/833 + one rtl_433 limit 625 (facts) |
| vibe_ism_weather3.h | lacrosse::ws2310 | 89–121 | **CLEAN** | pulse widths = src/devices/lacrossews.c (protocol facts) |
| vibe_ism_weather3.h | lacrosse::tx3 | 122–150 | **CLEAN** | timing = src/devices/lacrosse.c widths 550/1400 + one rtl_433 limit 3000 (facts) |
| vibe_ism_weather3.h | lacrosse::tx22u | 151–190 | **CLEAN** | pulse widths = src/devices/lacrosse_tx22uit.c (protocol facts) |
| vibe_ism_weather3.h | lacrosse::decodeWx3 | 191–199 | **CLEAN** | no match |
| vibe_ism_weather4.h | acurite2::txr | 159–168 | **CLEAN** | no match |
| vibe_ism_weather4.h | acurite2::th609 | 169–195 | **CLEAN** | timing = src/devices/acurite.c widths 1000/2000 + one rtl_433 limit 3000 (facts) |
| vibe_ism_weather4.h | acurite2::tx606 | 196–218 | **CLEAN** | timing = src/devices/acurite.c widths 2000/4000 + one rtl_433 limit 7000 (facts) |
| vibe_ism_weather4.h | acurite2::tx590 | 219–245 | **CLEAN** | timing = src/devices/acurite.c widths 500/1500 + one rtl_433 limit 2000 (facts); short region 22 tok |
| vibe_ism_weather4.h | acurite2::fridge | 246–275 | **CLEAN** | timing = src/devices/acurite.c widths 520/880 + one rtl_433 limit 1280 (facts) |
| vibe_ism_weather4.h | acurite2::rm275 | 276–318 | **CLEAN** | timing = src/devices/acurite.c widths 232/420/632 + one rtl_433 limit 520 (facts) |
| vibe_ism_weather5.h | wx5::s3318 | 15–41 | **CLEAN** | pulse widths = src/devices/holman_ws5029.c (protocol facts) |
| vibe_ism_weather5.h | wx5::xc0324 | 42–74 | **CLEAN** | pulse widths = src/devices/digitech_xc0324.c (protocol facts); short region 21 tok |
| vibe_ism_weather5.h | wx5::hideki | 75–127 | **CLEAN** | regions are the generic BCD-nibble idiom shared by many rtl_433 files (bresser/ced7000/oregon) — not hideki.c |
| vibe_ism_weather5.h | wx5::gtwt02 | 128–159 | **CLEAN** | pulse widths = src/devices/gt_wt_03.c (protocol facts); short region 28 tok |
| vibe_ism_weather5.h | wx5::gtwt03 | 160–178 | **CLEAN** | timing = src/devices/gt_wt_03.c widths 256/625/855 + one rtl_433 limit 1000 (facts) |
| vibe_ism_weather5.h | wx5::wt0124 | 179–199 | **CLEAN** | timing = src/devices/wt0124.c widths 680/1850/10000 + one rtl_433 limit 4000 (facts) |
| vibe_ism_weather5.h | wx5::cotech | 200–232 | **CLEAN** | no match |
| vibe_ism_weather5.h | wx5::tfaPool | 233–266 | **CLEAN** | no match |
| vibe_ism_weather6.h | wx6::afw2a1 | 16–36 | **CLEAN** | timing = src/devices/auriol_afw2a1.c widths 576/1536 + one rtl_433 limit 2012 (facts) |
| vibe_ism_weather6.h | wx6::aft77b2 | 37–56 | **CLEAN** | timing = src/devices/auriol_aft77b2.c widths 500/920 + one rtl_433 limit 1104 (facts) |
| vibe_ism_weather6.h | wx6::ahflVauno | 57–91 | **CLEAN** | no match |
| vibe_ism_weather6.h | wx6::hg02832 | 92–127 | **CLEAN** | timing = src/devices/auriol_hg02832.c widths 252/612/860 + one rtl_433 limit 750 (facts) |
| vibe_ism_weather6.h | wx6::alectoProlog | 128–238 | **CLEAN** | timing = src/devices/alecto.c widths 2000/4000 + one rtl_433 limit 7000 (facts) |
| vibe_ism_weather7.h | wx7::ws7000 | 11–57 | **CLEAN** | timing = src/devices/lacrosse_ws7000.c widths 400/800 + one rtl_433 limit 1100 (facts) |
| vibe_ism_weather7.h | wx7::f007th | 58–85 | **CLEAN** | no match |
| vibe_ism_weather7.h | wx7::tx8300 | 86–120 | **CLEAN** | no match |
| vibe_ism_weather8.h | wx8::tmbbq05 | 11–32 | **CLEAN** | timing = src/devices/gt_tmbbq05.c widths 2000/4000 + one rtl_433 limit 4200 (facts) |
| vibe_ism_weather8.h | wx8::twinPlus | 33–56 | **CLEAN** | timing = src/devices/tfa_twin_plus_30.3049.c widths 2000/4000 + one rtl_433 limit 6000 (facts) |
| vibe_ism_weather8.h | wx8::philips | 57–98 | **CLEAN** | pulse widths = src/devices/philips_aj3650.c (protocol facts) |
| vibe_ism_weather8.h | wx8::tfa303196 | 99–148 | **CLEAN** | no match |
| vibe_ism_weather9.h | wx9::efth800 | 14–39 | **CLEAN** | timing = src/devices/efth800.c widths 250/500/750 + one rtl_433 limit 900 (facts) |
| vibe_ism_weather9.h | wx9::thermopro | 40–78 | **CLEAN** | timing = src/devices/thermopro_tp11.c widths 500/1500 + one rtl_433 limit 2000 (facts) |
| vibe_ism_weather9.h | wx9::rubicson | 79–103 | **CLEAN** | timing = src/devices/nexus.c widths 1000/2000 + one rtl_433 limit 3000 (facts) |
| vibe_ism_weather9.h | wx9::bresser3ch | 104–123 | **CLEAN** | timing = src/devices/bresser_3ch.c widths 250/500/750 + one rtl_433 limit 625 (facts) |
| vibe_ism_weather9.h | wx9::wt450 | 124–157 | **CLEAN** | no match |
| vibe_ism_wxkit.h | wx | 19–273 | **PARTLY** | read both sides: lfsrDigest8/16 is rtl_433 bit_util.c lfsr_digest16 (same gen/key signature and loop; ~8 lines); the rest of the kit is generic helpers |
| vibe_wmbus.h | wmbus | 43–873 | **CLEAN** | timing = src/devices/govee_h5059.c widths 100/100 + one rtl_433 limit 2000 (facts) |

Units marked CLEAN with a note carry only protocol facts (pulse widths) or a single rtl_433 limit value; the infrastructure units (`kit`, `wx`, `tyre`, `ismgal`) were judged on the helpers alone.
