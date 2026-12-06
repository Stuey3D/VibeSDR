# b101-app-rest — the rest of the b101 app/web parity audit (12-05)

Branch `b101-app-rest` (worktree `.claude/worktrees/b101-app-rest`). Not merged, not pushed. Nothing has been run on a device.

## RESUME HERE

Everything in the brief is committed. What is left:

1. **Merge** `b101-app-rest` into `v12-experimental`. Then run `build-web` so `vibe_web_page.h` picks up the web edits:
   - `index.html`: the AGC row is removed.
   - `main.ts`: `#admin-rx888`, nrLevelInUse, and the AGC restate removed.
   - `spectrum.ts`, `tutorial.ts`.
   - `digiMsgsStandalone.ts`: its generated source is already regenerated.
2. **Device checks are owed** (see the list at the end).
3. ~~**Not ported to the app:** the altitude LEGEND for sonde tracks.~~ DONE b102 (12-06): MapOverlay airSeaLegend `sdtrk` section — heading, 24-stop bar from sondeAltColour (0–36 km, even), axis 0/12/24/36 km, burst-star row; shown while any `sd:` item carries `_trk`. Verified through LEGEND_READ_JS + legendClean in jsdom; device check still owed.
4. **Pre-existing test failures.** They also fail at the branch base; I did not touch the files involved.
   - `test_map_scope_app`: "the map's memo follows the scope" and "THIS SESSION beside its window…".
   - `test_nav_coverage`: LocalHardwarePanel has 38 entries against a baseline of 32.
   - `test_popup`: GalleryLiveView.tsx:140 and :153 have no scroll lane.

## What was done

| # | Item | Where |
|---|------|-------|
| 7 | AMATEUR map. The MESSAGES tab shows the 24 h log, 100 to a page, with older pages, EXPAND / EXPLAIN, a station's own day via `key=`, and "Messages with X ×". LIVE shows the CW/RTTY skimmers, polled every 2 s. Tapping a SPOTS or MESSAGES row opens the station card. BAND / MODE chips with ALL are remembered, and the page, list and messages all follow them. | Shared data in `src/utils/amMsgs.ts` and `src/services/skimLive.ts` (moved from web; the web now draws from the same models, with byte-identical output). Views in `src/components/AmMsgViews.tsx`. Wiring in `MapOverlay.tsx` (amListIn, amCardEl, dmRef/skRef) and `SDRScreen.tsx` amHttp (only digimsgs/skimlive paths). MapChrome gained `list.keys`, `list.card` and HostCard. On a phone, one card is open at a time: the host card and the chip card fold each other. |
| 10 | Sonde trails. Every live sonde's track is drawn, coloured by altitude. TRACKS in LAYERS hides them. A burst star marks where each balloon burst. | `SDRScreen.tsx` sdTracksChip, sondeBurst*. |
| 8 | AUTO NOTCH is ONE preference, `lsv_auto_notch`. `lsv_het_notch` is read once, only as a migration source. The NR restate states the LMS notch from it, and the first hwinfo states the whistle notch. A press before hetNotchKnown sets both. The per-radio blob only seeds it, once. | `SDRScreen.tsx` notchWantRef, restateNrRef, hetNotchOnly, onLocalNotch. |
| 8b | The Adaptive NR digits froze on stereo AM on the client route. Now, if the client engine's level is fresh (≤1.5 s), that level is shown; otherwise the server's `sig.nrLive`. | `clientNrMode.ts` nrLiveShown plus the `liveAt` stamp. App: `VibeServerAdapter.nrLive`. Web: `main.ts` onSigStat (imported as nrLevelInUse) and `audio.ts` cnrLiveAt. |
| 16 | RX888 GAIN HISTORY link. It shows only for an RX888, only to an owner holding a ticket, and opens SERVER ADMIN at its charts. The web now honours `#admin-rx888`. | `LocalHardwarePanel.tsx`, `SDRScreen.tsx` vibeRx888HistUrl, web `main.ts` adminHashAsked. |
| 16 | "(N AIS, M DSC)" now appears in the LAYERS chip's words. | `mapChrome.ts` layerFamilyWords. |
| 16 | Pad page-step in the map list. **Already present:** L1/R1 → PageUp/PageDown (`padActions.ts`) pages ListDrawer. No change. | — |
| 16 | Splash GALLERY CLEAN-UP. **Already covered in the app:** the chooser's GALLERY (a directory row) opens GalleryOverlay. Its own ADMIN key asks for the password and turns on MANAGING without taking a radio. That is the same clean-up the web's landing key opens. No change. | — |
| 6 | AGC OLD/NEW row removed on both clients. The server stopped reporting `agcNew` on 12-04 (local_sdr_shim.cpp answers any `agcnew` with NEW). The row's commit, 4002aec40, is in no release tag, so no supported server ever sent it. The hiss shelf stays on: native defaults are true, and the web sends `hiss: true`. | AudioSheet, SDRScreen, VibeServerWsClient, sdrProtocol, web index.html, main.ts, spectrum.ts. |
| 6 | Stale comments fixed. `amSync.ts`: #mBwRead is now edge labels. GalleryOverlay: the retired WEFAX CLEAN note is removed. The audio tour card's AGC note is updated. | — |

Copy:
- AboutOverlay has two new b101 notes at the top.
- sdrTour's decoders card: the AMATEUR sentence was updated (MESSAGES/LIVE, station card, BAND/MODE chips with ALL).
- Web tutorial.ts: the AMATEUR list tabs were updated.
- pickerTour, website and watch tips mention none of these controls; I checked.

## Tests (run individually with `node --no-warnings --max-old-space-size=512 scripts/<t>.ts`)

- `test_am_msgs`: new, 47/0. It is registered in run-tests.sh after test_digi_msgs.
- `test_client_nr`: 54/0. It gained 16 checks covering nrLiveShown, the liveAt stamp and the AUTO NOTCH source shape.
- `test_map_chrome`: 245/0. It gained 3 checks covering family words.
- `test_amateur_map`: 188/0. `test_sondes_app` passes, with 6 new checks.
- `test_am_cards`, `test_map_shared_app` and `test_binaural_modes` (77/0) pass.
- `test_popup`: only the 2 pre-existing GalleryLiveView failures remain.
- `gen-mapchrome-source.mjs --check`: ok.
- The root type-check (via build-lock) is clean apart from TS2591.

## Device checks owed

- AMATEUR map on a real VibeServer, on phone and tablet:
  - the MESSAGES tab, including paging and older pages;
  - EXPAND / EXPLAIN;
  - LIVE rows updating;
  - the station card from SPOTS and MESSAGES;
  - on a phone, one card at a time;
  - the BAND/MODE chips filtering the markers, the list and the messages;
  - the pad walking the rows and L1/R1 paging.
- AIR & SEA during a sonde flight: altitude-coloured trails, the TRACKS toggle, the burst star.
- AUTO NOTCH:
  - the setting holds across relaunch, a mode change into and out of AM, and a reconnect;
  - pressing it before hwinfo arrives;
  - migration from a saved whistle-notch value.
- The Adaptive NR badge digits on Binaural AM / AM stereo with client NR, in the app and on the web.
- RX888 GAIN HISTORY opens SERVER ADMIN scrolled to the charts (owner signed in).
- The audio sheet no longer shows the AGC row, and the hiss ease is still audible on a fading SSB station on the client route.
