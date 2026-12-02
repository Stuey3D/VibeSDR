# Provenance scan (generated)

Generated 2026-12-02T09:14:00.255Z by `scripts/check-provenance.mjs` at 8a3eef6dc0 — 3025 of our files against 66 upstreams in 4s.
Read docs/v12/PROVENANCE.md for what the numbers mean. **A score is a lead, not a verdict** — read both sides before calling a pair a copy.

Thresholds: longestRegion ≥ 80 · codeTokens ≥ 250 · codeTokensMinLongest ≥ 40 · tableTokens ≥ 300 · constShared ≥ 8 · strings ≥ 6 · keys ≥ 0 · palettes ≥ 1 (any one flags).

## Flagged: 13

| | surface | ours | upstream | licence | code tok | longest | table tok | consts | strings | keys | palette | score |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| **✗** | ios-lib | `android/app/src/main/cpp/decoders/sstv_decoder.cpp` | ka9q_ubersdr: `audio_extensions/sstv/vis.go` | GPL-3.0-or-later | 333 | 139 | 0 | 0 | 0 | 0 | 0 | 472 |
| **✗** | ios-lib | `android/app/src/main/cpp/decoders/sstv_decoder.cpp` | ka9q_ubersdr: `audio_extensions/sstv/video_demod.go` | GPL-3.0-or-later | 368 | 91 | 0 | 0 | 0 | 0 | 0 | 459 |
| **✗** | ios-lib | `android/app/src/main/cpp/decoders/wefax_decoder.cpp` | ubersdr_wefax: `decoder.go` | unstated (treat as GPL-3.0, from ka9q_ubersdr) | 283 | 73 | 115 | 0 | 0 | 0 | 0 | 414 |
| **✗** | ios-lib | `android/app/src/main/cpp/decoders/wefax_decoder.cpp` | ka9q_ubersdr: `audio_extensions/wefax/decoder.go` | GPL-3.0-or-later | 257 | 73 | 115 | 0 | 0 | 0 | 0 | 388 |
| **✗** | ios-lib | `android/app/src/main/cpp/decoders/sstv_decoder.cpp` | kiwisdr: `extensions/SSTV/sstv_modespec.cpp` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 0 | 0 | 308 | 6 | 0 | 0 | 0 | 254 |
| **✗** | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | ka9q_ubersdr: `audio_extensions/navtex/fsk.go` | GPL-3.0-or-later | 136 | 89 | 0 | 0 | 0 | 0 | 0 | 225 |
| **✗** | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | ka9q_ubersdr: `audio_extensions/fsk/fsk_demod.go` | GPL-3.0-or-later | 129 | 89 | 0 | 0 | 0 | 0 | 0 | 218 |
| **✗** | ios-swift | `ios/VibeSDR/VibeDSP.swift` | ka9q_ubersdr: `clients/electron/monitor/websdr-nr.js` | GPL-3.0-or-later | 791 | 83 | 27 | 7 | 0 | 0 | 0 | 1013 |
| **✗** | ios-swift | `ios/VibeSDR/VibeDSP.swift` | ka9q_ubersdr: `static/websdr-nr.js` | GPL-3.0-or-later | 791 | 83 | 27 | 7 | 0 | 0 | 0 | 1013 |
| **✗** | app-js | `src/services/imaAdpcm.ts` | openwebrxplus: `htdocs/lib/AudioEngine.js` | AGPL-3.0-only | 152 | 97 | 164 | 0 | 0 | 0 | 0 | 331 |
| **✗** | app-js | `src/services/imaAdpcm.ts` | openwebrx: `htdocs/lib/AudioEngine.js` | AGPL-3.0-only | 136 | 81 | 164 | 0 | 0 | 0 | 0 | 299 |
| **✗** | android | `android/app/src/main/java/com/vibesdr/app/VibeDSP.kt` | ka9q_ubersdr: `clients/electron/monitor/websdr-nr.js` | GPL-3.0-or-later | 505 | 83 | 27 | 7 | 0 | 0 | 0 | 727 |
| **✗** | android | `android/app/src/main/java/com/vibesdr/app/VibeDSP.kt` | ka9q_ubersdr: `static/websdr-nr.js` | GPL-3.0-or-later | 505 | 83 | 27 | 7 | 0 | 0 | 0 | 727 |

## Detail of flagged pairs

### `android/app/src/main/cpp/decoders/sstv_decoder.cpp` ↔ ka9q_ubersdr `audio_extensions/sstv/vis.go`

ios-lib · GPL-3.0-or-later · flagged by: code, region · coverage 3.4 % of our file

- code: ours L330–339 ↔ upstream L174–204 (139 tokens, 27 fp, coherence 1)
- code: ours L301–307 ↔ upstream L119–133 (97 tokens, 19 fp, coherence 1)
- code: ours L343–350 ↔ upstream L224–242 (77 tokens, 17 fp, coherence 1)
- code: ours L528–532 ↔ upstream L127–137 (75 tokens, 14 fp, coherence 1)
- code: ours L258–258 ↔ upstream L239–240 (21 tokens, 3 fp, coherence 1)
- code: ours L308–311 ↔ upstream L135–141 (20 tokens, 3 fp, coherence 1)

### `android/app/src/main/cpp/decoders/sstv_decoder.cpp` ↔ ka9q_ubersdr `audio_extensions/sstv/video_demod.go`

ios-lib · GPL-3.0-or-later · flagged by: code, region · coverage 3.8 % of our file

- code: ours L526–532 ↔ upstream L678–693 (91 tokens, 19 fp, coherence 1)
- code: ours L491–503 ↔ upstream L596–619 (89 tokens, 16 fp, coherence 1)
- code: ours L304–307 ↔ upstream L685–689 (63 tokens, 13 fp, coherence 1)
- code: ours L429–434 ↔ upstream L197–205 (44 tokens, 7 fp, coherence 1)
- code: ours L472–475 ↔ upstream L550–563 (44 tokens, 7 fp, coherence 1)
- code: ours L652–653 ↔ upstream L399–416 (39 tokens, 10 fp, coherence 0.6)
- code: ours L766–767 ↔ upstream L399–416 (39 tokens, 10 fp, coherence 0.6)
- code: ours L379–382 ↔ upstream L96–99 (26 tokens, 3 fp, coherence 1)
- code: ours L732–733 ↔ upstream L336–344 (21 tokens, 4 fp, coherence 1)

### `android/app/src/main/cpp/decoders/wefax_decoder.cpp` ↔ ubersdr_wefax `decoder.go`

ios-lib · unstated (treat as GPL-3.0, from ka9q_ubersdr) · flagged by: code · coverage 8.4 % of our file

- code: ours L205–215 ↔ upstream L461–478 (73 tokens, 15 fp, coherence 1)
- code: ours L705–724 ↔ upstream L575–594 (56 tokens, 7 fp, coherence 0.86)
- code: ours L522–530 ↔ upstream L397–408 (38 tokens, 7 fp, coherence 1)
- code: ours L173–176 ↔ upstream L469–476 (36 tokens, 7 fp, coherence 1)
- code: ours L573–586 ↔ upstream L425–441 (36 tokens, 3 fp, coherence 1)
- code: ours L698–704 ↔ upstream L566–574 (30 tokens, 5 fp, coherence 1)
- code: ours L647–650 ↔ upstream L551–558 (26 tokens, 3 fp, coherence 1)
- code: ours L228–234 ↔ upstream L499–507 (23 tokens, 3 fp, coherence 1)
- table: ours L15–17 ↔ upstream L56–58 (115 tokens)

### `android/app/src/main/cpp/decoders/wefax_decoder.cpp` ↔ ka9q_ubersdr `audio_extensions/wefax/decoder.go`

ios-lib · GPL-3.0-or-later · flagged by: code · coverage 7.6 % of our file

- code: ours L205–215 ↔ upstream L489–509 (73 tokens, 15 fp, coherence 1)
- code: ours L705–724 ↔ upstream L626–646 (56 tokens, 7 fp, coherence 0.86)
- code: ours L522–530 ↔ upstream L402–414 (38 tokens, 7 fp, coherence 1)
- code: ours L173–176 ↔ upstream L498–506 (36 tokens, 7 fp, coherence 1)
- code: ours L573–586 ↔ upstream L432–467 (36 tokens, 3 fp, coherence 1)
- code: ours L698–704 ↔ upstream L617–625 (30 tokens, 5 fp, coherence 1)
- code: ours L228–234 ↔ upstream L530–538 (23 tokens, 3 fp, coherence 1)
- table: ours L15–17 ↔ upstream L48–50 (115 tokens)

### `android/app/src/main/cpp/decoders/sstv_decoder.cpp` ↔ kiwisdr `extensions/SSTV/sstv_modespec.cpp`

ios-lib · GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) · flagged by: table · coverage 0.0 % of our file

