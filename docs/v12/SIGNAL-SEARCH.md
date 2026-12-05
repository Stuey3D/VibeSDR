# Known-signal search with parameters (b101, 12-05)

Ask: Mac Ha (Discord 12-05) — "what are these labels … Is it possible to search them, say all WEFAX, then just click in
the list to tune? I tried to add bookmarks, but they show as duplicates". Stuart: "can we also add some parameters to the
search please".

## What is built
- `src/utils/signalSearch.ts` — ONE pure module, app + web:
  - `buildSignalIndex` — curated table (KNOWN_SIGNALS) + EVERY EiBi row (utility rows classed as the labels class them,
    on air or not; broadcasts merged per frequency+name with their times) + bookmarks (personal, server saved, learnt FM).
    One row a signal: an EiBi row within 1 kHz of a curated one joins it (schedule, full station name, ITU); a bookmark on
    a known signal (±1 kHz of its dial OR marker, nearest wins) is that row marked ★ with the bookmark's name.
  - `parseSignalQuery` — type words (`wefax`, `fax`, `rtty`, `navtex`, `dsc`, `voice`, `hfdl`, `cw`/`morse`, `time`,
    `digi`, `broadcast`/`bc`, `bookmark(s)`/`bm`/`★`), `mode:` / `type:` / `kind:` / `dec:` prefixes, `band:40m`,
    ranges (`4-9 MHz`, `4–9MHz`, `4000 to 9000 kHz`, `4..9`), ham bands by metres (`40m`, `20 m`), one frequency
    (`8.4M` = ±50 kHz, `4610` = ±2 kHz — half the last typed digit, floor 2 kHz), `on air` / `onair` / `now` / `live`.
    Bare numbers: under 30 = MHz, under 30 000 = kHz; the card's MHz unit takes < 2000 as MHz, its kHz unit ≥ 30 as kHz.
    `volmet` / `ssb` stay TEXT (so "volmet" lists VOLMET, not HFGCS/NAT). Anything else is free text (AND of words) over
    name, label, EiBi station, ITU, notes, mode and the frequency in kHz/MHz.
  - `signalFilter` merges chips (type, band, ON AIR NOW) with the typed parameters; `searchSignals` filters (always inside
    the radio's reach), counts per chip, groups by type then frequency, caps at 200 with "N of M".
  - PLAIN text (no parameter) keeps each client's old list (stations, bookmarks, band plan) and adds the known signals
    above it, dropping old rows shown here (`oldRowShownHere`: a ★ bookmark, an EiBi utility row). Any parameter → the
    known-signal list is the answer (band-plan matches stay when no type is chosen).
- `knownSignals.ts` — `mergeBookmarkLabels` inside `knownSignalList`: a bookmark on a known signal is ONE label (the
  bookmark's name; marker, dial, mode, decoder, preset kept; `bm` field). `eibiSignal` is the shared one-row builder.
- App: `FreqModal` Bookmarks tab — type chips (always), band chips + ON AIR NOW (once anything is asked), the hint
  line, grouped rows; a row → `onSignalTap` = SDRScreen `onKnownTap` (the label's path); plain bookmark / broadcast rows →
  `tuneBm` (passband, DAB). Chip rows are ONE D-pad row each (`rowOf` via `bmSlot(…, group)`). `SDRScreen` builds the
  index only while the card is open.
- Web: `main.ts initSearch` — the same, chips at the bottom of the (upward-floating) results list, sticky; focus on a chip
  keeps the list open; a keyboard press keeps its place on the chip row; rows → `knownTap` / `tuneTo`.
  CSS in `web/client/index.html` (`.sigChips`, `.sigChip`, `.sigHint`, `.sigGroup`). **web/client changed — build-web owed.**
- Copy: AboutOverlay b101 note; sdrTour `freq` card; web tutorial MENU card.

## Tests
- `scripts/test_signal_search.ts` — 49 (registered in run-tests.sh).
- `scripts/test_known_signals.ts` — 137 (+5 dedupe; was not registered — now is).
- test_nav_coverage, test_popup (10331), test_platformCopy, test_release_label, root tsc — clean.

## RESUME HERE
- Device checks owed: app on a phone (narrow card, chips wrap) + Apple TV/pad (Down passes a chip row in one press);
  web: type "wefax", click a row → tunes 4608.1 USB and opens WEFAX at 120 LPM; Tab into the chips; phone width.
- The app's EiBi list is already filtered to now (no times in its comment), so its EiBi rows all read ON AIR; servers'
  GET /stations rows carry times and show off-air rows with their times.
