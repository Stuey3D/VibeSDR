# PSK Reporter, WSPRnet and the ranking card (V12 beta90)

Stuart, 2026-11-21: an owner switch, OFF by default, that sends this server's digital spots to PSK Reporter under the
owner's callsign; a second switch for WSPR spots to WSPRnet; and the server's place in the receiver rankings shown in
the gallery. Branch `b90-report`.

The ranking idea is **M9PSY's**: he built PSK Reporter / WSPR rank fetching into UberSDR. Ours is our own code, written
from the two sources' public pages. Nothing of his was copied.

## RESUME HERE

- **Built and tested:** the reporter (server), all settings surfaces, the directory Worker's ranking round, the gallery
  card (web + app). Everything below "Tests" passes.
- **Not deployed, and must not be without Stuart:** the directory Worker (`directory/src/ranks.js`, the new `41 * * * *`
  cron, `/api/ranks`). Apply `directory/migrations/0011-ranks.sql` BEFORE deploying the Worker.
- **Never sent from a test:** nothing in this branch has sent a datagram to report.pskreporter.info or an upload to
  wsprnet.org. The first real send is the first time an owner switches it on, and needs checking by a person:
  1. PSK Reporter: switch on with a real callsign on a server hearing FT8, wait ~6 minutes, look the callsign up as a
     receiver on https://pskreporter.info/pskmap.html. If nothing appears, PSK Reporter's packet analyser on port 14739
     (see its developer page, "Testing") shows how a datagram was read — point `Config::pskPort` at 14739 for that one
     test, by hand.
  2. WSPRnet: with the second switch on, check https://www.wsprnet.org/olddb ("Show spots heard by" the callsign). The
     line format is the documented ALL_MEPT one, but WSPRnet's parser has only been read about, not run against.
- **Open questions for Stuart:** see the bottom of this file.

## What is sent (PSK Reporter)

Written from the developer page **https://pskreporter.info/pskdev.html** (read 2026-11-21). `test-spot-report` checks
our encoder byte for byte against that page's own complete example datagram and its "later in the session" datagram.

- **Transport:** IPFIX (RFC 5101 / 7011) over UDP to `report.pskreporter.info:4739`. One socket for the reporter's life,
  so every datagram has the same source port (the page asks for this).