- table: ours L43–48 ↔ upstream L316–382 (86 tokens)
- table: ours L15–19 ↔ upstream L60–112 (67 tokens)
- table: ours L25–33 ↔ upstream L131–184 (62 tokens)
- table: ours L39–40 ↔ upstream L203–227 (37 tokens)
- table: ours L50–51 ↔ upstream L402–421 (30 tokens)
- table: ours L52–53 ↔ upstream L264–281 (26 tokens)
- constants (6): ours L41–80 ↔ upstream L261–300: 0.000489039, 0.000734532, 0.0055225, 0.38816, 0.47553, 0.711023
- constants (6): ours L41–80 ↔ upstream L301–340: 0.00019, 0.000382, 0.000532, 0.50848, 0.70304, 0.804416
- constants (5): ours L1–40 ↔ upstream L141–180: 0.0001375, 0.000215625, 0.00108053, 0.006, 1.0503
- constants (5): ours L41–80 ↔ upstream L321–360: 0.00019, 0.000382, 0.50848, 0.75424, 0.804416

### `android/app/src/main/cpp/decoders/fsk_decoder.cpp` ↔ ka9q_ubersdr `audio_extensions/navtex/fsk.go`

ios-lib · GPL-3.0-or-later · flagged by: region · coverage 2.2 % of our file

- code: ours L448–471 ↔ upstream L241–288 (89 tokens, 18 fp, coherence 1)
- code: ours L880–883 ↔ upstream L213–221 (24 tokens, 4 fp, coherence 1)
- code: ours L429–432 ↔ upstream L216–221 (22 tokens, 3 fp, coherence 1)
- code: ours L364–366 ↔ upstream L161–166 (20 tokens, 2 fp, coherence 1)

### `android/app/src/main/cpp/decoders/fsk_decoder.cpp` ↔ ka9q_ubersdr `audio_extensions/fsk/fsk_demod.go`

ios-lib · GPL-3.0-or-later · flagged by: region · coverage 2.1 % of our file

- code: ours L448–471 ↔ upstream L279–326 (89 tokens, 18 fp, coherence 1)
- code: ours L364–366 ↔ upstream L194–199 (20 tokens, 2 fp, coherence 1)
- code: ours L880–883 ↔ upstream L250–257 (20 tokens, 3 fp, coherence 1)

### `ios/VibeSDR/VibeDSP.swift` ↔ ka9q_ubersdr `clients/electron/monitor/websdr-nr.js`

ios-swift · GPL-3.0-or-later · flagged by: code, region · coverage 19.1 % of our file

- code: ours L643–653 ↔ upstream L693–707 (83 tokens, 28 fp, coherence 1)
- code: ours L468–476 ↔ upstream L450–487 (74 tokens, 15 fp, coherence 1)
- code: ours L328–332 ↔ upstream L255–261 (66 tokens, 15 fp, coherence 1)
- code: ours L527–547 ↔ upstream L546–564 (62 tokens, 10 fp, coherence 1)
- code: ours L602–606 ↔ upstream L638–641 (48 tokens, 11 fp, coherence 0.82)
- code: ours L311–319 ↔ upstream L237–245 (45 tokens, 6 fp, coherence 0.83)
- code: ours L676–683 ↔ upstream L752–760 (43 tokens, 7 fp, coherence 1)
- code: ours L482–486 ↔ upstream L454–487 (42 tokens, 9 fp, coherence 1)
- code: ours L343–350 ↔ upstream L282–289 (41 tokens, 10 fp, coherence 1)
- code: ours L494–500 ↔ upstream L499–504 (40 tokens, 7 fp, coherence 0.57)
- code: ours L362–363 ↔ upstream L299–340 (33 tokens, 22 fp, coherence 1)
- code: ours L272–277 ↔ upstream L206–213 (30 tokens, 7 fp, coherence 0.86)
- table: ours L547–549 ↔ upstream L564–566 (27 tokens)
- constants (7): ours L541–580 ↔ upstream L561–600: 0.142857, 0.285714, 0.428571, 0.571429, 0.714286, 0.857143, 6.91667

### `ios/VibeSDR/VibeDSP.swift` ↔ ka9q_ubersdr `static/websdr-nr.js`

ios-swift · GPL-3.0-or-later · flagged by: code, region · coverage 19.1 % of our file

- code: ours L643–653 ↔ upstream L693–707 (83 tokens, 28 fp, coherence 1)
- code: ours L468–476 ↔ upstream L450–487 (74 tokens, 15 fp, coherence 1)
- code: ours L328–332 ↔ upstream L255–261 (66 tokens, 15 fp, coherence 1)
- code: ours L527–547 ↔ upstream L546–564 (62 tokens, 10 fp, coherence 1)
- code: ours L602–606 ↔ upstream L638–641 (48 tokens, 11 fp, coherence 0.82)
- code: ours L311–319 ↔ upstream L237–245 (45 tokens, 6 fp, coherence 0.83)
- code: ours L676–683 ↔ upstream L752–760 (43 tokens, 7 fp, coherence 1)
- code: ours L482–486 ↔ upstream L454–487 (42 tokens, 9 fp, coherence 1)
- code: ours L343–350 ↔ upstream L282–289 (41 tokens, 10 fp, coherence 1)
- code: ours L494–500 ↔ upstream L499–504 (40 tokens, 7 fp, coherence 0.57)
- code: ours L362–363 ↔ upstream L299–340 (33 tokens, 22 fp, coherence 1)
- code: ours L272–277 ↔ upstream L206–213 (30 tokens, 7 fp, coherence 0.86)
- table: ours L547–549 ↔ upstream L564–566 (27 tokens)
- constants (7): ours L541–580 ↔ upstream L561–600: 0.142857, 0.285714, 0.428571, 0.571429, 0.714286, 0.857143, 6.91667

### `src/services/imaAdpcm.ts` ↔ openwebrxplus `htdocs/lib/AudioEngine.js`

app-js · AGPL-3.0-only · flagged by: region · coverage 17.3 % of our file

- code: ours L213–235 ↔ upstream L484–548 (97 tokens, 20 fp, coherence 1)
- code: ours L81–84 ↔ upstream L585–588 (28 tokens, 4 fp, coherence 1)
- code: ours L99–101 ↔ upstream L473–475 (27 tokens, 4 fp, coherence 1)
- table: ours L33–38 ↔ upstream L461–468 (132 tokens)
- table: ours L29–29 ↔ upstream L457–457 (32 tokens)

### `src/services/imaAdpcm.ts` ↔ openwebrx `htdocs/lib/AudioEngine.js`

app-js · AGPL-3.0-only · flagged by: region · coverage 15.4 % of our file

- code: ours L213–235 ↔ upstream L365–403 (81 tokens, 15 fp, coherence 1)
- code: ours L81–84 ↔ upstream L411–414 (28 tokens, 4 fp, coherence 1)
- code: ours L99–101 ↔ upstream L355–357 (27 tokens, 4 fp, coherence 1)
- table: ours L33–38 ↔ upstream L343–350 (132 tokens)
- table: ours L29–29 ↔ upstream L339–339 (32 tokens)

### `android/app/src/main/java/com/vibesdr/app/VibeDSP.kt` ↔ ka9q_ubersdr `clients/electron/monitor/websdr-nr.js`

android · GPL-3.0-or-later · flagged by: code, region · coverage 14.0 % of our file

- code: ours L582–592 ↔ upstream L693–707 (83 tokens, 28 fp, coherence 1)
- code: ours L451–459 ↔ upstream L450–487 (74 tokens, 21 fp, coherence 1)
- code: ours L530–543 ↔ upstream L618–635 (56 tokens, 8 fp, coherence 1)
- code: ours L289–307 ↔ upstream L546–564 (54 tokens, 9 fp, coherence 1)
- code: ours L546–550 ↔ upstream L638–641 (48 tokens, 11 fp, coherence 0.82)
- code: ours L464–469 ↔ upstream L453–487 (45 tokens, 15 fp, coherence 1)
- code: ours L477–482 ↔ upstream L499–504 (40 tokens, 7 fp, coherence 0.57)
- code: ours L224–227 ↔ upstream L255–258 (39 tokens, 8 fp, coherence 1)
- code: ours L324–334 ↔ upstream L182–200 (35 tokens, 5 fp, coherence 1)
- code: ours L406–409 ↔ upstream L125–128 (21 tokens, 3 fp, coherence 1)
- code: ours L232–235 ↔ upstream L286–289 (20 tokens, 6 fp, coherence 1)
- table: ours L204–206 ↔ upstream L564–566 (27 tokens)
- constants (7): ours L201–240 ↔ upstream L561–600: 0.142857, 0.285714, 0.428571, 0.571429, 0.714286, 0.857143, 6.91667

### `android/app/src/main/java/com/vibesdr/app/VibeDSP.kt` ↔ ka9q_ubersdr `static/websdr-nr.js`

android · GPL-3.0-or-later · flagged by: code, region · coverage 14.0 % of our file

