# Provenance scan (generated)

Generated 2026-12-05T04:45:33.458Z by `scripts/check-provenance.mjs` at a672ac1c67 — 3255 of our files against 66 upstreams in 3s.
Read docs/v12/PROVENANCE.md for what the numbers mean. **A score is a lead, not a verdict** — read both sides before calling a pair a copy.

Thresholds: longestRegion ≥ 80 · codeTokens ≥ 250 · codeTokensMinLongest ≥ 40 · tableTokens ≥ 300 · constShared ≥ 8 · strings ≥ 6 · keys ≥ 0 · palettes ≥ 1 (any one flags).

## Flagged: 8

| | surface | ours | upstream | licence | code tok | longest | table tok | consts | strings | keys | palette | score |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| **✗** | ios-lib | `android/app/src/main/cpp/vibedsp/hiss_ease.h` | ka9q_ubersdr: `static/v2/src/lib/dsp/biquad.js` | GPL-3.0-or-later | 95 | 95 | 0 | 0 | 0 | 0 | 0 | 190 |
| **✗** | ios-swift | `spike/WristSDR/WristSDR/ImaAdpcm.swift` | ka9q_ubersdr: `kiwi_adpcm.go` | GPL-3.0-or-later | 44 | 44 | 342 | 0 | 0 | 0 | 0 | 259 |
| **✗** | ios-swift | `spike/WristSDR/WristSDR/ImaAdpcm.swift` | kiwisdr: `rx/csdr/ima_adpcm.cpp` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 0 | 0 | 328 | 0 | 0 | 0 | 0 | 164 |
| **✗** | ios-swift | `spike/WristSDR/WristSDR/ImaAdpcm.swift` | kiwisdr: `web/openwebrx/ima_adpcm.js` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 0 | 0 | 328 | 0 | 0 | 0 | 0 | 164 |
| **✗** | ios-swift | `spike/WristSDR/WristSDR/ImaAdpcm.swift` | openwebrx: `htdocs/lib/AudioEngine.js` | AGPL-3.0-only | 0 | 0 | 328 | 0 | 0 | 0 | 0 | 164 |
| **✗** | ios-swift | `spike/WristSDR/WristSDR/ImaAdpcm.swift` | csdr: `include/adpcm.hpp` | GPL-3.0-or-later | 0 | 0 | 328 | 0 | 0 | 0 | 0 | 164 |
| **✗** | ios-swift | `spike/WristSDR/WristSDR/ImaAdpcm.swift` | openwebrxplus: `htdocs/lib/AudioEngine.js` | AGPL-3.0-only | 0 | 0 | 328 | 0 | 0 | 0 | 0 | 164 |
| **✗** | ios-swift | `spike/WristSDR/WristSDR/ImaAdpcm.swift` | ka9q_ubersdr: `kiwi/ima_adpcm.js` | GPL-3.0-or-later | 0 | 0 | 328 | 0 | 0 | 0 | 0 | 164 |

## Detail of flagged pairs

### `android/app/src/main/cpp/vibedsp/hiss_ease.h` ↔ ka9q_ubersdr `static/v2/src/lib/dsp/biquad.js`

ios-lib · GPL-3.0-or-later · flagged by: region · coverage 3.5 % of our file

- code: ours L118–125 ↔ upstream L56–72 (95 tokens, 20 fp, coherence 1)

### `spike/WristSDR/WristSDR/ImaAdpcm.swift` ↔ ka9q_ubersdr `kiwi_adpcm.go`

ios-swift · GPL-3.0-or-later · flagged by: table · coverage 4.2 % of our file

- code: ours L48–53 ↔ upstream L77–91 (44 tokens, 8 fp, coherence 1)
- table: ours L91–96 ↔ upstream L12–25 (171 tokens)
- table: ours L14–20 ↔ upstream L12–18 (139 tokens)
- table: ours L11–11 ↔ upstream L22–25 (32 tokens)

### `spike/WristSDR/WristSDR/ImaAdpcm.swift` ↔ kiwisdr `rx/csdr/ima_adpcm.cpp`

ios-swift · GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) · flagged by: table · coverage 0.0 % of our file

- table: ours L14–19 ↔ upstream L99–104 (132 tokens)
- table: ours L91–94 ↔ upstream L99–104 (132 tokens)
- table: ours L11–11 ↔ upstream L91–94 (32 tokens)
- table: ours L96–96 ↔ upstream L91–94 (32 tokens)

### `spike/WristSDR/WristSDR/ImaAdpcm.swift` ↔ kiwisdr `web/openwebrx/ima_adpcm.js`

