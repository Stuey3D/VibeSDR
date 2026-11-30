# The datalink MESSAGES list over 24 h (beta100 hotfix, branch b101-avmsgs)

Stuart, 2026-11-30, his XCover server on VDL2 at ~5.4 messages/s: the AIR & SEA map's MESSAGES tab said
"latest 500 500" and never went higher; the history "appears to reset"; "cant see how to remove the filter". His decision:
**RAM + disk, full 24 h**.

## What was wrong
1. **Server** — `vibe_avi_service.h` kept the newest 1500 messages in RAM (`kLogMax`): ~4.5 minutes at 5.4/s.
2. **Client** — `avMsgCeiling` returned 500 when the memory was unknown; Safari never reports `navigator.deviceMemory`.
3. **Tab words** — "latest N" used the FILTERED count ("latest 6 6" with the list filtered to one aircraft).
4. **The filter line** — `mapChrome.ts setFilter('')` emptied the line but kept its remembered words, so showing the same
   aircraft's filter again (AIRCRAFT tab and back to MESSAGES) skipped the redraw: a blank 9 px strip, no words, no × ALL.
   Reproduced headless at 1180×760. The drawer is now also re-measured when the line comes or goes.

## The server (`android/app/src/main/cpp/vibe_avi_msglog.h`)
- RAM: the newest messages, `mapceil::rows(512 B, floor 1500, max 65536)`:
  256 MB box 4 096 · 1 GB 16 384 · 3 GB (XCover) 49 152 · 8 GB+ 65 536 rows (2 / 8 / 24 / 32 MB).
- Disk: every message appended to `<gallery>/.avmsgs/YYYYMMDD-HH.tsv` (one file per UTC hour, one tab-separated line per
  message: `seq t icao reg flight src via label snr snrMode text`). 24 h kept; the folder at most 96 MB and never the disk's
  last 64 MB (oldest hours go first; the answer then says `"spaceTrim":true` and the tab says the hours it covers).
  NOT counted in the gallery's own space. Measured: ~74 bytes a message without a body → a busy VDL2 day (466 000
  messages at 5.4/s) ≈ 31–35 MB; with bodies on, up to ~2–3× that, held under the 96 MB bound.
- Index in RAM: a mark every 64 lines + each aircraft key's count per hour — ~80 KB for 6 h at 5.4/s (~0.3 MB a day).
- One log per server: every radio process appends under a flock on `<dir>/.lock`, numbers under it (file order = number
  order), and reads the others' lines back. Pending messages are written by the log's own thread at 8 KB or 5 s (or when a
  client asks) — never on the decoder's or audio thread. A message gets its number when written.
- Restart: the files are indexed again, the newest go back into RAM, numbers carry on from the files or `<dir>/.seq`
  (written once an hour and before any hour is removed — numbers never go backwards, even after a day switched off).
- `GET /vibeserver/avmsgs.json`: `window`, `since`, `max` (≤ 1500) as before; new `before=<id>` (paging back) and
  `key=<ICAO | registration | flight>` (one aircraft, whole window). The answer adds `"v":2`, `total`, `more`, `from`,
  `disk`, `spaceTrim`; `trunc` = `more` for old clients. The dead second copy of the handler is gone.

## The clients (`src/services/avMsgs.ts`, web `main.ts`, app `SDRScreen.tsx`)
- One `AvLog` state per list, shared logic: the newest page on open (1500), what is new every 5 s, an OLDER page
  (`before=`) when the reader reaches the end, a tapped aircraft's own list (`key=`) on a v2 server. A gap (a sleeping tab
  missed more than one call carries) starts the list again rather than leaving a hole.
- Ceiling: `clientMapRows()` (4 096 … 32 768).
- Tab: "MESSAGES · last 24 h <total>"; when the device is full "MESSAGES · last 24 h · 4,096 of <total>"; an older server
  capped: "latest <held>" (never a filtered count).
- The list's end line: "Showing the newest 300 of N — scroll for more" / "Scroll for older messages (N more on the server)"
  / "This device holds the newest 4,096 of N — tap an aircraft to see all of its messages".
- Never faster than `AV_MSGS_POLL_MS` (a scroll or a filter waits for the floor); this server's own HTTP (`galUrl`).

## Tests
- `vibeserver/test-avi-msglog.cpp` — 50 checks (run-tests: `test-avi-msglog`, -O2 -lpthread).
- `scripts/test_av_msgs.ts` — 51 checks (newly registered in run-tests).
- `scripts/test-web-avmsgs.mjs` — headless Edge, muted: a seeded day, > 1500 held, older pages, "4,096 of", the tapped
  aircraft's whole day, the filter line + × ALL at 1280×900, 1180×760, 390×844, 844×390, 375×667, the 5 s floor, a restart.

## RESUME HERE
- Not done: the app's standalone AIR & SEA map from the landing page (`src/services/airSeaStandalone.ts`) still uses the
  live feed for MESSAGES (it never used the log); worth porting to `AvLog` later.
- If a write to disk fails, those messages stay in RAM with numbers another radio may reuse (rare; documented in the header).