- code: ours L582–592 ↔ upstream L693–707 (83 tokens, 28 fp, coherence 1)
- code: ours L451–459 ↔ upstream L450–487 (74 tokens, 21 fp, coherence 1)
- code: ours L530–543 ↔ upstream L618–635 (56 tokens, 8 fp, coherence 1)
- code: ours L289–307 ↔ upstream L546–564 (54 tokens, 9 fp, coherence 1)
- code: ours L546–550 ↔ upstream L638–641 (48 tokens, 11 fp, coherence 0.82)
- code: ours L464–469 ↔ upstream L453–487 (45 tokens, 15 fp, coherence 1)
- code: ours L477–482 ↔ upstream L499–504 (40 tokens, 7 fp, coherence 0.57)
- code: ours L224–227 ↔ upstream L255–258 (39 tokens, 8 fp, coherence 1)
- code: ours L324–334 ↔ upstream L182–200 (35 tokens, 5 fp, coherence 1)
- code: ours L406–409 ↔ upstream L125–128 (21 tokens, 3 fp, coherence 1)
- code: ours L232–235 ↔ upstream L286–289 (20 tokens, 6 fp, coherence 1)
- table: ours L204–206 ↔ upstream L564–566 (27 tokens)
- constants (7): ours L201–240 ↔ upstream L561–600: 0.142857, 0.285714, 0.428571, 0.571429, 0.714286, 0.857143, 6.91667

## Below threshold, allowlisted or permissive (top 250 of 2316 by score)

