// check-android-settings-parity.mjs — every owner setting the Linux/Mac Setup page offers is either ON the Android
// server screen (ServerModeScreen, which the main app's server mode AND VibeServer Lite render) or listed here as not
// ported, with the reason. docs/v12/ANDROID-SETTINGS-PARITY.md is the table in words; this is the table as a test.
//
// ★★★ WHY IT EXISTS (Stuart, 2026-11-03: "does the android apps have the background decoder settings ported over?").
//     They had not: Background Decoding and the gallery shipped on the Setup page in beta3 and the phone's screen never
//     heard of them — nothing failed, so nobody knew. Now a NEW Setup-page control fails this test until it is
//     classified: ported (with the Android evidence) or not (with why — AGENTS.md: no dead controls).
// ★ Static, like check-setup-page.mjs and check-icom-servermode.mjs: the app and Lite cannot be driven headless here.
//   For a "ports" row, the Android evidence must be present: the screen's own words or key for it, and — for a setting
//   the engine must apply — the key carried to the engine (vibeServer.ts) and applied by VibeServerBoot (every start
//   path: start, crash restore, Lite).
import fs from 'node:fs';
const read = (p) => fs.readFileSync(new URL(`../${p}`, import.meta.url), 'utf8');
const PAGE = read('android/app/src/main/cpp/vibe_setup_page.h');
const SCREEN = read('src/screens/ServerModeScreen.tsx')
  + read('src/components/BackgroundDecodingSetup.tsx') + read('src/components/BandLimitEditor.tsx')
  + read('src/components/AntennaBandsEditor.tsx') + read('src/components/IcomSetupCard.tsx') + read('src/services/icomRadio.ts')
  + read('src/components/RspSetupCard.tsx') + read('src/components/DxScanSetup.tsx') + read('src/components/AdsbFeedSetup.tsx')
  + read('src/components/AircraftFeedsSetup.tsx')
  + read('src/components/BgInRangeSetup.tsx') + read('src/components/AntennaPortsSetup.tsx');   // ★★★ b101-setup-parity
const VS = read('src/services/vibeServer.ts') + read('src/services/rspCard.ts');
const BOOT = read('android/app/src/main/java/com/vibesdr/app/VibeServerBoot.kt');
const KT = BOOT + read('android/app/src/main/java/com/vibesdr/app/VibeIcom.kt') + read('android/app/src/main/java/com/vibesdr/app/VibeTef.kt');   // ★★ b104 a TEF's two
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

/* The table. `ids`: the Setup page's control ids. ports: `screen` must appear in the screen (a key, a word);
 * `engine` (optional) must be in the config vibeServer.ts sends AND read by VibeServerBoot/VibeIcom (cfg.x("key")).
 * not: `why` — said in the doc too. */
