# DSC COAST STATIONS on the AIR & SEA map (V12, 2026-11-30)

Branch `dsc-coast` (from `rx888-play`). Stuart, 11-30, on the RX888's "decode everything" (DSC on 2187.5, 4207.5, 6312,
8414.5, 12577 and 16804.5 kHz): *"yes do the same as we do for the hfdl stations"*.

## RESUME HERE

- Built and wired: server (`vibe_dsc_coast.h`, `/vibeserver/gallery/dsc-coast.json`), web (AIR & SEA map), app
  (SDRScreen's AIR & SEA / shipping map, the standalone AIR & SEA map). Not done: the COMMUNITY map (main/directory) and
  the R36S handheld; neither shows HFDL ground stations from this table either.
- Tests: `vibeserver/test-dsc-coast.cpp`, `scripts/test_dsc_coast.ts`, plus new checks in `scripts/test-server-dsc.mjs`
  and `scripts/test-web-shipping-map.mjs` (see Tests below).
- Coast stations heard on Stuart's box that the lists do not place: 002299200 (Malta), 002349480 (UK), 003179000 (MID 317).
  They are listed as "not placed". To place one, add an `EXTRA` row to `scripts/gen-dsc-coast-table.py` from a public
  source, name the source in the comment, and regenerate.

## Why

Most HF DSC calls are TEST calls between a ship and a coast station, for example
`SAFETY TEST · to coast station 002241022 (Spain) · from 374270000 (Panama) · acknowledgement requested`. A test call
carries no position, so the DSC layer (positions sent in calls) stayed empty however many calls were heard. A coast
station has a published position, just as an HFDL ground station does.

## What the map shows

- **DSC COAST STATIONS** is a layer in the MARITIME group. On the AIR & SEA map its id is `dscst`; in the shipping
  composer it is `coast`. It is live while the DSC decoder runs (`liveOf('dsc')` makes `dsc` and `dscst` live, as
  `hfdl` makes `hfdl` and `hfdlst` live). Otherwise it shows what is stored, and it has no chip when nothing has been heard.
- **The marker** is a mast, HFDL STATIONS' shape, in the DSC coast teal `#4fd1c5`. It is faded once a day passes with no
  call. One mast is drawn for every coast station heard that the lists place. There is **no count cap**.
- **The card** shows:
  - MMSI, country and transmitter site.
  - Range and bearing in NM.
  - How the station was heard: *calling N×* (as the sender: its acknowledgements, tests and relays) and *called N×* (as
    the addressee: ships calling it).
  - The frequencies, and when it was last heard.
  - Its last 12 calls, marked ← (sent by it) or → (sent to it).
  - The ships it worked.
- **The SHIPS tab** has two sections:
  - **DSC COAST STATIONS**: every station heard, newest first. Unplaced ones are marked "not placed".
  - **SHIPS IN COAST-STATION CALLS — NO POSITION SENT**: each ship as `MMSI 257123000 · Norway · called Lyngby Radio` (or
    "called by …"). Tapping the row finds the coast station. No ship position is ever invented.
- **AIS ship rows**: an AIS ship row whose MMSI is in a coast-station call gets "DSC: called …" added. This is the link
  between the ship table and the coast stations.

## Server

- **Source.** The gallery is the source of truth, as for the NAVTEX map. `dscCoastJson` (in `local_sdr_shim.cpp`) works
  like this:
  - It walks `forEachLive("dsc")` for the day logs (slot `day-YYYYMMDD-<Hz>`). Distress and position items are skipped,
    because their calls are in the day log too.
  - It reads only the days the window reaches, and folds each line with `dsccoast::Fold`.
  - The line is `dsc::describe()`'s own text, and `parties()` reads exactly what that function writes.
    `test-dsc-coast` describes every synthetic call in the bench and reads it back.
- **Answer.**
  - Each station: `{now, since, calls, oldest, source, stations[{mmsi, name, site, lat, lon, country, iso, n, sent, recv, first, last, khz[], recent[], ships[]}], shipsAll, ships[{mmsi, country, t, n, khz, coast, coastName, coastCountry, by, line}]}`.
  - An unplaced station has no `lat`/`lon`.
  - `?since=` sets the window, as the other gallery maps do.
  - `"off":1` is returned where the owner blocked DSC.
- **Cache.** One cache entry per `since`. It is keyed on `Gallery::kindStamp("dsc")`, so another kind's saves do not
  invalidate it, and it has a TTL of 20 s to 5 min.
- **Bounded.**
  - A card keeps the last 12 calls.
  - The ship list is capped by the box's RAM share (`mapceil::rows(512, 2048, 65536)`), and the answer says "showing N"
    when it trims.
  - Stations are not capped: the published table has 273, and an unlisted one only comes from what was heard.

## The table (`vibe_dsc_coast_table.h`, generated)

- **Sources.**
  - The IMO GMDSS Master Plan, GMDSS.1/Circ.22 (30 July 2018): Annex 3 (MF DSC, Sea Area A2) and Annex 4 (HF DSC, Sea
    Areas A3/A4).
  - Plus `002570000` from the ITU's coast-station list (MARS, List IV: "Norwegian Coastal Radio, South", Rogaland site).
- **Size.** 273 stations, 270 placed.
- **Position.** Each station is placed at its DSC transmitter where the plan names one (for example Spain 002241022 at
  Trijueque (Tx), and Lyngby Radio at Varde (Tx)). Otherwise it uses the HF entry, then the MF Main station, then the
  first listed site.
- **Hand corrections.** `scripts/gen-dsc-coast-table.py` documents each one. They cover:
  - names that the PDF layout wraps over two lines;
  - Pacific US stations that the plan gives as east longitude;
  - Colombian positions written with º;
  - New Orleans (089°75') and Turbo (006°50'W), which are left unplaced.
- **Regenerate** with the commands in the generator's header.

## Tests (2026-11-30, Mac)

- `vibeserver/test-dsc-coast.cpp` — 39/39:
  - the table: sorted, unique, coast MMSIs only, on the globe, the stations Stuart heard;
  - all 16 synthetic calls read back exactly;
  - the fold: sender / addressee, last calls, ships, the window, an unlisted station unplaced, distress and ship-to-ship
    calls ignored;
  - the index line, the JSON with no `nan`, and 20 000 calls bounded.
- `scripts/test_dsc_coast.ts` — 30/30: sanitise, masts for placed stations only, 2 000 masts (no cap), the card, the
  lists, the AIS row link, the layer ids, the KEY.
- `scripts/test_shipping_map.ts` 61/61 and `scripts/test_live_maps.ts` 70/70: expectations updated for the layer.
- `test_airsea_standalone`, `test_airsea_viewer`, `test_psk_jtty_dsc_app`, `test_map_scope` and `test_dsc_channels`
  are unchanged and green.
- `scripts/test-server-dsc.mjs` (real server, synthetic clip): the clip's all-ships safety call is FROM coast station
  002570000. `dsc-coast.json` names it as the sender, placed from the list, with its line on the card. The distress alert
  adds no coast station and no ship.
- `scripts/test-web-shipping-map.mjs` (Edge, real server, seeded gallery): a DSC day log with calls to Lyngby Radio and
  to 002349480. Checked: the chip order, Lyngby's mast, no mast for the unlisted station, the SHIPS tab sections, "called
  Lyngby Radio", and the KEY.

Real signals: none yet on this branch. Stuart's RX888 gallery already holds day logs that name 10 coast stations; seven of
them are in the table.

### Follow-ups found while testing (11-30)
- `test-web-dsc` threw a page exception once the coast layer drew its masts. The cause was a Leaflet 1.9 canvas redraw
  that was queued when the AIR & SEA map closed while framing a far station. It ran on the removed renderer and failed in
  `Canvas._clear` ("reading 'save'"). Bisected to the coast items; the base client passes. Fixed in
  `web/client/src/mapChrome.ts`: at teardown, each renderer's `_clear` and `_draw` do nothing once its context is gone.
  After the fix `test-web-dsc` is 29/29. This only affects the Leaflet fallback; the GPU map is unaffected.
- `test-web-shipping-map`: 49/50. The one failure is "Humber's near-gale arrow drawn inside its amber area". It fails the
  same way with the coast seed removed, so it does not come from this branch; it belongs to the sea-areas sweep.
- `test-web-airsea-standalone` 19/19 and `test-server-dsc` 24/24 on the final build.