| | surface | ours | upstream | licence | code tok | longest | table tok | consts | strings | keys | palette | score |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| allow | ios-lib | `android/app/src/main/cpp/vibe_sat_orbit.h` | satdump: `src-core/libs/predict/sdp4.c` | GPL-3.0-or-later | 1850 | 276 | 0 | 14 | 0 | 0 | 0 | 2426 |
| allow | ios-lib | `android/app/src/main/cpp/decoders/same_decoder.cpp` | openwebrxplus: `owrx/dsame3/defs.py` | AGPL-3.0-only | 0 | 0 | 0 | 0 | 28 | 0 | 0 | 840 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_navtex_met.h` | ubersdr_navtex: `src/navtex_mapdata.h` | GPL-3.0-or-later | 0 | 0 | 0 | 5 | 24 | 0 | 0 | 795 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_sat_orbit.h` | satdump: `src-core/libs/predict/sgp4.c` | GPL-3.0-or-later | 438 | 111 | 0 | 0 | 0 | 0 | 0 | 549 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_ais_asm.h` | ais-catcher: `frontend/packages/ui/binary.js` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 15 | 0 | 0 | 450 |
| allow | ios-lib | `android/app/src/main/cpp/decoders/drm/drm_params.h` | kiwisdr: `extensions/DRM/dream/tables/TableCarMap.cpp` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 0 | 0 | 739 | 4 | 0 | 0 | 0 | 420 |
| allow | ios-lib | `android/app/src/main/cpp/decoders/drm/drm_params.h` | ubersdr-drm: `src/tables/TableCarMap.cpp` | GPL-2.0-or-later (Dream) | 0 | 0 | 739 | 4 | 0 | 0 | 0 | 420 |
| allow | app-js | `src/services/vibeAuth.ts` | ais-catcher: `Source/Utilities/SHA256.h` | GPL-3.0-or-later | 134 | 68 | 120 | 6 | 0 | 0 | 0 | 362 |
|  | ios-lib | `android/app/src/main/cpp/decoders/wefax_decoder.cpp` | ka9q_ubersdr: `static/v2/src/playground/image/wefax.js` | GPL-3.0-or-later | 221 | 43 | 94 | 0 | 0 | 0 | 0 | 311 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_lora_crypto.h` | ais-catcher: `Source/Utilities/SHA256.h` | GPL-3.0-or-later | 142 | 83 | 126 | 0 | 0 | 0 | 0 | 288 |
|  | ios-lib | `android/app/src/main/cpp/vibe_sat_engine.h` | ubersdr_ndb: `src/main.cpp` | unstated (all rights reserved by default) | 184 | 72 | 0 | 0 | 0 | 0 | 0 | 256 |
| allow | ios-lib | `android/app/src/main/cpp/sdrplay_source.cpp` | satdump: `plugins/sdr_sources/sdrplay_sdr_support/dynload.h` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 6 | 5 | 0 | 240 |
|  | android | `android/app/src/main/cpp/vibe_android_setup.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 139 | 76 | 0 | 0 | 0 | 0 | 0 | 215 |
| perm. | ios-lib | `android/app/src/main/cpp/vibe_lrpt_image.h` | meteordemod: `decoder/protocol/lrpt/msumr/image.cpp` | MIT | 21 | 21 | 339 | 0 | 0 | 0 | 0 | 212 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `dxcluster_websocket.go` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 7 | 1 | 0 | 210 |
|  | ios-swift | `spike/WristSDR/WristSDR/CpuMeter.swift` | ka9q_ubersdr: `clients/capacitor/ios/UberSdrPlugin/sources/AppLoad.swift` | GPL-3.0-or-later | 134 | 75 | 0 | 0 | 0 | 0 | 0 | 209 |
|  | server-web | `scripts/mock-vibeserver.mjs` | kiwi-offload: `kweb/src/codec.hpp` | GPL-3.0-or-later | 68 | 68 | 144 | 0 | 0 | 0 | 0 | 208 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | wsjtx: `lib/superfox/qpc/nhash2.c` | GPL-3.0-or-later | 130 | 72 | 0 | 0 | 0 | 0 | 0 | 202 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | wsjtx: `lib/wsprcode/nhash.c` | GPL-3.0-or-later | 130 | 72 | 0 | 0 | 0 | 0 | 0 | 202 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | wsjtx: `lib/wsprd/nhash.c` | GPL-3.0-or-later | 130 | 72 | 0 | 0 | 0 | 0 | 0 | 202 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | kiwisdr: `extensions/wspr/nhash.cpp` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 130 | 72 | 0 | 0 | 0 | 0 | 0 | 202 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | ubersdr_wsprd: `src/msk40.cpp` | GPL-3.0-or-later | 130 | 72 | 0 | 0 | 0 | 0 | 0 | 202 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | ubersdr_wsprd: `src/wsprd_unpack.cpp` | GPL-3.0-or-later | 130 | 72 | 0 | 0 | 0 | 0 | 0 | 202 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | sdrpp-brown: `decoder_modules/ft8_decoder/src/ft8_etc/nhash.cpp` | GPL-3.0-or-later | 130 | 72 | 0 | 0 | 0 | 0 | 0 | 202 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_dab_charset.h` | welle.io: `src/backend/charsets.cpp` | GPL-2.0-or-later | 0 | 0 | 403 | 0 | 0 | 0 | 0 | 202 |
| perm. | ios-lib | `android/app/src/main/cpp/vibe_dab_charset.h` | abracadabra: `src/dabtables.cpp` | MIT | 0 | 0 | 403 | 0 | 0 | 0 | 0 | 202 |
|  | ios-lib | `android/app/src/main/cpp/vibe_ism_weather10.h` | rtl_433: `src/devices/bresser_7in1.c` | GPL-2.0-or-later | 130 | 71 | 0 | 0 | 0 | 0 | 0 | 201 |
|  | ios-lib | `android/app/src/main/cpp/vibe_ism_wxkit.h` | rtl_433: `src/bit_util.c` | GPL-2.0-or-later | 159 | 37 | 0 | 0 | 0 | 0 | 0 | 196 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_dab_mp2_tables.h` | satdump: `plugins/xrit_support/DecompWT/Bitlevel.h` | GPL-3.0-or-later | 0 | 0 | 369 | 0 | 0 | 0 | 0 | 185 |
|  | server-web | `handheld-ui/src/vts_core.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 108 | 76 | 0 | 0 | 0 | 0 | 0 | 184 |
|  | android | `android/app/src/main/java/com/vibesdr/app/VibeDSP.kt` | ka9q_ubersdr: `static/noise-blanker.js` | GPL-3.0-or-later | 126 | 54 | 0 | 0 | 0 | 0 | 0 | 180 |
|  | server-web | `handheld-ui/src/vts_core.h` | ka9q_ubersdr: `clients/electron/whisper/whisper_core.cpp` | GPL-3.0-or-later | 100 | 76 | 0 | 0 | 0 | 0 | 0 | 176 |
|  | ios-swift | `spike/WristSDR/WristSDR/ImaAdpcm.swift` | ka9q_ubersdr: `kiwi_adpcm.go` | GPL-3.0-or-later | 44 | 44 | 171 | 0 | 0 | 0 | 0 | 174 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | teensy-convolutionsdr: `Teensy_Convolution_SDR.ino` | GPL-3.0-or-later | 102 | 70 | 0 | 0 | 0 | 0 | 0 | 172 |
|  | server-web | `vibeserver/vibeserver_config.cpp` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 123 | 48 | 0 | 0 | 0 | 0 | 0 | 171 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_lrpt_image.h` | satdump: `src-core/libs/jpeg/jcparam.c` | GPL-3.0-or-later | 0 | 0 | 342 | 0 | 0 | 0 | 0 | 171 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_lrpt_image.h` | satdump: `src-core/libs/jpeg12/jcparam.c` | GPL-3.0-or-later | 0 | 0 | 342 | 0 | 0 | 0 | 0 | 171 |
|  | server-web | `web/client/src/main.ts` | ka9q_ubersdr: `static/app.js` | GPL-3.0-or-later | 137 | 33 | 0 | 0 | 0 | 0 | 0 | 170 |
|  | ios-lib | `android/app/src/main/cpp/decoders/psk_skimmer.cpp` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 104 | 66 | 0 | 0 | 0 | 0 | 0 | 170 |
|  | ios-lib | `android/app/src/main/cpp/vibedsp/simd_internal.h` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 137 | 33 | 0 | 0 | 0 | 0 | 0 | 170 |
|  | ios-swift | `ios/VibeSDR/VibePowerModule.swift` | ka9q_ubersdr: `clients/capacitor/ios/UberSdrPlugin/sources/AppLoad.swift` | GPL-3.0-or-later | 105 | 60 | 0 | 0 | 0 | 0 | 0 | 165 |
|  | android | `android/app/src/main/cpp/vibe_localsdr_jni.cpp` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 105 | 59 | 0 | 0 | 0 | 0 | 0 | 164 |
|  | ios-lib | `android/app/src/main/cpp/vibedsp/vibedsp.h` | ubersdr_ndb: `src/dsp.h` | unstated (all rights reserved by default) | 110 | 53 | 0 | 0 | 0 | 0 | 0 | 163 |
| allow | app-js | `src/services/vibeAuth.ts` | ka9q_ubersdr: `kiwi/pkgs/js/SHA256.js` | GPL-3.0-or-later | 0 | 0 | 124 | 6 | 0 | 0 | 0 | 162 |
| allow | app-js | `src/services/vibeAuth.ts` | ka9q_ubersdr: `static/v2/src/extensions/whisper/sha256.js` | GPL-3.0-or-later | 0 | 0 | 123 | 6 | 0 | 0 | 0 | 162 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | satdump: `src-core/angelscript/angelscript.h` | GPL-3.0-or-later | 96 | 66 | 0 | 0 | 0 | 0 | 0 | 162 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | satdump: `src-core/angelscript/lib/angelscript.h` | GPL-3.0-or-later | 96 | 66 | 0 | 0 | 0 | 0 | 0 | 162 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_dab_mp2_tables.h` | satdump: `src-core/libs/miniz/miniz_tdef.c` | GPL-3.0-or-later | 0 | 0 | 323 | 0 | 0 | 0 | 0 | 162 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_dab_mp2_tables.h` | welle.io: `src/libs/faad2/libfaad/bits.h` | GPL-2.0-or-later | 0 | 0 | 323 | 0 | 0 | 0 | 0 | 162 |
|  | app-js | `src/services/vibeAuth.ts` | sdrpp-brown: `core/src/utils/proto/picohash.h` | GPL-3.0-or-later | 0 | 0 | 121 | 6 | 0 | 0 | 0 | 161 |
| allow | app-js | `src/services/vibeAuth.ts` | fldigi: `src/mbedtls/sha256.c` | GPL-3.0-or-later | 0 | 0 | 120 | 6 | 0 | 0 | 0 | 160 |
| allow | server-web | `scripts/test_binauralSweep.ts` | ka9q_ubersdr: `clients/CW_Skimmer/UberSDRMonitor/UberSDRMonitor.cpp` | GPL-3.0-or-later | 80 | 80 | 0 | 0 | 0 | 0 | 0 | 160 |
|  | ios-swift | `ios/VibeSDR/VibePowerModule.swift` | ka9q_ubersdr: `kiwi_adpcm.go` | GPL-3.0-or-later | 39 | 39 | 164 | 0 | 0 | 0 | 0 | 160 |
| allow | app-js | `src/services/vibeAuth.ts` | sdrpp-brown: `core/src/utils/pbkdf2_sha256.h` | GPL-3.0-or-later | 0 | 0 | 120 | 6 | 0 | 0 | 0 | 160 |
| allow | app-js | `src/services/vibeAuth.ts` | wmbusmeters: `src/crypto/sha256.cc` | GPL-3.0-or-later | 0 | 0 | 120 | 6 | 0 | 0 | 0 | 160 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `rs41/rs41sg.c` | GPL-3.0-or-later | 45 | 45 | 137 | 0 | 0 | 0 | 0 | 159 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `demod/mod/old/rs41mod18.c` | GPL-3.0-or-later | 61 | 34 | 125 | 0 | 0 | 0 | 0 | 158 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `demod/rs41dm_dft.c` | GPL-3.0-or-later | 61 | 34 | 125 | 0 | 0 | 0 | 0 | 158 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `rs41/rs41ptu.c` | GPL-3.0-or-later | 61 | 34 | 125 | 0 | 0 | 0 | 0 | 158 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | radiosonde_auto_rx: `demod/mod/rs41_sgm.c` | GPL-3.0-or-later | 61 | 34 | 125 | 0 | 0 | 0 | 0 | 158 |
|  | ios-lib | `android/app/src/main/cpp/vibe_gallery.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 100 | 58 | 0 | 0 | 0 | 0 | 0 | 158 |
|  | app-js | `src/services/imaAdpcm.ts` | kiwisdr: `rx/csdr/ima_adpcm.cpp` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 37 | 37 | 164 | 0 | 0 | 0 | 0 | 156 |
|  | app-js | `src/services/imaAdpcm.ts` | kiwisdr: `web/openwebrx/ima_adpcm.js` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 37 | 37 | 164 | 0 | 0 | 0 | 0 | 156 |
|  | app-js | `src/services/imaAdpcm.ts` | ka9q_ubersdr: `kiwi/ima_adpcm.js` | GPL-3.0-or-later | 37 | 37 | 164 | 0 | 0 | 0 | 0 | 156 |
|  | ios-lib | `android/app/src/main/cpp/vibe_dab_service.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 105 | 51 | 0 | 0 | 0 | 0 | 0 | 156 |
|  | app-js | `src/services/satPreview.ts` | kiwi-offload: `bridge/kgps_core.h` | GPL-3.0-or-later | 106 | 50 | 0 | 0 | 0 | 0 | 0 | 156 |
| perm. | app-js | `src/components/UsbSdrIcon.tsx` | abracadabra: `src/l10n/AbracaDABra_fr.ts` | MIT | 78 | 78 | 0 | 0 | 0 | 0 | 0 | 156 |
|  | ios-lib | `android/app/src/main/cpp/vibedsp/rds.cpp` | gqrx: `src/dsp/rds/parser_impl.cc` | GPL-3.0-or-later | 113 | 41 | 0 | 0 | 0 | 0 | 0 | 154 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | sdrpp: `source_modules/sddc_source/libsddc/src/usb_interface.h` | GPL-3.0-or-later | 87 | 66 | 0 | 0 | 0 | 0 | 0 | 153 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | sdrpp-brown: `source_modules/sddc_source/libsddc/src/usb_interface.h` | GPL-3.0-or-later | 87 | 66 | 0 | 0 | 0 | 0 | 0 | 153 |
|  | android | `android/app/src/main/cpp/vibe_android_setup.h` | ka9q_ubersdr: `clients/electron/whisper/whisper_core.cpp` | GPL-3.0-or-later | 76 | 76 | 0 | 0 | 0 | 0 | 0 | 152 |
|  | server-web | `handheld-ui/src/json.h` | ka9q_ubersdr: `clients/electron/whisper/whisper_core.cpp` | GPL-3.0-or-later | 76 | 76 | 0 | 0 | 0 | 0 | 0 | 152 |
|  | server-web | `vibeserver/pocket.cpp` | ka9q_ubersdr: `clients/electron/whisper/whisper_core.cpp` | GPL-3.0-or-later | 76 | 76 | 0 | 0 | 0 | 0 | 0 | 152 |
|  | ios-lib | `android/app/src/main/cpp/vibe_navtex_map.h` | ubersdr_navtex: `src/navtex_ident_bayes.h` | GPL-3.0-or-later | 76 | 76 | 0 | 0 | 0 | 0 | 0 | 152 |
|  | server-web | `vibeserver/pocket.cpp` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 76 | 76 | 0 | 0 | 0 | 0 | 0 | 152 |
|  | server-web | `handheld-ui/src/json.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 76 | 76 | 0 | 0 | 0 | 0 | 0 | 152 |
|  | ios-swift | `ios/VibeSDRWatch/CpuMeter.swift` | ka9q_ubersdr: `clients/capacitor/ios/UberSdrPlugin/sources/AppLoad.swift` | GPL-3.0-or-later | 75 | 75 | 0 | 0 | 0 | 0 | 0 | 150 |
|  | ios-swift | `spike/WristSDR/WristSDR/Vitals.swift` | ka9q_ubersdr: `clients/capacitor/ios/UberSdrPlugin/sources/AppLoad.swift` | GPL-3.0-or-later | 75 | 75 | 0 | 0 | 0 | 0 | 0 | 150 |
| allow | app-js | `src/components/statusLogos.ts` | satdump: `plugins/inmarsat_support/aero/mbelib/mbelib_const.h` | GPL-3.0-or-later | 0 | 0 | 0 | 8 | 0 | 0 | 0 | 150 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_sat_orbit.h` | satdump: `src-core/libs/predict/defs.h` | GPL-3.0-or-later | 0 | 0 | 0 | 8 | 0 | 0 | 0 | 150 |
| perm. | ios-lib | `android/app/src/main/cpp/vibe_hwinfo.h` | abracadabra: `src/dabtables.cpp` | MIT | 0 | 0 | 0 | 8 | 0 | 0 | 0 | 150 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `static/dxcluster-client.js` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 5 | 0 | 0 | 150 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | ka9q_ubersdr: `audio_extensions/fsk/ita2.go` | GPL-3.0-or-later | 99 | 50 | 0 | 0 | 0 | 0 | 0 | 149 |
|  | ios-lib | `android/app/src/main/cpp/vibe_dab_bank.h` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 94 | 55 | 0 | 0 | 0 | 0 | 0 | 149 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `demod/mod/rs41mod.c` | GPL-3.0-or-later | 56 | 29 | 125 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `demod/multi/rs41base.c` | GPL-3.0-or-later | 56 | 29 | 125 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | radiosonde_auto_rx: `demod/mod/rs41mod.c` | GPL-3.0-or-later | 56 | 29 | 125 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/decoders/wefax_decoder.cpp` | kiwisdr: `extensions/FAX/FaxDecoder.cpp` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 58 | 33 | 113 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/decoders/time_decoder.cpp` | ubersdr-ntp: `src/clock/WwvDecoder.cpp` | GPL-3.0-or-later | 97 | 51 | 0 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/decoders/time_decoder.cpp` | ais-catcher: `Source/Utilities/Convert.cpp` | GPL-3.0-or-later | 74 | 74 | 0 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/vibe_ism_weather10.h` | rtl_433: `src/devices/bresser_6in1.c` | GPL-2.0-or-later | 77 | 61 | 15 | 0 | 0 | 0 | 0 | 146 |
|  | ios-lib | `android/app/src/main/cpp/decoders/sstv_decoder.cpp` | ka9q_ubersdr: `static/v2/src/playground/image/sstv.js` | GPL-3.0-or-later | 96 | 50 | 0 | 0 | 0 | 0 | 0 | 146 |
|  | ios-lib | `android/app/src/main/cpp/decoders/balloon_ssdv.h` | ssdv: `ssdv.c` | GPL-3.0-or-later | 44 | 44 | 115 | 0 | 0 | 0 | 0 | 146 |
|  | ios-lib | `android/app/src/main/cpp/decoders/balloon_ukhas.h` | ais-catcher: `Source/Aviation/Basestation.cpp` | GPL-3.0-or-later | 72 | 72 | 0 | 0 | 0 | 0 | 0 | 144 |
|  | server-web | `handheld-ui/src/map_data.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 92 | 50 | 0 | 0 | 0 | 0 | 0 | 142 |
|  | server-web | `vibeserver/test-sitora.cpp` | sdrpp-brown: `decoder_modules/tinycw_decoder/src/tinycw_calls.h` | GPL-3.0-or-later | 71 | 71 | 0 | 0 | 0 | 0 | 0 | 142 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | fldigi: `src/cw_rtty/view_rtty.cxx` | GPL-3.0-or-later | 70 | 70 | 0 | 0 | 0 | 0 | 0 | 140 |
|  | server-web | `vibeserver/main.cpp` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 104 | 36 | 0 | 0 | 0 | 0 | 0 | 140 |
|  | ios-lib | `android/app/src/main/cpp/vibe_lrpt_image.h` | ssdv: `ssdv.c` | GPL-3.0-or-later | 0 | 0 | 279 | 0 | 0 | 0 | 0 | 140 |
|  | ios-lib | `android/app/src/main/cpp/vibe_ism_weather2.h` | rtl_433: `src/devices/fineoffset.c` | GPL-2.0-or-later | 0 | 0 | 27 | 7 | 0 | 0 | 0 | 139 |
|  | ios-lib | `android/app/src/main/cpp/vibe_ism_security.h` | rtl_433: `src/devices/x10_sec.c` | GPL-2.0-or-later | 23 | 23 | 0 | 0 | 3 | 0 | 0 | 136 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | fldigi: `src/cw_rtty/rtty.cxx` | GPL-3.0-or-later | 68 | 68 | 0 | 0 | 0 | 0 | 0 | 136 |
|  | server-web | `handheld-ui/src/dec_box.h` | satdump: `src-core/angelscript/lib/as_compiler.cpp` | GPL-3.0-or-later | 68 | 68 | 0 | 0 | 0 | 0 | 0 | 136 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | fldigi: `src/rigcontrol/rigsupport.cxx` | GPL-3.0-or-later | 66 | 66 | 0 | 0 | 0 | 0 | 0 | 132 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | ubersdr-drm: `src/main-ubersdr.cpp` | GPL-2.0-or-later (Dream) | 66 | 66 | 0 | 0 | 0 | 0 | 0 | 132 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | satdump: `src-core/libs/muparserx/mpTypes.h` | GPL-3.0-or-later | 66 | 66 | 0 | 0 | 0 | 0 | 0 | 132 |
|  | ios-swift | `spike/WristSDR/WristSDR/UberClient.swift` | ka9q_ubersdr: `clients/capacitor/ios/UberSdrPlugin/sources/HostChannel.swift` | GPL-3.0-or-later | 86 | 45 | 0 | 0 | 0 | 0 | 0 | 131 |
|  | android | `android/app/src/main/java/com/vibesdr/app/VibeDSP.kt` | ka9q_ubersdr: `static/nr2.js` | GPL-3.0-or-later | 81 | 49 | 0 | 0 | 0 | 0 | 0 | 130 |
|  | android | `android/app/src/main/java/com/vibesdr/app/VibeDSP.kt` | ka9q_ubersdr: `static/v2/src/lib/nr2.js` | GPL-3.0-or-later | 81 | 49 | 0 | 0 | 0 | 0 | 0 | 130 |
|  | server-web | `vibeserver/test-utf8.cpp` | ubersdr_navtex: `src/mqtt_selftest.cpp` | GPL-3.0-or-later | 65 | 65 | 0 | 0 | 0 | 0 | 0 | 130 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | ubersdr_wsprd: `scripts/wsprd-sim.c` | GPL-3.0-or-later | 65 | 65 | 0 | 0 | 0 | 0 | 0 | 130 |
|  | ios-lib | `android/app/src/main/cpp/vibe_lora_crypto.h` | ais-catcher: `Source/IO/Protocol.cpp` | GPL-3.0-or-later | 65 | 65 | 0 | 0 | 0 | 0 | 0 | 130 |
|  | ios-lib | `android/app/src/main/cpp/vibe_dab_uep.h` | welle.io: `src/backend/dab-constants.cpp` | GPL-2.0-or-later | 0 | 0 | 257 | 0 | 0 | 0 | 0 | 129 |
|  | ios-lib | `android/app/src/main/cpp/vibe_dab_fic.h` | dablin: `src/fic_decoder.cpp` | GPL-3.0-or-later | 99 | 28 | 0 | 0 | 0 | 0 | 0 | 127 |
|  | ios-lib | `android/app/src/main/cpp/vibedsp/amsync.cpp` | fldigi: `src/include/dr_mp3.h` | GPL-3.0-or-later | 38 | 38 | 0 | 4 | 0 | 0 | 0 | 126 |
|  | ios-lib | `android/app/src/main/cpp/vibe_avi_msglog.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 63 | 63 | 0 | 0 | 0 | 0 | 0 | 126 |
|  | server-web | `vibeserver/handheld.cpp` | kiwi-offload: `kweb/src/main.cpp` | GPL-3.0-or-later | 48 | 48 | 0 | 0 | 1 | 0 | 0 | 126 |
|  | ios-lib | `android/app/src/main/cpp/decoders/tones_dtmf.h` | fldigi: `src/dtmf/dtmf.cxx` | GPL-3.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-selcal.cpp` | fldigi: `src/dtmf/dtmf.cxx` | GPL-3.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-selcal.cpp` | direwolf: `src/dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | ios-lib | `android/app/src/main/cpp/decoders/tones_dtmf.h` | direwolf: `src/dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `handheld-ui/src/vts_core.h` | direwolf: `src/grm_sym.h` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | ios-lib | `android/app/src/main/cpp/decoders/tones_dtmf.h` | multimon-ng: `demod_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-selcal.cpp` | multimon-ng: `demod_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | ios-lib | `android/app/src/main/cpp/decoders/tones_dtmf.h` | multimon-ng: `gen_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-selcal.cpp` | multimon-ng: `gen_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
| perm. | ios-lib | `android/app/src/main/cpp/decoders/sstv_decoder.cpp` | slowrx: `modespec.c` | ISC | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | ios-swift | `ios/VibeSDR/VibePowerModule.swift` | ka9q_ubersdr: `clients/capacitor/ios/UberSdrPlugin/sources/OnDeviceSpeechAnalyzer.swift` | GPL-3.0-or-later | 62 | 62 | 0 | 0 | 0 | 0 | 0 | 124 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | sdrpp-brown: `core/src/implot/implot.h` | GPL-3.0-or-later | 62 | 62 | 0 | 0 | 0 | 0 | 0 | 124 |
|  | android | `android/app/src/main/java/com/vibesdr/app/VibeDSP.kt` | ka9q_ubersdr: `static/v2/src/playground/noise/nr2.js` | GPL-3.0-or-later | 74 | 49 | 0 | 0 | 0 | 0 | 0 | 123 |
|  | ios-lib | `android/app/src/main/cpp/decoders/time_decoder.cpp` | ubersdr-clock: `src/WwvDecoder.cpp` | GPL-3.0-or-later | 71 | 51 | 0 | 0 | 0 | 0 | 0 | 122 |
|  | ios-lib | `android/app/src/main/cpp/decoders/cw_skimmer.cpp` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 73 | 48 | 0 | 0 | 0 | 0 | 0 | 121 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `clients/python/radio_gui.py` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `static/extensions/morse/main.js` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | sdrpp-brown: `decoder_modules/ft8_decoder/src/ft8_etc/hvrawfilter.cpp` | GPL-3.0-or-later | 60 | 60 | 0 | 0 | 0 | 0 | 0 | 120 |
|  | server-web | `scripts/test-server-decoders.mjs` | ka9q_ubersdr: `dxcluster_websocket.go` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
|  | server-web | `scripts/test-server-icom.mjs` | ka9q_ubersdr: `dxcluster_websocket.go` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
|  | server-web | `scripts/test-server-shared-decoders.mjs` | ka9q_ubersdr: `dxcluster_websocket.go` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
|  | server-web | `scripts/test-server-vfo-ab.mjs` | ka9q_ubersdr: `dxcluster_websocket.go` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `audio_extension_manager.go` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `clients/python/freedv_extension.py` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `clients/python/morse_extension.py` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `clients/python/soundmodem_extension.py` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `static/extensions/freedv/main.js` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `static/extensions/soundmodem/main.js` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `static/extensions/whisper/main.js` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `static/v2/src/extensions/protocol.js` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
|  | server-web | `web/client/src/decoders.ts` | ka9q_ubersdr: `dxcluster_websocket.go` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
|  | app-js | `src/constants/faceplate.ts` | ka9q_ubersdr: `clients/electron/monitor/multi_monitor.js` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
|  | ios-lib | `android/app/src/main/cpp/vibe_adsb_commb.h` | dump1090: `net_io.c` | GPL-2.0-or-later (mixed BSD) | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
|  | server-web | `vibeserver/main.cpp` | ubersdr_ndb: `src/main.cpp` | unstated (all rights reserved by default) | 82 | 36 | 0 | 0 | 0 | 0 | 0 | 118 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41_tx.h` | kiwi-offload: `tools/kgps_test.c` | GPL-3.0-or-later | 59 | 59 | 0 | 0 | 0 | 0 | 0 | 118 |
|  | ios-lib | `android/app/src/main/cpp/vibe_m17_fec.h` | libm17: `decode/symbols.c` | GPL-2.0-or-later | 59 | 59 | 0 | 0 | 0 | 0 | 0 | 118 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `demod/mod/old/rs41mod34.c` | GPL-3.0-or-later | 27 | 27 | 125 | 0 | 0 | 0 | 0 | 117 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `demod/old/rs41dm.c` | GPL-3.0-or-later | 27 | 27 | 125 | 0 | 0 | 0 | 0 | 117 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `rs41/rs41iq.c` | GPL-3.0-or-later | 27 | 27 | 125 | 0 | 0 | 0 | 0 | 117 |
|  | server-web | `vibeserver/test-iq-decoders.cpp` | ubersdr-drm: `src/main-ubersdr.cpp` | GPL-2.0-or-later (Dream) | 66 | 49 | 0 | 0 | 0 | 0 | 0 | 115 |
|  | ios-lib | `android/app/src/main/cpp/vibe_usrp_caps.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 84 | 30 | 0 | 0 | 0 | 0 | 0 | 114 |
|  | server-web | `web/mapkit/tracklayer.js` | ubersdr_ndb: `static/app.js` | unstated (all rights reserved by default) | 57 | 57 | 0 | 0 | 0 | 0 | 0 | 114 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_lora_crypto.h` | dsd-fme: `src/crypt-aes.c` | ISC-style + GPL-2.0-or-later (mixed, COPYRIGHT) | 57 | 57 | 0 | 0 | 0 | 0 | 0 | 114 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_lora_crypto.h` | wmbusmeters: `src/crypto/aes.cc` | GPL-3.0-or-later | 57 | 57 | 0 | 0 | 0 | 0 | 0 | 114 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | fldigi: `src/navtex/navtex.cxx` | GPL-3.0-or-later | 67 | 46 | 0 | 0 | 0 | 0 | 0 | 113 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | ubersdr_navtex: `src/navtex_rx.cpp` | GPL-3.0-or-later | 67 | 46 | 0 | 0 | 0 | 0 | 0 | 113 |
|  | server-web | `web/client/src/main.ts` | ka9q_ubersdr: `static/create_public.js` | GPL-3.0-or-later | 68 | 44 | 0 | 0 | 0 | 0 | 0 | 112 |
|  | server-web | `web/client/src/audio.ts` | ka9q_ubersdr: `static/v2/src/lib/recorder.js` | GPL-3.0-or-later | 79 | 33 | 0 | 0 | 0 | 0 | 0 | 112 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | ubersdr_dsc: `src/dsc.cpp` | GPL-3.0-or-later | 70 | 42 | 0 | 0 | 0 | 0 | 0 | 112 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | ubersdr_dsc: `src/dsc_message_json.cpp` | GPL-3.0-or-later | 70 | 42 | 0 | 0 | 0 | 0 | 0 | 112 |
|  | server-web | `vibeserver/dab-weak.cpp` | ubersdr_qsstv: `src/drmrx/demodulator.cpp` | GPL-3.0-or-later | 64 | 48 | 0 | 0 | 0 | 0 | 0 | 112 |
|  | ios-lib | `android/app/src/main/cpp/decoders/balloon_ssdv.h` | satdump: `src-core/libs/jpeg/jcparam.c` | GPL-3.0-or-later | 0 | 0 | 223 | 0 | 0 | 0 | 0 | 112 |
|  | ios-lib | `android/app/src/main/cpp/decoders/balloon_ssdv.h` | satdump: `src-core/libs/jpeg12/jcparam.c` | GPL-3.0-or-later | 0 | 0 | 223 | 0 | 0 | 0 | 0 | 112 |
|  | server-web | `vibeserver/dab-weak.cpp` | qsstv: `src/drmrx/demodulator.cpp` | GPL-3.0-or-later | 64 | 48 | 0 | 0 | 0 | 0 | 0 | 112 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | kiwisdr: `web/extensions/FSK/JNX.js` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 77 | 33 | 0 | 0 | 0 | 0 | 0 | 110 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | ka9q_ubersdr: `kiwi/extensions/FSK/JNX.js` | GPL-3.0-or-later | 77 | 33 | 0 | 0 | 0 | 0 | 0 | 110 |
|  | ios-lib | `android/app/src/main/cpp/vibe_bgdecode.h` | ubersdr_navtex: `src/navtex_ident_rules.h` | GPL-3.0-or-later | 55 | 55 | 0 | 0 | 0 | 0 | 0 | 110 |
|  | ios-lib | `android/app/src/main/cpp/vibe_callsign_entity.h` | ubersdr_navtex: `src/navtex_ident_rules.h` | GPL-3.0-or-later | 55 | 55 | 0 | 0 | 0 | 0 | 0 | 110 |
|  | ios-lib | `android/app/src/main/cpp/decoders/time_decoder.cpp` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 55 | 55 | 0 | 0 | 0 | 0 | 0 | 110 |
|  | ios-lib | `android/app/src/main/cpp/vibe_sonde_manch.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 55 | 55 | 0 | 0 | 0 | 0 | 0 | 110 |
|  | server-web | `vibeserver/bench-frontend.cpp` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 55 | 55 | 0 | 0 | 0 | 0 | 0 | 110 |
|  | ios-lib | `android/app/src/main/cpp/vibe_ais_service.h` | ais-catcher: `Source/Services/UiFormat.cpp` | GPL-3.0-or-later | 55 | 55 | 0 | 0 | 0 | 0 | 0 | 110 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | dump1090: `view1090.c` | GPL-2.0-or-later (mixed BSD) | 55 | 55 | 0 | 0 | 0 | 0 | 0 | 110 |
|  | ios-lib | `android/app/src/main/cpp/decoders/psk_skimmer.cpp` | ubersdr_qsstv: `src/drmrx/demodulator.cpp` | GPL-3.0-or-later | 67 | 42 | 0 | 0 | 0 | 0 | 0 | 109 |
|  | ios-lib | `android/app/src/main/cpp/decoders/psk_skimmer.cpp` | qsstv: `src/drmrx/demodulator.cpp` | GPL-3.0-or-later | 67 | 42 | 0 | 0 | 0 | 0 | 0 | 109 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/js8_ldpc.cpp` | js8call: `JS8.cpp` | GPL-3.0-or-later | 0 | 0 | 216 | 0 | 0 | 0 | 0 | 108 |
|  | app-js | `src/services/OwrxAdapter.ts` | ka9q_ubersdr: `clients/electron/monitor/multi_monitor.js` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | app-js | `src/services/adsbTypes.ts` | ka9q_ubersdr: `clients/electron/monitor/multi_monitor.js` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | ka9q_ubersdr: `static/v2/src/lib/dsp/biquad.js` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | ka9q_ubersdr: `static/v2/src/playground/blocks/viewers.js` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `scripts/lib/place-labels.mjs` | ubersdr_navtex: `src/navtex_ident.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `web/mapkit/vibemap.js` | ubersdr_navtex: `src/navtex_ident.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `scripts/lib/place-labels.mjs` | ubersdr_navtex: `src/navtex_ident_bayes.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `web/mapkit/vibemap.js` | ubersdr_navtex: `src/navtex_ident_bayes.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `scripts/lib/place-labels.mjs` | ubersdr_navtex: `src/navtex_ident_rules.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `web/mapkit/vibemap.js` | ubersdr_navtex: `src/navtex_ident_rules.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | app-js | `src/services/OwrxAdapter.ts` | ubersdr_qsstv: `ubersdr_qsstv/static/app.js` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | app-js | `src/services/adsbTypes.ts` | ubersdr_qsstv: `ubersdr_qsstv/static/app.js` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/js8_ldpc.cpp` | ubersdr-js8call: `JS8.cpp` | GPL-3.0-or-later | 0 | 0 | 216 | 0 | 0 | 0 | 0 | 108 |
|  | app-js | `src/services/OwrxAdapter.ts` | ubersdr_loran: `static/map.js` | unstated (all rights reserved by default) | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | app-js | `src/services/adsbTypes.ts` | ubersdr_loran: `static/map.js` | unstated (all rights reserved by default) | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `vibeserver/dab-weak.cpp` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 66 | 42 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/vibedsp/amsync.cpp` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `vibeserver/vibeserver_config.cpp` | kiwi-offload: `kweb/src/main.cpp` | GPL-3.0-or-later | 78 | 30 | 0 | 0 | 0 | 0 | 0 | 108 |
| perm. | ios-lib | `android/app/src/main/cpp/decoders/sstv_decoder.cpp` | slowrx: `video.c` | ISC | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | dump1090: `dump1090.c` | GPL-2.0-or-later (mixed BSD) | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | dump1090: `sdr_limesdr.c` | GPL-2.0-or-later (mixed BSD) | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | satdump: `src-core/dsp/ddc/calc_filt.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/jtty_decoder.cpp` | satdump: `src-core/dsp/ddc/calc_filt.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | satdump: `src-core/dsp/ddc/ddc.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/jtty_decoder.cpp` | satdump: `src-core/dsp/ddc/ddc.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | wdsp: `wdsp 2.11/Source/analyzer.c` | GPL-2.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/jtty_decoder.cpp` | wdsp: `wdsp 2.11/Source/analyzer.c` | GPL-2.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/drm/drm_receiver.cpp` | wdsp: `wdsp 2.11/Source/extrapolate.c` | GPL-2.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/vibe_ism_weather10.h` | rtl_433: `src/devices/oregon_scientific.c` | GPL-2.0-or-later | 53 | 53 | 0 | 0 | 0 | 0 | 0 | 106 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | kiwisdr: `web/extensions/FSK/BiQuadraticFilter.js` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 53 | 53 | 0 | 0 | 0 | 0 | 0 | 106 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | ka9q_ubersdr: `audio_extensions/fsk/biquad.go` | GPL-3.0-or-later | 53 | 53 | 0 | 0 | 0 | 0 | 0 | 106 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | ka9q_ubersdr: `audio_extensions/navtex/biquad.go` | GPL-3.0-or-later | 53 | 53 | 0 | 0 | 0 | 0 | 0 | 106 |
|  | ios-lib | `android/app/src/main/cpp/decoders/fsk_decoder.cpp` | ka9q_ubersdr: `kiwi/extensions/FSK/BiQuadraticFilter.js` | GPL-3.0-or-later | 53 | 53 | 0 | 0 | 0 | 0 | 0 | 106 |
|  | ios-lib | `android/app/src/main/cpp/vibe_ndb_suspect.h` | ubersdr_ndb: `static/timeline.js` | unstated (all rights reserved by default) | 53 | 53 | 0 | 0 | 0 | 0 | 0 | 106 |
|  | ios-lib | `android/app/src/main/cpp/vibe_dab_fft.h` | sdrpp-brown: `decoder_modules/tinycw_decoder/src/tinycw_fft.h` | GPL-3.0-or-later | 67 | 39 | 0 | 0 | 0 | 0 | 0 | 106 |
| perm. | app-js | `src/services/directories.ts` | abracadabra: `src/charts/linechartitem.cpp` | MIT | 53 | 53 | 0 | 0 | 0 | 0 | 0 | 106 |
|  | ios-lib | `android/app/src/main/cpp/decoders/sstv_decoder.cpp` | ka9q_ubersdr: `audio_extensions/sstv/sync.go` | GPL-3.0-or-later | 52 | 52 | 0 | 0 | 0 | 0 | 0 | 104 |
|  | server-web | `web/client/src/main.ts` | ka9q_ubersdr: `static/spectrum-display.js` | GPL-3.0-or-later | 73 | 31 | 0 | 0 | 0 | 0 | 0 | 104 |
|  | server-web | `web/client/src/controlColours.ts` | ka9q_ubersdr: `static/v2/src/lib/uiColors.js` | GPL-3.0-or-later | 27 | 27 | 0 | 4 | 0 | 0 | 0 | 104 |
|  | ios-lib | `android/app/src/main/cpp/vibe_adsb.h` | ubersdr_navtex: `src/navtex_ident_bayes.h` | GPL-3.0-or-later | 67 | 37 | 0 | 0 | 0 | 0 | 0 | 104 |
|  | ios-swift | `ios/VibeSDR/VibeDSP.swift` | ka9q_ubersdr: `clients/python/noise_blanker.py` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/decoders/sstv_decoder.cpp` | ka9q_ubersdr: `kiwi/pkgs/js/Ooura_FFT32.js` | GPL-3.0-or-later | 68 | 34 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_sbs.h` | ubersdr-ntp: `src/CivilTime.h` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_sbs.h` | ubersdr-clock: `src/CivilTime.h` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_sbs.h` | ubersdr-clock: `src/main.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_admin.h` | ubersdr_dsc: `src/dsc_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | ubersdr-dsp: `SpectralNR.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/decoders/jtty_decoder.cpp` | ubersdr-dsp: `SpectralNR.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | kiwi-offload: `bridge/kgps_core.h` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_station_store.h` | sdrpp-brown: `decoder_modules/ft8_decoder/src/ft8_etc/pack_msg.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_station_store.h` | sdrpp-brown: `decoder_modules/ft8_decoder/src/ft8_etc/pack_unpack_msg77.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | server-web | `vibeserver/test-iq-decoders.cpp` | ubersdr_wsprd: `scripts/wsprd-sim.c` | GPL-3.0-or-later | 52 | 49 | 0 | 0 | 0 | 0 | 0 | 101 |
|  | ios-lib | `android/app/src/main/cpp/benchsynth/cw_synth.h` | ubersdr_wsprd: `src/fst4w_ldpc.cpp` | GPL-3.0-or-later | 63 | 38 | 0 | 0 | 0 | 0 | 0 | 101 |
|  | ios-lib | `android/app/src/main/cpp/benchsynth/cw_synth.h` | ubersdr_wsprd: `src/ft8_ldpc.cpp` | GPL-3.0-or-later | 63 | 38 | 0 | 0 | 0 | 0 | 0 | 101 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | fldigi: `src/include/debug.h` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_vdl2_fec.h` | dumpvdl2: `src/decode.c` | GPL-3.0-or-later | 0 | 0 | 0 | 6 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_bg_everything.h` | kiwisdr: `rx/rx_util.cpp` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 0 | 0 | 0 | 6 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_bg_everything.h` | kiwisdr: `support/stats.cpp` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 0 | 0 | 0 | 6 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_uberhfdl.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 61 | 39 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | server-web | `vibeserver/test-iq-decoders.cpp` | ubersdr_qsstv: `src/main.cpp` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | app-js | `src/services/OwrxAdapter.ts` | ubersdr_doppler: `static/app.js` | unstated (all rights reserved by default) | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | app-js | `src/services/adsbTypes.ts` | ubersdr_doppler: `static/app.js` | unstated (all rights reserved by default) | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_navtex_warn.h` | kiwi-offload: `kweb/src/main.cpp` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | app-js | `src/linking/DeepLinkHandler.ts` | ais-catcher: `frontend/control/js/wizard.js` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | dump1090: `faup1090.c` | GPL-2.0-or-later (mixed BSD) | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | satdump: `src-core/libs/muparser/muParserTokenReader.h` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/decoders/audio_nr.cpp` | kiwisdr: `rx/Teensy/NR_spectral.cpp` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 64 | 35 | 0 | 0 | 0 | 0 | 0 | 99 |