ios-swift · GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) · flagged by: table · coverage 0.0 % of our file

- table: ours L14–19 ↔ upstream L96–101 (132 tokens)
- table: ours L91–94 ↔ upstream L96–101 (132 tokens)
- table: ours L11–11 ↔ upstream L88–91 (32 tokens)
- table: ours L96–96 ↔ upstream L88–91 (32 tokens)

### `spike/WristSDR/WristSDR/ImaAdpcm.swift` ↔ openwebrx `htdocs/lib/AudioEngine.js`

ios-swift · AGPL-3.0-only · flagged by: table · coverage 0.0 % of our file

- table: ours L14–19 ↔ upstream L343–350 (132 tokens)
- table: ours L91–94 ↔ upstream L343–350 (132 tokens)
- table: ours L11–11 ↔ upstream L339–339 (32 tokens)
- table: ours L96–96 ↔ upstream L339–339 (32 tokens)

### `spike/WristSDR/WristSDR/ImaAdpcm.swift` ↔ csdr `include/adpcm.hpp`

ios-swift · GPL-3.0-or-later · flagged by: table · coverage 0.0 % of our file

- table: ours L14–19 ↔ upstream L107–112 (132 tokens)
- table: ours L91–94 ↔ upstream L107–112 (132 tokens)
- table: ours L11–11 ↔ upstream L116–119 (32 tokens)
- table: ours L96–96 ↔ upstream L116–119 (32 tokens)

### `spike/WristSDR/WristSDR/ImaAdpcm.swift` ↔ openwebrxplus `htdocs/lib/AudioEngine.js`

ios-swift · AGPL-3.0-only · flagged by: table · coverage 0.0 % of our file

- table: ours L14–19 ↔ upstream L461–468 (132 tokens)
- table: ours L91–94 ↔ upstream L461–468 (132 tokens)
- table: ours L11–11 ↔ upstream L457–457 (32 tokens)
- table: ours L96–96 ↔ upstream L457–457 (32 tokens)

### `spike/WristSDR/WristSDR/ImaAdpcm.swift` ↔ ka9q_ubersdr `kiwi/ima_adpcm.js`

ios-swift · GPL-3.0-or-later · flagged by: table · coverage 0.0 % of our file

- table: ours L14–19 ↔ upstream L96–101 (132 tokens)
- table: ours L91–94 ↔ upstream L96–101 (132 tokens)
- table: ours L11–11 ↔ upstream L88–91 (32 tokens)
- table: ours L96–96 ↔ upstream L88–91 (32 tokens)

