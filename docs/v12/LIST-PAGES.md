# The map lists in pages of 100 (11-30 hotfix, branch `list-virtual`)

Stuart, 2026-11-30 (Mac app 597, the AIR & SEA map on VDL2): *"message limit was removed but aircraft still limited to 300"*,
then *"maybe the list needs to have a page system"* and *"100 the last line is the pages"*. The community map had the same
cap ("Showing the newest 300 of 345", "≡ 300 ⌄").

## What it does
- Every live list holds EVERY item (no `LIVE_ROW_CAP`, no `AM_ROWS_MAX`, no community `LIST_ROWS`) and draws ONE PAGE of
  100 rows. The list's last line is the page bar: ◀ · 1 2 3 … N · ▶ · "422 aircraft" · "order held".
- The tabs, the page bar and the list chip ("≡ n ⌄") all give the TRUE count. On the web and in the app the chip is every
  item in the list across its tabs (MESSAGES not counted, as before); on the community map it is every item in the list.
- Off page 1 the ORDER IS HELD (`src/utils/listPages.ts`): rows keep their places and take new content; a new item that sorts
  after the last held one is added at the end (older MESSAGES pages, far aircraft); others are held back ("12 new on page 1");
  a gone item keeps its place on the page being read, dimmed. The hold ends on page 1, a new sort / tab / filter, or after
  2 minutes untouched (back to page 1, live).
- An item chosen on the map opens the page its row is on, with the row lit.
- Keys: PageUp / PageDown (web and app; `AppDelegate.swift` reports them), left / right on a highlighted row, a two-stick
  pad's L / R shoulders (the buttons layout's shoulders stay enter / back). A keyboard / pad page step takes the LIST and puts
  the highlight on the new page's first row. The controller guide says so.
- MESSAGES: the hotfix's "fetch older from the server" is asked for by the page bar (the last page, or ▶ past it), not by the
  scroll's end; the end words say "N older messages on the server — ▶ on the last page loads them".
- The only remaining bound is the device's map ceiling (`clientMapRows`, ≥ 4 096) — "N of M" where it cuts.

## Where
- `src/utils/listPages.ts` — `ListPager`, `pageBarItems`, the words. Pure; `scripts/test_list_pages.ts`.
- Web: `web/client/src/mapChrome.ts` (`PagedRows`, `pageRows`, `pageHtml`, `.trkPager`), `main.ts` (keyed aircraft and
  MESSAGES; every other list as HTML, paged by its rows' keys past 100), `gamepad.ts` (`pageList`).
- App: `src/components/MapChrome.tsx` ListDrawer (`pgBar`, the key listener at priority 5), `MapOverlay.tsx`, `SDRScreen.tsx`,
  `services/airSeaStandalone.ts`, `utils/amateurMap.ts`, `utils/padActions.ts`, `utils/keyActions.ts`.
- Directory: `directory/public/community-map.html` (`drawListCard`), `map-chrome.js` (generated). Ported to main on `dir-pages`.

## Measured
- Web, 4 000 aircraft live (test-web-map-pages, headless Edge): 100 rows in the DOM; a list update median ≈ 9.5 ms, of which
  the page (keys → 100 rows' HTML + bar) ≈ 0.4 ms. In the same page, setting + laying out 300 rows of the same markup 9.6 ms
  vs 100 rows 3.2 ms. NB headless Edge has no WebGL here, so the map falls back to Leaflet: 4 040 DOM markers and their
  `altText` dominate the main thread (≈ 1.3 s of every 4 s) — the map's, not the list's (see open items).
- Community map, 6 busy receivers (37 800 items, 15 000 aircraft), phone viewport: 100 list rows (was 300), 1 823 document
  elements (was 3 812); re-render 246 ms (was 299) at ×1 CPU.
- App: the pager at 4 000 rows, keys + view: 0.15 ms (page 1) / 0.23 ms (held, re-sorted) on the M5 (node); ≤ 100 ListRows mounted.

## Tests (11-30)
test_list_pages 79/79 · test-web-map-pages 18/18 (new) · test-web-avmsgs 30/30 (now pages through to the ceiling) ·
test-web-map-cards 238 + 377 + 9 · test-web-map-pad 51/52 — ④ "DOWN keeps the row in view" is a PRE-EXISTING flake: it failed
the same way on a v12-experimental page build (1 of 2 runs; this branch 2 of 3, passed alone) · test-web-avmap 90/91 (the
known 390 px card check) · avdata 28, airsea-standalone 19, map-shared 36, map-waterfall 43, map-landscape 257, map-leaks 7,
map-scope 23, digimap-cards 81, ism-map 89, map-card-close 70, navtex-map 50 · directory suites all green on V12 and main.

## RESUME HERE
- Open: the Leaflet fallback with thousands of aircraft (no-WebGL browsers) is heavy — separate from the list.
- Open: the app's paging has no on-device run yet (tsc clean; the logic is the shared, tested `ListPager`). Check on the
  1 GB phone and the Mac app: the bar, PageUp / PageDown, a two-stick pad's L / R, a map tap opening the row's page.