## Upstreams

| name | licence | commit |
|---|---|---|
| [rtl_433](https://github.com/merbanan/rtl_433) | GPL-2.0-or-later | `6ef358787432` |
| [fldigi](https://github.com/w1hkj/fldigi) | GPL-3.0-or-later | `61b97f4133c4` |
| [dumphfdl](https://github.com/szpajder/dumphfdl) | GPL-3.0-or-later | `bb7234bdf12f` |
| [dumpvdl2](https://github.com/szpajder/dumpvdl2) | GPL-3.0-or-later | `686e87f2294e` |
| [acarsdec](https://github.com/TLeconte/acarsdec) | GPL-2.0-or-later | `339f63eb91a8` |
| [libacars](https://github.com/szpajder/libacars) | MIT (permissive: report only) | `88402846bd05` |
| [wsjtx](https://git.code.sf.net/p/wsjt/wsjtx) | GPL-3.0-or-later | `b4f9a431bcf6` |
| [js8call](https://github.com/js8call/js8call) | GPL-3.0-or-later | `a7ff1be0b389` |
| [direwolf](https://github.com/wb2osz/direwolf) | GPL-2.0-or-later | `eda1383f5fa9` |
| [multimon-ng](https://github.com/EliasOenal/multimon-ng) | GPL-2.0-or-later | `10c0aeb68bc7` |
| [rs1729-RS](https://github.com/rs1729/RS) | GPL-3.0-or-later | `ce448555d34d` |
| [radiosonde_auto_rx](https://github.com/projecthorus/radiosonde_auto_rx) | GPL-3.0-or-later | `99a617a5e1ab` |
| [kiwisdr](https://github.com/jks-prv/Beagle_SDR_GPS) | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | `efb38e2b2513` |
| [openwebrx](https://github.com/jketterl/openwebrx) | AGPL-3.0-only | `640c5b0b3e19` |
| [csdr](https://github.com/jketterl/csdr) | GPL-3.0-or-later | `1f15b8c5177c` |
| [openwebrxplus](https://github.com/luarvique/openwebrx) | AGPL-3.0-only | `5406a4b74de7` |
| [ka9q_ubersdr](https://github.com/madpsy/ka9q_ubersdr) | GPL-3.0-or-later | `8134b1fa5d98` |
| [ka9q-radio](https://github.com/ka9q/ka9q-radio) | GPL-3.0-or-later | `095ab864c4c7` |
| [ubersdr_navtex](https://github.com/madpsy/ubersdr_navtex) | GPL-3.0-or-later | `04618750d507` |
| [ubersdr-ntp](https://github.com/madpsy/ubersdr-ntp) | GPL-3.0-or-later | `81cfea974b04` |
| [ubersdr-clock](https://github.com/madpsy/ubersdr-clock) | GPL-3.0-or-later | `f3e1dc795334` |
| [ubersdr_dsc](https://github.com/madpsy/ubersdr_dsc) | GPL-3.0-or-later | `ba8524fdffb0` |
| [ubersdr_hfdl](https://github.com/madpsy/ubersdr_hfdl) | GPL-3.0-or-later | `b506b2e54013` |
| [ubersdr_wefax](https://github.com/madpsy/ubersdr_wefax) | unstated (treat as GPL-3.0, from ka9q_ubersdr) | `fb1f66cbac97` |
| [ubersdr_qsstv](https://github.com/madpsy/ubersdr_qsstv) | GPL-3.0-or-later | `303df1d34abd` |
| [ubersdr_ndb](https://github.com/madpsy/ubersdr_ndb) | unstated (all rights reserved by default) | `77631ccec194` |
| [ubersdr_packet](https://github.com/madpsy/ubersdr_packet) | unstated (all rights reserved by default) | `881bd3c6e165` |
| [ubersdr-dsp](https://github.com/madpsy/ubersdr-dsp) | GPL-3.0-or-later | `40271631b9c1` |
| [ubersdr-drm](https://github.com/madpsy/ubersdr-drm) | GPL-2.0-or-later (Dream) | `93cd71112c0e` |
| [ubersdr_wsprd](https://github.com/madpsy/ubersdr_wsprd) | GPL-3.0-or-later | `c675951bf85f` |
| [ubersdr-js8call](https://github.com/madpsy/ubersdr-js8call) | GPL-3.0-or-later | `9df33fe64b1d` |
| [ubersdr_dial](https://github.com/madpsy/ubersdr_dial) | GPL-3.0-or-later | `10fdf8b3a625` |
| [ubersdr_lightning](https://github.com/madpsy/ubersdr_lightning) | unstated (all rights reserved by default) | `3b87b558f1df` |
| [ubersdr_loran](https://github.com/madpsy/ubersdr_loran) | unstated (all rights reserved by default) | `cd0f23988491` |
| [ubersdr_doppler](https://github.com/madpsy/ubersdr_doppler) | unstated (all rights reserved by default) | `50b4c41847cc` |
| [ubersdr_airsplice](https://github.com/madpsy/ubersdr_airsplice) | unstated (all rights reserved by default) | `f4eb663560e6` |
| [aisdecode](https://github.com/madpsy/aisdecode) | GPL-3.0-or-later | `2313d6875709` |
| [kiwi-offload](https://github.com/madpsy/kiwi-offload) | GPL-3.0-or-later | `c6aab432ebe4` |
| [sdrpp](https://github.com/AlexandreRouma/SDRPlusPlus) | GPL-3.0-or-later | `bad387c032d7` |
| [sdrpp-brown](https://github.com/sannysanoff/SDRPlusPlusBrown) | GPL-3.0-or-later | `c4535db9403c` |
| [gqrx](https://github.com/gqrx-sdr/gqrx) | GPL-3.0-or-later | `5f5c9afc6f4d` |
| [slowrx](https://github.com/windytan/slowrx) | ISC (permissive: report only) | `ca6d7012ae78` |
| [dsd](https://github.com/szechyjs/dsd) | ISC-style (COPYRIGHT; parts GPL-2.0-or-later: dstar_header, fcs) (permissive: report only) | `59423fa46be8` |
| [dsd-fme](https://github.com/lwvmobile/dsd-fme) | ISC-style + GPL-2.0-or-later (mixed, COPYRIGHT) | `85266d754f8c` |
| [ais-catcher](https://github.com/jvde-github/AIS-catcher) | GPL-3.0-or-later | `0855b173bd8d` |
| [rtl-ais](https://github.com/dgiardini/rtl-ais) | GPL-2.0-or-later | `d84764bd20d9` |
| [gnuais](https://github.com/rubund/gnuais) | GPL-2.0-or-later | `746aad6e3fa4` |
| [readsb](https://github.com/wiedehopf/readsb) | GPL-3.0-or-later (dump1090 parts GPL-2.0-or-later) | `5a43f40744eb` |
| [dump1090](https://github.com/flightaware/dump1090) | GPL-2.0-or-later (mixed BSD) | `465e06330372` |
| [satdump](https://github.com/SatDump/SatDump) | GPL-3.0-or-later | `9fee0793c7d4` |
| [aptdec](https://github.com/Xerbo/aptdec) | GPL-2.0-or-later | `7db20300e54d` |
| [teensy-convolutionsdr](https://github.com/DD4WH/Teensy-ConvolutionSDR) | GPL-3.0-or-later | `59f66a93d5ea` |
| [wdsp](https://github.com/TAPR/OpenHPSDR-wdsp) | GPL-2.0-or-later | `e69de50d1d70` |
| [qsstv](https://github.com/ON4QZ/QSSTV) | GPL-3.0-or-later | `31c323ccb848` |
| [welle.io](https://github.com/AlbrechtL/welle.io) | GPL-2.0-or-later | `512558d1f8ac` |
| [dablin](https://github.com/Opendigitalradio/dablin) | GPL-3.0-or-later | `96ae480f7ff6` |
| [abracadabra](https://github.com/KejPi/AbracaDABra) | MIT (permissive: report only) | `d2dd7be325c2` |
| [redsea](https://github.com/windytan/redsea) | MIT (permissive: report only) | `b16943e17f6b` |
| [gr-lora](https://github.com/rpp0/gr-lora) | GPL-3.0-or-later | `90343d45a3c7` |
| [gr-lora_sdr](https://github.com/tapparelj/gr-lora_sdr) | GPL-3.0-or-later | `862746dd1cf6` |
| [meteordemod](https://github.com/Digitelektro/MeteorDemod) | MIT (permissive: report only) | `d1425ea9c171` |
| [wmbusmeters](https://github.com/wmbusmeters/wmbusmeters) | GPL-3.0-or-later | `1198e376f058` |
| [horusdemodlib](https://github.com/projecthorus/horusdemodlib) | LGPL-2.1-or-later | `8cc43de5567c` |
| [ssdv](https://codeberg.org/fsphil/ssdv) | GPL-3.0-or-later | `d1ceda81b69f` |
| [libm17](https://github.com/M17-Project/libm17) | GPL-2.0-or-later | `49c3010ab180` |
| [meshtastic-firmware](https://github.com/meshtastic/firmware) | GPL-3.0-only | `1f7796173bd6` |
