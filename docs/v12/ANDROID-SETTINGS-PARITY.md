# Android server screen ↔ Setup page — settings parity (V12, 2026-11-03)

Stuart: *"does the android apps have the background decoder settings ported over? If not please port over all the new
settings including the background decoding settings that we've added since v12 has been testing"*.

**Answer on 2026-11-03: no.** Background Decoding and the gallery reached the Linux/Mac Setup page in beta3 (2026-10-22)
and the phone's server screen never heard of them. The engine on the phone (the same `local_sdr_shim.cpp`) could run them;
nothing told it to. This branch ports them, end to end, plus the other V12 settings that were missing.

- **Reference:** `android/app/src/main/cpp/vibe_setup_page.h` (the Setup page), `vibeserver/vibeserver_config.*` (the keys),
  `vibeserver/main.cpp` (how they are applied).
- **Android:** `src/screens/ServerModeScreen.tsx` (rendered by the main app's Server mode **and** VibeServer Lite),
  `src/services/vibeServer.ts` (the config sent), `VibeServerBoot.kt` (applies it on every start path: Start, crash
  restore, Lite, the private DAB scan engine), JNI in `vibe_localsdr_jni.cpp`.
- **The test:** `scripts/check-android-settings-parity.mjs` (in `run-tests.sh`) classifies **every** Setup-page control id
  (150). A new Setup control fails it until it is either ported (on the screen, sent, applied at boot) or listed as not
  ported with the reason.

"On Android?" means the setting is on the screen **and** the native side applies it — not merely drawn.

## ★★★ Background decoding and the gallery (priority 1) — PORTED

| Setting (Setup page words) | Config key | On Android? | Notes |
|---|---|---|---|
| Background Decoding (switch) | `RadioConfig::bgDecode` → `on` | **ports** (this branch) | RADIO SETTINGS → after WHEN NOBODY IS LISTENING, beside the power save (Setup: Radio tab, beside power save / hand-off). `components/BackgroundDecodingSetup.tsx`. |
| "When the last user leaves the server after [N]" | `bgDecode.waitMin` | **ports** | Same seven choices (1 min … 1 hour); a stored odd value is kept and shown. |
| Keep decoding stations still in range while listeners are on | `bgDecode.keepInRange` | **ports** | Absent = on, as the engine reads it. |
| Profile: Decodes — Stations on VFOs / ISM sensors on a whole band / AIS ships | `profiles[].ism`, `profiles[].ais` | **ports** | ISM/AIS offered only where the radio reaches them (by driver, `vibeserver/main.cpp`'s save rules), never on a locked radio, never when the owner switched ISM/AIS off. A saved profile the radio can no longer run stays visible with the reason. |
| ISM band | `profiles[].ism` | **ports** | Band **ids** from the engine (`vibeism::bands()`); the descriptive words are the Setup page's. |
| RF Centre | `profiles[].centre` | **ports** | Not drawn on a locked radio (its window is the lock). |
| VFO row: frequency → demodulator → decoder | `profiles[].vfos[] {hz, mode, dec}` | **ports** | Decoders come from the **engine's table** (`vibe::bg::decoders()` via `LocalSdrShim::backgroundCapsJson`), filtered by demodulator — no copy in the app. Band VFO picks a band from the engine's Band list; NDB skimmer greys frequency + demodulator. |
| Priority order (tier list) | order of `vfos[]` | **ports** | ▲ / ▼ keys (D-pad friendly — Lite runs on TV boxes); drawn where the Setup page draws it on a one-radio server (keep-in-range on, or locked). The phone serves one radio, so the multi-radio case never arises. |
| Cap / slot lines | (decoder slots) | **ports** | From "Decoders at once" or the engine's `decoderDefaultMax()`. |
| + Add another VFO | — | **ports** | Up to the engine's `kMaxVfos`, or the slots on a single radio with no contention. |
| + DSC watch | — | **ports** | Same arithmetic as the Setup page (`bgDscWatch`), hidden when DSC is switched off. |
| Background profile active between [00:00] - [00:00] (UTC) + server time | `profiles[].from/to` | **ports** | The phone's own local time is the server's. |
| Want to add another background decoding profile? | — | **ports** | Only under a profile that is not all day; up to `kMaxProfiles` (4). |
| ADS-B kept running note | (`adsbKeepRunning`) | **ports** | Same sentence, pointing at "Where listeners start". |
| Release-when-idle share-by-time note | `releaseWhenIdle` | **not ported** | "Let another program use this radio" does not exist on Android (no other app can take a USB radio the app holds), so the note has nothing to explain. |
| Save refused in the engine's words | (`vibe::bg::validate`) | **ports** | `LocalSdrShim::validateBackgroundDecoding` (new JNI): the sentence shows under the profiles as they are edited, and **Start refuses** those profiles with it — the Setup page refuses the save. |
| Gallery size [N] MB + free space | `ServerConfig::galleryMb` | **ports** | Maps and gallery → GALLERY STORAGE, at the top (Setup: Server tab, Sharing & maps → Maps and gallery; b100). Free space and what the gallery holds from `galleryDisk` (Kotlin). Default 100. |
| Everyone may see the gallery | `galleryPublic` | **ports** | Default on. |
| Maps and gallery → On the landing screen and the directory (and Where?) | `landingLinks`, `landingLinksWhere` | **ports** | beta98. Default maps+gallery, landing only. |
| Keep listeners' decodes in the gallery too | `gallerySaveLive` | **ports** | Default on. |
| (gallery directory, radio label, serial redaction) | — | **ports** | `VibeServerBoot` → `setGallery(files/gallery, …)`, label = SDR display name or the USB model, the USB serial kept out of every item (as `main.cpp`'s `gallerySerials`). |
| (private DAB scan engine) | `bgDecode` | — | `privateScanConfig` drops `bgDecode`: a scan never runs the owner's profiles. |
| **DX Scanner** (switch) — V12 2026-11-04 | `RadioConfig::dxScan` → `on` | **ports** | RADIO SETTINGS → WHEN NOBODY IS LISTENING, under Background Decoding (Setup: Radio tab, under Background Decoding). `components/DxScanSetup.tsx`; one JSON blob as the Setup page saves it. **Lite too** — the brief allowed Lite to ship without it, but the engine is the same shim and the benchmark's `dec_dxscan` row already makes a weak box sweep in smaller steps, so leaving it out would only take the feature away. Not drawn on an Icom. |
| **Share ADS-B with flight trackers** — V12 beta96 | `RadioConfig::adsbFeed` (serve, port, open, push, feeds) | **ports** | RADIO SETTINGS → SHARE ADS-B WITH FLIGHT TRACKERS (`components/AdsbFeedSetup.tsx`, `utils/adsbFeed.ts`); one JSON blob as the Setup page saves it; not drawn on an HF+ or an Icom. docs/v12/ADSB-FEED.md. |
| Aircraft feeds from other receivers (server-level sources) — V12 beta96 b96-sbsfeed | `aircraftFeeds` (feedFind, feedFmt, feedDir, feedAddr, feedPort, feedLabel, feedName, feedOffsite) | **ports** | SERVER SETTINGS → AIRCRAFT FEEDS FROM OTHER RECEIVERS (`components/AircraftFeedsSetup.tsx`, `utils/aircraftFeeds.ts`): list, TEST, REMOVE, + Add aircraft feed (the address + FIND; Advanced: TEST, ADD tests first, ADD ANYWAY — VibeLocalSDR.feedTest, beta96 follow-up FEED-TEST.md), the **Not at this site** tick (b96-2: `"offsite":true` on an ADS-B feed, an "off-site" tag in the list — docs/v12/RANGE-FEED.md), each source's live line; VibeServerBoot → `setAircraftFeeds` (the phone owns them; no front door). Off in Simple (LAN_ONLY_OFF). |
| Air & sea map limits — V12 beta96 b96-sbsfeed | `mapViewers`, `mapTimeMin` | **ports** | Maps and gallery → AIR & SEA MAP VIEWERS (`AirSeaMapLimits`; b100 — was its own section): Map viewers (default 20), Map time limit (minutes, 0 = none), the measured cost line, the viewers now; VibeServerBoot → `setAirSeaViewers`. |
| Share ADS-B: "only this server's own radios" (Beast output and each site) — V12 beta96 | `adsbShare.serveOwn` / `feeds[].own` (afServeOwn) | **not ported** | Not on the phone's card yet: with feed sources on the phone, its Beast output and pushes send its radio's aircraft AND its ADS-B feeds'. |
| DX Scanner: bands (FM and DAB / FM only / DAB only) | `dxScan.bands` | **ports** | Not offered on an Airspy HF+ (FM only — it cannot hold a DAB multiplex), as on the Setup page. |
| DX Scanner: start after nobody has listened for [N] | `dxScan.waitMin` | **ports** | The same seven choices; a stored odd value is kept and shown. Default 5 min. |
| DX Scanner: FM channel raster 100 / 50 kHz | `dxScan.raster` | **ports** | Only while FM is swept; with the hop count at the radio's rate. |
| DX Scanner: only the owner may view the DX Log | `dxScan.viewAdmin` | **ports** | Default off (open). |
| (DX scanner's log file) | — | **ports** | `VibeServerBoot` → `setDxLogFile(files/dxlog.json)` (main.cpp: `data/dxlog[-serial].json`). |
| (private DAB scan engine) | `dxScan` | — | `privateScanConfig` drops `dxScan` too. |

Applied: on every start (`VibeServerBoot.applyAndStart` — Start, crash restore, Lite). The settings screen is only shown
while the server is stopped, so "live" here is the next Start; the engine's tick picks a new profile up within two seconds.

## Everything else since V12 testing began

| Setting | Config key | On Android? | Notes |
|---|---|---|---|
| Modes and decoders tree (every decoder a switch, options under it) | `blockedModes` | ports (verified) | `BLOCKABLE` in step with the Setup page. |
| **Only what this radio can do** (modes, decoders, and the usage / VFO A/B / Raw IQ / impulse NB / FM defaults rows) | (`radioCaps`, `caps`) | **ports** (2026-11-05) | ONE function, `vibe_radio_caps.h`: the Setup page reads the door's `radioCaps` (from config) and the running radio's `caps` (`/vibeserver/hardware`); the phone asks the engine (`radioCapsFor`, JNI → `vibecaps::compute`) with its driver, USB model, direct sampling and converter. A hidden switch keeps its saved value. `check-android-settings-parity.mjs`, `test-setup-radio-caps.mjs`, `vibeserver/test-radio-caps.cpp`. |
| **Band, mode by mode (Auto / Always / Off)** | `blockedModes` `spotsband±<mode>` | **ports** (this branch) | Was "the setup page's alone". Now the `bandModes` node under Band; modes from the build's own registry (`DIGI_MODE_STYLE` — the server on this phone is this build). |
| LoRa: listen on every channel | `blockedModes` `lora+all` | ports (verified) | |
| DAB station-label scan | `dabScanLabels` | ports (verified) | Lite only, as decided (main app: always on). |
| AIS ship store | `blockedModes` `aisstore` | ports (verified) | |
| Region defaults of the owner's switches | (`regionJson`) | ports (verified) | `regionDefaults`, the owner's `+id` word kept. |
| Benchmark-tailored defaults (`defaultOff`) | (benchmark) | ports (verified) | `applyBench`; every switch it names is on the screen (never hidden). |
| Broadcast FM defaults (+ remember / return) | `fm*` | ports (verified) | `setVibeServerFmDefaults(cfg)` reads the flat keys. |
| Antenna port names | `antennaNames` | ports — **fixed** (this branch) | The screen called `NativeModules.VibeLocalSdrModule`, which does not exist (the module is `VibeLocalSDR`), so the radio's ports were never read and the names card never drew. Also the antenna switch's live apply and search. |
| ADS-B as the landing / keep it running | `landingAdsb`, `adsbKeepRunning` | ports (verified) | |
| ★ beta96 the landing map + keep-running modes (VDL2, ACARS, ACARS + VDL2, the VOR map, AIS, ADS-B) | `landingMap`, `landingModes`, `mapKeep` (+ the ADS-B pair mirrored) | ports | The screen's card (utils/keepRun.ts, the page's rule); the engine reads the three off the config JSON (`vsMapFromConfigJson`, no new JNI). docs/v12/KEEP-RUNNING.md. |
| ADS-B at 2.56 MS/s (RTL) | `adsb256` | ports (verified) | |
| ISM at 2.56 MS/s (RTL) | `ism256` | ports | V12 2026-11-16: the ADS-B switch's twin (MeshCom 433.175 beside LoRa APRS 433.775). |
| Change the sample rate when a mode needs it + the rate guard | `dabRateBoost` | ports (verified) | |
| VFO A/B | `vfoB` | ports (verified) | |
| Keep the spectrum sharp when zoomed in (zoom detail) | `zoomSpectrum` | ports (verified) | Default on; benchmark decides. |
| Icom IC-7300 (baud, CI-V, scope speed, tune lock, power on over CI-V, automatic power-off + delay) | `icom*` | ports (verified) | `check-icom-servermode.mjs`. `icomTuneLock` replaced `icomOwnerLock` (2026-11-04, default now OFF — the old key is not read); `icomPowerOn`, `icomAutoOff` and `icomOffDelayMin` (2026-11-05) reach the phone's server through `setIcomNext`. There are no RADIO ON / RADIO OFF buttons in the clients (2026-11-05); the owner's manual POWER ON / POWER OFF are on the Linux front door's radio list. `icomRfOpen` is gone from the phone (2026-11-04): an Icom's ATT/preamp/AGC/RF gain follow the SDRs' gain rules on the server. `icomPort` / `icomTtyOk` / `icomAudio` are Linux's (not ported — Android finds the radio and its audio itself). |
| **VibeAGC (SDRplay)** | `rspVibeAgc` | **ports** (this branch) | Drawn only for an RSP; new JNI `setRspVibeAgc`; Android's RSP driver is OpenRSP, so Automatic = on. |
| USRP options and FPGA image | `usrpClock/Time/DcOffset/IqBalance/RxBw` | **not ported** | No USRP on Android (UHD not built; `usrp_source.cpp` not in the app's CMakeLists). |
| Locked range (centre, rate, users) | `lockedCentre`, `lockedRate`, `maxUsers` | ports (verified) | Background decoding follows it (never moves a locked radio). |
| Chat / canned-chat translation | — | n/a | Not an owner setting on the Setup page. |
| Landing message / link | `landingMessage…` | ports (verified) | |
| **DAB band scan for the owner ("Scan all DAB blocks")** — on Linux it moved from the Setup page to SERVER ADMIN → DAB SCAN (2026-11-04) | — (bookmarks) | **ports** (this branch) | The engine's GET /vibeserver/dab-bandscan, on the running server or on the owner's radio in a private loopback engine (privateScanConfig) while the screen is up; progress, Cancel, each multiplex with its stations, "Use <block> as the landing block"; stations go to the bookmarks. Start waits for it. |
| Pause / remove a radio | (multi-radio) | not ported | A phone serves one radio; stopping the server is the pause. |

## Deliberately not ported (no dead controls — AGENTS.md)

| Setup page | Why not on Android |
|---|---|
| Sign-in, first-run claim | the screen is on the device itself |
| One-time setup code sign-in, its first admin password, Finish / remote access (beta96) | the page's door for setting a TV or phone up from another device; on the device itself the screen is the setup |
| Pocket Wi-Fi, hotspot, SSH, Wi-Fi country | Android owns its network |
| CPU governor | an app cannot set one |
| ~~Reduce Decoder Load when system gets warm~~ | **ported 2026-12-05** — see "b101 audit (12-05)" below |
| Hide DC spike (`dcRepair`), a shared dial's per-listener extras (`sharedExtras`) (b101) | not configurable on the phone yet: its engine keeps both ON (the Linux defaults); the page prunes them there (audit 12-05 item 7) |
| On tour's home box (`homeLocator`, b101) | a phone's home IS its place, which follows its moves (VibeTunnel.setTour); the On tour switch itself is ported (`publicOnTour`) |
| RX888 options / VibeAGC level | RX888 is 64-bit Linux only |
| Server port | the phone takes the first free port of 48000–48049 |
| Radio serials, per-radio PIN | one radio per phone; the server PIN covers it |
| Let another program use this radio | no other program can take a USB radio the app holds |
| USRP | not built for Android |
| External antenna switch setup | **ported, behind the same gate as the Setup page** (`ANT_SWITCH_SETUP` here, `SW_SETUP` there — both false since V11, Stuart 2026-10-10); flipping both to true is Stuart's call |
| Icom port / tty / audio device | Linux's; Android finds them itself |

## Ported in the second pass (Stuart, 2026-11-04: "all the ones currently in Linux go to android")

| Setting (Setup page words) | Config key | On Android? | Notes |
|---|---|---|---|
| Broadcast notch | `rfNotch` | **ports** | RADIO SETTINGS → SDRPLAY (`components/RspSetupCard`), only on models that have it; greyed under automatic notching. |
| DAB notch | `dabNotch` | **ports** | Not on the RSP1 or RSP2. |
| AM broadcast notch (RSPduo) | `rspAmNotch` | **ports** | RSPduo only. |
| HDR mode below 2 MHz (RSPdx family) | `rspHdr` | **ports** | RSPdx / dx-R2 only. |
| 24 MHz reference output (RSP2, RSPduo) | `rspExtRef` | **ports** | RSP2 / RSPduo only. |
| DAB through the API's decimation | `rspDabDecim` | **ports** | |
| Automatic RF gain | `rfAgc` | **ports** | |
| VibeAGC (SDRplay) | `rspVibeAgc` | **ports** | Now inside the card, in the Setup page's place. |
| Automatic notch filtering | `autoNotch` | **ports** | Only where the model has a notch. |
| Let listeners toggle the notches | `userNotch` | **ports** | Default on. |
| Use a separate IF AGC target for DAB + DAB AGC target | `dabAgcOverride`, `dabAgcTarget` | **ports** | − / + keys (D-pad), -60…-10, default on at -40. |
| IF AGC target + Lock the AGC target | `agcSet`, `agcSetLock` | **ports** | -72…-10, default -30 (SDRplay's own). |
| Aerial socket: Switch aerial by band + Only I may change the aerial | `antennaMap`, `antennaPortLocked` | **ports** | Only on a model with more than one socket; sent as antennaMap / antennaLocked (setRspAntennaMap / setAntennaLocked) when no external switch is set up. |
| Calibration (ppb) | `ppb` | **ports** | Airspy HF+ only; 0 = the radio's own flash calibration (never written as 0). |
| Impulse noise blanker | `nbWide` | **ports** | Off / Auto (below 30 MHz, default) / On; not on an Icom. |

Which rows a model has: the RSP's own hwinfo `radio` object, read while the server runs and remembered (`vs_rspcaps`),
else the model from its USB name, else everything — the Setup page's `rspCaps`, line for line (`services/rspCard.ts`).
All applied by `VibeServerBoot` before the radio opens, as `main.cpp` does, every value definite (new JNI
`setRspFrontEnd`, `setAhfPpb`).

★ Found on the way: `VibeServerBoot` read `rawIq`, `rawIqMax`, `rawIqLanMaxHz`, `nbWide` and `vfoB` through
`optString().toIntOrNull()`. The app's map arrives through `ReadableMap.toHashMap` (every number a Double) and
`optString(1.0)` is `"1.0"`, so on an ordinary Start those always fell back to their defaults — VFO B could not be switched
off and raw IQ never came on (a crash restore re-parses JSON where 1.0 is written "1", so only the ordinary path was
wrong). Now read as numbers; the parity check refuses the pattern.

## Left

- **No GAP rows.** Every Setup-page control is either on the phone (applied by the engine) or listed above as unable to
  work on Android, with why. `scripts/check-android-settings-parity.mjs` fails on any GAP row or any new unclassified
  control.
- Untested by hand on a device: compiled (Mac vibeserver; Android main app arm64 and Lite armeabi-v7a, Kotlin + native)
  and statically tested only.

## ★★★ b96-2 (2026-11-27) — on the phone's screen is not the same as on the phone's REMOTE page

Stuart: *"why cant i schedule satellite passes on the xcover?"* The XCover's remote Setup page showed Background Decoding
but no **Unattended satellite passes**. The phone's server screen had it (BackgroundDecodingSetup), the engine runs it (the
shim's `satPassTick`, the same housekeeping tick on every platform; orbit data from `vibe_localsdr_jni.cpp`'s daily fetch; the
owner's location through `setLocationJson`), and a page save already carried `satPasses` inside `bgDecode`. But the remote
page hides every control not in `vibe_android_setup.h`'s `controlTable()` (`androidPrune`), and nothing had a row for
`hwSatPass` / `spOn` / `spMinEl` / `spMeteor` / `spOrbcomm` / `spFirst` / `spBirds` / `spXpdr` — so the whole block was pruned.
The same check found two more: **When an update adds new modes** (`newModesPolOn/Off`) and **Not at this site** (`feedOffsite`).

- **Fixed:** rows added (satellite passes D_RADIO, Lite included; the other two beside their siblings).
- **The guard:** `check-android-settings-parity.mjs` §3b — every *ported* id must also be in the control table, unless the
  page hides it on a phone on purpose (`androidPrune`'s own list). Before the fix it named all 8.
- **Tests:** `test-setup-android-e2e.mjs` (block + groups + generated ticks visible on the pruned page; a save carries
  `satPasses` {on, 20°, Meteor} in `bgDecode` and the phone's page config hands it back) — 5 FAIL before, all pass after;
  `test-android-setup` (198 ids, each with its home in the page config).

## ★★★ b101 audit (2026-12-05) — Decode everything in range, the heat rule, and the guard (branch b101-android-setup)

| Setting (Setup page words) | Config key | On Android? | Notes |
|---|---|---|---|
| Decode everything in range — RF Centre, Sample rate, the tick, the grouped list, run-or-wait on a locked range | inside `bgDecode`: `everything`, `skip`, `famCentre`, `famRate`, `lockedWait` | **remote page** (a row in `vibe_android_setup.h`'s table, every radio but an Icom, Lite too) | Saved inside bgDecode, which settingsPatch writes whole; the shim runs it and answers `GET /vibeserver/bgplan` on the phone too. The app's own screen keeps the values untouched (services/bgDecode.ts) and has **no editor of its own yet** (→ built in b101-setup-parity, below). |
| Reduce Decoder Load when system gets warm + its temperature | `heatShed` (default off), `heatShedC` (default 90, 40–125) | **ports** | Screen: VibeServer Full → Decoders at once (`heatSource()` words the switch: `sensor` = the owner's °C; `status` = Android 11+'s thermal status, the number hidden; `none` = greyed). Remote page: Processor card (`heatOffer` reads `/vibeserver/hardware` `tempSensor` / `thermalStatus`). Engine: `LocalSdrShim::setHeatRule` ← `VibeServerBoot` on every start; `vibethermal::ruleReading` — a readable thermal zone wins, else SEVERE+ trips, MODERATE holds, LIGHT/NONE releases. |

**The guard:** `scripts/check-remote-keys.mjs` §6 now fails when a Setup-page control id is neither in the phone's
`controlTable()` nor in its `NOT_ON_ANDROID` list (with the reason). This is the check that would have caught both gaps.

### (superseded — see b101-setup-parity below) b101-android-setup
- Built: everything in the table above; tests `test-android-setup` (C++), `test-thermal` (ruleReading), `test-setup-android.mjs`
  (prune + heatOffer), `check-remote-keys.mjs` §6, `check-android-settings-parity.mjs` (12 unclassified ids classified).
- Not built: a native Decode-everything editor on ServerModeScreen; switches for `dcRepair` / `sharedExtras` (audit item 7);
  `antennaPorts` is set by the remote page but not kept by the screen or sent by Start (check-remote-keys' remaining failure —
  a Start may wipe it; belongs to the antenna-ports work).
- Needs a device: the heat rule on (a) a phone (expect `status`), (b) a TV box whose thermal zone an app may read (`sensor`),
  (c) Android 10 or older without one (`none`, greyed); Decode everything in range on the phone's remote page against a live
  RTL (the plan list fills from `/vibeserver/bgplan`).

## ★★★ b101-setup-parity (2026-12-05) — three-way parity: the Setup page ⇄ the phone's remote page ⇄ the phone's own screen

Stuart: *"The setup screens need full feature parity regardless if on the phone tv or web."* The TV runs the same
`ServerModeScreen` (Lite renders it verbatim; the main app on a TV too), so "phone" below means phone **and** TV.

| Setting (Setup page words) | Config key | Was | Now |
|---|---|---|---|
| Decode everything in range — RF centre, sample rate, the tick, groups (Enable all), stations, band × mode grid, cost / Not recommended, left out and why | inside `bgDecode`: `everything`, `skip`, `famCentre`, `famRate` | remote page only | **both**: `components/BgInRangeSetup.tsx` under Background decoding (every radio but an Icom); the plan comes from the engine itself — `LocalSdrShim::bgPlanJson` (same `planFromQuery` as `GET /vibeserver/bgplan`) via `VibeLocalSDR.bgPlan` / `getBgPlan()`; the ticks/groups/cost logic is the page's, lifted into `utils/bgInRange.ts` |
| Run them / wait until listeners leave (locked range) | `bgDecode.lockedWait` | screen had the question, page's wording/N differed | the page's question: "The decoders selected will use N VFOs…" plus the benchmark's advice |
| Antenna ports — in use, default, auto switch rows, return to default, HF+ Dual Port | `antennaPorts` (vs_antcover) | remote page only (screen kept it) | **both**: `components/AntennaPortsSetup.tsx` (state = `utils/antennaPorts.ts`, the page's antPortsState/Commit); the aerial's ranges/filters drawn one block per aerial, `[port]`-tagged, as the page's `antDetailBlocks` |
| (bug) the screen's aerial editor | `antennaRanges` / `antennaFilters` | **collapsed** the page's `[port]`-tagged rows into untagged ones on any edit | `AntennaBandsEditor port=` edits its own aerial's rows and carries every other row unchanged |
| Hide DC spike | `dcRepair` | page only (not on Android at all) | **both** + engine: `nativeSetDcSpikeRepair` ← VibeServerBoot (RTL/Airspy R2/HackRF/RSP — `D_HWSETUP`) |
| Noise reduction for older apps, and each listener's own noise blanker | `sharedExtras` | page only | **both** + engine: `nativeSetSharedExtras` (any radio not on a locked range) |
| DAB own station (as the benchmark says / on / off) | `dabOwnStation` | page only | **both** + engine: `nativeSetDabOwnStation` (−1..1); screen: under the DAB mode, the page's note (`utils/dabOwnStation.ts`) |
| Only this server's own radios (aircraft sharing) | `afServeOwn` + per-feed `own` | page only | **both** (`utils/adsbFeed.ts` = the page's afBlob) |
| Radio PIN | `radioPin` | listed "not ported" | it **is** the phone's server PIN (settingsPatch writes `pin`) — reclassified |
| Reduce decoder load when warm — server side | `heatShed` | `heatDefersHeavyWork` (vibe_admin.h) read only the sensor | uses `vibethermal::ruleReading`, so Android's thermal status counts there too |
| TV remote | — | four setup components used a plain `TextInput` (an Android 6 box traps D-pad focus) | `AdsbFeedSetup`, `AntennaSwitchSetup`, `AircraftFeedsSetup`, `AntennaBandsEditor` use `TvTextInput` |

**The guards.** `check-remote-keys.mjs` §6 (page ⇄ remote page; NOT_ON_ANDROID 46 → 42); `check-android-settings-parity.mjs`
§3c NEW (remote page ⇄ own screen: every `controlTable()` id is a `ports` row or a container with screen evidence; the
`REMOTE_ONLY` allow-list is empty); `serverSettingsMirror.ts` DEVICE_ONLY (own screen ⇄ page: 4 keys that are deliberately
device-only — protocol, keep-alive, admin password, .local name); `scripts/test_bg_in_range_native.ts` NEW (the page's own
functions run beside the TS modules: flows, ticks, groups, matrix, cost, advice, DAB own note, antenna ports state).

**Still not on Android (NOT_ON_ANDROID, 42), each impossible or meaningless there:** the claim / sign-in / setup-code doors
(the phone is set up on the phone), Windows auto-start, CPU governor, Pocket Wi-Fi/SSH, server port (fixed on Android),
the wide benchmark (≥ 8 MS/s radios do not run on Android), fps default, reachability / directory alias / public URL /
tunnel resume (the app runs its own tunnel and listing), battery resume (derived), home locator, serial ports and the Icom
Linux items, release-when-idle (Android lets nothing else take the dongle), RX888 and USRP (no Android driver),
`autoPpm` (the shim persists POST /vibeserver/autoppm; the page's checkbox is not wired live on Android — possible later).

### RESUME HERE (b101-setup-parity)
- Built and committed on `b101-setup-parity`: all of the table above.
- Not built: VibeServer **Simple** is a deliberately short screen (name, width, PIN, location) — not in scope; `autoPpm` on the
  phone's page (above).
- Needs a device: (1) phone — Background decoding → Decode everything in range on an RTL: the list fills, ticks stick after a
  Start, the run-or-wait question shows N; Antenna → an RSPdx/RSP2: ports, default, auto rows, return; edit an aerial's range
  and check the page still shows per-aerial blocks; Hide DC spike / older apps NR / DAB own station reach the engine (the page
  shows the same after a Start). (2) TV (Lite, D-pad only): reach every new control and the text boxes in aircraft sharing /
  antenna switch / aerial, and Start, with the remote. (3) laptop page on a phone server: the four new rows show, save, and
  the phone's screen shows the change.