const P = (ids, screen, engine) => ({ ids, status: 'ports', screen, engine });
const N = (ids, why) => ({ ids, status: 'not', why });
const TABLE = [
  // ── Pocket / Linux machine maintenance: the phone IS the machine and has its own screens for these ──
  N(['tefPort', 'tefAudioPick', 'tefAudio', 'tefLiveVol', 'tefInput', 'tefMixerVal', 'tefTuneTo', 'tefTuneLock', 'tefModeAuto', 'tefModeManual', 'tefLevelRanges', 'tefLevelMode', 'tefLevelCal', 'tefClipGuard'], 'a TEF6686 receiver\'s onboarding (b103): a USB serial port + a soundcard line-in on a Linux/Mac server; on Android (b104) the port and the input are the USB devices the phone hands over, its level is Android\'s, and the owner lock is owed'),
  // ★★ b104 a TEF6686 served from Android (VibeTef.kt): its two start settings on the screen's TEF6686 card
  P(['tefDeemph'], 'DE-EMPHASIS (FM)', 'tefDeemph'),
  P(['tefAgc'], 'RF AGC THRESHOLD', 'tefAgc'),
  N(['claimPass', 'claimPass2', 'claimPin', 'pass', 'adminLapsePass'], 'the Setup page\'s own sign-in and first-run claim; the phone\'s screen is on the device itself'),
  // ★★★ beta96 b96-serverchoice: the one-time SETUP CODE sign-in (vibe_setup_code.h) — the page's door for setting a TV / phone up from
  //     another device; on the device itself the phone's screen IS the setup (and sets the admin password and remote access there).
  N(['setupCode', 'codePw', 'codePw2', 'codeRemote'], 'the one-time setup code\'s sign-in, first admin password and Finish (remote access) — the page\'s door for setting a TV or phone up from another device; on the device the screen itself is the setup and sets these'),
  N(['wifiIgnore', 'apSsid', 'apPsk', 'wifiCountry', 'sshPass', 'sshPass2'], 'Pocket (Pi image) Wi-Fi, hotspot and SSH — Android owns its own network'),
  N(['winAutoOn'], 'Start with Windows — a Windows server\'s own Scheduled Task / sign-in list; the card shows only on Windows'),
  // ★★★ b101-setup-parity (Stuart 12-05: full Setup parity) DAB own station — the screen's modes tree, under DAB (dabOwn node)
  P(['dabOwnStation'], 'DAB: each listener their own station', 'dabOwnStation'),
  N(['cpuGovernor'], 'Linux cpufreq governor — an Android app cannot set one'),
  // ★★★ b101 the owner's heat rule (Setup › CPU, beside the governor) — PORTED 12-05 (audit item 2): the screen's DECODERS AT ONCE
  //     card, VibeServerBoot's setHeatRule. It reads the CPU sensor where Android lets an app read one (TV boxes, older
  //     phones), else Android 11+'s own thermal status (vibethermal::ruleReading) — the switch and the page say which, and
  //     grey it where neither exists (heatSource "none").
  P(['heatShed', 'heatShedC'], 'Reduce decoder load when the device gets warm', 'heatShed'),
  N(['benchWideRadio', 'benchWideRate'], 'the WIDE benchmark\'s radio and rate (V12 2026-11-18): only the desktop server offers one (vibeserver/main.cpp vsWideOffer → wideOffer); the phone\'s server never does, so the Setup page hides the card there too — the phone\'s screen still shows a wide result\'s lines if one is ever sent (benchProfileBlocks)'),
  // ★★ V12 auto-PPM (vibe_afc.h): on by default; on the phone its switch, line, Reset and Turn off are the radio menu's (the app's
  //    hardware panel and the web page — hwinfo `afc`), and the switch is kept in the radio's store beside the bookmarks, as the
  //    R36S keeps it; the server screen has no row of its own.
  N(['autoPpm'], 'auto-PPM is on by default; its switch, line, Reset and Turn off live in the radio menu (hwinfo afc), kept beside the bookmarks'),
  // ★★ V12 2026-11-12 how listeners reach it: the phone's server can only register a Cloudflare tunnel (VibeTunnel.kt
  //    sends kind:"tunnel"; there is no address box), so the three-way choice and the alias opt-out cannot work there.
  N(['reachAuto', 'reachOwn', 'reachHttps', 'dirAlias'], 'the phone server is always the Automatic tunnel (VibeTunnel.kt) — an own address and the vibesdr.net alias opt-out need a direct listing it cannot make'),
  // ★★ V12 beta96 an "ADS-B Beast feed (from another receiver)" radio: the phone serves the one radio it holds; a radio with
  //    no hardware beside it is a desktop server's (Stuart 11-26 — the Lenovo reading a PiAware Pi on the LAN)
  // ★★ V12 beta96 SERVER-LEVEL AIRCRAFT FEED SOURCES (vibe_feeds.h) — the screen's AIRCRAFT FEEDS card (components/AircraftFeedsSetup),
  //    VibeServerBoot's setAircraftFeeds; the Beast output's own-only switch rides the phone's one adsbFeed blob
  P(['feedFind', 'feedFmt', 'feedDir', 'feedAddr', 'feedPort', 'feedLabel', 'feedName', 'feedOffsite'], 'Add aircraft feed', 'aircraftFeeds'),   // ★★ b96-2 feedOffsite: "Not at this site"
  // ★★★ b101-setup-parity the Beast output's own-only switch (and each site's) — inside the phone's one adsbFeed blob
  P(['afServeOwn'], 'Only this server\\u2019s own radios (not its feeds)', 'adsbFeed'),
  // ★★ V12 beta96 the standalone AIR & SEA map's limits — the screen's AIR & SEA MAP card (AirSeaMapLimits), setAirSeaViewers
  P(['mapViewers', 'mapTimeMin'], 'Map viewers', 'mapViewers'),
  // ★★ b101 LIVE NOW's limit (vibe_gallery_live.h) — the same card's "Live gallery viewers" (AirSeaMapLimits), setGalleryLiveViewers
  P(['galleryLiveViewers'], 'Live gallery viewers', 'galleryLiveViewers'),
  N(['srvPort'], 'the phone takes the first free port of 48000-48049 itself (one VibeServer per device)'),
  N(['rtlSerialNow', 'serialA', 'serialB'], 'radio serials that tell several radios apart on one box — a phone serves one radio'),
  // ★★★ b101-setup-parity the page's radio PIN IS the phone's server PIN on a phone (settingsPatch writes it as "pin")
  P(['radioPin', 'radioPinClear'], 'K.pin', 'pin'),
  N(['releaseWhenIdle'], '"Let another program use this radio" — on Android no other program can take a USB radio the app holds, so it would be a dead control'),
  N(['rx888Ppm'], 'RX888 — a USB 3 FX3 radio served by rx888_source on Linux only; it is not in the app\'s CMakeLists, so no RX888 can be served from a phone'),
  // ★★★ b101-bg-in-range DECODE EVERYTHING IN RANGE (every radio but an Icom): on the phone it is edited on the REMOTE Setup page
  //     (vibe_android_setup.h's table — check-remote-keys holds it there); the app's own screen carries the values inside
  //     bgDecode untouched (services/bgDecode.ts "not edited in the app") and the engine runs them (the shim, /vibeserver/bgplan).
  // ★★★ b101-setup-parity (Stuart 12-05) now ON the screen too: components/BgInRangeSetup (the page's logic, utils/bgInRange.ts; the
  //     plan from the engine through JNI — LocalSdrShim::bgPlanJson), the run-or-wait question BackgroundDecodingSetup's own
  P(['bgEverything', 'bgFamCentre', 'bgFamRate'], 'Decode everything in range', 'bgDecode'),
  P(['bgLockedRun', 'bgLockedWait'], 'Wait until listeners leave', 'bgDecode'),
  // ★★ b101 ON TOUR — the switch is the screen's publicOnTour (VibeTunnel.setTour); the home box is not offered: a phone's home IS its place
  P(['onTour'], 'K.publicOnTour'),
  N(['homeLocator'], 'On tour\'s home box (b101) — a phone\'s home is its RECEIVER LOCATION, which follows its moves; VibeTunnel sends that place as home, so a typed home would be a second, disagreeing answer'),
  // ★ b101 the Antenna ports card (coverage / preference / auto) — on the remote Setup page only (table row antAuto…)
  // ★★★ b101-setup-parity the Antenna ports card on the screen too (components/AntennaPortsSetup, utils/antennaPorts.ts)
  P(['antAuto', 'antReturn', 'antHfDual'], 'Auto switch antenna based on frequency range', 'antennaPorts'),
  // ★★ b101 display/CPU extras the phone's engine keeps at their defaults (audit item 7)
  // ★★★ b101-setup-parity (were audit 12-05 item 7) — the ZOOM DETAIL group's two new cards; VibeServerBoot setDcSpikeRepair / setSharedExtras
  P(['dcRepair'], 'Hide DC spike', 'dcRepair'),
  P(['sharedExtras'], 'Noise reduction for older apps, and each listener', 'sharedExtras'),
  N(['rx888AgcTarget'], 'RX888 VibeAGC level — the RX888 is served by rx888_source on 64-bit Linux only; it is not in the app\'s CMakeLists, so no RX888 can be served from a phone'),
  N(['autoStepDown'], 'RX888/USRP have no Android driver — "drop to a lower rate automatically" (b101) is drawn only on the RX888 and USRP cards'),
  N(['usrpRxBw', 'usrpImgName', 'usrpImgFile'], 'USRP — UHD is not built for Android (usrp_source.cpp is not in the app\'s CMakeLists); no USRP can be served from a phone'),
  // ★ the external antenna switch: ported (components/AntennaSwitchSetup) behind the SAME gate as the Setup page's
  //   (SW_SETUP there, ANT_SWITCH_SETUP here — both false since V11, Stuart 2026-10-10; a configured switch still shows)
  P(['swYes', 'swNo', 'swBroker', 'swUser', 'swPass', 'swLocked'], 'AntennaSwitchSetup', 'antennaSwitch'),
  N(['icomPort', 'icomTtyOk', 'icomAudio'], 'an Icom\'s serial port, tty permission and audio device are Linux\'s; Android finds the Icom on USB and its audio itself (ICOM_PHONE_KEYS)'),

  // ── SERVER ──
  P(['mdns', 'name'], 'K.advertise'),
  P(['place', 'country', 'locator', 'lat', 'lon', 'locFollow'], 'RECEIVER LOCATION'),
  P(['dirList', 'dirName', 'dirPublicUrl', 'tunnelResume', 'dirShareSec'], 'ADVERTISE ON VIBESDR.NET'),
  P(['batteryPauseAt', 'batteryResumeAt'], 'batteryPauseAt', 'batteryPauseAt'),
  P(['landingMessage', 'landingLinkUrl', 'landingLinkLabel'], "title: 'Landing screen message'", 'landingMessage'),
  P(['otherServers'], 'Other servers you host', 'otherServers'),   // ★★★ "Other servers I host"
  P(['trustedProxies'], "title: 'Connections', body: vs ? (<>{secBody_proxy}", 'trustedProxies'),   // ★★ b100 the CONNECTIONS card (Stuart 11-30)
  P(['maxRadiosPerIp'], 'oneRadioPerIp', 'oneRadioPerIp'),
  P(['decoderMax'], 'DECODERS', 'decoderMax'),
  P(['rttySkimWorkers'], 'RTTY skimmer', 'rttySkimWorkers'),   // ★ V12 the RTTY skimmer's search workers, under DECODERS
  P(['galleryMb'], 'Gallery size', 'galleryMb'),
  P(['galleryPublic'], 'Everyone may see the gallery', 'galleryPublic'),
  P(['gallerySaveLive'], 'Keep listeners', 'gallerySaveLive'),
  // ★★ V12 beta94 the VibeSDR COMMUNITY MAP (docs/v12/COMMUNITY-MAP.md): the screen's COMMUNITY MAP card (switch + the modes left
  //    out, communityOff), VibeServerBoot's setCommunityMap
  P(['communityMap'], 'COMMUNITY MAP', 'communityMap'),
  // ★★ V12 beta98 maps + gallery on the landing screen / the directory: the screen's card, VibeServerBoot's setLandingLinks
  P(['landingLinks'], 'SHOW MAPS AND GALLERY ON THE LANDING SCREEN AND DIRECTORY?', 'landingLinks'),
  P(['landingLinksWhere'], 'WHERE?', 'landingLinksWhere'),
  // ★ V12 beta90 PSK Reporter / WSPRnet / the DMR ID lookup — the screen's PSK REPORTER card, VibeServerBoot's keys
  P(['pskrOn'], 'Send this server', 'pskrOn'),
  P(['pskrCall'], 'Receiver name (required)', 'pskrCall'),   // ★ 11-21: the receiver's NAME (any PSK Reporter name), not only a callsign
  P(['pskrAntenna'], 'Antenna (blank', 'pskrAntenna'),
  P(['wsprnetOn'], 'Also send WSPR spots to WSPRnet', 'wsprnetOn'),
  P(['wsprnetCall'], 'Callsign for WSPRnet', 'wsprnetCall'),   // ★ 11-21 WSPRnet's own callsign
  P(['pskrStatsOn'], 'own 24-hour totals from PSK Reporter', 'pskrStatsOn'),   // ★★ 12-10 PSK Reporter's own 24 h totals
  P(['dmrIdLookup'], 'Show callsigns for DMR IDs', 'dmrIdLookup'),
  P(['uncompressed'], 'UNCOMPRESSED AUDIO', 'uncompressedAudio'),
  // ── RADIO ──
  P(['radioName'], 'SDR DISPLAY NAME', 'radioLabel'),
  P(['users'], 'HOW MANY LISTENERS', 'maxUsers'),
  P(['askFirst'], 'askFirst', 'askBeforeTuning'),
  P(['lockFreq'], 'lockedCentre', 'lockedCentre'),
  P(['zoomSpectrum'], 'ZOOM DETAIL', 'zoomSpectrum'),
  P(['icomBaud', 'icomCiv', 'icomScopeSpeed', 'icomTuneLock', 'icomPowerOn', 'icomAutoOff', 'icomOffDelayMin'], 'ICOM_PHONE_KEYS', 'icomBaud'),
  P(['antenna'], 'ANTENNA', 'antennaIcon'),
  P(['antRangePreset', 'antFilterPreset'], 'AntennaBandsEditor', 'antennaRanges'),
  P(['adsbLandOn'], 'landingAdsb', 'landingAdsb'),
  P(['adsbKeep'], 'adsbKeep', 'adsbKeepRunning'),
  // ★★★ beta96 the landing map + keep-running modes (utils/keepRun.ts on the screen; the engine reads them off the config)
  P(['mapLandOn', 'mapLandWhich'], 'landingMap', 'landingMap'),
  // ★★★ b96-bgsplit keep-running became BACKGROUND DECODING (its own choice); the landing is one choice of three
  P(['bgKindManual', 'bgKindWhole'], 'BACKGROUND DECODING', 'bgMode'),
  P(['landKindPlain', 'landKindDab', 'landKindMap'], 'WHERE LISTENERS START', 'landingMap'),
  P(['radioUseGeneral', 'radioUseSingle', 'singlePick'], 'RADIO USE', 'singleMode'),
  // ★ the Setup page's Operating mode tile (Single use) keeps its tuning arrangement — the app's RADIO USE row sits beside
  //   its own unlocked / locked choice (radioUse), so nothing extra is needed there
  N(['singleWindow'], 'the Setup page\'s Single use tile carries the radio\'s tuning (unlocked / locked) beneath it; the app\'s server screen already shows its own unlocked / locked choice beside RADIO USE'),
  // ★★★ beta96 new modes (b96-newmodes, docs/v12/NEW-MODES-OFF.md): the policy is a word in blockedModes ("newmodes@on|off");
  //    the screen's Modes card has the same pair (utils/newModes.ts setPolicy), the engine reads it off blockedModes
  P(['newModesPolOn', 'newModesPolOff'], 'When an update adds new modes', 'blockedModes'),
  P(['dabLandOn', 'dabLandBlock', 'dabLandStation'], 'landingDabCh', 'landingDabChannel'),
  P(['landingFreq', 'demodMode'], 'WHERE LISTENERS START', { sent: 'centerFreq: landingHz', applied: 'setVibeServerLanding(centerFreq, mode)' }),
  P(['fmDeemph', 'fmStereo', 'fmIms', 'fmCeq', 'fmAutoBw', 'fmNb', 'fmReturn', 'fmRemember'], 'BROADCAST FM DEFAULTS', { sent: 'fmDefaultsKeys(cfg.fmDefaults', applied: 'setVibeServerFmDefaults(cfg.toString())' }),
  P(['sessionLimit', 'sessionLimitMode'], "key: 'timeLimit', title: secBody_vfoB ? 'Time limit and VFO A/B' : 'Time limit per listener'", 'sessionLimitSoft'),   // ★ b100 LISTENER OPTIONS
  P(['idleKick'], 'IDLE LISTENERS', 'idleKickMin'),
  P(['rawIqOn', 'rawIqLan', 'rawIqStreams', 'rawIqLocalOnly'], 'RAW IQ OUT', 'rawIqLanMaxHz'),
  P(['vfoB'], 'K.vfoB', 'vfoB'),
  P(['gainRestSlider', 'gainRest', 'gainRestLock', 'rtlAgc', 'gainAgcLock'], 'restGain', 'restGain'),
  P(['gainPick', 'gainCurve', 'gainMaxSlider', 'gainMax', 'gainIfSlider', 'gainIfMax', 'gainSplitSlider', 'gainIfBw',
     'gainAspLock', 'gainLock', 'bandCopyFrom'], "title: 'Gain limits'", 'gainLimits'),
  P(['allowPick', 'allowLo', 'allowHi', 'blockPick', 'blockLo', 'blockHi'], "title: 'Where listeners may tune'", 'allowRanges'),
  P(['dabScanLabels'], 'dabScanLabels', 'dabScanLabels'),
  P(['rate', 'rateLock'], 'CAPTURE WIDTH', 'rateLock'),
  P(['maxFps'], "title: 'Frame rate'", 'maxFftRate'),   // ★ beta96 b96-setupux: the section was WATERFALL RATE
  N(['setupCode', 'codePw', 'codePw2', 'codeRemote'], 'beta96 first-time REMOTE SETUP on the page itself (the one-time code, the first admin password typed twice, the remote-access tick at Finish) — the way IN, not a setting; the phone\'s side is SetupElsewhereScreen'),
  N(['fpsDefault'], 'the machine\'s frame rate for every radio (beta96) — a phone serves one radio, so its one rate (the Frame rate section, maxFps above) IS the server\'s'),
  P(['dabRateBoost'], 'dabRateBoost', 'dabRateBoost'),
  P(['adsb256'], 'adsb256', 'adsb256'),
  P(['ism256'], 'ism256', 'ism256'),   // ★ V12 ISM at 2.56 MS/s (RTL)
  P(['biasT'], 'BIAS-T', 'biasT'),
  P(['ppm'], 'FREQUENCY CORRECTION', 'ppm'),
  P(['convLo', 'convDown', 'convHi'], 'CONVERTER IN FRONT OF THE RADIO', 'converterOffsetHz'),
  P(['autoDs', 'autoDsBelow'], 'DIRECT SAMPLING (HF)', 'autoDirectSampling'),
  P(['spectrogram'], 'spectrogram', 'spectrogram'),
  P(['idleGrace'], 'Power down the radio', 'idleGraceSec'),
  // ── ★★★ V12 BACKGROUND DECODING (the reason this test exists) ──
  P(['bgOn', 'bgWait', 'bgKeepInRange'], 'Background Decoding', 'bgDecode'),
  // ★★ V12 beta90 unattended satellite passes — inside the same bgDecode JSON ("satPasses"), BackgroundDecodingSetup's own section
  P(['spOn', 'spMinEl'], 'Unattended satellite passes', 'bgDecode'),
  // ★★★ beta94 the Meteor / ORBCOMM groups and their priority — the same JSON, BackgroundDecodingSetup's "Satellite passes"
  P(['spMeteor', 'spOrbcomm', 'spFirst'], 'Satellite passes', 'bgDecode'),
  P(['spSkim', 'spSkimMode', 'spSkimIq'], 'Skim transponder digital modes', 'bgDecode'),
  // ★★★ V12 the idle DX scanner (components/DxScanSetup) — one JSON blob, RadioConfig::dxScan; Lite too (the same engine)
  P(['dxOn', 'dxWait', 'dxBands', 'dxRaster', 'dxOirt', 'dxExt', 'dxViewAdmin'], 'Only the owner may view the DX Log', 'dxScan'),
  // ★★ V12 beta96 share ADS-B with flight trackers (components/AdsbFeedSetup) — one JSON blob, RadioConfig::adsbFeed
  P(['afServe', 'afPort', 'afOpen', 'afPush'], 'SHARE ADS-B WITH FLIGHT TRACKERS', 'adsbFeed'),
  P(['rspVibeAgc'], 'VibeAGC (SDRplay)', 'rspVibeAgc'),
  P(['nbWide'], "title: 'Impulse noise blanker'", 'nbWide'),   // ★ b100 its own section in HARDWARE & DISPLAY
  // ── the SDRplay card (Stuart 2026-11-04: "all the ones currently in Linux go to android") and the HF+ calibration ──
  P(['rfNotch'], 'Broadcast notch', 'rfNotch'),
  P(['dabNotch'], 'DAB notch', 'dabNotch'),
  P(['rspAmNotch'], 'AM broadcast notch (RSPduo)', 'rspAmNotch'),
  P(['rspHdr'], 'HDR mode below 2 MHz (RSPdx family)', 'rspHdr'),
  P(['rspExtRef'], '24 MHz reference output (RSP2, RSPduo)', 'rspExtRef'),
  P(['rspDabDecim'], 'decimation (flat ensemble)', 'rspDabDecim'),
  P(['rfAgc'], 'Automatic RF gain', 'rfAgc'),
  P(['autoNotch'], 'Automatic notch filtering', 'autoNotch'),
  P(['userNotch'], 'Let listeners toggle the notches', 'userNotch'),
  P(['dabAgcOverride', 'dabAgcTarget'], 'Use a separate IF AGC target for DAB', 'dabAgcTarget'),
  P(['agcSet', 'agcSetLock'], 'Lock the AGC target', 'agcSetLock'),
  P(['antennaMap', 'antennaPortLocked'], 'Switch aerial by band', { sent: 'antennaLocked: live.current.rspCard.antennaPortLocked', applied: 'cfg.s("antennaMap")' }),
  P(['ppb'], 'CALIBRATION (PPB)', 'ppb'),
  // ── ★★ beta88: rows the Setup page draws ONLY on a phone (.androidOnly) — the phone's own settings, for the remote page ──
  P(['androidWebServer'], 'Serve the web client', 'webServer'),
  P(['androidTunerBw'], 'K.tunerBwAuto', 'tunerBwAuto'),
  P(['androidDsFixed'], 'K.directSampling', 'directSampling'),
  P(['androidConvInLo'], 'K.convLoMhz', 'converterInputLoHz'),
];