## Below threshold, allowlisted or permissive (top 250 of 2333 by score)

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
| allow | ios-lib | `android/app/src/main/cpp/vibe_dab_mp2_tables.h` | satdump: `plugins/xrit_support/DecompWT/Bitlevel.h` | GPL-3.0-or-later | 0 | 0 | 369 | 0 | 0 | 0 | 0 | 185 |
|  | server-web | `handheld-ui/src/vts_core.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 108 | 76 | 0 | 0 | 0 | 0 | 0 | 184 |
|  | server-web | `handheld-ui/src/vts_core.h` | ka9q_ubersdr: `clients/electron/whisper/whisper_core.cpp` | GPL-3.0-or-later | 100 | 76 | 0 | 0 | 0 | 0 | 0 | 176 |
|  | server-web | `vibeserver/vibeserver_config.cpp` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 123 | 48 | 0 | 0 | 0 | 0 | 0 | 171 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_lrpt_image.h` | satdump: `src-core/libs/jpeg/jcparam.c` | GPL-3.0-or-later | 0 | 0 | 342 | 0 | 0 | 0 | 0 | 171 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_lrpt_image.h` | satdump: `src-core/libs/jpeg12/jcparam.c` | GPL-3.0-or-later | 0 | 0 | 342 | 0 | 0 | 0 | 0 | 171 |
|  | ios-lib | `android/app/src/main/cpp/decoders/psk_skimmer.cpp` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 104 | 66 | 0 | 0 | 0 | 0 | 0 | 170 |
|  | ios-lib | `android/app/src/main/cpp/vibedsp/simd_internal.h` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 137 | 33 | 0 | 0 | 0 | 0 | 0 | 170 |
|  | app-js | `src/services/imaAdpcm.ts` | openwebrx: `htdocs/lib/AudioEngine.js` | AGPL-3.0-only | 55 | 28 | 164 | 0 | 0 | 0 | 0 | 165 |
|  | app-js | `src/services/imaAdpcm.ts` | openwebrxplus: `htdocs/lib/AudioEngine.js` | AGPL-3.0-only | 55 | 28 | 164 | 0 | 0 | 0 | 0 | 165 |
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
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | ubersdr_dsc: `src/dsc.cpp` | GPL-3.0-or-later | 109 | 42 | 0 | 0 | 0 | 0 | 0 | 151 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | ubersdr_dsc: `src/dsc_message_json.cpp` | GPL-3.0-or-later | 109 | 42 | 0 | 0 | 0 | 0 | 0 | 151 |
|  | ios-swift | `ios/VibeSDRWatch/CpuMeter.swift` | ka9q_ubersdr: `clients/capacitor/ios/UberSdrPlugin/sources/AppLoad.swift` | GPL-3.0-or-later | 75 | 75 | 0 | 0 | 0 | 0 | 0 | 150 |
|  | ios-swift | `spike/WristSDR/WristSDR/Vitals.swift` | ka9q_ubersdr: `clients/capacitor/ios/UberSdrPlugin/sources/AppLoad.swift` | GPL-3.0-or-later | 75 | 75 | 0 | 0 | 0 | 0 | 0 | 150 |
| allow | app-js | `src/components/statusLogos.ts` | satdump: `plugins/inmarsat_support/aero/mbelib/mbelib_const.h` | GPL-3.0-or-later | 0 | 0 | 0 | 8 | 0 | 0 | 0 | 150 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_sat_orbit.h` | satdump: `src-core/libs/predict/defs.h` | GPL-3.0-or-later | 0 | 0 | 0 | 8 | 0 | 0 | 0 | 150 |
| perm. | ios-lib | `android/app/src/main/cpp/vibe_hwinfo.h` | abracadabra: `src/dabtables.cpp` | MIT | 0 | 0 | 0 | 8 | 0 | 0 | 0 | 150 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `static/dxcluster-client.js` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 5 | 0 | 0 | 150 |
|  | ios-lib | `android/app/src/main/cpp/vibe_dab_bank.h` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 94 | 55 | 0 | 0 | 0 | 0 | 0 | 149 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `demod/mod/rs41mod.c` | GPL-3.0-or-later | 56 | 29 | 125 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `demod/multi/rs41base.c` | GPL-3.0-or-later | 56 | 29 | 125 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | radiosonde_auto_rx: `demod/mod/rs41mod.c` | GPL-3.0-or-later | 56 | 29 | 125 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/decoders/time_decoder.cpp` | ubersdr-ntp: `src/clock/WwvDecoder.cpp` | GPL-3.0-or-later | 97 | 51 | 0 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/decoders/time_decoder.cpp` | ais-catcher: `Source/Utilities/Convert.cpp` | GPL-3.0-or-later | 74 | 74 | 0 | 0 | 0 | 0 | 0 | 148 |
|  | ios-lib | `android/app/src/main/cpp/decoders/balloon_ssdv.h` | ssdv: `ssdv.c` | GPL-3.0-or-later | 44 | 44 | 115 | 0 | 0 | 0 | 0 | 146 |
|  | server-web | `web/client/src/main.ts` | ka9q_ubersdr: `static/app.js` | GPL-3.0-or-later | 111 | 33 | 0 | 0 | 0 | 0 | 0 | 144 |
|  | ios-swift | `spike/WristSDR/WristSDR/ImaAdpcm.swift` | kiwi-offload: `kweb/src/codec.hpp` | GPL-3.0-or-later | 0 | 0 | 288 | 0 | 0 | 0 | 0 | 144 |
|  | ios-lib | `android/app/src/main/cpp/decoders/balloon_ukhas.h` | ais-catcher: `Source/Aviation/Basestation.cpp` | GPL-3.0-or-later | 72 | 72 | 0 | 0 | 0 | 0 | 0 | 144 |
|  | server-web | `handheld-ui/src/map_data.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 92 | 50 | 0 | 0 | 0 | 0 | 0 | 142 |
|  | server-web | `vibeserver/test-sitora.cpp` | sdrpp-brown: `decoder_modules/tinycw_decoder/src/tinycw_calls.h` | GPL-3.0-or-later | 71 | 71 | 0 | 0 | 0 | 0 | 0 | 142 |
|  | ios-lib | `android/app/src/main/cpp/vibe_lrpt_image.h` | ssdv: `ssdv.c` | GPL-3.0-or-later | 0 | 0 | 279 | 0 | 0 | 0 | 0 | 140 |
|  | ios-lib | `android/app/src/main/cpp/vibe_ism_weather2.h` | rtl_433: `src/devices/fineoffset.c` | GPL-2.0-or-later | 0 | 0 | 27 | 7 | 0 | 0 | 0 | 139 |
|  | server-web | `handheld-ui/src/dec_box.h` | satdump: `src-core/angelscript/lib/as_compiler.cpp` | GPL-3.0-or-later | 68 | 68 | 0 | 0 | 0 | 0 | 0 | 136 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | fldigi: `src/rigcontrol/rigsupport.cxx` | GPL-3.0-or-later | 66 | 66 | 0 | 0 | 0 | 0 | 0 | 132 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | satdump: `src-core/libs/muparserx/mpTypes.h` | GPL-3.0-or-later | 66 | 66 | 0 | 0 | 0 | 0 | 0 | 132 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `demod/mod/old/rs41mod18.c` | GPL-3.0-or-later | 34 | 34 | 125 | 0 | 0 | 0 | 0 | 131 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `demod/rs41dm_dft.c` | GPL-3.0-or-later | 34 | 34 | 125 | 0 | 0 | 0 | 0 | 131 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | rs1729-RS: `rs41/rs41ptu.c` | GPL-3.0-or-later | 34 | 34 | 125 | 0 | 0 | 0 | 0 | 131 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | radiosonde_auto_rx: `demod/mod/rs41_sgm.c` | GPL-3.0-or-later | 34 | 34 | 125 | 0 | 0 | 0 | 0 | 131 |
|  | ios-swift | `spike/WristSDR/WristSDR/UberClient.swift` | ka9q_ubersdr: `clients/capacitor/ios/UberSdrPlugin/sources/HostChannel.swift` | GPL-3.0-or-later | 86 | 45 | 0 | 0 | 0 | 0 | 0 | 131 |
|  | server-web | `vibeserver/test-utf8.cpp` | ubersdr_navtex: `src/mqtt_selftest.cpp` | GPL-3.0-or-later | 65 | 65 | 0 | 0 | 0 | 0 | 0 | 130 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | ubersdr_wsprd: `scripts/wsprd-sim.c` | GPL-3.0-or-later | 65 | 65 | 0 | 0 | 0 | 0 | 0 | 130 |
|  | ios-lib | `android/app/src/main/cpp/vibe_lora_crypto.h` | ais-catcher: `Source/IO/Protocol.cpp` | GPL-3.0-or-later | 65 | 65 | 0 | 0 | 0 | 0 | 0 | 130 |
|  | ios-lib | `android/app/src/main/cpp/vibe_dab_uep.h` | welle.io: `src/backend/dab-constants.cpp` | GPL-2.0-or-later | 0 | 0 | 257 | 0 | 0 | 0 | 0 | 129 |
|  | ios-lib | `android/app/src/main/cpp/vibe_dab_fic.h` | dablin: `src/fic_decoder.cpp` | GPL-3.0-or-later | 99 | 28 | 0 | 0 | 0 | 0 | 0 | 127 |
|  | ios-lib | `android/app/src/main/cpp/vibedsp/amsync.cpp` | fldigi: `src/include/dr_mp3.h` | GPL-3.0-or-later | 38 | 38 | 0 | 4 | 0 | 0 | 0 | 126 |
|  | server-web | `vibeserver/handheld.cpp` | kiwi-offload: `kweb/src/main.cpp` | GPL-3.0-or-later | 48 | 48 | 0 | 0 | 1 | 0 | 0 | 126 |
|  | ios-lib | `android/app/src/main/cpp/decoders/tones_dtmf.h` | fldigi: `src/dtmf/dtmf.cxx` | GPL-3.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-selcal.cpp` | fldigi: `src/dtmf/dtmf.cxx` | GPL-3.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-hiss-ease.cpp` | fldigi: `src/dtmf/dtmf.cxx` | GPL-3.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/tool-hiss-nfm.cpp` | fldigi: `src/dtmf/dtmf.cxx` | GPL-3.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-selcal.cpp` | direwolf: `src/dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | ios-lib | `android/app/src/main/cpp/decoders/tones_dtmf.h` | direwolf: `src/dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-hiss-ease.cpp` | direwolf: `src/dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/tool-hiss-nfm.cpp` | direwolf: `src/dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `handheld-ui/src/vts_core.h` | direwolf: `src/grm_sym.h` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | ios-lib | `android/app/src/main/cpp/decoders/tones_dtmf.h` | multimon-ng: `demod_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-hiss-ease.cpp` | multimon-ng: `demod_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-selcal.cpp` | multimon-ng: `demod_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/tool-hiss-nfm.cpp` | multimon-ng: `demod_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | ios-lib | `android/app/src/main/cpp/decoders/tones_dtmf.h` | multimon-ng: `gen_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-hiss-ease.cpp` | multimon-ng: `gen_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/test-selcal.cpp` | multimon-ng: `gen_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | server-web | `vibeserver/tool-hiss-nfm.cpp` | multimon-ng: `gen_dtmf.c` | GPL-2.0-or-later | 0 | 0 | 0 | 7 | 0 | 0 | 0 | 125 |
|  | ios-swift | `ios/VibeSDR/VibePowerModule.swift` | ka9q_ubersdr: `clients/capacitor/ios/UberSdrPlugin/sources/OnDeviceSpeechAnalyzer.swift` | GPL-3.0-or-later | 62 | 62 | 0 | 0 | 0 | 0 | 0 | 124 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | sdrpp-brown: `core/src/implot/implot.h` | GPL-3.0-or-later | 62 | 62 | 0 | 0 | 0 | 0 | 0 | 124 |
|  | ios-lib | `android/app/src/main/cpp/decoders/time_decoder.cpp` | ubersdr-clock: `src/WwvDecoder.cpp` | GPL-3.0-or-later | 71 | 51 | 0 | 0 | 0 | 0 | 0 | 122 |
|  | ios-lib | `android/app/src/main/cpp/decoders/cw_skimmer.cpp` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 73 | 48 | 0 | 0 | 0 | 0 | 0 | 121 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `clients/python/radio_gui.py` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
| allow | app-js | `src/services/DecoderClient.ts` | ka9q_ubersdr: `static/extensions/morse/main.js` | GPL-3.0-or-later | 0 | 0 | 0 | 0 | 4 | 0 | 0 | 120 |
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
|  | ios-lib | `android/app/src/main/cpp/vibedsp/voice_clean.cpp` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 85 | 30 | 0 | 0 | 0 | 0 | 0 | 115 |
|  | ios-lib | `android/app/src/main/cpp/vibe_usrp_caps.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 84 | 30 | 0 | 0 | 0 | 0 | 0 | 114 |
|  | server-web | `web/mapkit/tracklayer.js` | ubersdr_ndb: `static/app.js` | unstated (all rights reserved by default) | 57 | 57 | 0 | 0 | 0 | 0 | 0 | 114 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_lora_crypto.h` | dsd-fme: `src/crypt-aes.c` | ISC-style + GPL-2.0-or-later (mixed, COPYRIGHT) | 57 | 57 | 0 | 0 | 0 | 0 | 0 | 114 |
| allow | ios-lib | `android/app/src/main/cpp/vibe_lora_crypto.h` | wmbusmeters: `src/crypto/aes.cc` | GPL-3.0-or-later | 57 | 57 | 0 | 0 | 0 | 0 | 0 | 114 |
|  | server-web | `web/client/src/main.ts` | ka9q_ubersdr: `static/create_public.js` | GPL-3.0-or-later | 68 | 44 | 0 | 0 | 0 | 0 | 0 | 112 |
|  | server-web | `web/client/src/audio.ts` | ka9q_ubersdr: `static/v2/src/lib/recorder.js` | GPL-3.0-or-later | 79 | 33 | 0 | 0 | 0 | 0 | 0 | 112 |
|  | ios-lib | `android/app/src/main/cpp/vibe_periodic_cancel.h` | ka9q_ubersdr: `static/v2/src/playground/blocks/viewers.js` | GPL-3.0-or-later | 65 | 47 | 0 | 0 | 0 | 0 | 0 | 112 |
|  | server-web | `vibeserver/dab-weak.cpp` | ubersdr_qsstv: `src/drmrx/demodulator.cpp` | GPL-3.0-or-later | 64 | 48 | 0 | 0 | 0 | 0 | 0 | 112 |
|  | ios-lib | `android/app/src/main/cpp/decoders/balloon_ssdv.h` | satdump: `src-core/libs/jpeg/jcparam.c` | GPL-3.0-or-later | 0 | 0 | 223 | 0 | 0 | 0 | 0 | 112 |
|  | ios-lib | `android/app/src/main/cpp/decoders/balloon_ssdv.h` | satdump: `src-core/libs/jpeg12/jcparam.c` | GPL-3.0-or-later | 0 | 0 | 223 | 0 | 0 | 0 | 0 | 112 |
|  | server-web | `vibeserver/dab-weak.cpp` | qsstv: `src/drmrx/demodulator.cpp` | GPL-3.0-or-later | 64 | 48 | 0 | 0 | 0 | 0 | 0 | 112 |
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
|  | server-web | `scripts/lib/place-labels.mjs` | ubersdr_navtex: `src/navtex_ident.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `web/mapkit/vibemap.js` | ubersdr_navtex: `src/navtex_ident.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `scripts/lib/place-labels.mjs` | ubersdr_navtex: `src/navtex_ident_bayes.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `web/mapkit/vibemap.js` | ubersdr_navtex: `src/navtex_ident_bayes.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `scripts/lib/place-labels.mjs` | ubersdr_navtex: `src/navtex_ident_rules.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `web/mapkit/vibemap.js` | ubersdr_navtex: `src/navtex_ident_rules.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/vibe_avi_msglog.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | app-js | `src/services/OwrxAdapter.ts` | ubersdr_qsstv: `ubersdr_qsstv/static/app.js` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | app-js | `src/services/adsbTypes.ts` | ubersdr_qsstv: `ubersdr_qsstv/static/app.js` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | ubersdr-drm: `src/main-ubersdr.cpp` | GPL-2.0-or-later (Dream) | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `vibeserver/tool-rsp-gain-bench.cpp` | ubersdr-drm: `src/main-ubersdr.cpp` | GPL-2.0-or-later (Dream) | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/js8_ldpc.cpp` | ubersdr-js8call: `JS8.cpp` | GPL-3.0-or-later | 0 | 0 | 216 | 0 | 0 | 0 | 0 | 108 |
|  | app-js | `src/services/OwrxAdapter.ts` | ubersdr_loran: `static/map.js` | unstated (all rights reserved by default) | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | app-js | `src/services/adsbTypes.ts` | ubersdr_loran: `static/map.js` | unstated (all rights reserved by default) | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `vibeserver/dab-weak.cpp` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 66 | 42 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/vibedsp/amsync.cpp` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `vibeserver/vibeserver_config.cpp` | kiwi-offload: `kweb/src/main.cpp` | GPL-3.0-or-later | 78 | 30 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | dump1090: `dump1090.c` | GPL-2.0-or-later (mixed BSD) | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | dump1090: `sdr_limesdr.c` | GPL-2.0-or-later (mixed BSD) | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | satdump: `src-core/dsp/ddc/calc_filt.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/jtty_decoder.cpp` | satdump: `src-core/dsp/ddc/calc_filt.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | satdump: `src-core/dsp/ddc/ddc.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/jtty_decoder.cpp` | satdump: `src-core/dsp/ddc/ddc.h` | GPL-3.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | wdsp: `wdsp 2.11/Source/analyzer.c` | GPL-2.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/jtty_decoder.cpp` | wdsp: `wdsp 2.11/Source/analyzer.c` | GPL-2.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/decoders/drm/drm_receiver.cpp` | wdsp: `wdsp 2.11/Source/extrapolate.c` | GPL-2.0-or-later | 54 | 54 | 0 | 0 | 0 | 0 | 0 | 108 |
|  | ios-lib | `android/app/src/main/cpp/vibe_ndb_suspect.h` | ubersdr_ndb: `static/timeline.js` | unstated (all rights reserved by default) | 53 | 53 | 0 | 0 | 0 | 0 | 0 | 106 |
|  | ios-lib | `android/app/src/main/cpp/vibe_dab_fft.h` | sdrpp-brown: `decoder_modules/tinycw_decoder/src/tinycw_fft.h` | GPL-3.0-or-later | 67 | 39 | 0 | 0 | 0 | 0 | 0 | 106 |
| perm. | app-js | `src/services/directories.ts` | abracadabra: `src/charts/linechartitem.cpp` | MIT | 53 | 53 | 0 | 0 | 0 | 0 | 0 | 106 |
|  | server-web | `web/client/src/controlColours.ts` | ka9q_ubersdr: `static/v2/src/lib/uiColors.js` | GPL-3.0-or-later | 27 | 27 | 0 | 4 | 0 | 0 | 0 | 104 |
|  | ios-lib | `android/app/src/main/cpp/vibe_adsb.h` | ubersdr_navtex: `src/navtex_ident_bayes.h` | GPL-3.0-or-later | 67 | 37 | 0 | 0 | 0 | 0 | 0 | 104 |
|  | ios-lib | `android/app/src/main/cpp/vibe_sbs.h` | ubersdr-ntp: `src/CivilTime.h` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_sbs.h` | ubersdr-clock: `src/CivilTime.h` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_sbs.h` | ubersdr-clock: `src/main.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_admin.h` | ubersdr_dsc: `src/dsc_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | server-web | `vibeserver/tool-rsp-gain-bench.cpp` | ubersdr_qsstv: `src/main.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | ubersdr-dsp: `SpectralNR.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/decoders/jtty_decoder.cpp` | ubersdr-dsp: `SpectralNR.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rs41.h` | kiwi-offload: `bridge/kgps_core.h` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_station_store.h` | sdrpp-brown: `decoder_modules/ft8_decoder/src/ft8_etc/pack_msg.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/vibe_station_store.h` | sdrpp-brown: `decoder_modules/ft8_decoder/src/ft8_etc/pack_unpack_msg77.cpp` | GPL-3.0-or-later | 51 | 51 | 0 | 0 | 0 | 0 | 0 | 102 |
|  | ios-lib | `android/app/src/main/cpp/benchsynth/cw_synth.h` | ubersdr_wsprd: `src/fst4w_ldpc.cpp` | GPL-3.0-or-later | 63 | 38 | 0 | 0 | 0 | 0 | 0 | 101 |
|  | ios-lib | `android/app/src/main/cpp/benchsynth/cw_synth.h` | ubersdr_wsprd: `src/ft8_ldpc.cpp` | GPL-3.0-or-later | 63 | 38 | 0 | 0 | 0 | 0 | 0 | 101 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | fldigi: `src/include/debug.h` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_vdl2_fec.h` | dumpvdl2: `src/decode.c` | GPL-3.0-or-later | 0 | 0 | 0 | 6 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_uberhfdl.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 61 | 39 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | server-web | `vibeserver/test-iq-decoders.cpp` | ubersdr_qsstv: `src/main.cpp` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_antenna_ports.h` | ubersdr_ndb: `src/main.cpp` | unstated (all rights reserved by default) | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | server-web | `vibeserver/tool-rsp-gain-bench.cpp` | ubersdr_wsprd: `scripts/wsprd-sim.c` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | app-js | `src/services/OwrxAdapter.ts` | ubersdr_doppler: `static/app.js` | unstated (all rights reserved by default) | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | app-js | `src/services/adsbTypes.ts` | ubersdr_doppler: `static/app.js` | unstated (all rights reserved by default) | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_navtex_warn.h` | kiwi-offload: `kweb/src/main.cpp` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | app-js | `src/linking/DeepLinkHandler.ts` | ais-catcher: `frontend/control/js/wizard.js` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | server-web | `vibeserver/faad2-drm-bench/faad2-drm-bench.c` | dump1090: `faup1090.c` | GPL-2.0-or-later (mixed BSD) | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_rx888_caps.h` | satdump: `src-core/libs/muparser/muParserTokenReader.h` | GPL-3.0-or-later | 50 | 50 | 0 | 0 | 0 | 0 | 0 | 100 |
|  | ios-lib | `android/app/src/main/cpp/vibe_navtex_map.h` | ubersdr_navtex: `src/navtex_ident_rules.h` | GPL-3.0-or-later | 49 | 49 | 0 | 0 | 0 | 0 | 0 | 98 |
|  | ios-lib | `android/app/src/main/cpp/vibe_adsb_delta.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 49 | 49 | 0 | 0 | 0 | 0 | 0 | 98 |
|  | ios-lib | `android/app/src/main/cpp/vibe_port_names.h` | ubersdr_ndb: `src/main.cpp` | unstated (all rights reserved by default) | 63 | 35 | 0 | 0 | 0 | 0 | 0 | 98 |
|  | server-web | `vibeserver/gen-sat-preview-fixture.cpp` | ubersdr_ndb: `src/main.cpp` | unstated (all rights reserved by default) | 49 | 49 | 0 | 0 | 0 | 0 | 0 | 98 |
|  | server-web | `vibeserver/main.cpp` | ubersdr_wsprd: `wasm/check-wspr-api.mjs` | GPL-3.0-or-later | 52 | 46 | 0 | 0 | 0 | 0 | 0 | 98 |
|  | server-web | `handheld-ui/src/wf/wf_wide.cpp` | kiwi-offload: `bridge/ksnap.c` | GPL-3.0-or-later | 49 | 49 | 0 | 0 | 0 | 0 | 0 | 98 |
|  | app-js | `src/utils/wfWide.ts` | kiwi-offload: `bridge/ksnap.c` | GPL-3.0-or-later | 49 | 49 | 0 | 0 | 0 | 0 | 0 | 98 |
|  | ios-lib | `android/app/src/main/cpp/vibe_navtex_map.h` | sdrpp-brown: `decoder_modules/dabplus_decoder/src/cli.cpp` | GPL-3.0-or-later | 62 | 36 | 0 | 0 | 0 | 0 | 0 | 98 |
|  | ios-lib | `android/app/src/main/cpp/decoders/time_decoder.cpp` | ais-catcher: `Source/Tracking/Journal.cpp` | GPL-3.0-or-later | 65 | 32 | 0 | 0 | 0 | 0 | 0 | 97 |
|  | server-web | `image/r36s/native/vibe-usbcap.c` | rtl_433: `src/http_server.c` | GPL-2.0-or-later | 48 | 48 | 0 | 0 | 0 | 0 | 0 | 96 |
|  | server-web | `handheld-ui/src/vts.h` | ka9q_ubersdr: `clients/python/ax25decode.py` | GPL-3.0-or-later | 48 | 48 | 0 | 0 | 0 | 0 | 0 | 96 |
|  | ios-lib | `android/app/src/main/cpp/vibe_station_store.h` | ubersdr_navtex: `src/navtex_ident_rules.h` | GPL-3.0-or-later | 48 | 48 | 0 | 0 | 0 | 0 | 0 | 96 |
|  | server-web | `handheld-ui/src/kb/controller_keyboard.cpp` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 48 | 48 | 0 | 0 | 0 | 0 | 0 | 96 |
|  | server-web | `vibeserver/test-iq-decoders.cpp` | ubersdr-drm: `src/main-ubersdr.cpp` | GPL-2.0-or-later (Dream) | 54 | 42 | 0 | 0 | 0 | 0 | 0 | 96 |
|  | server-web | `tools/sstv_synth.h` | wdsp: `wdsp 2.11/Source/emnr.c` | GPL-2.0-or-later | 48 | 48 | 0 | 0 | 0 | 0 | 0 | 96 |
| perm. | server-web | `vibeserver/main.cpp` | abracadabra: `src/charts/linechartitem.cpp` | MIT | 48 | 48 | 0 | 0 | 0 | 0 | 0 | 96 |
|  | ios-lib | `android/app/src/main/cpp/vibe_dab_receiver.h` | fldigi: `src/logbook/qso_db.cxx` | GPL-3.0-or-later | 63 | 32 | 0 | 0 | 0 | 0 | 0 | 95 |
|  | app-js | `src/services/imaAdpcm.ts` | csdr: `src/lib/adpcm.cpp` | GPL-3.0-or-later | 58 | 37 | 0 | 0 | 0 | 0 | 0 | 95 |
|  | ios-lib | `android/app/src/main/cpp/vibe_station_store.h` | ubersdr_navtex: `src/navtex_rx_from_ubersdr.cpp` | GPL-3.0-or-later | 59 | 36 | 0 | 0 | 0 | 0 | 0 | 95 |
|  | server-web | `vibeserver/handheld.cpp` | ubersdr_ndb: `src/main.cpp` | unstated (all rights reserved by default) | 50 | 45 | 0 | 0 | 0 | 0 | 0 | 95 |
|  | ios-lib | `android/app/src/main/cpp/vibe_sat_engine.h` | kiwi-offload: `kweb/src/dsp.hpp` | GPL-3.0-or-later | 60 | 35 | 0 | 0 | 0 | 0 | 0 | 95 |
|  | ios-lib | `android/app/src/main/cpp/decoders/mt63.cpp` | fldigi: `src/mt63/dsp.cxx` | GPL-3.0-or-later | 47 | 47 | 0 | 0 | 0 | 0 | 0 | 94 |
|  | ios-lib | `android/app/src/main/cpp/vibedsp/hiss_ease.h` | kiwisdr: `web/extensions/FSK/BiQuadraticFilter.js` | GPL-2.0/3.0 + MIT mix (per-directory _LICENSE files) | 57 | 37 | 0 | 0 | 0 | 0 | 0 | 94 |
|  | server-web | `handheld-ui/src/vts.h` | openwebrx: `htdocs/lib/MessagePanel.js` | AGPL-3.0-only | 47 | 47 | 0 | 0 | 0 | 0 | 0 | 94 |
|  | ios-lib | `android/app/src/main/cpp/decoders/digimodes/wspr_decoder.cpp` | ka9q_ubersdr: `clients/rtl_sdr/resampler.go` | GPL-3.0-or-later | 47 | 47 | 0 | 0 | 0 | 0 | 0 | 94 |
|  | ios-lib | `android/app/src/main/cpp/decoders/jtty_decoder.cpp` | ka9q_ubersdr: `clients/rtl_sdr/resampler.go` | GPL-3.0-or-later | 47 | 47 | 0 | 0 | 0 | 0 | 0 | 94 |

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