- **Receiver record** (every datagram): receiverCallsign (the owner's), receiverLocator (the server's grid: the Setup
  page's locator, else worked out from its latitude and longitude; on Android, RECEIVER LOCATION), decoderSoftware
  `VibeServer <version>`, antennaInformation (the owner's text, else the radio's port name from `antennaNames`, else its
  antenna description).
- **Sender records:** senderCallsign, frequency (Hz, 4 bytes), sNR (1 byte), mode (ADIF name), informationSource = 1
  ("automatically extracted"), senderLocator (the station's own grid if it sent one, else empty), flowStartSeconds (the
  start of the slot it was heard in).
- **Our descriptors:** the page's fourth sender descriptor without iMD (we never send an IMD we did not measure), with
  our own template ids 0x5652 / 0x5653 (the page: "advisable to have distinct values"). IPFIX is self-describing; the
  page invites a descriptor that fits the software. → open question 2.
- **Descriptors** in the first three datagrams, then once an hour.
- **Sequence number** counts the data records sent (RFC 7011; the page: "the count of reports").
- **Modes:** only those with an ADIF name: FT8, FT4, JS8, WSPR, Q65, MSK144, PSK31, PSK63, FST4, FST4W, JT65, JT9.
  FT2 and JTTY have none yet and are not sent; CW (the skimmer) is not included.
- **Never anything about listeners.** The spots come from the decoders (`DecoderHost::emitSpot`, both a listener's run
  and background decoding); no record names who was listening, or whether anyone was.

### Batching (the page's rules)
- A batch every **5 minutes from when the reporter started, + 0–60 s** at first and + 0–30 s after each batch; never
  on the clock's minute ("must not be synchronized to the system clock").
- **Each call + band + mode at most once per batch** (the first record kept, a later locator taken). beta94: was each
  call — a station on two bands or modes in one batch lost the second; PSK Reporter's limit is per call + band + mode.
- **The same callsign + band + mode not again for an hour** (the page: "Ideally … once per hour if it has not
  'changed'. A change might be a move to a different band"). A new band is reported at once.
- A full batch splits into datagrams of at most **1400 bytes**, each carrying the receiver record.
- Bounded: 8000 waiting call|band|mode reports (beta94, was 2000; ~270 B each, ~4.3 MB at a full batch's peak), 16384
  entries in the repeat memory, 600 WSPR lines. What a full batch turns away is counted once per call|band|mode
  (`droppedHour` / `droppedTotal` in the status; the setup page's line says "dropped: N (queue full)").

## WSPRnet

Written from WSPRnet's upload form (https://www.wsprnet.org/olddb, "Upload your log!") and its published note
**https://www.wsprnet.org/automate.txt** ("How can I automate this?"): an HTTP POST (multipart) of a file element
`allmept` with `call` and `grid`, to `http://wsprnet.org/meptspots.php`. No account.

- **WSPR spots only**, each transmission once (callsign + slot), sent with the PSK Reporter batch.
- **Line format** (ALL_MEPT / ALL_WSPR, as QRP Labs AN002 also shows):
  `YYMMDD HHMM sync snr dt freqMHz call grid dBm drift`, e.g. `110101 0102   5 -21  0.3   10.140211  K1JT FN20 30 0`.
  `sync` is written as 5. We have no WSPR-program quality figure, and the parser's use of it is not documented.
  → open question 3.
- `digi::Spot` gained `dbm` and `drift` (set only by the WSPR engine).
- A failed upload (not 200) is said in words on the status line and kept **once** for the next batch.
- Our own small HTTP/1.1 client over a socket (`postHttp`), with deadlines of 10 s to connect and 20 s to answer. This
  is the same on the daemon and on Android, which has no curl.

## The status line

"412 spots sent to PSK Reporter in the last hour, last 16:40 · 37 WSPR spots sent to WSPRnet in the last hour, last 16:40".
- Each radio process writes `spotreport-<pid>.json` into the runtime directory (`handoffDir()`), and the setup page's
  config carries `spotReportStatus`, which is all of them added up (`aggregateStatus`, files under 2 h old).
- On Android the page's config carries the one process's line (JNI config handler). The phone's screen reads
  `GET /vibeserver/gallery/spotreport.json`, which gives counts and times only, every minute while the server runs.

## The ranking card

- **Directory Worker** (`directory/src/ranks.js`, hourly cron `41 * * * *`, D1 table `rank_mirror`):
  - **PSK Reporter:** one GET of https://www.pskreporter.info/cgi-bin/pskstats.pl. It reads the two tables by their
    variable names: `reportResult` ("Top Monitors by reports over last 24 hours") and `countryResult` ("Top Monitors by
    number of different countries reported"). Each has the top 50 a band, `{"callsign","day","week"}`; we read `day`.
  - **wspr.live:** one query of its public ClickHouse (`https://db1.wspr.live/?query=`, the only parameter it keeps). The
    query takes the last 24 hours and ranks receivers by unique transmitters heard, the top 100 a band. wspr.live's
    terms: free use as long as the results are free to everyone. A receiver only appears there if it uploads to WSPRnet,
    which is the second switch.
  - **Places use competition ranking** (ties share a place: 1, 2, 2, 4).
  - **Manners:** a clear User-Agent `VibeSDR-directory-ranks/1 (+https://vibesdr.net)` with no person's address, and
    compression asked for. There is at most one round in 50 minutes. A failure holds that source for 1 h, doubling to a
    day, and its last good copy keeps serving. A 200 that is not the page never replaces a good copy. Answers are
    capped at 4 MB.
  - **Storage:** the lookup is kept in buckets by the callsign's first character (about 40 rows and 40 writes an hour).
    `GET /api/ranks?call=G4ABC` returns that callsign's places only, with `psk`/`wspr` `{fetched, window, source,
    bands}`, cached for 15 minutes. `GET /api/ranks/status` gives the round's state in words.
- **Server:** with reporting on and a callsign, the reporter asks the directory hourly (+ 0–5 min) for its own callsign.
  The daemon asks through curl (`spotHttpGet`, no shell, 20 s, 64 KB cap); Android asks through VibeHttp. It keeps the
  last good answer and serves it at `GET /vibeserver/gallery/ranks.json`. That gives `{"on":false}` unless reporting is
  on, and the gallery's privacy switch covers it. The front door asks too, because it serves the gallery.
- **Card** (`src/utils/spotRanks.ts`, web + app): on page 1 of ALL, "G4ABC · PSK Reporter: No. 5 on 40 m for reports ·
  No. 2 on 60 m for countries · WSPR: No. 3 on 40 m (431 stations heard)". The second line names each source, its
  window and its age. There is nothing to press.
- The page's tables are **24-hour** figures, not the last hour, so the card says "last 24 hours". There is no "callsigns"
  ranking on the page; the two measures it has are reports and countries.

## The PSK REPORTER tab (12-10, replaces the web card)

Stuart's design, modelled on his UberSDR badge. A **PSK REPORTER** key in the gallery's kind row, drawn only while
`ranks.json` says `on`. Its drawing is a lazy chunk (`web/client/src/lazy/pskrTab.ts`); the rules are
`src/utils/pskrTab.ts` (`scripts/test-pskr-tab.mjs`). The app still shows the one-line card (`GalleryOverlay.tsx`).

- **Overall:** PSK Reporter's `All` row (directory `psk.all`). A directory that sends `top50` but no `all` means "not
  in the overall top 50". An older directory, with neither, falls back to the best band, and the tab says so.
- **Listed** (a band, or overall, in the top 50): the place, the step trend (▲/▼ against the previous snapshot), the
  day's direction (a move of one place either way counts as Stable), and a 24 h rank graph per band and measure. Overall
  also gets Start / Previous / Current (held for) / Best in 24 h.
- **Not listed:** no graph and **never a place**. The tab shows No. 50's 24 h figure ("Not in the top 50 · No. 50 has
  9,800 reports"). Overall, with **own totals** on (below): "Not in the top 50 · you: 58,551 reports · No. 50 has
  61,158 · 2,607 short", both PSK Reporter's figures. This server's own *sent* count is never shown (it restarts with
  the server). A band that left the list in the last 24 h is shown in red with when it left and its last place.
- Gaps in the history (more than 2.5× the usual spacing, or no new snapshot) and a history younger than 24 h are named.
- **Server, `vibe_spot_report.h`:**
  - **History:** each hourly fetch adds `{t, r: <the directory's answer>}`. It is kept 49 h (≤ 64 entries, ≤ 256 KB)
    in `<data dir>/pskr-rank-history.txt`, as lines `t\tcall\tbody`. Every radio process shares the file, and an
    answer identical to the newest is not added twice. It is served at `GET /vibeserver/gallery/ranks-history.json` as
    `{"on":true,"call","snaps":[…]}`, behind the same gallery gate as `ranks.json`. After a restart, the newest
    snapshot (if under 2 h old) stands in for `ranks.json` until the first fetch.
  - **Sent counts:** `ranks.json` now carries `sent: {since, bands: {band: {reports, countries}}, all}`. These are
    the reports this server sent in the last 24 h (hourly cells), counted only for batches that went out whole.
    Countries are distinct by the call's administration (`vibe_callsign_entity.h`). The file is
    `<data dir>/pskr-sent-24h.txt`, merged under `flock` by every process (counts add, countries union), and the
    front door reads it. PSK Reporter de-duplicates, so its own count of our reports can differ a little.
- **Directory, `ranks.js` (NOT DEPLOYED, Stuart's call):** it keeps the page's `All` row as `all`. Per band and for
  `all`, it publishes `top50: {reports, countries}`, the 50th entry's `day` figure, only where the list is full. It
  sends `psk` (with `top50`) even for a callsign that is not listed anywhere. Older servers and the app's card pass the
  new fields through or ignore them.

## Settings

| Where | Keys |
|---|---|
| `vibeserver.json` (ServerConfig, machine-level) | `pskrOn`, `pskrCall`, `pskrAntenna`, `wsprnetOn` (all off / empty by default) |
| Setup page | Server tab, **PSK Reporter** card (after the gallery); a pointer under Background Decoding on the radio tab. The save is refused in words when the switch is on with no callsign. |
| Android | `vibe_android_setup.h` table / pageConfig / settingsPatch; `serverSettingsMirror.ts`; ServerModeScreen **PSK REPORTER**; `nativeServerConfig`; VibeServerBoot → `VibeLocalSDR.setSpotReporting` (JNI) |
| Shim | `LocalSdrShim::setSpotReporting`, `setSpotReportStatusDir`, `setSpotReportFetcher` |

## Tests (what was run, how)

- `vibeserver/test-spot-report.cpp`: **59/59.** The IPFIX golden bytes against the page; our descriptors decoded by an
  independent reader in the test; batching and dedupe against a **local UDP socket on 127.0.0.1**; the timing, the
  descriptors, the sequence and the split; off and no-callsign; WSPRnet against a **local HTTP sink**; the status line,
  the aggregate, and the ranking (a fake fetcher).
- `vibeserver/test-config-pskr.cpp`: 5/5 (the config round trip, off by default).
- `directory/scripts/test-ranks.mjs`: **32/32.** Real SQLite with every migration, a fake network, and fixtures trimmed
  from the real answers (`directory/scripts/testdata/`, fetched once each on 2026-11-21).
- `scripts/test_spot_ranks.ts`: 8/8 (the card's words).
- `check-remote-keys` 470/470, `check-android-settings-parity` 193/193, `test-android-setup` + e2e green,
  `check-setup-page` green, `tsc` clean for our files. The only errors left are the existing `node:` types in
  handheld-ui/test and scripts/wefax-world.
- **Not run:** a real send to PSK Reporter or WSPRnet (by the rules, and see RESUME HERE). No live end-to-end through
  the full server binary: the binary builds, and the units are tested.

## Open questions for Stuart
1. **Deploy** the directory Worker (and apply migration 0011 first)?
2. **Tell PSK Reporter's maintainer (Philip Gladstone)** about a new reporting program, and about our sender descriptor
   (the page's fourth without iMD)? His page invites contact for software that does not fit the standard descriptors.
3. **WSPRnet's `sync` column:** written as 5. Check the first real upload on wsprnet.org/olddb.
4. Should CW skimmer spots go to PSK Reporter too? They are left out for now.

### 12-10 additions: reported bands, "currently sending", and the AMATEUR SPOTS tab

* **Exactly the bands this server reports.** `bgTick()` (local_sdr_shim.cpp) reads the effective background-decoding config
  (every radio's plan, "decode everything" included) and hands the bands of its spotting VFOs to
  `Reporter::setReportBands`. Each process writes them in its `spotreport-<pid>.json` status file; `ranks.json` carries the
  union as `reportBands` (low → high). The tab shows a card for every one of them, even with no data ("No reports in 24 h"),
  and no others. WSPR is filtered the same way. A note line lists the bands. An older server without `reportBands` keeps
  the old behaviour.
* **Currently sending** — `/vibeserver/gallery/pskr-rate.json`: reports a minute by mode, counted per WHOLE batch (one
  every 5 min). Window: the batches of the last 20 min over their span. Every radio process together, via the status
  files. The tab asks every 10 s at most (floored in code), only while it is open and the page is visible
  (`web/client/src/lazy/livePoll.ts`).
* **AMATEUR SPOTS** (the gallery's ft8 key, once DIGITAL SPOTS) — `vibe_spot_history.h`:
  * Spot summary cards (all ft8 / rttyskim items; cw / psk items from a skimmer or with a summary title) carry
    `Store::kSpotSum`. `gallery.json?nosum=1` leaves them out of every list, and `kinds` gains `"s"` (how many of each
    kind are summaries). An older client asks without nosum and sees the cards as before.
  * `/vibeserver/gallery/spots-live.json` — DECODING NOW: spots a minute and countries by mode over 10 min, read from the
    shared last-10 windows (`<gallery>/.shared/last10-*.state`, each spot once whichever radio heard it). Cached 5 s.
  * `/vibeserver/gallery/spots-history.json?since=` — the hourly cards' titles as rows of hour × band × mode label. Spots
    are summed; countries are the larger card's, so an hour's total is a floor ("≥").
  * The web tab draws the readout, the DIGI MODES MAP row and the history. The time range is the history's `since=`. The
    search matches band and mode words. A band row opens that hour's card.
  * The weather RTTY key (kind rtty) is unchanged.

### 12-10 Own totals: PSK Reporter's own 24 h figures for this server (opt-in)

Stuart approved this on 12-10: "It needs to get the actual rolling 24h figure from PSKR".

* **Where the figure comes from.** PSK Reporter's map page shows "58551 reports, 159 countries last 24 hours" for a
  receiver. It gets that from the query service with the map's own parameters:
  `https://retrieve.pskreporter.info/query?callback=doNothing&statistics=1&noactive=1&nolocator=1&flowStartSeconds=-300&rptlimit=1&receiverCallsign=CALL&appcontact=VibeSDR`.
  The JSONP answer carries `"rawReports":[{"last24hours":N,"lastweek":N}]` and
  `"countriesSeen":[{"last24hours":N,"lastweek":N}]` (the key order inside varies). These are PSK Reporter's own
  counts, the same ones as its top-50 tables, so the tab may set them against No. 50's.
  * `appcontact=VibeSDR` is a generic name, never a person's address.
* **What did not work (one query, 12-10 22:52 UTC).** The documented reception-report query
  (`receiverCallsign=…&flowStartSeconds=-86400&rronly=1&rptlimit=1000000`) was cut to exactly the last **1 hour**
  (1,133 records, one per sender). `rptlimit` makes no difference. A 24 h count cannot be built from it.
* **Size (measured 12-10 23:03 UTC).** **301,179 bytes on the wire** (gzip) and **1,592,485 bytes unpacked**.
  * Nearly all of it is `activeReceiver`, the list of every active monitor. The JSON path sends it even with
    `noactive=1`, and no documented parameter drops it.
  * The answer is **streamed**:
    * daemon: curl `--compressed`, 16 KB reads into `StatsScanner`.
    * Android: `VibeHttp.getStats` slides a 512-character window and returns only the two arrays.
  * The read stops at 6 MB unpacked.
* **Schedule.**
  * The first fetch is 2–12 minutes after the switch (or a start), then hourly + 0–10 min.
  * One fetch per machine: the shared file `<data dir>/pskr-own-24h.txt` is claimed under `flock` before the network
    call. A process that finds a try in the last 55 minutes (a restart included) uses that answer instead.
* **What is kept.** Only the totals and the fetch time: one line in that file. The answer itself is never stored.
  * Figures older than **24 h are deleted** from the file, never shown.
  * Switching the setting off removes the file.
* **`ranks.json` `"own"`.** Present only with the setting on:
  `{"attemptAt","fetched","reports24","countries24","reportsWeek","countriesWeek"}`.
  * The figures are sent only when they are this receiver name's, under 2 h old, and the last try worked.
  * Otherwise there are no figures: `"error"` (the failure in words) or `"staleSince"` says why.
  * The tab checks the 2 h limit again itself.
* **Tab** (`ownTotals`, `notListedLine`, `ownOnlyLine`, `ownSourceLines` in `src/utils/pskrTab.ts`).
  * Overall boxes only. PSK Reporter gives no per-band total for a receiver, so the band boxes are unchanged.
  * Listed: PSK Reporter's place and figure, unchanged.
  * Not listed: "Not in the top 50 · you: N · No. 50 has M · K short". "Short" is shown only when it is above 0, and
    never as a place.
  * No all-bands row yet: "You: N reports in the last 24 h" only.
  * Under the boxes: "Your totals: PSK Reporter, last 24 h, fetched HH:MM." and "Last week (PSK Reporter): …". When
    the figures are stale or failed: "… are unavailable: <why>".
* **Setting `pskrStatsOn`** (ServerConfig; OFF by default; needs `pskrOn`).
  * The Setup page's PSK Reporter card and the phone's PSK REPORTER card both read: **"Show this server's own
    24-hour totals from PSK Reporter"**.
  * The hint gives the hourly ask, the ~0.3 MB download (1.6 MB unpacked), and "Only the totals are kept, for 24 hours".
  * Plumbing: Android table + pageConfig + settingsPatch, `serverSettingsMirror`, `vibeServer.ts`, VibeServerBoot →
    `setSpotReporting(…, stats)`, and `LAN_ONLY_OFF_FALSE` (Simple mode turns it off).
* **Tests:**
  * `test-spot-report`: scanner, schedule, shared file, restart, stale, failed, 24 h delete, off.
  * `test-config-pskr`: round trip, off by default.
  * `test-android-setup` + e2e, `check-android-settings-parity`, `check-setup-page`, `check-remote-keys`.
  * `test-pskr-tab`: the words.