console.log('Android server screen ↔ the Setup page\'s settings');

// ── 1. every control id the Setup page draws is classified ──
const pageIds = new Set([...PAGE.matchAll(/<(?:input|select|textarea)\b[^>]*\bid="([A-Za-z][\w-]*)"/g)].map((m) => m[1]));
const classified = new Map();
for (const row of TABLE) for (const id of row.ids) classified.set(id, row);
const unclassified = [...pageIds].filter((id) => !classified.has(id));
ok(unclassified.length === 0, `every Setup-page control is classified (${pageIds.size} ids)` +
   (unclassified.length ? ` — NEW, not in this table: ${unclassified.join(', ')}. Port it to ServerModeScreen (and say so here) or list it as not ported, with why.` : ''));
const stale = [...classified.keys()].filter((id) => !pageIds.has(id));
ok(stale.length === 0, 'no row names a control the Setup page no longer has' + (stale.length ? ` — gone: ${stale.join(', ')}` : ''));

// ── 2. every "ports" row is really on the phone: on the screen, carried to the engine, applied at boot ──
for (const row of TABLE.filter((r) => r.status === 'ports')) {
  const what = row.ids.join('/');
  ok(SCREEN.includes(row.screen), `${what}: on the server screen ("${row.screen}")`);
  if (row.engine && typeof row.engine === 'object') {
    ok((VS + SCREEN).includes(row.engine.sent) && KT.includes(row.engine.applied), `${what}: sent to the engine ("${row.engine.sent}") and applied by VibeServerBoot ("${row.engine.applied}")`);
  } else if (row.engine) {
    const sent = VS.includes(`${row.engine}:`) || VS.includes(`${row.engine}?:`) || SCREEN.includes(row.engine);
    const applied = KT.includes(`"${row.engine}"`) || KT.includes(row.engine);
    ok(sent && applied, `${what}: "${row.engine}" sent to the engine and applied by VibeServerBoot`);
  }
}
// ── 3. every "not" row says why ──
for (const row of TABLE.filter((r) => r.status === 'not')) ok(!!row.why && row.why.length > 20, `${row.ids.join('/')}: not ported, and says why`);

