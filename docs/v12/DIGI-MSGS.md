# The AMATEUR map's MESSAGES — every digital decode kept 24 h (b101, branch `digi-msgs`)

Stuart, 2026-11-30: *"is it possible to save the ft8 etc messages and view them in the list on the map with the expand and
explain buttons?"*

## What it does
- **Server**: every FT8 / FT4 / FT2 / WSPR / JS8 / Q65 / FST4 / JTTY / PSK decode (and the band skimmers' and listeners'
  CW / RTTY skimmer spots), past the false-decode filter, from background decoding and every listener, is kept 24 h in RAM
  and on disk, through restarts, one log per server across its radio processes.
- **Web, the AMATEUR map** (VIEWS → AMATEUR): a **MESSAGES** tab after SPOTS — "MESSAGES · last 24 h 4000" (the server's
  total), newest first, pages of 100 (the page bar), the last page loads older ones (`before=`). **EXPAND** / **EXPLAIN** in the
  list's head, as in the decoder box: EXPAND adds the detail line (mode · band · locator · km · bearing° · hh:mm:ssz · SNR · DT ·
  MHz · country), EXPLAIN the plain English with the message as sent under it (dim). EXPLAIN is the box's own setting
  (`vibe.cwPlain`, the opener's box follows at once and the map follows the box via the storage event); EXPAND is remembered
  (`vibesdr.digiMsgsExpand`). A message tapped → its station centred (or "Not on the map — no locator from X"). A station
  tapped (its SPOTS row, or **MESSAGES ›** in its map pop-up) → that station's own messages from the server over the whole
  window (`key=` — what it sent AND what was sent to it), with "Messages with X · × ALL". BAND / MODE in MAP CONTROLS filter the
  messages too (client side; the count then says so).

## Where
- `android/app/src/main/cpp/vibe_msglog.h` — **the engine**, the datalink log's (`vibe_avi_msglog.h`, AVMSGS-24H.md) moved
  into a template over a record policy (line, parse, keys, JSON). `vibe_avi_msglog.h` is now the datalink's record over it —
  behaviour unchanged (test-avi-msglog 50/50).
- `android/app/src/main/cpp/vibe_digi_msglog.h` — the digital record + `DigiLog` (de-dup ring, JSON) + `vibedigi::sharedLog()`.
  Fed from `vibe_decoder_host.h` `toMsgLog_` (emitSpot after the false-decode filter; the CW, PSK, RTTY-skimmer and JTTY spot
  lambdas). Pending only on the decoder thread; the log's own thread writes (8 KB / 5 s).
- `local_sdr_shim.cpp` — `GET /vibeserver/digimsgs.json` (window, since, max ≤ 1500, before, key; `"v":2`, total, more, from,
  disk, spaceTrim) beside avmsgs; `setGallery` → `<gallery>/.digimsgs`. No owner gate (amateur traffic, as the spot frames and
  the station store); the read gate (`vsPinHttpOk`) as every map's data.
- `src/services/avMsgs.ts` — AvLog made generic over the message and the log's path (defaults unchanged for the datalink).
- `src/services/digiMsgs.ts` — `parseDigiMsgs`, `digiLogNew`, `digiMsgWindowS`, `DigiLogFollower` (the air & sea tick as one
  object: the 5 s floor, one call at a time, a station's own list, older pages).
- `src/utils/spotDetail.ts` — EXPAND's parts and EXPLAIN's lines, **moved out of main.ts** (the decoder box's spots list now
  draws through it — the same words in both places).
- `web/client/src/digiMsgsStandalone.ts` → `generated/digiMsgsSource.ts` (`DIGI_MSGS_JS`, 55 KB, by
  `scripts/gen-mapchrome-source.mjs`, `--check` in run-tests) — the window is about:blank written as text, so the shared code is
  bundled into `window.VibeDigiMsgs` and inlined (loaded with the map only, like the map chrome).
- `web/client/src/digiMapPage.ts` — the tab, the keys, the filter line, the popup link; `main.ts` passes `msgUrl`
  (`galUrl('/vibeserver/digimsgs.json')` — this server's own HTTP, never the Worker) and the bundle.
- `web/client/src/mapChrome.ts` `setListKeys` + `mapChromeApi.ts` `listKeys` / `filter` (additive; `map-chrome.js` regenerated).

## Storage (measured, test-digi-msglog)
- **~71 bytes a message on disk** (`seq t mode call grid band snr hz dt via how msg`, tab-separated, a typical FT8 line).
- A busy single FT8 band (~2 decodes/s, 173 k a day): **~12 MB a day**. An all-band skimmer at 20 decodes/s (1.73 M a day):
  **~117–121 MB a day** — inside the **128 MB** folder bound (`kDiskMaxBytes`); past it (or near the disk's last 64 MB) the
  oldest hours go first and the answer says `spaceTrim` (the tab then names the hours it covers).
- RAM: `mapceil::rows(384 B, floor 1500, max 65536)` — 256 MB box 5 461 rows (2 MB), 1 GB 21 845, 3 GB+ 65 536 (24 MB).
  Index ~174 KB per 6 h at 20/s (~0.7 MB a day). De-dup ring 8 192 × 8 B. 432 000 decodes written in 1.3 s; three questions
  over the 6 h 0.12 s (M5 Pro).
- The browser holds at most `clientMapRows()` (4 096 … 32 768) messages; more on the server → "N of M" and the end line.

## Tests
- `vibeserver/test-digi-msglog.cpp` — 49 (cleaning, de-dup, keys both ways, ceilings, hourly files, paging, restart, two
  radios, trim, the disk bound, the thread, 6 h at 20/s on a 256 MB budget). `test-avi-msglog` 50 (the engine refactor).
- `scripts/test_digi_msgs.ts` — 32 (the answer, the AvLog on the spots' path, the window, the follower's floor, EXPAND /
  EXPLAIN words, one code in the box and the map).
- `scripts/test-web-digimsgs.mjs` — 38, headless Edge `--mute-audio`, the real server with a seeded day in `.digimsgs` at its
  RAM floor + the real built page: the tab and total, 100 a page, newest first, EXPAND / EXPLAIN, a message → its station, a
  station → its whole day + filter line + × ALL, the popup link, older pages contiguous, the 5 s floor, the page's own host,
  1440×900 / 390×844 / 844×390, no script errors.
- Unchanged and green: test_av_msgs 50, test_list_pages 79, test_map_chrome 237, test_digi_map 116, test_digi_map_stats 65,
  test_amateur_explain 216 (its source-shape check now follows spotDetail.ts), gen-mapchrome `--check`.

## RESUME HERE
- **The app** (not built): its amateur map's list is React Native (`src/components/MapOverlay.tsx` amateur tabs over
  `MapChrome.tsx` ListDrawer), not the WebView page, so it does not come for free. Needed: a MESSAGES tab in `amTabs`, a
  `DigiLogFollower` with `withReadAuth` fetch (the shared `src/services/digiMsgs.ts`), rows drawn from `spotDetailParts` /
  `spotMsgLines` (the shared `src/utils/spotDetail.ts`, the app's `DecoderPanel` explain is already `amateurExplain`), EXPAND /
  EXPLAIN keys in ListDrawer's head (it has the sort key slot), a station row → `setKey`, a message row → the page's
  `__amFocus`. All the logic is shared and tested; it is the drawing only.
- Not live-tested on a real server's decodes yet (synthetic seeded day + the real endpoint). On Stuart's servers after the
  next build: the tab's count against PSK Reporter's/the station store's "TODAY", and the folder size after a day.
- Open: CW / RTTY skimmer spots are logged (the map's SPOTS shows them); if they swamp FT8 on a busy contest day, a per-mode
  switch is easy (`toMsgLog_` callers).