// ── 3b. ★★★ b96-2 every PORTED control is also on the phone's REMOTE page (Stuart 11-27: "why cant i schedule satellite passes
//    on the xcover?"). The remote Setup page hides every control that is not in vibe_android_setup.h's control table
//    (androidPrune), so a control ported to the phone's screen but missing from that table is on the phone and gone from the
//    page — Unattended satellite passes, "When an update adds new modes" and "Not at this site" all were. Only the few the
//    page hides on a phone ON PURPOSE (androidPrune's own list — the phone handles them itself) are excused.
{
  const HDR = read('android/app/src/main/cpp/vibe_android_setup.h');
  const tab = HDR.slice(HDR.indexOf('controlTable()'), HDR.indexOf('inline std::vector<std::string> splitIds'));
  const remote = new Set();
  for (const m of tab.matchAll(/\{\s*((?:"[^"]*"\s*)+),\s*D_/g))
    for (const s of m[1].matchAll(/"([^"]*)"/g)) for (const id of s[1].split(/\s+/)) if (id) remote.add(id);
  const pr = PAGE.slice(PAGE.indexOf('function androidPrune()'), PAGE.indexOf('function androidSrvCard()'));
  const onPurpose = new Set([...((pr.match(/for \(const id of \[([^\]]*)\]\)[^\n]*androidOff/) || [])[1] || '').matchAll(/"([A-Za-z]\w*)"/g)].map((m) => m[1]));
  ok(remote.size > 150 && onPurpose.size >= 3, `read the phone's control table (${remote.size} ids) and the page's on-purpose list (${[...onPurpose].join(', ')})`);
  const gone = TABLE.filter((r) => r.status === 'ports').flatMap((r) => r.ids).filter((id) => !remote.has(id) && !onPurpose.has(id));
  ok(gone.length === 0, 'every ported control is on the phone\'s remote Setup page (a row in vibe_android_setup.h\'s control table)'
     + (gone.length ? ` — PRUNED from the page: ${gone.join(', ')}` : ''));
}

// ── 3c. ★★★ b101-setup-parity THE THIRD SIDE (Stuart 12-05: "The setup screens need full feature parity regardless if on the phone
//    tv or web"). §1-2 hold the Setup page to the phone's SCREEN; §3b and check-remote-keys §6 hold the page to the phone's REMOTE
//    page (vibe_android_setup.h controlTable). This holds the remote page to the screen: every control the phone's remote page
//    offers must be on the phone's own screen too — a "ports" row above, or (a CONTAINER whose generated rows have no ids of
//    their own) its screen evidence below. Decode everything in range and the Antenna ports card were remote-page-only until
//    b101-setup-parity; this is the check that would have said so. REMOTE_ONLY is the honest allow-list (empty today).
{
  const HDR = read('android/app/src/main/cpp/vibe_android_setup.h');
  const tab = HDR.slice(HDR.indexOf('controlTable()'), HDR.indexOf('inline std::vector<std::string> splitIds'));
  const remote = new Set();
  for (const m of tab.matchAll(/\{\s*((?:"[^"]*"\s*)+),\s*D_/g))
    for (const x of m[1].matchAll(/"([^"]*)"/g)) for (const id of x[1].split(/\s+/)) if (id) remote.add(id);
  const CONTAINERS = {
    communityModes: 'communityOff', modeSingle: 'radioUse', modeLocked: 'radioUse', modeBlockList: 'BLOCKABLE', bandModeList: "m.node === 'bandModes'",
    singleWindow: 'RADIO USE', modeSingleUse: 'RADIO USE', gainList: "title: 'Gain limits'", gainAdd: "title: 'Gain limits'",
    mapModeList: 'landingModes', bgModeList: 'bgMode', antPortNames: 'Name each port', antRanges: 'AntennaBandsEditor', antFilters: 'AntennaBandsEditor',
    antAutoRows: '+ Add range', antBlocks: 'port={b.port}', swAntennas: 'AntennaSwitchSetup',
    bgProfiles: 'Want to add another background decoding profile?', bgFamList: 'Amateur band skimming',
    hwSatPass: 'Unattended satellite passes', spBirds: 'Other downlinks', spXpdr: 'Linear transponders',
  };
  const REMOTE_ONLY = {};   // id: 'why it can only be set from the remote page' — none today
  const portedIds = new Set(TABLE.filter((r) => r.status === 'ports').flatMap((r) => r.ids));
  const missing = [...remote].filter((id) => !portedIds.has(id) && !(id in REMOTE_ONLY) && !(CONTAINERS[id] && SCREEN.includes(CONTAINERS[id])));
  ok(missing.length === 0, `★★★ every control on the phone's REMOTE Setup page is on its own server screen too (${remote.size} ids)`
     + (missing.length ? ` — REMOTE PAGE ONLY: ${missing.join(', ')}. Draw it on ServerModeScreen (and mark it ports here), or list it in REMOTE_ONLY with why.` : ''));
  for (const id of Object.keys(CONTAINERS)) ok(remote.has(id) && !portedIds.has(id), `container ${id}: still a row of the remote page and not also a ports row`);
  for (const [id, why] of Object.entries(REMOTE_ONLY)) ok(remote.has(id) && why.length > 20, `${id}: remote page only, and says why`);
}

// ── 4. the V12 background-decoding chain, link by link (the shape a future edit could quietly break) ──
const JNI = read('android/app/src/main/cpp/vibe_localsdr_jni.cpp');
const SHIM = read('android/app/src/main/cpp/local_sdr_shim.cpp');
const MOD = read('android/app/src/main/java/com/vibesdr/app/VibeLocalSdrModule.kt');
ok(/VibeLocalSDR\.setBackgroundDecoding\(cfg\.s\("bgDecode"\)\)/.test(BOOT), 'VibeServerBoot applies bgDecode on every start');
ok(/VibeLocalSDR\.setGallery\(galleryDir\(filesDir\)/.test(BOOT), 'VibeServerBoot points the gallery at files/gallery on every start');
{
  const priv = BOOT.slice(BOOT.indexOf('fun privateScanConfig'), BOOT.indexOf('fun privateScanConfig') + 1700);
  ok(/"bgDecode",?/.test(priv) && /\.remove\(k\)/.test(priv), 'the private DAB scan engine never runs the owner\'s profiles');
  ok(/"dxScan",?/.test(priv), '…nor the owner\'s DX scanner (V12)');
  ok(/"adsbFeed"\)\)/.test(priv), '…nor share ADS-B with flight trackers (beta96)');
  ok(/VibeLocalSDR\.setAdsbFeed\(cfg\.s\("adsbFeed"\)\)/.test(BOOT) && JNI.includes('nativeSetAdsbFeed'), 'VibeServerBoot applies adsbFeed on every start (beta96)');
  ok(/VibeLocalSDR\.setDxScan\(cfg\.s\("dxScan"\)\)/.test(BOOT) && /VibeLocalSDR\.setDxLogFile\(/.test(BOOT), 'VibeServerBoot applies dxScan and the DX log file on every start');
}
ok(JNI.includes('nativeSetBackgroundDecoding') && JNI.includes('nativeSetGallery') && JNI.includes('nativeBackgroundCaps') && JNI.includes('nativeValidateBackgroundDecoding'), 'JNI: background decoding, gallery, caps and the save rule');
ok(/@ReactMethod\s+fun backgroundCaps/.test(MOD) && /@ReactMethod\s+fun validateBackgroundDecoding/.test(MOD) && /@ReactMethod\s+fun galleryDisk/.test(MOD), 'the bridge exports backgroundCaps / validateBackgroundDecoding / galleryDisk (@ReactMethod)');
ok(SHIM.includes('LocalSdrShim::backgroundCapsJson') && /vibe::bg::decoders\(\)/.test(SHIM.slice(SHIM.indexOf('LocalSdrShim::backgroundCapsJson'))), 'the editor\'s decoders are the ENGINE\'s table (vibe::bg::decoders), not a list in the app');
ok(!/id: 'navtex',\s*label:/.test(read('src/services/bgDecode.ts')), 'services/bgDecode.ts keeps no copy of the decoder table');
/* ★★★ V12 (2026-11-05) WHAT EACH RADIO CAN DO — ONE ANSWER (vibe_radio_caps.h). The Setup page's tabs draw from it (the door's
 *  radioCaps / the radio's caps); the phone's screen asks the ENGINE for the same function, so the two never disagree about
 *  which modes, decoders and settings a radio is offered. */
ok(JNI.includes('Java_com_vibesdr_app_VibeLocalSDR_nativeRadioCapsFor') && /vibecaps::compute\(f\)/.test(JNI), 'JNI: radioCapsFor is vibe_radio_caps.h itself (vibecaps::compute)');
ok(/@ReactMethod\s+fun radioCapsFor/.test(MOD), 'the bridge exports radioCapsFor (@ReactMethod)');
{
  const Sc = read('src/screens/ServerModeScreen.tsx');
  ok(/getRadioCapsFor\(/.test(Sc) && /modeCapShown\(full, m\)/.test(Sc), 'the screen\'s modes tree is filtered by the engine\'s caps');
  for (const k of ['vfoB', 'rawIq', 'nbWide', 'fmDefaults'])
    ok(Sc.includes(`capsAllowSetting(radioCapsNow, '${k}')`), `…and its ${k} row follows the same caps as the Setup page (${k})`);
  const Pg = read('android/app/src/main/cpp/vibe_setup_page.h');
  ok(/function capsApply\(\)/.test(Pg) && /cfg\.radioCaps/.test(Pg) && /HW_CAPS/.test(Pg), 'the Setup page reads the door\'s radioCaps and the radio\'s own caps');
}
const S0 = read('src/screens/ServerModeScreen.tsx');
ok(/bgDecode: live\.current\.bgJson/.test(S0), 'Start sends the profiles read through the live ref (never a stale closure)');
ok(/\[K\.bgDecode, live\.current\.bgJson\]/.test(S0), 'Start persists the profiles it sends');
ok(/live\.current\.bgProblem/.test(S0), 'Start refuses profiles the engine would refuse');
ok(/!isAudio && !!bgCaps && \(!bgWhole \|\| bgCaps\.satPasses\.length > 0\) && \(/.test(S0) && /satOnly=\{!!bgWhole\}/.test(S0),
   'not drawn on an Icom, nor on an engine without it (never drawn empty); with a whole-radio background mode only its UNATTENDED SATELLITE PASSES (satOnly — b100, Stuart 11-29: they still run there), and not at all without satellites');
ok(/NativeModules as any\)\.VibeLocalSDR\b/.test(S0) && !/NativeModules as any\)\.VibeLocalSdrModule/.test(S0), 'the screen calls the native module by its real name, VibeLocalSDR');

// ── 5. the owner's DAB band scan ("Scan all DAB blocks", a button — not an input, so not in the id table) ──
// ★ 2026-11-04 the Linux Setup page's scan moved to SERVER ADMIN → DAB SCAN (it ran only on an idle radio and failed
//   "radio not running"); the page now points there. The Android server screen keeps its own — the radio is on the device.
ok(!PAGE.includes('id="dabBandScan"') && PAGE.includes('DAB SCAN') && S0.includes('Scan all DAB blocks') && S0.includes('Find the DAB multiplexes this aerial hears'),
   'Scan all DAB blocks: on the Android server screen; the Setup page points to SERVER ADMIN → DAB SCAN');
ok(/@ReactMethod\s+fun dabBandScanStart/.test(MOD) && /@ReactMethod\s+fun dabBandScanState/.test(MOD) && /@ReactMethod\s+fun dabBandScanCancel/.test(MOD),
   'the bridge exports dabBandScanStart / State / Cancel (@ReactMethod)');
ok(/\/vibeserver\/dab-bandscan/.test(MOD) && /privateScanConfig\(owner\)/.test(MOD.slice(MOD.indexOf('fun dabBandScanStart'))),
   'the band scan is the ENGINE\'s (GET /vibeserver/dab-bandscan), on the owner\'s radio in a private engine when stopped');
ok(/bandScanRef\.current\) \{\s*Alert\.alert\('A DAB scan is running'/.test(S0), 'Start waits for (or cancels) a running band scan');
// ── 5b. the SDRplay card: only for an RSP, each row only where its model has it, applied through one JNI call ──
ok(/radio\?\.driver === 'sdrplay' && \(<>\s*<Text[^>]*>SDRPLAY<\/Text>/.test(S0), 'the SDRplay card is drawn only for an RSP');
const RC = read('src/components/RspSetupCard.tsx');
ok(/caps\.hdr && /.test(RC) && /caps\.amNotch && /.test(RC) && /caps\.extRef && /.test(RC) && /caps\.rfNotch && /.test(RC) && /caps\.dabNotch && /.test(RC),
   'each model-only row is gated on the radio\'s capabilities (rspCaps)');
ok(/rspCaps\(/.test(S0) && /caps\.driver === 'sdrplay'/.test(S0), 'the capabilities come from hwinfo (remembered from serving), else the model');
ok(JNI.includes('nativeSetRspFrontEnd') && JNI.includes('nativeSetAhfPpb') && /VibeLocalSDR\.setRspFrontEnd\(/.test(BOOT) && /VibeLocalSDR\.setAhfPpb\(/.test(BOOT),
   'VibeServerBoot applies the card and the HF+ ppb through JNI on every start');
ok(!TABLE.some((r) => r.status === 'not' && /GAP/.test(r.why)), 'no GAP rows left in the table — every row is ported or cannot work on Android');

// ── 6. numbers from the app's map are read as numbers (toHashMap gives Doubles; optString(1.0) is "1.0") ──
ok(!/cfg\.s\("[A-Za-z]+"\)\.toIntOrNull\(\)/.test(BOOT), 'VibeServerBoot never reads a number through optString().toIntOrNull()');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
