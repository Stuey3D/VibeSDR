import React, { useCallback, useEffect, useRef, useState } from 'react';
import { clampPortName, portLabel, portNamesFrom } from '../utils/antennaPortNames';
import { LANDING_MARKUP_HINT } from '../utils/landingMarkup';
import { DIGI_MODE_STYLE } from '../utils/digiModes';   // ★ V12 the digital-spots modes (per-mode switches)
import AntennaSwitchSetup from '../components/AntennaSwitchSetup';
import AntennaBandsEditor from '../components/AntennaBandsEditor';
import BackgroundDecodingSetup from '../components/BackgroundDecodingSetup';
import DxScanSetup, { collectDxScan, parseDxScan, type DxScanModel } from '../components/DxScanSetup';   // ★★★ V12
import AdsbFeedSetup from '../components/AdsbFeedSetup';   // ★★ V12 beta96 share ADS-B with flight trackers
import AircraftFeedsSetup, { AirSeaMapLimits } from '../components/AircraftFeedsSetup';   // ★★ V12 beta96 feed sources + the AIR & SEA map's limits
import { feedsBlob, feedStatusLines, feedTitle, mapTimeMinOf, mapViewersLine, mapViewersOf, parseFeeds, MAP_VIEWERS_DEFAULT, type FeedSource } from '../utils/aircraftFeeds';
import { galleryLiveViewersOf, GALLERY_LIVE_VIEWERS_DEFAULT } from '../utils/galleryLive';   // ★★ b101 LIVE NOW's limit
import { adsbFeedOffered, adsbFeedStatusLine, collectAdsbFeed, parseAdsbFeed, type AdsbFeedModel } from '../utils/adsbFeed';
import RspSetupCard from '../components/RspSetupCard';
import { RSP_DEFAULTS, readRspCard, rspCaps, type RspCard } from '../services/rspCard';
import { type BgCaps, type BgModel, bgReach, collectBg, emptyBgModel, parseBg, parseBgCaps, BG_ISM_WORDS } from '../services/bgDecode';
import { type AntennaSwitchCfg, EMPTY_SWITCH, parseSwitchCfg, serverFields } from '../services/antennaSwitch';
/** ★★ THE GATE (Stuart, 2026-10-09: "pushed to [Chicopee] as a test — if it works it ships as V11, if not gated off for
 *  V12"). false hides the antenna-switch setup; a server already configured keeps working AND keeps the section, so its
 *  owner can still change or switch it off.
 *  ★ OFF FOR V11 (Stuart, 2026-10-10): Chicopee has no switch to test with — "it is being left out of V11 for now".
 *    The test build (lite-v11.0.0-rc34test1-antenna-switch) stays up for anyone who has one. Flip to true for V12. */
const ANT_SWITCH_SETUP = false;
import GainSlider, { gainSliderInk } from '../components/GainSlider';
import BandLimitEditor, { Band } from '../components/BandLimitEditor';

/* ★★★ EVERYTHING A LISTENER CAN CHOOSE, so an owner can switch off what this receiver cannot
 *  usefully do. The ids are the ones the client and the server already use, so the CSV is matched
 *  against them directly (vsModeBlocked in the shim) with nothing translating in between.
 *  ★ Only what EXISTS is listed. Offering to block ADS-B before there is an ADS-B decoder would
 *    be a setting with nothing behind it — but the mechanism takes any name, so each decoder
 *    joins this list on the day it ships. Keep it in step with BLOCKABLE in vibe_setup_page.h. */
type ModeEntry = { id: string; label: string; parent?: string; on?: boolean; node?: string; spotMode?: boolean;
  /** ★ an `on` option the radio answers for itself (radio caps), not its parent — the datalink's 8 MS/s */
  cap?: boolean;
  /** ★★★ b104 an Off / Admin only / Everybody choice (utils/textReach.ts TEXT_REACH key), drawn by TextReachChoice */
  reach?: string;
  /** ★★★ b104 the group's rows this entry draws (else all) — the aircraft group is drawn in two places, one group */
  only?: string[] };
/* ★★★ V12 (2026-10-31, Stuart: "all the decoders need to be able to be toggled and any options such as LoRA all or All
 *  station name scanning for DAB need to be options under the enable toggle for the main decoder itself"). The SAME list
 *  as vibe_setup_page.h BLOCKABLE — ids, parents, labels (ONE LIST, TWO READERS). A decoder's options are drawn indented
 *  directly UNDER it (`parent`); with the parent off they stay, greyed with the reason — never hidden. `on: true` is a "+"
 *  token IN the CSV when ticked ("lora+all"); `node` is one of this screen's own controls drawn there (DAB's label scan).
 *  ★ V12 2026-11-03: the page's "Band, mode by mode" list (spotsband±mode) is here too — the `bandModes` node under Band. */
const BLOCKABLE: ModeEntry[] = [
  { id: 'wfm', label: 'WFM' }, { id: 'rds', label: 'Advanced RDS', parent: 'wfm' },
  { id: 'nfm', label: 'NFM' }, { id: 'tone', label: 'CTCSS / DCS tone ID', parent: 'nfm' },
  { id: 'am', label: 'AM' }, { id: 'usb', label: 'USB' },
  /* ★★ V12 synchronous AM (docs/v12/AM-SYNC.md) — the benchmark can start one OFF (applyBench), so each is here. */
  { id: 'sam', label: 'SAM' }, { id: 'sau', label: 'SAM-U' }, { id: 'sal', label: 'SAM-L' },
  { id: 'ecssu', label: 'ECSS-U' }, { id: 'ecssl', label: 'ECSS-L' }, { id: 'amst', label: 'AM Stereo (C-QUAM compatible)' },
  { id: 'dsb', label: 'DSB' },   // ★ V12 b101 DSB — the carrier recovered from the sidebands
  { id: 'lsb', label: 'LSB' }, { id: 'cwu', label: 'CW-U' }, { id: 'cwl', label: 'CW-L' },
  { id: 'drm', label: 'DRM' },
  /* ★★ V12 2026-11-20 FreeDV (700D / 700E / 1600) and M17: the APK now ships its own libcodec2.so (sdr-kit/build-codec2.sh,
   *  Codec 2 1.2.0), which vibe_freedv.h dlopens — so the phone's server offers both, and the switches are here as on the
   *  setup page.
   *  ★★ RADE V1 (2026-11-20): the APK now links FreeDV's RADE receiver too (sdr-kit/build-rade-android.sh — the servers'
   *  own builder and pins, VIBE_HAVE_RADE), so its switch is here under FreeDV as on the setup page. The benchmark's
   *  dec_rade row starts it OFF on a phone that measured it below green (applyBench) — offered, never hidden (Stuart:
   *  "add it because the benchmark will advise it to be disabled"). */
  { id: 'freedv', label: 'FreeDV (digital voice)' },
  { id: 'rade', label: 'FreeDV: RADE V1', parent: 'freedv' },
  { id: 'm17', label: 'M17 (digital voice)' },
  { id: 'dab', label: 'DAB' }, { id: 'dabScan', label: '', parent: 'dab', node: 'dabScan' },
  // ★★★ b101-setup-parity DAB own station per listener — the Setup page's dabOwnRow node under DAB (not a switch of its own)
  { id: 'dabOwn', label: '', parent: 'dab', node: 'dabOwn' },
  { id: 'rtty', label: 'RTTY (and RTTY AUTO)' }, { id: 'navtex', label: 'NAVTEX' },
  { id: 'wefax', label: 'WEFAX' }, { id: 'sstv', label: 'SSTV' },
  /* ★★★ b101 AUTO INTERFERENCE REMOVAL (the OTH-radar canceller) — AUTOMATIC from the benchmark (airmAutoFrom); a press is
   *  the owner's own choice ("wefax+airm" / "wefax-airm"), which always wins. As on the setup page. Owner settings only. */
  { id: 'wefax+airm', label: 'WEFAX: auto interference removal (OTH radar)', parent: 'wefax', on: true },
  { id: 'ft8', label: 'FT8 / FT4' }, { id: 'time', label: 'Time signals (MSF, DCF77, TDF, WWV/WWVB, RWM, JJY)' },
  // ★★ V12 the VARA HF tag (vibe_varatag.h) — identify only; VARA is proprietary and never decoded
  { id: 'varatag', label: 'VARA HF tag on the spectrum (identify only \u2014 VARA is proprietary and never decoded)' },
  // ★★ beta91 satellite labels on the waterfall (vibe_sat_engine.h skyLabels) — names only (★★ 2026-11-24 ORBCOMM is decoded
  //    from a SATELLITE pick now, so the old "ORBCOMM is never decoded" was dropped — as on the server's setup page)
  { id: 'satlabels', label: 'Satellite labels on the waterfall (names only)' },
  // ★★★ b101 the HF voice skimmer (vibe_voice_skim.h) — SSB voices marked on the waterfall, the scanner's live list
  { id: 'voiceskim', label: 'Voice skimmer: SSB voices marked on the waterfall (HF)' },
  // ★★★ beta96 SATELLITE mode itself — off = no SATELLITE button for listeners (the engine stops offering `doppler`)
  { id: 'sat', label: 'SATELLITE mode (pick a satellite, Doppler followed)' },
  { id: 'spots', label: 'Digital spots / map' },
  // ★ V12: Band spots (a whole band at once) — off by default where the benchmark measured it below green (applyBench).
  { id: 'spotsband', label: 'Band skimmer: a whole band at once', parent: 'spots' },
  /* ★★ V12 THE BAND GOVERNOR, MODE BY MODE (decoders/digi_governor.h) — the setup page's bandModes node: Auto / Always /
   *  Off per mode, stored in this same CSV ("spotsband-psk" off in Band, "spotsband+wspr" always). Under Band. */
  { id: 'bandModes', label: '', parent: 'spotsband', node: 'bandModes' },
  /* ★★ V12 beta91 FT8 / FT4 "dig deeper" (Ft8Decoder::deepTier) — AUTOMATIC (ft8DeepAutoFrom); a press is the owner's
   *  own choice ("ft8+deep" / "ft8-deep"), which always wins. As on the setup page. Owner settings only. */
  { id: 'ft8+deep', label: 'FT8 / FT4: dig deeper', parent: 'spots', on: true },
  /* ★★ V12 (2026-10-31): every decoder the server has, as on the setup page. The benchmark times each one and starts a
   *  switch OFF where its decoder measured below green (applyBench) — so every such switch must be HERE, or the owner
   *  could not switch it back on from this screen (Stuart: "never hide any controls"). */
  { id: 'ism', label: 'ISM sensors and meters' },
  { id: 'lora', label: 'LoRa / Meshtastic / MeshCore', parent: 'ism' },
  { id: 'lora+all', label: 'LoRa: listen on every channel', parent: 'lora', on: true },
  // ★ V12 LoRa-APRS, MeshCom, FANET (vibe_lora_ham.h) — under LoRa, as on the setup page
  { id: 'loraaprs', label: 'LoRa APRS (amateur trackers and iGates, 433.775 MHz)', parent: 'lora' },
  { id: 'meshcom', label: 'MeshCom (amateur mesh, 433.175 MHz)', parent: 'lora' },
  { id: 'fanet', label: 'FANET (paragliders and gliders, 868.2 MHz)', parent: 'lora' },
  // ★★ b98 the mesh networks' public messages in the gallery, an item per network per hour (vibe_mesh_gallery.h) — default
  //   ON: "lora-meshlog" is in the list when UNticked (an option, never a new mode), as on the setup page
  { id: 'lora-meshlog', label: 'Keep public mesh messages in the gallery', parent: 'lora' },
  { id: 'cw', label: 'CW decoder and skimmer' }, { id: 'psk', label: 'PSK decoder and skimmer (PSK31/63/125, QPSK31/63)' },
  // ★★ b101 DSC, one switch per band (vibe_decoder_reach.h splitBands; NM.MODE_SPLITS) — as on the setup page
  { id: 'dsc-hf', label: 'DSC \u2013 HF' }, { id: 'dsc-vhf', label: 'DSC \u2013 VHF' }, { id: 'sitora', label: 'SITOR-A' },
  // ★★ b101 SELCAL and APRS per band, as on the setup page
  { id: 'same', label: 'EAS / SAME' }, { id: 'selcal-hf', label: 'SELCAL \u2013 HF' }, { id: 'selcal-vhf', label: 'SELCAL \u2013 VHF' },
  // ★ V12 HFDL (docs/v12/AVIATION.md): aircraft on HF, a listener's decoder on the USB dial — as on the setup page
  { id: 'hfdl', label: 'HFDL (aircraft on HF)' },
  /* ★★★ b104 (Stuart 12-13: "HFDL should move to the HFDL option in the HF section") HFDL's message text under its own
   *  switch — the aircraft group's HFDL row (utils/textReach.ts "avtext", `only`), the same tokens as ever; as on the setup page. */
  { id: 'hfdl+text', label: 'HFDL message text', parent: 'hfdl', on: true, only: ['hfdl'], reach: 'avtext' },
  { id: 'mfsk', label: 'MFSK, Olivia, Contestia, THOR, DominoEX, MT63' }, { id: 'hell', label: 'Feld Hell (Hellschreiber)' },
  { id: 'ndb', label: 'NDB beacons' }, { id: 'jtty', label: 'JTTY' },
  // ★★ b101 NCDXF beacons and ORBCOMM were on the setup page and missing here (ONE LIST, TWO READERS) — added with the groups
  { id: 'ncdxf', label: 'NCDXF beacons' },
  // ★ V12 balloons (docs/v12/BALLOONS.md): UKHAS RTTY, Horus Binary, SSDV pictures — a listener's decoder on 70 cm, as on the setup page
  { id: 'balloon', label: 'Balloons (UKHAS, Horus, SSDV)' },
  /* ★★ V12 tone decoders (docs/v12/TONES.md): DTMF and 5-tone selective calling on a listener's NFM / AM audio, and under it
   *  the owner's opt-in for 5-tone numbers off the amateur bands ("+" token, IN the CSV when on, off by default) — as on the
   *  setup page, with the same notice. */
  { id: 'tones', label: 'DTMF and 5-tone selective calling' },
  { id: 'tones+digits', label: '5-tone: called numbers off the amateur bands', parent: 'tones', on: true, reach: 'tones' },
  // ★★ V12 METEOR-M LRPT (docs/v12/LRPT.md): weather-satellite pictures on 137 MHz, a listener's decoder on an IQ slice — as on the setup page
  { id: 'lrpt', label: 'METEOR weather satellite pictures (LRPT)' },
  // ★ V12 beta90 FUNcube telemetry (AO-73, vibe_fctlm.h) — as on the setup page
  { id: 'fctlm', label: 'FUNcube satellite telemetry (AO-73)' },
  { id: 'orbcomm', label: 'ORBCOMM satellites (housekeeping + sky plot; messages not decoded)' },
  // ★ V12 VOR / ILS and 406 MHz beacons (docs/v12/VOR-ILS.md, SARSAT.md) — the setup page's same two switches
  { id: 'vor', label: 'VOR bearing and ILS deviation' },
  // ★★ V12 the VOR / ILS MAP (docs/v12/VOR-MAP.md) — a whole-radio mode treated as NDB is, as on the setup page
  { id: 'vormap', label: 'VOR / ILS map (the whole navaid band, swept)' },
  { id: 'sarsat', label: '406 MHz distress beacons (COSPAS-SARSAT)' },
  /* ★★ V12 DV ID (docs/v12/DV-SIGNALLING.md): DMR, D-STAR, YSF, NXDN, dPMR — who is talking, never the voice — a demodulator
   *  on VHF / UHF, and under it the owner's opt-in for radio IDs off the amateur bands ("+" token), as on the setup page. */
  { id: 'dvsig', label: 'Digital voice ID: DMR, D-STAR, YSF, NXDN, dPMR (who is talking \u2014 the data only; the voice codec, AMBE, is patented)' },
  { id: 'dvsig+ids', label: 'Digital voice ID: radio IDs off the amateur bands', parent: 'dvsig', on: true, reach: 'dvsig' },
  // ★ V12 2026-11-19 2G HF ALE (docs/v12/HF-DATA.md) — and its opt-in: AMD message text off the amateur bands, owner only
  { id: 'ale', label: 'ALE (HF automatic link establishment)' },
  { id: 'ale+amd', label: 'ALE: AMD message text off the amateur bands', parent: 'ale', on: true, reach: 'ale' },
  { id: 'ais', label: 'AIS ships' },
  // ★★ V12 2026-11-02 the ship store for the SHIPPING MAP (vibe_ais_store.h) — under AIS, as on the setup page
  { id: 'aisstore', label: 'AIS: keep the ships for the SHIPPING MAP (in the gallery)', parent: 'ais' },
  /* ★★★ beta96 MARITIME at 8 MS/s ("ais+8m", IN the CSV when ticked; Stuart 11-26, the datalink's avdata+8m for the sea) —
   *  drawn only where the radio can (caps "ais+8m": channel 70 and AIS in reach, 8 MS/s listed). */
  { id: 'ais+8m', label: 'MARITIME: AIS + DSC together (raise the capture to 8 MS/s)', parent: 'ais', on: true, cap: true },
  { id: 'aprs-hf', label: 'APRS \u2013 HF' }, { id: 'aprs-vhf', label: 'APRS \u2013 VHF/UHF' },
  { id: 'adsb', label: 'ADS-B aircraft' },
  // ★ V12 Mode S Comm-B (vibe_adsb_commb.h) — under ADS-B, as on the setup page
  { id: 'commb', label: 'ADS-B: radar replies (selected altitude, airspeeds, winds)', parent: 'adsb' },
  /* ★★ V12 AIRCRAFT DATALINK (ACARS, VDL2 — a whole-radio mode) and, under it, the owner's opt-in for the message TEXT
   *  ("+" token, IN the CSV when on, off by default) with DECODER-RESEARCH.md §4.3's notice — as on the setup page. */
  { id: 'avdata', label: 'Aircraft datalink (ACARS, VDL2)' },
  /* ★★★ b104 (Stuart 12-13) ONE ROW PER MESSAGE TYPE — ACARS, VDL2 here, each Off / Admin only / Everybody (utils/textReach.ts
   *  "avtext"), the warning beside it — its own row in VHF, as on the setup page; HFDL's is under HFDL ('hfdl+text'). The id
   *  stays "avdata+text" (the legacy token: alone, Admin only on all three, HFDL included). */
  { id: 'avdata+text', label: 'Aircraft message text (ACARS, VDL2)', on: true, only: ['acars', 'vdl2'], reach: 'avtext' },
  /* ★★★ b104 PAGING (POCSAG / FLEX, Stuart 12-13): Off / Admin only / Everybody, default Off — as on the setup page. */
  { id: 'paging+owner', label: 'Paging decoder (POCSAG, FLEX)', on: true, reach: 'paging' },
  /* ★★ V12 2026-11-24 ACARS + VDL2 together at 8 MS/s ("avdata+8m", IN the CSV when ticked) — drawn only where the radio
   *  lists 8 MS/s (radio caps: an RSP, an Airspy R2, a HackRF, a USRP), as on the setup page. */
  { id: 'avdata+8m', label: 'Aircraft datalink: ACARS + VDL2 together (raise the capture to 8 MS/s)', parent: 'avdata', on: true, cap: true },
  // ★★ V12 RADIOSONDES (RS41 on 400–406 MHz, a whole-radio mode) — as on the setup page
  { id: 'sondes', label: 'Radiosondes (RS41, DFM, M10, M20 weather balloons)' },
];
/* ★ V12 beta91 FT8 / FT4 dig deeper — ONE TEXT, TWO READERS: vibe_setup_page.h FT8_DEEP_HINT. */
const FT8_DEEP_HINT = 'More FT8, FT4 and FT2 decodes from the same audio \u2014 weak repeats of messages heard in the last minute, '
  + 'and more of the stations that only just failed \u2014 for up to about a fifth more decoding work. It is automatic and only ever runs while this '
  + 'server has CPU to spare; a busy server decodes as it does without it. Every FT8 / FT4 decode on this radio uses it: the '
  + 'spots, Band and a listener\u2019s decoder.';
/** ★★ V12 beta91 dig deeper is AUTOMATIC — the same rule as the server's decoders/ft8_deep_auto.h and the setup page's
 *  ft8DeepAuto: the benchmark's dig-deeper row below 25 % of a core, or an older benchmark's Band row x 1.25 below it;
 *  null = no benchmark here (the server measures itself once, at idle). The owner's own choice ("ft8+deep" on,
 *  "ft8-deep" off) always wins. The owner's settings only — listeners never see it. */
function ft8DeepAutoFrom(rows: any[]): boolean | null {
  const d = rows.find((r) => r && r.id === 'dec_ft8deep'), b = rows.find((r) => r && r.id === 'dec_ft8band');
  if (d && Number(d.pct) >= 0) return Number(d.pct) < 25;
  if (b && typeof b.pct === 'number') return b.pct >= 0 && b.pct * 1.25 < 25;
  if (d) return false;
  return null;
}
/** ★★★ b101 ONE TEXT, TWO READERS: vibe_setup_page.h AIRM_HINT. */
const AIRM_HINT = 'Finds an over-the-horizon radar repeating across a WEFAX picture (the vertical bars) and takes it off the '
  + 'decoder\u2019s own copy of the signal \u2014 never the listeners\u2019 audio or the waterfall. Standing by it costs almost '
  + 'nothing; while removing a radar it costs a little more (about 2 % of a Pi 2 core per WEFAX decoder, under 1 % on a '
  + 'Pi 4), so the benchmark switches it on where the box can afford it. It adds a fixed 0.3 s to the WEFAX picture.';
/** ★★★ b101 the server's rule (vibe_airm_auto.h) and the setup page's airmAuto: the benchmark's dec_airm row below 1.5 % of
 *  a core = on; null = no row (the server measures itself once and decides). The owner's own choice always wins. */
function airmAutoFrom(rows: any[]): boolean | null {
  const d = rows.find((r) => r && r.id === 'dec_airm');
  if (d && Number(d.pct) >= 0) return Number(d.pct) < 1.5;
  return null;
}
/** ★★ b98 ONE TEXT, TWO READERS: vibe_setup_page.h MESHLOG_NOTICE. */
const MESHLOG_NOTICE = 'This radio: every public-channel message its LoRa decoder shows (MeshCore, Meshtastic, MeshCom, FANET, LoRa APRS '
  + 'bulletins) is kept in the server\u2019s gallery, one list per network per hour (other radios have their own switch). Anyone who can open the gallery can read them. '
  + 'Direct and private messages are never decoded, so they are never kept.';
/** ★ V12 2026-11-24 ONE TEXT, TWO READERS: vibe_setup_page.h AVDATA_8M_NOTICE. */
const AVDATA_8M_NOTICE = 'Adds \u201cACARS + VDL2\u201d to the aircraft datalink\u2019s bands: picking it raises this radio\u2019s '
  + 'capture to 8 MS/s so both sets of channels fit inside the flat part of its filter, and leaving gives your own rate back. '
  + 'Without it, ACARS + VDL2 is offered only when the radio already runs at 6.1 MS/s or more. Never while you have pinned the rate.';
/** ★★★ beta96 ONE TEXT, TWO READERS: vibe_setup_page.h AIS_8M_NOTICE. */
const AIS_8M_NOTICE = 'Lets MARITIME (AIS + DSC channel 70) raise this radio\u2019s capture to 8 MS/s so channel 70 and both AIS '
  + 'channels fit inside the flat part of its filter, and leaving gives your own rate back. Without it, MARITIME is offered '
  + 'only when the radio already runs at 6.2 MS/s or more. Never while you have pinned the rate.';
/* ★★★ b101 THE GROUPS (Stuart 12-01) — ONE LIST, TWO READERS: vibe_setup_page.h MODE_GROUPS. Each group has its own ALL ON /
 * ALL OFF; inside a group the rows are ALPHABETICAL (modeGroupRows); a decoder on several bands is listed once per band. */
type ModeGroupId = 'basic' | 'amateur' | 'hf' | 'vhf' | 'uhf' | 'sat';
const MODE_GROUPS: ReadonlyArray<{ id: ModeGroupId; label: string; what: string }> = [
  { id: 'basic', label: 'Basic', what: 'the demodulators' },
  // ★★★ b101 the amateur digital modes (any amateur band) — as on the setup page; FreeDV and M17 with them
  { id: 'amateur', label: 'Amateur digital', what: 'any amateur band \u2014 HF, 2 m, 70 cm and satellites' },
  { id: 'hf', label: 'VLF\u2013HF', what: 'below 30 MHz' },
  { id: 'vhf', label: 'VHF', what: '30\u2013300 MHz' },
  { id: 'uhf', label: 'UHF', what: '300 MHz and up' },
  { id: 'sat', label: 'Satellites', what: 'the satellite modes and decoders' },
];
/** Each switch's group — the setup page's MODE_GROUP_OF, the same ids (Advanced RDS drawn in VHF, away from WFM). */
const MODE_GROUP_OF: Record<string, ModeGroupId> = {
  wfm: 'basic', nfm: 'basic', am: 'basic', usb: 'basic', sam: 'basic', sau: 'basic', sal: 'basic', ecssu: 'basic', ecssl: 'basic', amst: 'basic', lsb: 'basic', cwu: 'basic', cwl: 'basic',
  drm: 'hf', freedv: 'amateur', rtty: 'amateur', navtex: 'hf', wefax: 'hf', sstv: 'amateur', ft8: 'amateur', time: 'hf', varatag: 'hf', spots: 'amateur', cw: 'amateur', psk: 'amateur', 'dsc-hf': 'hf', sitora: 'hf', 'selcal-hf': 'hf', 'aprs-hf': 'hf', hfdl: 'hf', mfsk: 'amateur', hell: 'amateur', ndb: 'hf', jtty: 'amateur', ncdxf: 'hf', ale: 'hf',
  rds: 'vhf', m17: 'amateur', dvsig: 'vhf', dab: 'vhf', same: 'vhf', 'dsc-vhf': 'vhf', tones: 'vhf', vor: 'vhf', vormap: 'vhf', ais: 'vhf', 'aprs-vhf': 'vhf', 'selcal-vhf': 'vhf', avdata: 'vhf',
  adsb: 'uhf', ism: 'uhf', sondes: 'uhf', sarsat: 'uhf', balloon: 'uhf',
  satlabels: 'sat', sat: 'sat', lrpt: 'sat', fctlm: 'sat', orbcomm: 'sat',
  'avdata+text': 'vhf',   // ★★★ b104 aircraft message text (ACARS, VDL2), beside the datalink (HFDL's: under HFDL)
  'paging+owner': 'vhf',  // ★★★ b104 the paging decoder (Off / Admin only / Everybody)
};
/** A row drawn on its own in a group (top level, or named in MODE_GROUP_OF though it has a parent). */
const modeOwnRow = (m: ModeEntry) => !m.parent || m.id in MODE_GROUP_OF;
/** The group a row is drawn in: its own, else its parent's. */
function modeGroupOf(tree: ModeEntry[], m: ModeEntry): ModeGroupId {
  for (let x: ModeEntry | undefined = m; x; x = x.parent ? tree.find((y) => y.id === x!.parent) : undefined) if (MODE_GROUP_OF[x.id]) return MODE_GROUP_OF[x.id];
  return 'hf';
}
/** A group's top rows, alphabetical by label (the setup page's modeGroupRows). */
function modeGroupRows(tree: ModeEntry[], gid: ModeGroupId): ModeEntry[] {
  return tree.filter((m) => modeOwnRow(m) && modeGroupOf(tree, m) === gid)
    .sort((a, b) => a.label.localeCompare(b.label, 'en', { sensitivity: 'base', numeric: true }));
}
/** The list as drawn: BLOCKABLE plus one switch per digital-spots mode under "spots", before Band — `spots-<mode>` off.
 *  ★ The modes are this build's own (DIGI_MODE_STYLE, the map legend's list): the server on this phone IS this build. */
function modeTree(): ModeEntry[] {
  const out: ModeEntry[] = [];
  for (const m of BLOCKABLE) {
    if (m.id === 'spotsband')
      for (const sm of Object.keys(DIGI_MODE_STYLE)) out.push({ id: 'spots-' + sm.toLowerCase(), label: sm, parent: 'spots', spotMode: true });
    out.push(m);
  }
  return out;
}
/** The nearest switch above `id` that is OFF (null = all on). Same as the setup page's modeOffAncestor. */
function modeOffAncestor(tree: ModeEntry[], id: string, off: Set<string>): ModeEntry | null {
  let m = tree.find((x) => x.id === id);
  while (m && m.parent) {
    const p = tree.find((x) => x.id === m!.parent);
    if (!p) return null;
    if (!p.on && !p.node && off.has(p.id)) return p;
    m = p;
  }
  return null;
}
/** ★ What an Icom can never offer, so its server screen never offers to block it (the rest work on its audio). Band spots
 *  need IQ, which an Icom's audio is not; ISM / LoRa / NDB / AIS / ADS-B / DRM / tone ID need IQ too; the Icom
 *  demodulates the AM family itself. */
const ICOM_NEVER_MODES = ['wfm', 'dab', 'dabScan', 'dabOwn', 'rds', 'spotsband', 'bandModes', 'ism', 'lora', 'lora+all', 'lora-meshlog', 'loraaprs', 'meshcom', 'fanet', 'ndb', 'ais', 'aisstore', 'adsb', 'commb', 'drm', 'tone',
  'avdata', 'avdata+text', 'avdata+8m', 'ais+8m', 'sondes', 'vormap', 'paging+owner',
  'sam', 'sau', 'sal', 'ecssu', 'ecssl', 'amst', 'dsb'];
/** ★★ b104 What a TEF6686 can never offer: everything an Icom cannot, except Broadcast FM and its RDS — the receiver's own
 *  FM demodulator, stereo and RDS ARE what it serves. Everything else that needs IQ is impossible on its line-out. */
const TEF_NEVER_MODES = ICOM_NEVER_MODES.filter((m) => m !== 'wfm' && m !== 'rds');
import {
  Image,
  View, Text, TouchableOpacity, ScrollView, ActivityIndicator,
  StyleSheet, Platform, PermissionsAndroid, Switch, Alert, NativeModules, BackHandler, Pressable,
  unstable_batchedUpdates,
} from 'react-native';
// ★ On a TV the remote must be able to move PAST a text field — see TvTextInput (Kiko, Android 6 box).
import TextInput from '../components/TvTextInput';
import ExportLogsLink from '../components/ExportLogs';
import { FM_DEFAULTS, fmPolicyWords, readFmDefaults, type FmDefaults } from '../services/fmDefaults';
import LiteUpdate from '../components/LiteUpdate';   // ★ draws nothing outside VibeServer Lite
import { SafeAreaView } from 'react-native-safe-area-context';
import AsyncStorage from '@react-native-async-storage/async-storage';
import type { NativeStackScreenProps } from '@react-navigation/native-stack';
import { RootStackParamList } from '../../App';
import { themeFor } from '../constants/theme';
import { serverPalette } from '../constants/serverPalette';
import { meaningText } from '../constants/decoderTokens';
import type { PopupTokens } from '../constants/popupTokens';
import { saveServerName, PUBLIC_NAME_KEY, NAME_KEY } from '../services/rtlTcpServer';
// ★★★ beta88 "Remote access to server settings" — the server's one settings store, mirrored here (serverSettingsMirror.ts)
import { getServerSettings, onServerSettings, putServerSettings, remoteSettingsSupported, MIRROR_STORAGE_KEYS,
         setRemoteAccess as setRemoteAccessNative, storageFromSettings,
         adminPwToRecover, adminPwEmptyIsOwners, recoverAdminPassword } from '../services/serverSettingsMirror';
import { readPrefs } from '../services/serverPrefs';
import { adsbRangeLine, parseAdsbRange, type AdsbRangeInfo } from '../services/adsbTypes';   // ★ beta94 the range outline
import {
  startVibeServer, stopVibeServer, getVibeServerStatus, setVibeServerCompressAudio, getConnectedRadio,
  setVibeServerAdminSecret, setVibeServerUncompressedAudio, setVibeServerSessionLimit,
  vibeServerSupported, randomPin, fmtRate, FPS_TIERS, fpsForTier, DEFAULT_FPS_TIER,
  setServerLocationMode, getManualServerLocation, LOC_KEY, LOCMODE_KEY,
  LOC_MOVING_KEY, setServerLocationMoving, migrateDeviceMode, watchLocationWhileServing,
  getResolvedServerLocation,
  setManualServerLocation, resolveLocation, publishLocation, homeFromDevice,
  getDabBlocks, dabQuickScan, dabScanPhase, dabScanOutcome, setKeepRadioAlive, rateGuardState, rateGuardClear,
  nativeServerConfig,   // ★ beta88: the mirror sends the server the config Start would send
  getBackgroundCaps, validateBackgroundDecoding, galleryDisk, heatSource, type HeatSource,
  getRadioCapsFor, capsAllowMode, capsAllowSetting, type RadioCaps,
  dabBandScanStart, dabBandScanState, dabBandScanCancel, dabBandScanSupported, type DabBandScan,
  type DabBlock, type DabScanResult, type VibeServerConfig,
  type FpsTier, type VibeServerInfo, type VibeServerStatus, type LocationMode,
} from '../services/vibeServer';
import { latLonToGrid } from '../services/grid';   // ★★ b101 ON TOUR — the home square for the listing
import { loadActiveEibi, eibiStatusNote } from '../services/eibi';
import { IcomFacts, IcomSettingsFields, type IcomSwitchInk } from '../components/IcomSetupCard';
import {
  type IcomSettings, type IcomPhoneFields, icomPhoneFields, icomPresence, icomSettingsFrom, parseIcomRadio,
  parseCivHex, fmtCivHex,
} from '../services/icomRadio';
import { androidIcomFacts, androidTefFacts, icomAskForAudio, type AndroidIcomFacts, type AndroidConnectedRadio } from '../services/androidIcom';
import { advertiseServer, stopAdvertiseRtlTcp } from '../services/mdns';
import { keepAvailLocal, keepGate, keepMirror, keepMigrate, keepName, keepParse, keepSatWords, keepRateWords, keepBase, keepModeSwitch, singleOptionsLocal, singleFromTicks, singleWords, MAP_AVMAR, MAP_AMATEUR, KEEP_GROUP_WORDS, type KeepMap,
         keepBgMigrate, keepBgNormal, keepMapKeepMirror, keepIsmOrder, keepIsmDefault, keepIsCombo } from '../utils/keepRun';
import { dabOwnText } from '../utils/dabOwnStation';   // ★★★ b101-setup-parity
import AntennaPortsSetup from '../components/AntennaPortsSetup';   // ★★★ b101-setup-parity the Antenna ports card
import { antInUse, antPortsParse } from '../utils/antennaPorts';
import { rateGuardIsBad, rateGuardLine, type RateGuardState } from '../services/rateGuard';
import * as NM from '../utils/newModes';
import { TEXT_REACH, TEXT_REACH_WORDS, textReachLevel, textReachSet, type TextReachLevel } from '../utils/textReach';   // ★★★ b104   // ★★★ beta96 new modes off on a restricted radio
// ★★★ beta96 SERVER CHOICE (b96-serverchoice, docs/v12/SERVER-CHOICE.md): START/STOP at the top, the device-only password /
//     PIN change and RESET at the bottom, the address on this network. Kept to these components and the lines marked SC.
import ServerTopBar from '../components/ServerTopBar';
import DeviceCredentials from '../components/DeviceCredentials';
import DeviceReset from '../components/DeviceReset';
import { saveAdminPasswordOnDevice, savePinOnDevice, setChoice, storeFacts } from '../services/serverChoiceStore';
import { mdnsLabel, SIMPLE_LIST_HEAD, SIMPLE_LIST_TEXT, SIMPLE_TO_FULL_KEY } from '../utils/serverChoice';
import ServerKey from '../components/ServerKey';
import { OTHER_SERVERS_MAX, OTHER_SERVER_TYPES, otherServerName, otherServerRowWhy, otherServersOf, otherServersText } from '../utils/otherServers';   // ★★★ "Other servers I host"
import { SERVER_LOGOS } from '../components/serverLogos';
import { LANDING_LINKS_OPTIONS, LANDING_WHERE_OPTIONS, landingLinksNote, landingLinksSummary, normLandingLinks, normLandingWhere, type LandingLinks, type LandingLinksWhere } from '../utils/landingLinks';   // ★★ V12 beta98
// ★★★ beta96 b96-setupux the screen in collapsible sections, in Stuart's order (src/utils/setupSections.ts)
import SetupSection, { SectionAllRow, SetupGroupHead, SetupTabs } from '../components/SetupSection';
import { EMPTY_MEMO, RADIO_GROUPS, SECTIONS_KEY, SERVER_GROUPS, groupSections, type SetupGroup, locationMust, mustCleared, opModeSummary, parseStored,
         sectionOpen, setAllSections, toggleSection, type SectionMemo,
         secState, startRefusal, triedAfterStart, triedPrune, reopenFor, FULL_TABS, radioTabLabel, type FullTab,
         type SectionGroup, pskrAdvice } from '../utils/setupSections';

/** ★ `tokens`: the main app's glass tokens in the user's colours (screens/ServerModeThemed.tsx); Lite passes none. */
type Props = NativeStackScreenProps<RootStackParamList, 'ServerMode'> & { tokens?: PopupTokens };

// Server-mode picker + VibeServer control screen.
//   • VibeServer (default) — server-side DSP, compressed audio + waterfall,
//     ~25x lighter than raw IQ, HMAC PIN. Handled inline here.
//   • RTL-TCP — raw IQ, maximum compatibility. Delegates to RtlTcpServerScreen.
// The auto-discovery (mDNS) toggle and the LOCAL name are shared by both.

type Proto = 'vibeserver' | 'rtltcp';
type PinMode = 'random' | 'custom' | 'off';

// 0 = CLIENT-CONTROLLED: the client picks the span live. Anything else PINS the rate — the client's picker
// is then hidden and told the server set it, because a rate it can't change is a
// rate it shouldn't offer.
// ★★ PER RADIO. These were a dongle's rates offered to whatever was plugged in, so an Airspy
// HF+ — which tops out near 912 kHz — was shown 2.4 MHz, 1.2 MHz and 960 kHz: every option
// impossible (Stuart, 2026-07-27). The shim would snap a pinned rate to the nearest real one,
// so the menu was lying rather than breaking, which is worse.
// ★ FIFTH time today the same shape has bitten: a list written when there was one radio.
// ★★ THE SAME RATES AS THE LINUX SETUP PAGE (vibe_setup_page.h, `rtl: { rates: [...] }`), plus 1.2 and 960 k
//    which were only ever here. Android offered three while the Pi offered eight, so a TV with an RTL-SDR V4
//    could not pick 2.048 — DAB's native rate — while the Pi's NooElec could (Stuart, 2026-09-19). It looked
//    like a per-dongle limit; it was two copies of one list. Edit both together.
export const RATE_OPTIONS_RTL = [
  { label: 'Client-controlled',     value: 0 },
  { label: 'Full · 2.4 MHz',        value: 2_400_000 },
  { label: '2.16 MHz',              value: 2_160_000 },
  { label: '2.048 MHz (DAB native)', value: 2_048_000 },
  { label: '1.92 MHz',              value: 1_920_000 },
  { label: '1.792 MHz',             value: 1_792_000 },
  { label: '1.536 MHz',             value: 1_536_000 },
  { label: '1.2 MHz',               value: 1_200_000 },
  { label: '1.024 MHz',             value: 1_024_000 },
  { label: '960 kHz (light)',       value: 960_000 },
  { label: '250 kHz (lightest)',    value: 250_000 },
];
// ★★★ HackRF One — EXPERIMENTAL, and the ONLY radio here whose FLOOR is above the dongle
// menu's CEILING. A HackRF cannot go below 2 MSPS, so the RTL list (2.4 / 1.2 / 960 kHz) would
// have offered it two impossible options out of three and the shim would have snapped them
// silently upward — the 2026-07-27 Airspy fault exactly, in reverse and quieter, because the
// TOP entry happens to be legal so the menu looks like it works.
// ★★ These mirror kRates[] in cpp/hackrf_source.cpp. That list is authoritative; this one only
// decides which menu to draw. 10 MS/s is offered but flagged — it is far more than the phone's
// DSP can carry, and the server-side comment says the ceiling is what the DSP can plausibly
// process, not what the radio can emit.
export const RATE_OPTIONS_HRF = [
  { label: 'Client-controlled', value: 0 },
  { label: '2 MS/s (lightest)', value: 2_000_000 },
  { label: '2.4 MS/s',          value: 2_400_000 },
  { label: '4 MS/s',            value: 4_000_000 },
  { label: '5 MS/s',            value: 5_000_000 },
  { label: '8 MS/s (heavy)',    value: 8_000_000 },
];
// ★★★ SDRplay RSP (2026-10-22, the OpenRSP driver inside the app, Android 8.0+). Mirrors supportedRates() in the shim
// (2 – 8 MS/s) and `sdrplay` in vibe_setup_page.h's DRIVER_HW — edit together. Above 6.048 MS/s the converter gives up
// bits (12-bit to 8.064), and a phone's DSP pays for every one of them, so the light end is marked.
export const RATE_OPTIONS_RSP = [
  { label: 'Client-controlled',          value: 0 },
  { label: '2 MS/s (lightest)',          value: 2_000_000 },
  { label: '2.048 MS/s',                 value: 2_048_000 },
  { label: '3 MS/s',                     value: 3_000_000 },
  { label: '4 MS/s',                     value: 4_000_000 },
  { label: '5 MS/s',                     value: 5_000_000 },
  { label: '6 MS/s (14-bit top)',        value: 6_000_000 },
  { label: '8 MS/s (12-bit, heavy)',     value: 8_000_000 },
];
/* ★★★ b100 the HF+'s menu, from what its running server says about the firmware (ahfHw — see the screen). */
export type AhfHw = { firmware: string; fwKnown: boolean; fwR6: boolean; rateNow: number; shownHz: number; rateWhy: string;
                      rateOffer?: number[]; rateOfferShown?: number[]; rateAuto?: number; ratePinned?: boolean; autoValue?: number };
export const AHF_HW_KEY = 'vs_ahfhw';
export function ahfHwParse(t: string | null | undefined): AhfHw | null {
  if (!t) return null;
  try {
    const j = JSON.parse(t);
    if (!j || typeof j !== 'object' || typeof j.fwR6 !== 'boolean') return null;
    const nums = (a: unknown) => Array.isArray(a) ? a.filter((x): x is number => typeof x === 'number' && x > 0 && x < 1e8) : undefined;
    return { firmware: String(j.firmware ?? '').slice(0, 32), fwKnown: !!j.fwKnown, fwR6: j.fwR6, rateNow: Number(j.rateNow) || 0,
             shownHz: Number(j.shownHz) || 0, rateWhy: String(j.rateWhy ?? '').slice(0, 200), rateOffer: nums(j.rateOffer),
             rateOfferShown: nums(j.rateOfferShown), rateAuto: Number(j.rateAuto) || undefined, ratePinned: !!j.ratePinned,
             autoValue: Number(j.autoValue) || undefined };
  } catch { return null; }
}
const kS = (hz: number) => `${Math.round(hz / 1000)} kS/s`, kHzShown = (hz: number) => `${Math.round(hz / 1000)} kHz shown`;
/** R6: Automatic + the offer (each with its span shown). Older firmware: its one rate, said. Not known yet: one line. */
export function ahfRateOptions(h: AhfHw | null): { label: string; value: number }[] {
  if (h?.fwR6 && h.rateOffer?.length) {
    const auto = h.autoValue || 912_000;
    return [{ label: `Automatic${h.rateAuto ? ` · ${kS(h.rateAuto)} on this phone` : ''}`, value: auto },
            ...h.rateOffer.map((r, i) => ({ label: `${kS(r)} · ${kHzShown(h.rateOfferShown?.[i] || 0)}`, value: r }))];
  }
  if (h && h.rateNow > 0) return [{ label: `${kS(h.rateNow)} · ${kHzShown(h.shownHz)} (firmware ${h.firmware || 'older'}: one rate)`, value: 912_000 }];
  return [{ label: 'Set by the radio\u2019s firmware (shown once the server has opened it)', value: 912_000 }];
}
export function ahfTopLabel(h: AhfHw | null): string { return h && h.shownHz > 0 ? `${Math.round(h.shownHz / 1000)} kHz` : 'the radio\u2019s span'; }
// Airspy HF+ Discovery / Dual Port — ✗ b100: no longer drawn (ahfRateOptions); kept for any old reader.
export const RATE_OPTIONS_AHF = [
  { label: 'Client-controlled', value: 0 },
  { label: 'Full · 912 kHz',  value: 912_000 },
  { label: '768 kHz',         value: 768_000 },
  { label: '384 kHz (light)', value: 384_000 },
];
// ★★★ Airspy R2 / Mini — which fell to RATE_OPTIONS_RTL and was offered a dongle's rates, none of
// which it can do. An R2 does 10 and 2.5 MS/s, a Mini 6 and 3 (libairspy enumerates them from the
// device), and getConnectedRadio() cannot tell the two apart from VID/PID — so both boards' rates
// are listed and the shim snaps a pinned one to the radio's nearest (AirspySource::nearestRate).
// ★ Same list as `airspy` in vibe_setup_page.h's DRIVER_HW — edit both together.
export const RATE_OPTIONS_ASP = [
  { label: 'Client-controlled',        value: 0 },
  { label: '10 MS/s (R2, heavy)',      value: 10_000_000 },
  { label: '6 MS/s (Mini)',            value: 6_000_000 },
  { label: '3 MS/s (Mini, lightest)',  value: 3_000_000 },
  { label: '2.5 MS/s (R2, lightest)',  value: 2_500_000 },
];

/** ★ The Airspy R2 / Mini's 22 preset positions, in the tenths the server speaks (position x 10) —
 *  AirspySource::gainListTenthDb. What a per-band limit is chosen ON for that radio. */
const ASP_POSITIONS = Array.from({ length: 22 }, (_, i) => i * 10);

/** ★★ THE R820T/R828D's 29 TUNER GAINS, tenths of a dB. Fixed in the tuner, identical across
 *  every RTL dongle we support, and the reason the control is a slider: there is nothing between
 *  these values, so a typed number is a value the radio will quietly move.
 *  ★ 157 (15.7 dB) is in here and is the figure Stuart measured as the sweet spot on broadcast FM
 *    — a useful default for the AUTO toggle to fall back to rather than an invented number. */
const RTL_GAINS = [0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254,
                   280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496];

/** ★★★ THE SAME ELEVEN KEYS THE WEB CLIENT AND THE SETUP PAGE DRAW. The phone shows NAMES rather
 *  than the line art — a small glyph in a wrapped row is harder to read than a word, and the
 *  drawing is what a listener sees on the landing screen anyway.
 *  ★★★ THE KEYS ARE THE CONTRACT: they are what the config stores and what every other client
 *      looks up, so a key renamed here silently unsets an owner's choice on a radio they set up
 *      months ago. Redraw freely; rename never. See ANT_ICONS in web/client/src/main.ts. */
const ANT_ICONS = [
  { key: 'vertical',    label: 'Vertical' },
  { key: 'groundplane', label: 'Ground plane' },
  { key: 'whip',        label: 'Whip' },
  { key: 'discone',     label: 'Discone' },
  { key: 'dipole',      label: 'Dipole' },
  { key: 'longwire',    label: 'Long wire' },
  { key: 'loop',        label: 'Loop' },
  { key: 'deltaloop',   label: 'Delta loop' },
  { key: 'qfh',         label: 'QFH' },
  { key: 'yagi',        label: 'Yagi' },
  { key: 'dish',        label: 'Dish' },
];

/** ★★ V12 beta94 the community map's modes, as the Setup page lists them (AVIATION · MARITIME · MISC). */
const COMMUNITY_MODES: Array<[string, string]> = [['adsb', 'ADS-B'], ['acars', 'ACARS'], ['vdl2', 'VDL2'], ['hfdl', 'HFDL'], ['ndb', 'NDB'], ['vor', 'VOR map'],
  ['ais', 'AIS'], ['dsc', 'DSC'], ['navtex', 'NAVTEX'], ['sondes', 'Radiosondes'], ['aprs', 'APRS'], ['mesh', 'MeshCore'], ['meshtastic', 'Meshtastic']];
const K = {
  proto: 'vs_proto', advertise: 'vs_advertise', pinMode: 'vs_pinmode',
  pin: 'vs_pin', rate: 'vs_rate', fps: 'vs_fps', compress: 'vs_compress',
  webServer: 'vs_webserver',
  landingMsg: 'vs_landingmsg', landingUrl: 'vs_landingurl', landingLbl: 'vs_landinglbl', otherServers: 'vs_otherservers',
  idleKick: 'vs_idlekick', limitSoft: 'vs_limitsoft', askFirst: 'vs_askfirst',
  batteryPauseAt: 'vs_batpause',
  keepAlive: 'vs_keepalive',
  rawIq: 'vs_rawiq', rawIqMax: 'vs_rawiqmax', rawIqLanMaxHz: 'vs_rawiqlanmaxhz',
  decoderMax: 'vs_decodermax',
  rttySkimWorkers: 'vs_rttyskimworkers',   // ★ V12 the RTTY skimmer's search workers (0 = this device's default)
  lockedCentre: 'vs_lockedcentre', zoomSpectrum: 'vs_zoomspec', spectrogram: 'vs_spectrogram',
  /** ★★★ b101-setup-parity (Stuart 12-05: full Setup parity on phone, TV and web) the Setup page's Hide DC spike, a shared
   *  dial's per-listener extras (both absent = ON, Linux's defaults) and DAB own station per listener (absent = -1, the
   *  benchmark's rule) — RadioConfig dcRepair / sharedExtras / dabOwnStation. */
  dcRepair: 'vs_dcrepair', sharedExtras: 'vs_sharedextras', dabOwnStation: 'vs_dabown',
  idleGrace: 'vs_idlegrace', alwaysOn: 'vs_alwayson', antenna: 'vs_antenna', antennaIcon: 'vs_antennaicon', antSwitch: 'vs_antswitch', antRanges: 'vs_antranges', antFilters: 'vs_antfilters',
  antNames: 'vs_antnames', antPorts: 'vs_antports',
  antCover: 'vs_antcover',   // ★★ b101 the Setup page's ANTENNA PORTS group (`antennaPorts` JSON: in use, default, auto rows, return, hfDual) — ★★★ b101-setup-parity edited here (AntennaPortsSetup)   // ★ V12 per-port names, and the ports the radio last listed
  adminPw: 'vs_adminpw', adminPwCleared: 'vs_adminpw_cleared',   // ★★★ b101 the owner emptied it on purpose
  uncomp: 'vs_uncompressed', limitMin: 'vs_sessionlimit',
  advanced: 'vs_advanced', maxUsers: 'vs_maxusers',
  allowRanges: 'vs_allow', blockRanges: 'vs_block', blockedModes: 'vs_blockedmodes',
  dabRateBoost: 'vs_dabboost', adsb256: 'vs_adsb256', ism256: 'vs_ism256',
  vfoB: 'vs_vfob',   // ★★ V12 VFO A/B — the owner's switch; absent = on
  dabScanLabels: 'vs_dabscan',
  /** ★ RETIRED 2026-09-28 (the start-on-boot switch) — kept only so the stored value can be removed. */
  startOnBootRetired: 'vs_startonboot',
  gainLimits: 'vs_gainlimits', restGain: 'vs_restgain', agcLock: 'vs_agclock',
  gainLocks: 'vs_gainlocks', gainSplits: 'vs_gainsplits', gainCurves: 'vs_gaincurves',
  ifBwLimits: 'vs_ifbwlimits',
  rtlAgc: 'vs_rtlagc', tunerBwAuto: 'vs_tunerbwauto', publicName: PUBLIC_NAME_KEY,
  publicOnTour: 'vs_publicontour',   // ★★ b101 ON TOUR — the owner's switch
  ppm: 'vs_ppm', directSampling: 'vs_directsampling', autoDs: 'vs_autods', autoDsMhz: 'vs_autodsmhz',
  convOffsetMhz: 'vs_convoffset', convLoMhz: 'vs_convlo', convHiMhz: 'vs_convhi', convDown: 'vs_convdown',
  proxies: 'vs_proxies', radioUse: 'vs_radiouse', oneRadioPerIp: 'vs_oneradioperip',
  landingHz: 'vs_landinghz', landingMode: 'vs_landingmode', biasT: 'vs_biast',
  landingDabCh: 'vs_landingdabch', landingDabSid: 'vs_landingdabsid', landingDabSvc: 'vs_landingdabsvc',
  landingAdsb: 'vs_landingadsb', adsbKeep: 'vs_adsbkeep',
  landingMap: 'vs_landingmap', landingModes: 'vs_landingmodes', mapKeep: 'vs_mapkeep',   // ★★★ beta96 the landing map
  bgMode: 'vs_bgmode',   // ★★★ b96-bgsplit the BACKGROUND whole-radio mode ('' = manual; absent = derived once from mapKeep)
  singleMode: 'vs_singlemode',   // ★★★ beta96 the single-mode radio ('' = not chosen, 'general', or the token)
  radioLabel: 'vs_radiolabel',
  mdnsName: 'vs_mdnsname',   // ★ SC beta96 the address on this network ('' = from the name) — DEVICE_ONLY in the mirror
  /** ★★ The owner's Broadcast FM defaults + REMEMBER / RETURN (vibe_fm_defaults.h), one JSON value — see FmDefaults. */
  fmDefaults: 'vs_fmdefaults',
  /** ★ An Icom's five settings (icomPhoneFields), one JSON value — see the ICOM TRANSCEIVER card. */
  icom: 'vs_icom',
  /** ★★ b104 a TEF6686's two (VibeTef.prepareStart): FM de-emphasis ('' = the phone's region) and the RF AGC threshold. */
  tefDeemph: 'vs_tefdeemph',
  tefAgc: 'vs_tefagc',
  /** ★★★ V12 background decoding — the radio's profiles, exactly RadioConfig::bgDecode's JSON ('' = none). */
  bgDecode: 'vs_bgdecode',
  /** ★★★ V12 the idle DX scanner — exactly RadioConfig::dxScan's JSON ('' = never set: off). */
  dxScan: 'vs_dxscan',
  /** ★★ V12 beta96 share ADS-B with flight trackers — exactly RadioConfig::adsbFeed's JSON ('' = never set: off). */
  adsbFeed: 'vs_adsbfeed',
  /** ★★ V12 beta96 server-level aircraft feed sources — exactly ServerConfig::aircraftFeeds' JSON list ('' = none). */
  aircraftFeeds: 'vs_aircraftfeeds',
  /** ★★ V12 beta96 the standalone AIR & SEA map's limits (ServerConfig::mapViewers, default 20; mapTimeMin, 0 = none). */
  mapViewers: 'vs_mapviewers', mapTimeMin: 'vs_maptimemin',
  /** ★★ b101 LIVE NOW's limit (ServerConfig::galleryLiveViewers, default 10, 0 = no limit). */
  galleryLiveViewers: 'vs_galleryliveviewers',
  /** ★★★ b101 (audit 12-05) the owner's heat rule (vibe_thermal.h; the Setup page's heatShed / heatShedC). Absent = OFF, 90 °C. */
  heatShed: 'vs_heatshed', heatShedC: 'vs_heatshedc',
  /** ★★ V12 the gallery — size (MB), may everyone see it, are listeners' decodes kept. Absent = 100 / yes / yes. */
  galleryMb: 'vs_gallerymb', galleryPublic: 'vs_gallerypublic', gallerySaveLive: 'vs_gallerysavelive',
  /** ★★ V12 beta94 the COMMUNITY MAP (vibe_community.h) — the owner's switch. Absent = off. */
  communityMap: 'vs_communitymap', communityOff: 'vs_communityoff',
  /** ★★ V12 beta98 maps + gallery on the landing screen / the directory (vibe_landing_viewers.h). Absent = maps+gallery, landing only. */
  landingLinks: 'vs_landinglinks', landingLinksWhere: 'vs_landinglinkswhere',
  /** ★★ V12 beta90 PSK Reporter (switch, receiver callsign, antenna text), "Also send WSPR spots to WSPRnet", and the
   *  DMR ID lookup (RadioID.net). Absent = off / empty. */
  pskrOn: 'vs_pskron', pskrCall: 'vs_pskrcall', pskrAntenna: 'vs_pskrantenna', wsprnetOn: 'vs_wsprneton', wsprnetCall: 'vs_wsprnetcall', pskrStatsOn: 'vs_pskrstatson', dmrIdLookup: 'vs_dmridlookup',
  /** ★★ V12 VibeAGC for SDRplay (0 automatic, 1 on, 2 off). */
  rspVibeAgc: 'vs_rspvibeagc',
  /** ★ The wide impulse blanker (0 off, 1 auto below 30 MHz, 2 on). Absent = 1, the server's default. */
  nbWide: 'vs_nbwide',
  /** ★★★ The SDRplay card (services/rspCard.ts), one JSON value; and the RSP's own hwinfo capabilities as last served. */
  rsp: 'vs_rsp', rspCaps: 'vs_rspcaps',
  /** ★★ The Airspy HF+'s calibration, ppb, as typed ('' / 0 = the radio's own). */
  ppb: 'vs_ppb',
};

/** ★★★ HOW LONG THE SETTINGS SCREEN WAITS FOR A DAB QUICK SCAN, and the number its hint QUOTES — one
 *  constant, so the two cannot disagree again (2026-10-06: "SCANNING 11A… 38 s" under "stops at 15 s").
 *  The engine's own scan is capped at 15 s; around it the radio is opened, a private receiver started
 *  and stopped, and the loopback request has 3 s to connect and 25 s to answer (dabScanHttp). 45 s
 *  covers all of that on a slow box with room to spare, and nothing ever counts past it. */
const DAB_SCAN_LIMIT_S = 45;

/** ★★ WHAT THIS SCREEN CAN SERVE, in one sentence for the two places that say it (no radio found; a Start that
 *  failed). Kept in step with the drivers getConnectedRadio reports (rtl, airspyhf, airspy, hackrf, sdrplay, icom)
 *  and with icom_models.h's supported Icom models by scripts/check-icom-servermode.mjs. */
/** ★★★ b101 the idle grace in words, for "Power down the radio" — it was always "five minutes" whatever the Setup page set. */
const idleGraceWords = (sec: number) => (!(sec > 0) ? 'At once'
  : sec < 60 ? `After ${Math.round(sec)} seconds`
  : sec === 60 ? 'After a minute'
  : `After ${Math.round(sec / 60)} minutes`);
/** The engine's audio sentences start in lower case (they follow "Audio: " elsewhere); here one stands alone. */
const capFirst = (t: string) => (t ? t.charAt(0).toUpperCase() + t.slice(1) : t);

const SERVABLE_RADIOS = 'VibeServer can serve an RTL-SDR, an Airspy HF+, an Airspy R2 or Mini, a HackRF, an SDRplay '
  + 'RSP (Android 8.0 or later), a TEF6686 receiver (its USB lead plus its line-out in a USB sound card) or \u2014 '
  + 'receive only \u2014 an Icom IC-7300 on its USB lead.';

/** Is DAB in the owner's blocked-modes list? Same reading as the engine's (any case, , ; or space). */
const dabBlockedNow = (csv: string) =>
  csv.split(/[,;\s]+/).filter(Boolean).some((t) => t.toLowerCase() === 'dab');

/* ★★★ V12 THE THREE LOCKED-RANGE PROFILES, IN WORDS (vibe_bench_profiles.h — Stuart, 2026-11-17/18): "CPU/RAM:" then
 *  "50 DAB users @ 8 MS/s" / "25 WFM + Advanced RDS users @ …" / "200 SSB/AM/NFM users @ …", each saying which bound set
 *  it, never a line for a profile not measured. ONE RULE, TWO READERS: vibe_setup_page.h benchProfileLines says the same;
 *  scripts/test-setup-bench-wide.mjs runs both on one result. */
function benchRateWords(hz: any) {
  const v = Number(hz) || 0;
  if (v < 1e6) return Math.round(v / 1e3) + ' kS/s';
  return String(Number((v / 1e6).toFixed(3))) + ' MS/s';
}
function benchProfileLine(p: any, what: string) {
  if (!p || typeof p.n !== 'number') return '';
  // ★★★ NOT "0 users" — the SHARED front end did not keep up (vibe_setup_page.h benchProfileLine says why)
  if (p.by === 'capture')
    return what + ' @ ' + benchRateWords(p.rate) + ': the shared front end (one capture for every listener) did not keep up '
         + 'at this rate here, so there is no listener figure';
  const n = Math.max(0, p.n | 0);
  let s = n + ' ' + what + (n === 1 ? ' user' : ' users') + ' @ ' + benchRateWords(p.rate);
  if (Number(p.blocks) >= 2) s += ', ' + p.blocks + ' blocks';
  if (p.by === 'ram') s += ' (set by RAM)';
  else if (p.by === 'cpu') s += ' (set by CPU)';
  return s;
}
function benchProfileLines(lu: any) {
  if (!lu) return [];
  const out: string[] = [];
  const dab = benchProfileLine(lu.dab, 'DAB'), wfm = benchProfileLine(lu.fmPlain, 'WFM'),
        fm = benchProfileLine(lu.fm, 'WFM + Advanced RDS'),
        nb = benchProfileLine(lu.narrow, 'SSB/AM/NFM');
  if (dab) out.push(dab); else if (lu.dabWhy) out.push('DAB: ' + lu.dabWhy);
  if (wfm) out.push(wfm);
  if (fm) out.push(fm);
  if (nb) out.push(nb);
  return out;
}
/* END benchProfileLines */
/** ★ The profile blocks a saved result holds: the quick one (only in the new shape), then each wide one with its USB bus
 *  verdict. A wide result comes only from the desktop server's WIDE BENCHMARK; this screen shows one if the file has it. */
function benchProfileBlocks(j: any): { head: string; lines: string[]; usb?: string; unusable?: boolean }[] {
  const out: { head: string; lines: string[]; usb?: string; unusable?: boolean }[] = [];
  const lu = j?.lockedUsers;
  if (lu && (lu.fm || lu.narrow || lu.dab)) out.push({ head: 'Quick benchmark \u2014 locked range (one capture shared by every listener), CPU/RAM:', lines: benchProfileLines(lu) });
  for (const k of Object.keys(j?.wide || {})) {
    const w = j.wide[k];
    if (!w || !w.rate) continue;
    const u = w.usb || {};
    const unusable = !u.notRun && !u.ok;
    const usb = u.notRun ? 'USB bus: not tested \u2014 ' + u.notRun
      : u.ok ? `USB bus: kept up (${Number(u.deliveredPct || 0).toFixed(2)} % delivered, ${(u.usbDrops || 0) + (u.iqDrops || 0)} drops)`
      : `USB bus: could not keep up (${u.why || Number(u.deliveredPct || 0).toFixed(2) + ' % delivered'})`;
    out.push({ head: `Wide benchmark \u2014 ${w.label || w.driver || 'radio'} @ ${benchRateWords(w.rate)} \u2014 CPU/RAM:`
                     + (unusable ? ' not usable at this rate (the USB bus could not keep up)' : ''),
               lines: benchProfileLines(w), usb, unusable });
  }
  return out;
}

/* ★★★ beta96 the NEW-MODE rule lives in ../utils/newModes (the server's vibe_decoder_reach.h newModesState): a switch an
 *  update added stays OFF on a restricted or single-mode radio until the owner ticks it. docs/v12/NEW-MODES-OFF.md */
export { newModeOff } from '../utils/newModes';

export default function ServerModeScreen({ navigation, route, tokens }: Props) {
  const { font: F } = themeFor();
  /* ★★★ IN THE USER'S COLOURS (Stuart, 2026-10-12: "Follow the text colour except for when the colours have a
   *  meaning … yes colours apply everywhere") — text roles in the TEXT colour, keys / selectors / switches in the
   *  CONTROLS colour, meanings (errors, warnings, grades, the landing station, START green / STOP red) fixed
   *  through the clash rule. The roles are named in constants/serverPalette.ts. */
  const C = serverPalette(tokens);

  const [proto, setProto]         = useState<Proto>('vibeserver');
  /* ★ VibeServer Lite mounts THIS screen (lite/app/index.js) and is a VibeServer-only build —
   *  Stuart, 2026-09-18: "rtl-tcp can be fully removed". AGENTS.md: a control that cannot work is
   *  removed, not left inert, so with this param the protocol picker is absent and a saved
   *  'rtltcp' is never restored. The main app never passes it; nothing changes here for it. */
  const vibeServerOnly = !!(route.params as any)?.vibeServerOnly;
  const [name, setName]           = useState(route.params?.name ?? 'VibeSDR');
  const [mdnsName, setMdnsNameSt] = useState('');   // ★ SC beta96
  const [advertise, setAdvertise] = useState(true);
  const [pinMode, setPinMode]     = useState<PinMode>('random');
  const [pin, setPin]             = useState(() => randomPin(Date.now()));
  const [rate, setRate]           = useState(0);          // 0 = client-controlled
  const [fps, setFps]             = useState<FpsTier>(DEFAULT_FPS_TIER);   // ★ Default · 10 for a new server; a saved key wins (below)
  const [compress, setCompress]   = useState(true);
  // ★ Admin password — protects the CONTROLS (bias-T, direct sampling, calibration), not
  // access. Deliberately separate from the listening PIN: Hans's server is open to everyone
  // and still must not let a visitor put DC on the feedline.
  const [adminPw, setAdminPw]     = useState('');
  /** ★★★ b101 the owner emptied the password field THEMSELVES — the only empty that may replace a stored password. */
  const [adminPwCleared, setAdminPwCleared] = useState(false);
  // ★★★ ADVANCED MODE. NOT "Full" — the Mac and the Pi serve SEVERAL radios behind a front door,
  // and a phone serves ONE (it cannot power three over OTG), so "Full" would promise a parity it
  // cannot deliver (Stuart, 2026-08-12). It adds no process and no second port: everything it
  // offers is applied to the radio this app is already running.
  /* ★★★ beta96 (Stuart 11-26) FULL'S OLD "SIMPLE / ADVANCED" TOGGLE IS GONE. With the tabbed page every setting is in its
   *  section, and "Simple" now means only the entry's VibeServer Simple (Local Network Only). What it decided is decided
   *  where it belongs: ONE LISTENER or MANY is "Listeners" (maxUsers) and "Operating mode" (radioUse) on the RADIO tab.
   *  Full is therefore always what Advanced was — EXCEPT with the web client off, where the admin page (log, banning) has no
   *  way to be reached, so those parts stay off exactly as the old toggle forced them (Stuart 2026-08-19). */
  const [webServer, setWebServer] = useState(true);
  const advanced = webServer;
  const [landingMsg, setLandingMsg] = useState('');
  const [landingUrl, setLandingUrl] = useState('');
  const [landingLbl, setLandingLbl] = useState('');
  /* ★★★ "OTHER SERVERS I HOST" (Stuart 12-20) — the editor's rows as typed; otherServersText() is what is stored and sent. */
  const [otherRows, setOtherRows] = useState<{ type: string; url: string; desc: string }[]>([]);
  const [otherTypeFor, setOtherTypeFor] = useState(-1);   // the row whose type list is open
  const otherServers = otherServersText(otherRows);
  const setOtherRow = (i: number, p: Partial<{ type: string; url: string; desc: string }>) =>
    setOtherRows((v) => v.map((x, j) => (j === i ? { ...x, ...p } : x)));
  const [eibiBusy, setEibiBusy]     = useState(false);
  const [eibiMsg, setEibiMsg]       = useState('');
  /** The time limit as a GUARANTEE rather than a deadline, and the optional idle release. */
  const [limitSoft, setLimitSoft]   = useState(false);
  /** ★★ Ask before tuning on a shared dial (docs/TUNING-ETIQUETTE.md). Off by default. */
  const [askFirst, setAskFirst]     = useState(false);
  const [idleKick, setIdleKick]     = useState(0);
  /** ★ Suspend the server at this battery % (0 = never); it resumes 20 points above (2026-09-17). */
  const [batteryPauseAt, setBatteryPauseAt] = useState(0);
  /** ★★★ KEEP RADIO ALIVE (2026-10-06) — see VibeServerBoot.keepRadioAliveDefault. Starts ON on a TV or TV box (the
   *  native constant, the one rule); a saved choice wins. */
  const [keepAlive, setKeepAlive] = useState<boolean>((NativeModules as any).VibeLocalSDR?.keepRadioAliveDefault === true);
  /** ★ RAW IQ OUT: 0 off, 1 local network, 2 local and public; and the stream cap (0 = default). */
  const [rawIq, setRawIq]           = useState(0);
  const [rawIqMax, setRawIqMax]     = useState(0);
  const [rawIqLanMaxHz, setRawIqLanMaxHz] = useState(0);
  /** ★★ DECODERS AT ONCE (RTTY, WEFAX, SSTV, time signals, FT8) — 0 = the default for this device.
   *  The benchmark measures each decoder here and sets it at first setup (see applyBench). */
  const [decoderMax, setDecoderMax] = useState(0);
  const [rttySkimWorkers, setRttySkimWorkers] = useState(0);
  /** Machine-wide spectrum slowdown when nobody is looking — lives with the frame rate. */
  /** ★ Locked mode only: the captured window everyone shares, and real bins at deep zoom. */
  const [lockedCentre, setLockedCentre] = useState(0);
  // ★ ON by default, as the browser's setup page has it: a shared receiver that goes blocky the
  //   moment somebody zooms reads as a poor receiver rather than as a setting nobody switched on.
  //   The cost is a little CPU, which is the trade the label now states.
  const [zoomSpec, setZoomSpec]     = useState(true);
  /** ★★★ b101-setup-parity Hide DC spike / the shared dial's extras (ON) and DAB own station (-1 = the benchmark's rule). */
  const [dcRepair, setDcRepair] = useState(true);
  const [sharedExtras, setSharedExtras] = useState(true);
  const [dabOwnStation, setDabOwnStation] = useState(-1);
  const [dabOwnN, setDabOwnN] = useState(0);   // ★ the benchmark's dabStations.n (0 = not measured)
  const [benchAll, setBenchAll] = useState<any>(null);   // ★★★ b101-setup-parity the whole last benchmark (Decode everything's estimates)
  const [spectrogram, setSpectrogram] = useState(false);
  /** Power down the radio when nobody is listening. ON by default; it never releases the dongle. */
  /* ★ OFF by default on a TELEVISION (Stuart, 2026-09-19): mains-powered, so parking saves nothing worth having,
   *  and a Sony powers down a USB port that goes quiet in standby — a parked dongle may not be there for the
   *  next listener. A saved choice still wins; this is only the starting value. */
  const [idleGrace, setIdleGrace]   = useState((NativeModules as any).VibeLocalSDR?.isTv ? 0 : 300);
  /** ★★★ b101 ALWAYS ON — "Power down the radio" switched OFF. It used to be written as a grace of 0, which the engine
   *  reads as "park AT ONCE" (armIdlePark), so the screen's "keeps capturing" was not what happened; now it is its own
   *  setting, the Setup page's "Let go after: Never — always on". The grace keeps its other meanings (the mode-leave
   *  wait, the held session). */
  const [alwaysOn, setAlwaysOn]     = useState(!!(NativeModules as any).VibeLocalSDR?.isTv);
  const [antenna, setAntenna]       = useState('');
  const [antennaIcon, setAntennaIcon] = useState('');
  /** ★ The external antenna switch (2026-10-09) — services/antennaSwitch.ts, components/AntennaSwitchSetup.tsx. */
  const [antSwitch, setAntSwitch] = useState<AntennaSwitchCfg>(EMPTY_SWITCH);
  /** ★ Whether a switch was SAVED as on when this screen loaded — what the V11 gate (ANT_SWITCH_SETUP) shows the section for. */
  const antSwitchSaved = useRef(false);
  /** ★ What the aerial covers / which filters are fitted (2026-10-09) — the shared text format (utils/antennaBands.ts). */
  const [antRanges, setAntRanges] = useState('');
  const [antFilters, setAntFilters] = useState('');
  /** ★ V12 the owner's name for each of the radio's own ports (`antennaNames`, a JSON object keyed by port) and the
   *  ports themselves — FROM THE RADIO (the running engine's hwinfo `antennas`), remembered so they can be edited while
   *  stopped. The app knows no radio's ports of its own. */
  const [antNames, setAntNames] = useState('');
  const [antPorts, setAntPorts] = useState<string[]>([]);
  /** ★★ b101 `antennaPorts` (the Setup page's Antenna ports card) — ★★★ b101-setup-parity edited here too (AntennaPortsSetup),
   *  and sent by every Start (check-remote-keys: every page-set key is taken back). */
  const [antCover, setAntCover] = useState('');
  /**
   * ★★★ HOW WILL THIS RADIO BE USED — and it is asked FIRST in Advanced, because it decides which
   *     of the questions below even apply. A shared radio has a locked range and a listener count;
   *     a single-user one has neither and gets the allow/block lists instead. Asking it last means
   *     answering questions that the next answer makes irrelevant — the web setup page learnt this
   *     and says so in its own comment; this is the same choice, worded the same way.
   * ★★ 'single' = one user at a time, the whole radio and every control, as if it were plugged
   *    into their machine. 'locked' = you choose the window, listeners tune inside it and cannot
   *    move the radio for everybody.
   * ★ Simple mode IS 'single' without the restrictions, so this only appears under Advanced.
   */
  const [radioUse, setRadioUse]   = useState<'single' | 'locked'>('single');
  /** ★ True = refuse a second radio to one address. Default true, as the server's own default. */
  const [oneRadioPerIp, setOneRadioPerIp] = useState(true);
  // ★ Listeners sharing the radio. 1 = single occupant, which is Simple mode's behaviour.
  const [maxUsers, setMaxUsers]   = useState(1);
  /** ★ The listener box's raw text — see the note where it is drawn. */
  const [usersText, setUsersText] = useState('1');
  /**
   * ★★★ THE BANDS THE SERVER ITSELF KNOWS, not a copy. vibe_bands.h is what resolves "fm" or
   *     "airband" when a limit is applied, so a list written again in TypeScript would drift from
   *     the one being enforced — and the copy that drifts is the one that quietly stops matching.
   *  ★ Empty until it arrives, and the editors simply show no band chips until then: an owner can
   *    still type a range, which is the half that never needed the list.
   */
  // ── ADVERTISE ON VIBESDR.NET ───────────────────────────────────────────────────────────────
  /** ★ Its own field rather than reusing the LOCAL NAME: what a phone answers to on the LAN
   *  ("Living room Pi") is not necessarily what its owner wants published to the world. It is
   *  PREFILLED from the local name, so for most people it is still one thing to check. */
  const [publicName, setPublicName]   = useState('');
  const [publicOn, setPublicOn]       = useState(false);
  const [publicBusy, setPublicBusy]   = useState(false);
  const [publicAddr, setPublicAddr]   = useState('');
  const [publicErr, setPublicErr]     = useState('');
  /** ★★ arm64 only. Where the tunnel is not in the build the switch is ABSENT, never inert —
   *  AGENTS.md: a control that works in one scenario and not another should be removed. */
  const [publicSupported, setPublicSupported] = useState(false);

  /** ★★ PERMANENT UNLESS THE OWNER SAYS OTHERWISE — the safe default and the common case. A club
   *  server up for the week of a contest is the exception, and an exception should be chosen.
   *  ★★★ AND IT ONLY ENDS THE LISTING. When the offer runs out the receiver carries on exactly as
   *      an unlisted VibeServer does — it is removed from the directory, not switched off
   *      (Stuart, 2026-08-22: "it simply reverts to an unlisted but still active vibeserver"). */
  const [publicTemp, setPublicTemp]   = useState(false);
  /** ★★ b101 ON TOUR (Stuart 12-02) — "List it as On tour" whatever the distance. The directory ALSO lists the server on
   *  tour by itself while its published place is more than 25 km from home (coarse grid squares, directory/src/tour.js);
   *  home is the place set below (LOC_KEY), sent to the directory only (VibeTunnel.setTour) and never published. */
  const [publicOnTour, setPublicOnTour] = useState(false);
  /* ★★★ THE TOGGLE SHOWS THE SHARE THE SERVER HAS, NOT A FRESH `false`. It always opened OFF, while the
   *  end time lives in VibeTunnel's prefs and in the directory — so a temporary share set and then
   *  restarted over (the app updated, the box rebooted) read OFF on screen, still ended on its own,
   *  and switching it "off" did nothing because it already looked off. The Sony, 2026-10-04: listed as
   *  a temporary share nobody could see on the TV. tunnelStatus().until is the server's own end. */
  const [publicUntil, setPublicUntil] = useState(0);
  const publicTempRef = useRef(false);
  publicTempRef.current = publicTemp;
  /** Set when the toggle is moved to match the server, so the republish effect does not treat it as
   *  the owner changing their mind (which would send a NEW end, or clear the real one). */
  const tempFromStatus = useRef(false);
  /** When the owner last moved it — the status lags a republish, so it must not undo a fresh choice. */
  const tempTouchedAt = useRef(0);
  const [publicForN, setPublicForN]   = useState('1');
  const [publicForU, setPublicForU]   = useState<'minutes'|'hours'|'days'|'weeks'|'months'>('days');

  /** ★ A month is 30 days and a week is 7 — this is an OFFER, not a calendar appointment, and
   *  nobody setting "2 months" means it to the hour. */
  const shareSeconds = () => {
    const n = Math.max(1, Math.floor(Number(publicForN) || 1));
    const mult = { minutes: 60, hours: 3600, days: 86400, weeks: 604800, months: 2592000 }[publicForU];
    return n * mult;
  };

  const [bands, setBands] = useState<Band[]>([]);
  /** ★★ V12 (2026-11-03) THE REGION DEFAULTS of the decoder switches, from the engine (LocalSdrShim::regionDefaultsJson,
   *  the setup page's vibeserver.json regionDefaults — ONE TABLE, vibe_decoder_reach.h): id → the words shown beside the
   *  switch. SAME off by default outside the Americas, DAB off by default in them. Only a DEFAULT — the owner's tap always
   *  wins: off is the id in the list as ever, ON against the default is "+id". Empty = region unknown (no position). */
  const [regionDefaults, setRegionDefaults] = useState<Record<string, string>>({});
  /** ★★★ beta96 the switches' generations, from the engine (modeGens) — which modes an update added. */
  const [modeGens, setModeGens] = useState<NM.ModeGens>(NM.NO_MODE_GENS);
  const [modeAllNote, setModeAllNote] = useState('');
  const [modeUndo, setModeUndo] = useState<string | null>(null);   // ★ ALL ON / ALL OFF: the list before, one tap back
  const [allowRanges, setAllowRanges] = useState('');
  const [blockRanges, setBlockRanges] = useState('');
  /** Modes and decoders switched off on this receiver, comma separated — see BLOCKABLE. */
  const [blockedModes, setBlockedModes] = useState('');
  /** ★ THE RATE SWITCH — "change the sample rate when a mode needs it" (DAB 2.048 MS/s, ADS-B 2.4), the base rate
   *  back when the mode ends. Still stored as dabRateBoost / vs_dabboost, so a saved choice carries over. */
  const [dabRateBoost, setDabRateBoost] = useState(false);
  /** ★★ V12 VFO A/B — may listeners add a second VFO (B)? On unless the owner says no (the server's default too). */
  const [vfoB, setVfoB] = useState(true);
  /** ★★★ V12 BACKGROUND DECODING — this radio's profiles (services/bgDecode; stored as RadioConfig::bgDecode's JSON),
   *  what the engine on this phone offers for them (null = an engine without it: the card is not drawn), the
   *  engine's own sentence when it would refuse them, and an epoch that remounts the editor when a stored value lands. */
  const [bgModel, setBgModel] = useState<BgModel>(() => emptyBgModel());
  // ★★★ V12 THE IDLE DX SCANNER (components/DxScanSetup) — and whether it was ever saved (off-and-never-set stores nothing)
  const [dxModel, setDxModel] = useState<DxScanModel>(() => parseDxScan(''));
  const [dxWasSet, setDxWasSet] = useState(false);
  const [bgCaps, setBgCaps] = useState<BgCaps | null>(null);
  const [bgProblem, setBgProblem] = useState('');
  const [bgEpoch, setBgEpoch] = useState(0);
  /** ★★ V12 THE GALLERY — the Setup page's defaults: 100 MB, everyone may see it, listeners' decodes kept. */
  const [galleryMb, setGalleryMb] = useState(100);
  const [galleryPublic, setGalleryPublic] = useState(true);
  const [gallerySaveLive, setGallerySaveLive] = useState(true);
  const [communityMap, setCommunityMap] = useState(false);   // ★★ V12 beta94 off unless the owner says
  const [landingLinks, setLandingLinks] = useState<LandingLinks>('maps+gallery');   // ★★ V12 beta98 (today's behaviour)
  const [landingLinksWhere, setLandingLinksWhere] = useState<LandingLinksWhere>('landing');
  const [communityOff, setCommunityOff] = useState('');      // ★ the modes left out ('' = all)
  const [galDisk, setGalDisk] = useState<{ freeBytes: number; usedBytes: number } | null>(null);
  /** ★★ V12 beta90 PSK REPORTER — off by default; the callsign is required (nothing is sent without one). */
  const [pskrOn, setPskrOn] = useState(false);
  const [pskrCall, setPskrCall] = useState('');
  const [pskrAntenna, setPskrAntenna] = useState('');
  const [wsprnetOn, setWsprnetOn] = useState(false);
  /** ★ WSPRnet's own callsign (Stuart 2026-11-21) — '' = the PSK Reporter name when that is a callsign (vibe_spot_report.h wsprCallOf). */
  const [wsprnetCall, setWsprnetCall] = useState('');
  /** ★★ 12-10 PSK Reporter's own 24 h totals (hourly, opt-in) for the gallery's PSK REPORTER tab. */
  const [pskrStatsOn, setPskrStatsOn] = useState(false);
  const [dmrIdLookup, setDmrIdLookup] = useState(false);
  const [pskrStatus, setPskrStatus] = useState('');
  /** ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS (components/AdsbFeedSetup) — off by default; its status line. */
  const [afModel, setAfModel] = useState<AdsbFeedModel>(() => parseAdsbFeed(''));
  const [afStatus, setAfStatus] = useState('');
  /** ★★ V12 beta96 SERVER-LEVEL AIRCRAFT FEEDS (components/AircraftFeedsSetup) — none by default; each source's status line. */
  const [feeds, setFeeds] = useState<FeedSource[]>([]);
  const [feedLines, setFeedLines] = useState<string[]>([]);
  /** ★★ V12 beta96 the standalone AIR & SEA map's limits and its viewers now. */
  const [mapViewers, setMapViewers] = useState(MAP_VIEWERS_DEFAULT);
  const [mapTimeMin, setMapTimeMin] = useState(0);
  const [galleryLiveViewers, setGalleryLiveViewers] = useState(GALLERY_LIVE_VIEWERS_DEFAULT);   // ★★ b101 LIVE NOW's limit
  /** ★★★ b101 (audit 12-05) THE OWNER'S HEAT RULE — off / 90 °C (Linux's defaults); heatSrc = what it reads on this device. */
  const [heatShed, setHeatShed] = useState(false);
  const [heatShedC, setHeatShedC] = useState(90);
  const [heatSrc, setHeatSrc] = useState<HeatSource | null>(null);
  const [mapViewersNow, setMapViewersNow] = useState('');
  /** ★★ V12 VibeAGC for SDRplay: 0 automatic (on with the OpenRSP driver), 1 on, 2 off — drawn only for an RSP. */
  const [rspVibeAgc, setRspVibeAgc] = useState(0);
  /** ★ The wide impulse blanker: 0 off, 1 auto (below 30 MHz — the Setup page's and the server's default), 2 on. */
  const [nbWide, setNbWide] = useState(1);
  /** ★★★ The SDRplay card — RadioConfig's keys and defaults (services/rspCard). Drawn and sent only for an RSP. */
  const [rspCard, setRspCard] = useState<RspCard>(() => ({ ...RSP_DEFAULTS }));
  /** ★ The RSP's own capability object (hwinfo `radio`) as last read while serving — which rows its model has. */
  const [rspLive, setRspLive] = useState<any>(null);
  const onRspCard = (c: RspCard) => { setRspCard(c); void AsyncStorage.setItem(K.rsp, JSON.stringify(c)); };
  /** ★★ The Airspy HF+'s calibration in ppb, as typed. */
  const [ppbText, setPpbText] = useState('');
  /* ★★★ A stall or crash at a rate a mode boosted to (vibe_rate_guard.h), read from the engine's record on mount. While
   *  one is recorded the switch is drawn off and disabled, and the saved choice is turned off too — the engine turned
   *  it off, and this screen's copy would otherwise send it back at the next Start. */
  const [rateGuard, setRateGuard] = useState<RateGuardState | null>(null);
  /** ★★ ADS-B at 2.56 MS/s on an RTL — never the default; acts only with the switch above on. */
  const [adsb256, setAdsb256] = useState(false);
  /** ★★ V12 ISM at 2.56 MS/s on an RTL (MeshCom 433.175 beside LoRa APRS 433.775) — never the default. */
  const [ism256, setIsm256] = useState(false);
  /** ★ LITE ONLY — the DAB whole-multiplex label scan (every station's name/text, not just the one playing).
   *  -1 = the server's default (OFF on VibeServer Lite: it costs a 32-bit box real CPU), 0 off, 1 on.
   *  Stuart, 2026-09-19: off on Lite "but with a toggle in the options"; the main app keeps it on, no switch. */
  const isLite = !!(NativeModules as any).VibeLocalSDR?.isLite;
  /** ★ A television: no battery (its battery service is invented — see VibeServerBoot), mains power. */
  const isTv = !!(NativeModules as any).VibeLocalSDR?.isTv;
  /* ★★★ beta96 b96-setupux which sections are open — remembered per device (AsyncStorage SECTIONS_KEY); a red "!" opens
   *  its section by itself (sectionOpen). Read once; a failed read is "all closed", never an error. */
  const [secMemo, setSecMemo] = useState<SectionMemo>(EMPTY_MEMO);
  useEffect(() => {
    AsyncStorage.getItem(SECTIONS_KEY).then((v) => setSecMemo((m) => ({ ...m, stored: parseStored(v) }))).catch(() => {});
  }, []);
  const secPersist = (m: SectionMemo) => { setSecMemo(m); AsyncStorage.setItem(SECTIONS_KEY, JSON.stringify(m.stored)).catch(() => {}); };
  /* ★★★ beta96 (Stuart 11-26) FULL IS TABBED — SERVER | RADIO, like the web Setup page — and a section is RED only after a
   *  START it stopped (secTried: the keys START was refused for; each stays red until fixed, then forgotten). */
  const [fullTab, setFullTab] = useState<FullTab>('server');
  const [secTried, setSecTried] = useState<Record<string, boolean>>({});
  const [startRefused, setStartRefused] = useState('');
  /** ★ "Start automatically when power returns" — offered only on Android 5.0–7.0 (VibeBootStart.MAX_SDK), where
   *  Android may give the radio back after a restart (Kiko's Moto G, 2026-10-02). Stored natively: the boot
   *  receiver reads it with no JS running. */
  const startOnPowerSupported = !!(NativeModules as any).VibeLocalSDR?.startOnPowerSupported;
  const [startOnPower, setStartOnPowerState] = useState<boolean>(() => {
    try { return !!(NativeModules as any).VibeLocalSDR?.getStartOnPower?.(); } catch { return false; }
  });
  const setStartOnPower = (on: boolean) => {
    setStartOnPowerState(on);
    try { (NativeModules as any).VibeLocalSDR?.setStartOnPower?.(on); } catch { /* ★ never blocks the screen */ }
  };
  const [dabScanLabels, setDabScanLabels] = useState(-1);
  /* ★★★ NO "START ON BOOT" ANY MORE (2026-09-28). The switch promised a server that comes back by itself
   *  after a power cut, and on the Sony it could not: BOOT_COMPLETED started the restore, and 60 s later
   *  it gave up with "no USB permission" — Android does not grant a USB device that was present at boot,
   *  only one that is ATTACHED while the system is up. Stuart: "we would be promising something that we
   *  couldnt achieve". The switch, the boot receiver and every sentence that promised it are gone; the
   *  stored value is removed below so nothing reads it again. What remains is the attach itself (see
   *  MainActivity.resumeServerIfWanted), which Android DOES grant and which promises nothing. */
  /* ★★★ THE BENCHMARK (VibeBenchmark / vibe_benchmark.h). Lite runs it at FIRST setup — that is the class of
   *  box that needs it — and applies what it finds: red = off by default, with the reason shown, and the owner
   *  may switch it back on. Everywhere else it is a button and nothing is changed without being asked.
   *  ★ Never on an already-running server: it takes the radio off the air. */
  const [benchRows, setBenchRows] = useState<any[]>([]);
  /** ★★★ V12 the locked-range profiles' lines (benchProfileBlocks) — the same words as the setup page. */
  const [benchProfiles, setBenchProfiles] = useState<{ head: string; lines: string[]; usb?: string; unusable?: boolean }[]>([]);
  /** ★ How long the last measurement took, s (0 = not said — an older engine). Shown under the table. */
  const [benchSec, setBenchSec] = useState(0);
  const [benchBusy, setBenchBusy] = useState(false);
  const [benchNote, setBenchNote] = useState('');
  /** ★ {step, steps, label} while it runs — polled from the engine. See runBench. */
  const [benchProg, setBenchProg] = useState<{ step: number; steps: number; label: string } | null>(null);

  const applyBench = React.useCallback((j: any, firstSetup: boolean) => {
    setBenchRows(Array.isArray(j?.rows) ? j.rows : []);
    setDabOwnN(Number(j?.dabStations?.n) > 0 ? Number(j.dabStations.n) : 0);
    setBenchAll(j && Array.isArray(j.rows) ? j : null);   // ★★★ b101-setup-parity DAB own station's note
    setBenchProfiles(benchProfileBlocks(j));
    setBenchSec(Number(j?.benchSec) > 0 ? Number(j.benchSec) : 0);
    if (!j || !firstSetup) return;
    const row = (id: string) => (j.rows || []).find((r: any) => r.id === id);
    const notes: string[] = [];
    const rdsx = row('rdsx_2048'), scan = row('dab_scan');
    /* ★★★ REFERENCE GRADE OR NOT AT ALL (Stuart, 2026-09-29: "I'd rather sacrifice the ultimate bottom devices to
     *  make it more accurate and reference grade"). Advanced RDS now runs a dedicated measurement path (MpxMeasure);
     *  on a box near its limit it skips blocks to protect audio, so the figures update unevenly. Only GREEN keeps it;
     *  amber is off as well as red. The same rule is in vibe_setup_page.h benchApplyDefaults — keep them in step. */
    // ★ One running list: two switches turned off by the same measurement must not overwrite each other.
    let bm = blockedModes;
    if (rdsx && rdsx.grade !== 'green' && rdsx.grade !== 'none' && !/(^|,)rds(,|$)/.test(bm)) {
      bm = bm ? bm + ',rds' : 'rds';
      setBlockedModes(bm); AsyncStorage.setItem(K.blockedModes, bm);
      notes.push(`Advanced RDS is off — it measured ${Math.round(rdsx.pct)}% of a core here, and it only runs where it can measure to reference standard.`);
    }
    /* ★★ V12 BAND SPOTS — the same rule as vibe_setup_page.h benchApplyDefaults (ONE RULE, TWO READERS): only a GREEN box
     *  offers "Digital spots: Band" by default. The owner can always switch it back on. */
    const band = row('dec_ft8band');
    if (band && band.grade !== 'green' && band.grade !== 'none' && !/(^|,)spotsband(,|$)/.test(bm)) {
      bm = bm ? bm + ',spotsband' : 'spotsband';
      setBlockedModes(bm); AsyncStorage.setItem(K.blockedModes, bm);
      notes.push(`The band skimmer is off — a busy band measured ${Math.round(band.pct)}% of a core here. Switch it on to offer it anyway.`);
    }
    /* ★★ KEEP-SHARP ZOOM (Stuart, 2026-10-29) — the same rule as vibe_setup_page.h benchApplyDefaults: ON unless the
     *  box measured RED carrying it beside WFM stereo. The owner can switch it back on. */
    const zoom = row('zoom_2048');
    if (zoom && zoom.grade === 'red' && zoomSpec) {
      setZoomSpec(false); AsyncStorage.setItem(K.zoomSpectrum, '0');
      notes.push(`Keep the spectrum sharp is off — zooming in measured ${Math.round(zoom.pct)}% of a core here. Switch it on to use it anyway.`);
    }
    // ★★ V12 beta91 FT8 / FT4 dig deeper is AUTOMATIC (ft8DeepAutoFrom): nothing is written here — the chip shows it.
    /* ★★ V12 LoRa ON EVERY CHANNEL ("lora+all", under LoRa) — the one INVERTED rule, as vibe_setup_page.h
     *  benchApplyDefaults: GREEN dec_lora_all ticks it ON, anything else leaves it off with the figure. Never hidden. */
    const lall = row('dec_lora_all');
    if (lall && lall.grade !== 'none') {
      const has = new RegExp('(^|,)lora\\+all(,|$)').test(bm);
      if (lall.grade === 'green') {
        if (!has) { bm = bm ? bm + ',lora+all' : 'lora+all'; setBlockedModes(bm); AsyncStorage.setItem(K.blockedModes, bm); }
        notes.push(`LoRa on every channel is on — it measured ${Math.round(lall.pct)}% of a core here at its busiest thread, so it was turned on.`);
      } else {
        if (has) { bm = bm.split(',').filter((t: string) => t !== 'lora+all').join(','); setBlockedModes(bm); AsyncStorage.setItem(K.blockedModes, bm); }
        notes.push(`LoRa on every channel is off — it measured ${Math.round(lall.pct)}% of a core here at its busiest thread. Switch it on to use it anyway; the default channels decode either way.`);
      }
    }
    /* ★★ V12 2026-11-24 ACARS + VDL2 AT 8 MS/s ("avdata+8m", under the datalink) — lora+all's INVERTED rule, as
     *  vibe_setup_page.h benchApplyDefaults: GREEN dec_avboth ticks it ON, anything else leaves it off with the figure.
     *  Only where the radio lists 8 MS/s (the row is drawn nowhere else). Never hidden. */
    const avb = row('dec_avboth');
    if (avb && avb.grade !== 'none' && capsAllowMode(radioCapsNow, 'avdata+8m')) {
      const has = new RegExp('(^|,)avdata\\+8m(,|$)').test(bm);
      if (avb.grade === 'green') {
        if (!has) { bm = bm ? bm + ',avdata+8m' : 'avdata+8m'; setBlockedModes(bm); AsyncStorage.setItem(K.blockedModes, bm); }
        notes.push(`ACARS + VDL2 together is on — both decoders at 8 MS/s measured ${Math.round(avb.pct)}% of a core here at their busiest thread, so it was turned on.`);
      } else {
        if (has) { bm = bm.split(',').filter((t: string) => t !== 'avdata+8m').join(','); setBlockedModes(bm); AsyncStorage.setItem(K.blockedModes, bm); }
        notes.push(`ACARS + VDL2 together is off — both decoders at 8 MS/s measured ${Math.round(avb.pct)}% of a core here at their busiest thread. Switch it on to use it anyway; ACARS and VDL2 each work either way.`);
      }
    }
    /* ★★★ beta96 MARITIME AT 8 MS/s ("ais+8m", under AIS — Stuart 11-26: "exactly as dec_avboth does for the datalink"):
     *  GREEN dec_aisdsc ticks it ON on a first setup, anything else leaves it off with the figure. Only where the radio can
     *  run 8 MS/s and reach both (caps "ais+8m" — the row is drawn nowhere else). First setup only: the owner's choice wins. */
    const amb = row('dec_aisdsc');
    if (amb && amb.grade !== 'none' && capsAllowMode(radioCapsNow, 'ais+8m')) {
      const has = new RegExp('(^|,)ais\\+8m(,|$)').test(bm);
      if (amb.grade === 'green') {
        if (!has) { bm = bm ? bm + ',ais+8m' : 'ais+8m'; setBlockedModes(bm); AsyncStorage.setItem(K.blockedModes, bm); }
        notes.push(`MARITIME at 8 MS/s is on — AIS + DSC together measured ${Math.round(amb.pct)}% of a core here at its busiest thread, so it was turned on.`);
      } else {
        if (has) { bm = bm.split(',').filter((t: string) => t !== 'ais+8m').join(','); setBlockedModes(bm); AsyncStorage.setItem(K.blockedModes, bm); }
        notes.push(`MARITIME at 8 MS/s is off — AIS + DSC together measured ${Math.round(amb.pct)}% of a core here at its busiest thread. Switch it on to use it anyway; AIS works either way.`);
      }
    }
    /* ★★★ EVERY OTHER DECODER (2026-10-31) — the server's defaults rule (vibe_benchmark_more.h ruleFor) says which owner
     *  switches start OFF: each one's main decoder measured below green on this device. Offered, never hidden — the
     *  switch is in BLOCKABLE and the owner can turn it back on. The same as vibe_setup_page.h benchApplyDefaults. */
    const offList: any[] = Array.isArray(j.decoders?.defaultOff) ? j.decoders.defaultOff : [];
    for (const o of offList) {
      const sw = String(o?.switch || '').replace(/[^a-z0-9+-]/gi, '');
      if (!sw || sw === 'spotsband' || sw === 'rds' || new RegExp('(^|,)' + sw + '(,|$)').test(bm)) continue;
      // ★ never switch off what this screen cannot switch back on (★★ b101 "dsc" = DSC – HF and DSC – VHF, both here)
      if (!BLOCKABLE.some((m) => m.id === sw) && !NM.MODE_SPLITS.some((x) => x.id === sw)) continue;
      bm = bm ? bm + ',' + sw : sw;
      setBlockedModes(bm); AsyncStorage.setItem(K.blockedModes, bm);
      const label = String(row(o.row)?.label || sw).replace(/^Decoder: /, '');
      notes.push(`${label} is off — it measured ${Math.round(Number(o.pct) || 0)}% of a core here. Switch it on to offer it anyway.`);
    }
    /* ★★ V12 DEMODULATORS — the same rule as vibe_setup_page.h benchApplyDefaults: a SAM / SAM-U/L / ECSS-U/L / AM stereo
     *  listener that measured below green starts that mode off; the owner can switch it back on above. */
    for (const [rid, sw] of [['lk_sam', 'sam'], ['lk_sau', 'sau'], ['lk_sal', 'sal'], ['lk_ecssu', 'ecssu'], ['lk_ecssl', 'ecssl'], ['lk_amst', 'amst']]) {
      const r = row(rid);
      if (!r || r.grade === 'green' || r.grade === 'none' || new RegExp('(^|,)' + sw + '(,|$)').test(bm)) continue;
      bm = bm ? bm + ',' + sw : sw;
      setBlockedModes(bm); AsyncStorage.setItem(K.blockedModes, bm);
      notes.push(`${String(r.label).replace(/^Locked range, per | listener$/g, '')} is off — one listener measured ${Math.round(r.pct)}% of a core here. Switch it on to offer it anyway.`);
    }
    if (scan && scan.grade === 'red' && dabScanLabels === 1) {
      setDabScanLabels(0); AsyncStorage.setItem(K.dabScanLabels, '0');
      notes.push(`The station-label scan is off — it measured ${Math.round(scan.pct)}% of a core here.`);
    }
    // ★ The honest ceiling is the SMALLER of what the cores can demodulate and what the link can carry.
    const lu = j.lockedUsers || {};
    const cpuUsers = Math.max(lu.nfm || 0, lu.wfm || 0);
    const netUsers = (j.network && j.network.users) || 0;
    const cap = Math.min(cpuUsers || 99, netUsers || 99);
    if (cap > 0 && cap < 99 && Number(usersText || '1') > cap) {
      // ★ The VALUE too, not only the box (2026-10-08): this set the text alone, so the box showed the ceiling while
      //   the receiver was still configured from the old number.
      setUsersText(String(cap)); setMaxUsers(cap);
      notes.push(`Listener limit set to ${cap} — what this device and its link measured.`);
    }
    /* ★★★ DECODERS AT ONCE — the benchmark times every decoder here and says how many fit beside a
     *  full house of listeners. The SAME rule as vibe_setup_page.h benchApplyDefaults (ONE RULE, TWO
     *  READERS): only on a first setup, and only ever tightening what the owner already has. */
    const rec = j.decoders && Number(j.decoders.recommend);
    if (rec > 0 && (decoderMax === 0 || decoderMax > rec)) {
      setDecoderMax(rec); AsyncStorage.setItem(K.decoderMax, String(rec));
      notes.push(`Decoders at once set to ${rec} — what this device measured with ${j.decoders.forUsers || 0} listeners on it.`);
    }
    /* ★★ V12 THE RTTY SKIMMER'S SEARCH WORKERS — the benchmark's figure, only where the owner has not chosen one. The
     *  SAME rule as vibe_setup_page.h benchApplyDefaults. */
    const rw = j.decoders && Number(j.decoders.rttySkimWorkers);
    if (rw > 0 && rttySkimWorkers === 0) {
      setRttySkimWorkers(rw); AsyncStorage.setItem(K.rttySkimWorkers, String(rw));
      notes.push(`RTTY skimmer set to ${rw} signal${rw === 1 ? '' : 's'} set up at once — what this device measured.`);
    }
    setBenchNote(notes.join(' '));
  }, [blockedModes, dabScanLabels, usersText, decoderMax, rttySkimWorkers, zoomSpec]);

  const runBench = React.useCallback(async (manual: boolean) => {
    const mod = (NativeModules as any).VibeLocalSDR;
    if (!mod?.runBenchmark) { setBenchNote('This build cannot measure itself.'); return; }
    setBenchBusy(true); setBenchNote(''); setBenchProg(null);
    /* ★★★ SHOW IT MOVING. Two minutes behind the word "Measuring…" is indistinguishable from two
     *  minutes hung, and this runs on the SLOWEST devices we support — the ones least able to
     *  spare the wait and most likely to be thought dead (Stuart, 2026-09-22: "no progress bar
     *  like the VibeServer Linux app either"). The Linux/web setup page has had one all along,
     *  drawn from figures the engine publishes; nothing was missing but the asking.
     *  ★ POLLED, not pushed. The benchmark is a CPU measurement on its own thread, and an event
     *    per step would cross onto the JS thread in the middle of the thing being measured. A
     *    poll every 700 ms cannot perturb what it is watching.
     *  ★ Cleared in `finally` whatever happens, so a failed measurement cannot leave a bar
     *    frozen at 4 of 11 looking like it is still going. */
    const timer = setInterval(() => {
      mod.benchProgress?.().then((s: string) => {
        try {
          const p = JSON.parse(s);
          setBenchProg(p?.running ? { step: p.step | 0, steps: p.steps | 0, label: String(p.label || '') } : null);
        } catch { /* a malformed reading just leaves the bar where it was */ }
      }).catch(() => {});
    }, 700);
    try {
      const j = JSON.parse(await mod.runBenchmark(true));
      applyBench(j, !manual || !benchRows.length);
    } catch (e: any) {
      setBenchNote('The measurement did not finish: ' + (e?.message || String(e)));
    } finally { clearInterval(timer); setBenchProg(null); setBenchBusy(false); }
  }, [applyBench, benchRows.length]);

  useEffect(() => {
    const mod = (NativeModules as any).VibeLocalSDR;
    if (!mod?.lastBenchmark) return;
    mod.lastBenchmark().then((s: string | null) => {
      if (s) { try { applyBench(JSON.parse(s), false); return; } catch (_) {} }
      // ★ Never measured, and this is a Lite box at first setup: do it now, before anything is chosen.
      if (isLite) runBench(false);
    }).catch(() => {});
    // ★ Once, on mount: re-running it whenever a setting changes would take the radio off the air repeatedly.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);
  useEffect(() => {
    if (!isLite) return;
    AsyncStorage.getItem(K.dabScanLabels).then(v => { if (v === '0' || v === '1') setDabScanLabels(Number(v)); });
  }, [isLite]);
  // ★ The retired start-on-boot switch's stored value — removed, on every build, so no reader can find it.
  useEffect(() => { AsyncStorage.removeItem(K.startOnBootRetired).catch((e) => console.warn('[server] could not clear the retired start-on-boot value:', e)); }, []);
  const [gainLimits, setGainLimits]   = useState('');
  /** ★★ WHICH BANDS ARE FIXED at their ceiling rather than limited by it, and — on a HackRF — where
   *  between LNA and VGA a fixed band's total sits. Per band, both of them: an owner can hold FM at
   *  one figure and leave HF adjustable under a ceiling (Stuart, 2026-08-28). */
  const [gainLocks, setGainLocks]     = useState('');
  const [gainSplits, setGainSplits]   = useState('');
  /** ★ Airspy R2 / Mini: the preset curve each limited band is held on — see BandLimitEditor. */
  const [gainCurves, setGainCurves]   = useState('');
  /** ★★★ The tuner's IF filter per band, kHz ("fm:1400") — RTL only; see BandLimitEditor's `ifable`. */
  const [ifBwLimits, setIfBwLimits]   = useState('');
  const [restGain, setRestGain]       = useState(-1);
  /** ★★★ ONE SLIDER, TWO MEANINGS — see the note by the toggles. Protection is ON by default (it
   *  can only ever prevent clipping); the AGC is OFF, because it may raise the gain above what the
   *  owner set and that has to be asked for. */
  const [rtlAgc, setRtlAgc]           = useState(false);
  const [tunerBwAuto, setTunerBwAuto] = useState(false);
  /** ★★ THE FRONT END, as the browser setup page offers it (parity pass, Stuart 2026-09-17: "the
   *  XCover was missing … the auto direct sampling mode"). ppm and direct sampling are RTL things;
   *  a converter can sit in front of any radio. Strings, so a half-typed number is never coerced. */
  const [ppm, setPpm]                 = useState('');
  const [directSampling, setDirectSampling] = useState<'off' | 'i' | 'q'>('off');
  const [autoDs, setAutoDs]           = useState(false);
  const [autoDsMhz, setAutoDsMhz]     = useState('24');
  const [convOffsetMhz, setConvOffsetMhz] = useState('');
  const [convLoMhz, setConvLoMhz]     = useState('');
  const [convHiMhz, setConvHiMhz]     = useState('');
  const [convDown, setConvDown]       = useState(false);   // an LNB / transverter block; an up-converter is the default
  /** ★★ WHERE A LISTENER LANDS. The macOS settings window calls these "Listener's starting
   *  frequency / mode"; same setting, same words, so an owner who runs both meets one idea once.
   *  ★ 0 = leave it to the server's own default rather than assert a frequency nobody chose. */
  const [landingHz, setLandingHz]     = useState(0);
  const [landingMode, setLandingMode] = useState('wfm');
  /** ★★★ A DAB STATION AS THE LANDING (Stuart, 2026-09-28) — the block (an index into the engine's own
   *  Band III table, -1 = none), the station's SId (0 = the block only) and its label. The frequency
   *  and mode above stay as the FALLBACK. See the WHERE LISTENERS START card. */
  const [landingDabCh, setLandingDabCh]   = useState(-1);
  const [landingDabSid, setLandingDabSid] = useState(0);
  const [landingDabSvc, setLandingDabSvc] = useState('');
  /** ★★ V12: ADS-B AS THE LANDING (Stuart, 2026-10-24) — a new listener goes straight to the aircraft map; the frequency
   *  above is EXIT ADS-B's fallback. adsbKeep (only beneath it, off by default): the radio sits in ADS-B whenever nobody
   *  is connected, so the list is warm for the next one — continuous CPU, and the idle radio is ADS-B's. */
  const [landingAdsb, setLandingAdsb] = useState(false);
  const [adsbKeep, setAdsbKeep]       = useState(false);
  /** ★★★ beta96 THE LANDING MAP (utils/keepRun.ts; the Setup page's "Start new listeners on the Aviation & Maritime map"):
   *  the map on/off, the mode(s) it opens in (VDL2, ADS-B, ACARS, ACARS + VDL2, the VOR map, AIS) and keep-running. ADS-B is
   *  one of its modes now — landingAdsb / adsbKeep above are MIRRORED from these (an older engine reads the same landing). */
  const [mapOn, setMapOn]       = useState(false);
  const [mapWhich, setMapWhich] = useState<KeepMap>('avmar');   // ★★ Aviation & Maritime, or Amateur (ISM — Stuart 11-26)
  const [mapModes, setMapModes] = useState('');
  /** ★★★ b96-bgsplit BACKGROUND DECODING, separate from the landing (Stuart 11-26: "Listen-Amateur uses FM radio as his landing
   *  zone, so if he enabled background AIS that would break that"): '' = manual (the profiles below), else ONE whole-radio
   *  mode of any map. mapKeep is now a MIRROR of "background = the landing map's mode" (an older engine reads the same). */
  const [bgWhole, setBgWhole]   = useState('');
  const mapKeep = keepMapKeepMirror(mapOn, mapModes, bgWhole);
  /** ★★★ beta96 RADIO USE (Stuart 11-26): '' = not chosen (derived from the ticks), 'general', or the single mode's token. */
  const [singleMode, setSingleMode] = useState('');
  const [dabBlocks, setDabBlocks]         = useState<DabBlock[]>([]);
  const [dabStations, setDabStations]     = useState<Record<number, { sid: number; label: string }[]>>({});
  const [dabScanBusy, setDabScanBusy]     = useState(false);
  /** ★★ V12 the owner's DAB band scan — the engine's state, and busy until the radio is put away again. */
  const [dabBand, setDabBand]             = useState<DabBandScan | null>(null);
  const [dabBandBusy, setDabBandBusy]     = useState(false);
  const bandScanRef = useRef(false);
  useEffect(() => {
    if (!dabBandBusy) return;
    let alive = true;
    const t = setInterval(() => {
      void dabBandScanState().then(({ scan, busy }) => {
        if (!alive) return;
        if (scan) setDabBand(scan);
        if (!busy && !(scan && scan.running)) {
          bandScanRef.current = false; setDabBandBusy(false);
          // ★ what it found becomes each block's station list here too (the setup page's dabLandStations)
          if (scan?.found?.length)
            setDabStations((prev) => { const n = { ...prev }; for (const h of scan.found!) n[h.channel] = (h.services || []).slice(); return n; });
        }
      });
    }, 1000);
    return () => { alive = false; clearInterval(t); };
  }, [dabBandBusy]);
  const [dabScanSecs, setDabScanSecs]     = useState(0);
  /** ★ What the scan is doing (native), shown beside the seconds — see dabScanPhase(). */
  const [dabScanStage, setDabScanStage]   = useState('');
  const [dabScanMsg, setDabScanMsg]       = useState('');
  const [dabLandNote, setDabLandNote]     = useState('');
  /** ★ "SDR display name" — the radio's name in the server and directory listings. '' = the USB port's. */
  const [radioLabel, setRadioLabel]       = useState('');
  /* ★★ BROADCAST FM DEFAULTS (Stuart, 2026-11-03) — the same card as the browser's Setup page, and the same defaults the
   *  engine runs with when nothing is set: de-emphasis by region, NR off, the rest on, RETURN. */
  const [fmDef, setFmDefState] = useState<FmDefaults>(FM_DEFAULTS);
  const setFmDef = (patch: Partial<FmDefaults>) => setFmDefState((was) => {
    const next = { ...was, ...patch };
    AsyncStorage.setItem(K.fmDefaults, JSON.stringify(next)).catch(() => {});
    return next;
  });
  /** ★★ BIAS-T LIVES HERE, not only in the client's hardware panel. On a phone acting as the
   *  server there may be no client attached at all — and a powered loop needs its DC before the
   *  first listener arrives, not after one turns up and unlocks the hardware (Stuart, 2026-08-17:
   *  "as soon as you press go live you are in play").
   *  ★★★ SHOWN ONLY WHERE THE RADIO HAS ONE. The Airspy HF+ has no bias-T; drawing a dead switch
   *  teaches the owner the FEATURE is broken rather than absent — the rule in AGENTS.md. */
  const [biasT, setBiasT]             = useState(false);
  const [agcLock, setAgcLock]         = useState(false);
  const [proxies, setProxies]         = useState('');
  const [showAdminPw, setShowAdminPw] = useState(false);
  /** ★★★ beta88 "Remote access to server settings" — the owner's switch (the server keeps it), and its last refusal. */
  const [remoteAccess, setRemoteAccess] = useState(false);
  const [remoteMsg, setRemoteMsg] = useState<string | null>(null);
  // 0 = off, 1 = listener's choice, 2 = compatibility only.
  const [uncomp, setUncomp]       = useState<0 | 1 | 2>(0);
  // ★ Per-listener time limit, minutes. 0 = unlimited — right for a private receiver.
  const [limitMin, setLimitMin]   = useState(0);
  // ★ Which radio is attached, so the menus match it. VID/PID only — see getConnectedRadio.
  const [radio, setRadio] = useState<AndroidConnectedRadio | null>(null);
  useEffect(() => { void getConnectedRadio().then(setRadio); }, []);
  /* ★★★ b100 THE HF+'s RATE MENU COMES FROM THE RADIO'S FIRMWARE (Airspy R6.0.0, 2026-11-28: 1475 / 1024 / 768 …, no 912).
   *  The old fixed list (912 / 768 / 384) misdescribed an R6 radio — 912 and 384 silently meant Automatic and a stored 768
   *  pinned 768 kS/s (614 kHz shown). The running server says what this radio's firmware offers (/vibeserver/hardware →
   *  ahf: firmware, fwR6, rateOffer, rateOfferShown, rateAuto, autoValue); the last answer is kept, so the menu is right while
   *  the server is stopped too. No answer yet: one honest line, no choices (AGENTS.md: no control that cannot work). */
  const [ahfHw, setAhfHw] = useState<AhfHw | null>(null);
  useEffect(() => { void AsyncStorage.getItem(AHF_HW_KEY).then((t) => { const h = ahfHwParse(t); if (h) setAhfHw((cur) => cur ?? h); }); }, []);
  // ★ THREE RADIOS, THREE MENUS — not a two-way choice with a default any more.
  const rateOptionsAll = radio?.driver === 'airspyhf' ? ahfRateOptions(ahfHw)
                       : radio?.driver === 'sdrplay'  ? RATE_OPTIONS_RSP
                       : radio?.driver === 'hackrf'   ? RATE_OPTIONS_HRF
                       : radio?.driver === 'airspy'   ? RATE_OPTIONS_ASP
                       : RATE_OPTIONS_RTL;
  // ★★★ "CLIENT-CONTROLLED" CANNOT EXIST IN A LOCKED RANGE. The whole point of a pinned window is
  //     that the SERVER decides what is captured and everybody pans inside it — a listener who
  //     could re-rate the radio would move the window out from under every other listener. It was
  //     offered anyway, so a locked receiver had a control that either did nothing or broke the
  //     mode (Stuart, 2026-08-21: "the sample rate cannot be client controlled in this mode so
  //     that option needs removing").

  const rateOptions = radioUse === 'locked'
    ? rateOptionsAll.filter(o => o.value !== 0)
    : rateOptionsAll;
  // ★ And a receiver ALREADY set to client-controlled has to be moved off it when the mode
  //   changes, or the option is merely hidden while still in force — which is worse than showing
  //   it, because nothing on screen would say what the radio is actually doing.
  useEffect(() => {
    if (radioUse === 'locked' && rate === 0) {
      const first = rateOptionsAll.find(o => o.value !== 0);
      if (first) { setRate(first.value); AsyncStorage.setItem(K.rate, String(first.value)); }
    }
  }, [radioUse, rate, rateOptionsAll]);

  /**
   * ★★★ THE HF+ HAS NOTHING TO SET UP, so do not draw it a panel of dead controls. Android has no
   *     SDRplay support, which leaves two radios and a very short answer: the Airspy HF+ has no
   *     choosable sample rate (it is pinned to the one rate that tunes correctly — see
   *     nearestRate()), no bias-T, and its AGC is locked on. Everything hardware in here is
   *     therefore RTL-SDR's (Stuart, 2026-08-17: "the radio settings in simple mode is literally
   *     just RTL-SDR stuff").
   * ★★ This is the rule AGENTS.md states outright: branch on the driver and draw the right control,
   *    or remove it. A switch that does nothing teaches the owner the FEATURE is broken, not that
   *    their radio hasn't got one.
   * ★ Where a listener LANDS is not hardware and applies to both — it stays on show.
   */
  const isAhf = radio?.driver === 'airspyhf';
  /* ★★★ AN ICOM TRANSCEIVER, RECEIVE ONLY (docs/ICOM-SUPPORT-PLAN.md Phase 4, 2026-10-22). Branched on FIRST, like
   *  every reader of `driver` must be ("else means dongle"): it has no sample rate, no gain table, no window to lock,
   *  no bias-T, no ppm, no converter, no IQ — the radio's own scope is the waterfall and its own audio is what
   *  listeners hear. So every IQ card below is hidden for it (the setup page hides the same cards, icomRender) and
   *  the ICOM TRANSCEIVER card takes their place. 'maybe' = a USB serial chip Android will not name until the owner
   *  allows it (Android 10+): Start asks, then the engine checks before a byte is sent. */
  const icomHere = icomPresence(radio);
  const isIcom = icomHere !== 'none';
  /* ★★ b104 A TEF6686 (VibeTef.kt): like an Icom an AUDIO radio — one dial, no IQ, no waterfall — so every IQ card is
   *  hidden for it exactly as for an Icom (isAudio), and the TEF6686 card takes their place. */
  const isTef = radio?.driver === 'tef';
  const isAudio = isIcom || isTef;
  // ★ An Icom serves ONE dial (the radio's), so the locked-centre questions do not exist for it.
  const radioUseEff: 'single' | 'locked' = isAudio ? 'single' : radioUse;
  // ★ RTL-TCP is raw IQ, which an Icom does not give (the rtl_tcp server never opens its CP2102).
  /* ★★ EVERY OTHER RADIO IS SERVED (Sloper, 2026-11-25). RTL-TCP was briefly offered for an RTL-SDR only, because the
   *  old server opened everything through librtlsdr and an Airspy or an RSP sent nothing. It is now the engine's front
   *  door (LocalSdrShim::startRtlTcpDoor) — the radio's own driver, RAW IQ OUT's stream — so it serves them all. */
  const protoEff: Proto = isAudio ? 'vibeserver' : proto;
  /** ★ RAW IQ OUT is refused on a shared dial — several listeners on one VFO. Simple mode serves one listener, so only
   *  an Advanced, unlocked receiver with more than one listener is shared. */
  const rawIqShared = advanced && maxUsers > 1 && radioUseEff !== 'locked';
  const hasHwSetup = !isAhf && !isAudio;
  /** ★ The Icom's five settings (the start config's icom* keys), stored as one value (K.icom). The CI-V address is
   *  held as TEXT while typed, and only a valid one reaches the settings. */
  const [icomSet, setIcomSet] = useState<IcomPhoneFields>(() => icomPhoneFields(null));
  const [icomCivTxt, setIcomCivTxt] = useState('');
  /** ★ What Android knows (androidIcom.ts): the permission, the USB input picked, capture state, and — while an Icom
   *  is served — the engine's own hwinfo `radio` (model, CI-V, baud, transport, preflight). */
  const [icomFacts, setIcomFacts] = useState<AndroidIcomFacts | null>(null);
  /** ★★ b104 a TEF6686's two settings (K.tefDeemph / K.tefAgc): null = the phone's region's de-emphasis (VibeTef). */
  const [tefDeemph, setTefDeemph] = useState<number | null>(null);
  const [tefAgc, setTefAgc] = useState(-1);
  /** ★★ b104 what Android and the engine know about a TEF being served (androidTefFacts) — the Icom's shape. */
  const [tefFacts, setTefFacts] = useState<AndroidIcomFacts | null>(null);
  const setIcomField = <Kk extends keyof IcomSettings>(k: Kk, v: IcomSettings[Kk]) => {
    const next = icomPhoneFields({ ...icomSet, [k]: v });
    setIcomSet(next);
    void AsyncStorage.setItem(K.icom, JSON.stringify(next));
  };
  const onIcomCiv = (t: string) => {
    setIcomCivTxt(t);
    const c = parseCivHex(t);
    if (c !== null) setIcomField('icomCiv', c);
  };
  /* ★★ AN RSP's BIAS-T IS PER MODEL: the original RSP1 has none (SdrplaySource::hasBiasT). The model is the USB product
   *  id's (VibeRsp.modelName), known before anything is opened. Every other radio here with hardware setup has one. */
  const isRsp = radio?.driver === 'sdrplay';
  const hasBiasT = hasHwSetup && !(isRsp && radio?.model === 'SDRplay RSP1');
  /* ★★★ THE GAIN + AGC + IF-FILTER BLOCK IS THE DONGLE'S, AND ONLY THE DONGLE'S.
   *   Every control in it is an R820T fact: a 29-step gain TABLE (RTL_GAINS, hardcoded),
   *   VibeAGC — which does not exist for any other radio — its lock, and the IF filter, whose
   *   own comment already says "RTL only: the R820T has a real IF filter and the other radios
   *   have nothing like it". None of it was gated on the driver, so an Airspy HF+ and a HackRF
   *   both got the lot: a gain table their radio does not have, and an AGC switch that writes a
   *   setting nothing will ever read.
   * ★★ THIS IS THE RULE FROM AGENTS.md, which is in the repo because of exactly this shape:
   *   "I would rather a control be removed if it only works in one scenario than keep it there
   *   dead." A switch that is drawn, accepted and inert teaches the owner the FEATURE is broken.
   * ★ `!radio` COUNTS AS RTL — with nothing plugged in the screen still has to draw something,
   *   and the dongle is the overwhelmingly common case. Same convention as LocalHardwarePanel. */
  const isRtl = !radio || radio.driver === 'rtl';
  // The rate ceiling to quote in prose, so the hint cannot drift from the list above it.
  const topRateLabel = radio?.driver === 'airspyhf' ? ahfTopLabel(ahfHw)
                     : radio?.driver === 'hackrf'   ? '8 MS/s'
                     : radio?.driver === 'sdrplay'  ? '8 MS/s'
                     : radio?.driver === 'airspy'   ? '10 MS/s'
                     : '2.4 MHz';

  /* ★★★ V12 BACKGROUND DECODING — what this radio may do with nobody listening. The engine's own decoder table and Band
   *  list (getBackgroundCaps), what the radio reaches by its driver (bgReach — vibeserver/main.cpp's save rules; the
   *  screen is drawn while the server is STOPPED, so there is no running radio to ask), and what the owner switched off
   *  under Modes and decoders (the setup page's modeBlockSet: the owner's list plus the region defaults). */
  useEffect(() => { void getBackgroundCaps().then((j) => setBgCaps(parseBgCaps(j))); }, [radio?.driver]);
  /* ★★★ V12 WHAT THIS RADIO CAN DO (vibe_radio_caps.h, through the engine — the Setup page's own answer, so the two never
   *  disagree): the modes list, VFO A/B, Raw IQ, the impulse blanker and the FM defaults follow it. From the radio's
   *  facts as this screen holds them (the server is usually STOPPED here): driver, USB model (a V4), direct sampling, a
   *  converter. null (an engine without it) = everything drawn as before. */
  const [radioCapsNow, setRadioCapsNow] = useState<RadioCaps | null>(null);
  useEffect(() => {
    const drv = isIcom ? 'icom' : (radio?.driver ?? '');
    const off = (convDown ? 1 : -1) * (Number(convOffsetMhz) || 0) * 1e6;
    void getRadioCapsFor(drv, String(radio?.model ?? ''), autoDs, directSampling === 'i' ? 1 : directSampling === 'q' ? 2 : 0,
                         off, (Number(convLoMhz) || 0) * 1e6, (Number(convHiMhz) || 0) * 1e6).then(setRadioCapsNow);
  }, [radio?.driver, radio?.model, isIcom, autoDs, directSampling, convOffsetMhz, convLoMhz, convHiMhz, convDown]);
  /** A row of the modes tree is drawn when this radio can run it and every row above it is drawn (the page's modeCapShown). */
  const modeCapShown = (tree: ModeEntry[], m: ModeEntry): boolean => {
    // ★★★ b104 an Off / Admin only / Everybody row none of whose message types this radio has (ACARS + VDL2 on an HF-only radio)
    if (m.reach && TEXT_REACH[m.reach]) {
      const g = TEXT_REACH[m.reach];
      if (!(m.only ? g.rows.filter((r) => m.only!.includes(r.id)) : g.rows).some((r) => !r.cap || capsAllowMode(radioCapsNow, r.cap))) return false;
    }
    // ★★★ b104 an option the radio answers for itself (8 MS/s) is never drawn before that answer — unknown is not "can" (the page)
    if (m.cap && !radioCapsNow) return false;
    for (let x: ModeEntry | undefined = m; x; x = x.parent ? tree.find((y) => y.id === x!.parent) : undefined) {
      if (x.node || (x.on && !x.cap) || x.spotMode) continue;
      if (!capsAllowMode(radioCapsNow, x.id)) return false;
    }
    return true;
  };
  useEffect(() => { void galleryDisk().then(setGalDisk); }, []);
  useEffect(() => { void heatSource().then(setHeatSrc); }, []);   // ★★★ b101 what the heat rule reads here
  /* ★★ Which SDRplay rows this RSP has: its own hwinfo answer as last served (only if it is the same model plugged in
   *  now), else its model from the USB name, else everything — the Setup page's rspCaps. */
  const rspCapsNow = rspCaps(rspLive && (!radio?.model || !rspLive.model || String(radio.model).includes(rspLive.model)) ? rspLive : null,
                             radio?.model ?? '');
  const bgDriver = radio?.driver ?? 'rtl';
  const bgR = bgReach(bgDriver, autoDs, directSampling === 'off' ? 0 : 1);
  // ★★★ b101 (Stuart 12-01) background decoding is the OWNER'S: never limited by the listeners' switches (Modes and decoders)
  const bgReachNow = { ismOk: bgR.ismOk, aisOk: bgR.aisOk, ndbOk: bgR.ndbOk };
  // ★ The rate the radio runs at: the pinned one, else what Start sends (serverConfig: rate || 2.4 MS/s; an HF+ its full 912 kHz)
  const bgRate = rate > 0 ? rate : bgDriver === 'airspyhf' ? 912_000 : 2_400_000;
  const bgLockCentre = advanced && radioUseEff === 'locked' && lockedCentre > 0 ? lockedCentre : 0;
  const bgSlotCap = decoderMax > 0 ? decoderMax : (bgCaps?.decoderSlotsDefault ?? 0);
  const bgJson = collectBg(bgModel);
  const onBgChange = (m: BgModel) => { setBgModel(m); void AsyncStorage.setItem(K.bgDecode, collectBg(m)); };
  const dxJson = collectDxScan(dxModel, dxWasSet);
  const afOut = collectAdsbFeed(afModel);   // ★★ beta96 — {blob} or {error} (said under the card, refused at Start)
  const afJson = afOut.blob ?? '';
  const afProblem = afOut.error ?? '';
  const onAfChange = (m: AdsbFeedModel) => { setAfModel(m); const o = collectAdsbFeed(m); if (o.blob !== undefined) void AsyncStorage.setItem(K.adsbFeed, o.blob); };
  const onDxChange = (m: DxScanModel) => { setDxModel(m); setDxWasSet(true); void AsyncStorage.setItem(K.dxScan, collectDxScan(m, true)); };
  /* ★ The engine's save rule, as the owner edits — the Setup page refuses a save in these words, so this screen says them
   *  under the profiles and Start refuses the same profiles (start()). */
  useEffect(() => {
    // ★★★ b100 a whole-radio background mode (VDL2, AIS, ISM …): the manual profiles never run, so they cannot refuse Start
    //     (Stuart 11-29, the XCover: "! Profile 1: set an RF centre" with VDL2 chosen)
    if (bgWhole) { setBgProblem(''); return; }
    let alive = true;
    const t = setTimeout(() => {
      void validateBackgroundDecoding(bgJson, bgRate, bgSlotCap, bgLockCentre, bgReachNow)
        .then((e) => { if (alive) setBgProblem(e); });
    }, 300);
    return () => { alive = false; clearTimeout(t); };
  }, [bgJson, bgRate, bgSlotCap, bgLockCentre, bgReachNow.ismOk, bgReachNow.aisOk, bgReachNow.ndbOk, bgWhole]);

  // ★★★ THE ORDER AN OWNER SETS A LOCKED RECEIVER IN, which is not the order the page grew in.
  //     A pinned window is defined by its CENTRE and its WIDTH together — the centre says where
  //     the window is, the sample rate says how wide, and neither means anything without the
  //     other. They were pages apart: the centre was the last thing in Advanced (Stuart found it
  //     "buried underneath everything") and the width sat below the landing frequency.
  //  ★★ So in Locked Range the five settings that define the receiver come first, in the order
  //     they depend on each other: centre, sample rate, starting frequency/mode, gain, Bias-T.
  //     Unlocked keeps the old order, where the width belongs with the hardware because no window
  //     is being pinned.
  //  ★ Held as fragments and RENDERED in one place or the other — never both. Two copies of one
  //    control is the fault this screen already had with the machine form.
  const centreBlock = (<>
                {/* ★★★ THE CAPTURED WINDOW — the setting that makes shared listening possible at
                    all. Everybody gets a slice of ONE window, so the centre must not move; on this
                    phone the centre has always followed whatever the landing frequency was, which
                    is right for a single listener retuning the radio themselves and meaningless
                    the moment several people share it.
                    ★ Blank/0 = follow the listener, i.e. the old behaviour. */}
                <Text style={[styles.section, { color: C.section, fontFamily: F }]}>CENTRE FREQUENCY</Text>
                <TextInput
                  value={lockedCentre ? String(Math.round(lockedCentre / 1000)) : ''}
                  onChangeText={(t) => setLockedCentre(Math.round((Number(t) || 0) * 1000))}
                  placeholder="kHz — the window everyone shares"
                  placeholderTextColor={C.placeholderDim} keyboardType="numeric"
                  style={[styles.input, { color: C.text, fontFamily: F, borderColor: C.border }]} />
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                  Listeners tune freely INSIDE this window but cannot move the radio for everybody.
                  The width is the capture rate above, so the window runs half that either side.
                </Text>

  </>);
  /* ★★ THE ICOM CARD'S PIECES IN THIS SCREEN'S LOOK. IcomFacts / IcomSettingsFields are the components the remote
   *  setup card draws (one set of words, one order); they take their styles by role, and here the roles are this
   *  screen's own — hints, chips like DIRECT SAMPLING's, switches like every other — so default/silver/black and
   *  Lite's palette all hold. */
  const icomStyles = {
    section: [styles.section, { color: C.section, fontFamily: F }],
    toggleLabel: { color: C.text, fontFamily: F, fontSize: 14 },
    note: [styles.hint, { color: C.textDim, fontFamily: F }],
    noteBad: { ...meaningText(C.m, C.badSoft) },
    noteStrong: { color: C.text },
    fieldLbl: [styles.hint, { color: C.text, fontFamily: F, marginTop: 14 }],
    segRow: { flexDirection: 'row', flexWrap: 'wrap', gap: 8, marginTop: 6 },
    seg: [styles.chip, { borderColor: C.border }],
    segActive: { borderColor: C.keyBorderAct },
    segTxt: { color: C.keyQuiet, fontFamily: F, fontSize: 12 },
    segTxtActive: { color: C.keyAct },
    convInput: [styles.input, { color: C.text, fontFamily: F, borderColor: C.border, marginTop: 4 }],
    toggleRow: [styles.rowBetween, { marginTop: 12 }],
  };
  const icomInk: IcomSwitchInk = { trackOn: C.trackOn, trackOff: C.trackOff, thumbOn: C.thumb, thumbOff: C.thumb,
                                   placeholder: C.placeholderDim };
  const icomRadioNow = parseIcomRadio(icomFacts?.radio);
  const icomMicMissing = (icomFacts ? icomFacts.micPermission : radio?.micPermission) === false;
  /* ★★★ THE ICOM TRANSCEIVER CARD — in RADIO SETTINGS, where every other radio's gain and hardware cards are. The
   *  facts first (what it is, what VibeServer will and will not do to it, what Android will ask), then the five
   *  settings Android's server reads. Saved as they change; Start applies them (as everything else here). */
  const icomSetupBlock = (<>
    <Text style={[styles.section, { color: C.section, fontFamily: F }]}>ICOM TRANSCEIVER — RECEIVE ONLY</Text>
    <View style={[styles.card, { borderColor: C.border }]}>
      {icomHere === 'maybe' ? (
        <Text style={[styles.hint, { ...meaningText(C.m, C.warn), fontFamily: F, marginTop: 0 }]}>
          {'An Icom? Press Start and allow it. Android names a USB serial device only once you allow it, so '
           + 'VibeSDR cannot tell yet. Start reads the device’s own name first and uses it only if it is an Icom '
           + 'VibeServer supports (the IC-7300); anything else — a GPS, a programming lead — is left untouched.'}
        </Text>
      ) : (
        <Text style={{ color: C.text, fontFamily: F, fontSize: 15 }}>{radio?.model || 'Icom'}</Text>
      )}
      <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 0 }]}>
        {'Shared as a receiver — VibeServer never transmits. The radio’s own scope is the waterfall, its '
         + 'received audio is what listeners hear, and only receive commands are ever sent to it. Each time it '
         + 'connects it reads the radio’s USB SEND, USB Keying and VOX settings, and will not start the radio '
         + 'if any of them could key the transmitter.'}
      </Text>
      {icomFacts?.audioSupported === false ? (
        <Text style={[styles.hint, { ...meaningText(C.m, C.badSoft), fontFamily: F, marginTop: 0 }]}>
          {'This Android version cannot prove which input it records from, so listeners get the dial and the '
           + 'waterfall but not the radio’s audio (Android 7.0 or later is needed for that).'}
        </Text>
      ) : icomMicMissing ? (
        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 0 }]}>
          {'The radio’s audio reaches this device as a USB audio input, which Android counts as a microphone, '
           + 'so you will be asked to allow it when the server starts. VibeSDR records only the radio’s USB '
           + 'audio — never this device’s own microphone — and only while serving.'}
        </Text>
      ) : null}
      <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 0 }]}>
        {'After the radio is unplugged or this device restarts, Android asks again for the radio — tap Allow. '
         /* ★ Lite has no browser to return to; its listeners are on other devices. */
         + (isLite
            ? 'Listeners tune it from VibeSDR or a web browser; '
            : 'To listen yourself, start the server, then “Return to browse” and open it like any other server; ')
         + 'in VibeSDR the radio’s own controls (mode, filters, scope span, preamp, ATT, AGC, RF gain) are in the '
         + 'cog under its name.'}
      </Text>
    </View>
    <IcomSettingsFields phone form={icomSettingsFrom(icomSet)} civTxt={icomCivTxt} onCivTxt={onIcomCiv}
                        onSet={setIcomField} styles={icomStyles} ink={icomInk} Input={TextInput} />
  </>);
  /* ★★ b104 THE TEF6686 CARD — in RADIO SETTINGS, where an Icom's card is. What it is and what Android will ask, then
   *  the receiver's two start settings. The serial port and the sound input are not choices here: they are the USB
   *  devices Android hands over (the receiver's lead, and the USB sound card its line-out is wired to). */
  const tefMicMissing = (tefFacts ? tefFacts.micPermission : radio?.micPermission) === false;
  const tefSetupBlock = (<>
    <Text style={[styles.section, { color: C.section, fontFamily: F }]}>TEF6686 RECEIVER</Text>
    <View style={[styles.card, { borderColor: C.border }]}>
      <Text style={{ color: C.text, fontFamily: F, fontSize: 15 }}>{radio?.model || 'TEF6686 receiver'}</Text>
      <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 0 }]}>
        {'A TEF6686 receiver with PE5PVB (or Megatron) firmware on its USB lead: VibeServer tunes it over XDR, as FM-DX '
         + 'Webserver does, and serves its own audio and RDS \u2014 FM 64\u2013108 MHz in stereo, AM below 27 MHz, one dial '
         + 'for everybody and no waterfall. Wire its line-out into a USB sound card plugged into this device too: that is '
         + 'the audio listeners hear. With an SDR also plugged in, the SDR is served instead.'}
      </Text>
      {tefFacts?.audioSupported === false ? (
        <Text style={[styles.hint, { ...meaningText(C.m, C.badSoft), fontFamily: F, marginTop: 0 }]}>
          {'This Android version cannot prove which input it records from, so listeners get the dial and RDS but not '
           + 'the receiver\u2019s audio (Android 7.0 or later is needed for that).'}
        </Text>
      ) : tefMicMissing ? (
        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 0 }]}>
          {'Android counts the USB sound card as a microphone, so you will be asked to allow it when the server starts. '
           + 'VibeSDR records only that USB input \u2014 never this device\u2019s own microphone \u2014 and only while serving.'}
        </Text>
      ) : null}
      <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 0 }]}>
        {'Noise reduction is each listener\u2019s own choice, run in their own browser or app \u2014 never here. After the '
         + 'receiver is unplugged or this device restarts, Android asks again for it \u2014 tap Allow.'}
      </Text>
    </View>
    <Text style={[styles.section, { color: C.section, fontFamily: F }]}>DE-EMPHASIS (FM)</Text>
    <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 8 }]}>
      What the receiver starts with. Listeners may still change it on the dial.
    </Text>
    {[{ v: null, l: 'For this device\u2019s region', h: '75 \u00b5s in the Americas and South Korea, 50 \u00b5s everywhere else' },
      { v: 50, l: '50 \u00b5s', h: 'Europe, Asia, Africa, Oceania' },
      { v: 75, l: '75 \u00b5s', h: 'The Americas, South Korea' },
      { v: 0, l: 'Off', h: '' }].map((o) => (
      <OptRow key={String(o.v)} C={C} F={F} active={tefDeemph === o.v} label={o.l} hint={o.h}
        onPress={() => { setTefDeemph(o.v); void AsyncStorage.setItem(K.tefDeemph, o.v == null ? '' : String(o.v)); }} />
    ))}
    <Text style={[styles.section, { color: C.section, fontFamily: F }]}>RF AGC THRESHOLD</Text>
    {[{ v: -1, l: 'Leave the receiver\u2019s own' }, { v: 0, l: 'FM 92 / AM 102 dB\u00b5V (highest)' },
      { v: 1, l: 'FM 90 / AM 99 dB\u00b5V' }, { v: 2, l: 'FM 87 / AM 96 dB\u00b5V' }, { v: 3, l: 'FM 84 / AM 94 dB\u00b5V (lowest)' }].map((o) => (
      <OptRow key={String(o.v)} C={C} F={F} active={tefAgc === o.v} label={o.l}
        onPress={() => { setTefAgc(o.v); void AsyncStorage.setItem(K.tefAgc, String(o.v)); }} />
    ))}
  </>);
  const rateBlock = (<>
            {/* ★★ THE RADIO'S CAPTURE WIDTH, so it sits with the radio rather than with the
                server. On an HF+ there is one usable rate and the list says so; the choice here
                is really the RTL's. */}
            <Text style={[styles.section, { color: C.section, fontFamily: F }]}>CAPTURE WIDTH</Text>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 8 }]}>
              {rate === 0
                ? `Listeners choose their own span, up to ${topRateLabel}.`
                : 'Pinned — listeners cannot change it. Lower it to save processing on a slow device.'}
            </Text>
            {rateOptions.map(o => (
              <OptRow key={o.value} C={C} F={F} active={rate === o.value} label={o.label} onPress={() => setRate(o.value)} />
            ))}

            {/* ★★★ DAB CAPTURES AT 2.4 MS/s. 2.048 is TWO OTHER THINGS and this comment used to
                confuse all three: it is the DAB IF filter width, and it is the decoder's canonical
                rate (Mode I's useful symbol is 2048 samples, so the FFT is one symbol at 2.048).
                ★ REVERSED 2026-09-08: the dongle is asked for 2.048 DIRECTLY now. It was asked for
                2.400 and resampled because this very phone delivered only ~94 % of its samples at
                2.048 — re-measured with the USB reader at audio priority and a lighter chain
                behind it, it delivers 100 % (2.0513 MS/s against 2.048 asked, zero drops, 260/260
                super frames on 7D). The 94 % was the phone starving its reader, not the dongle.
                2.4 + resample remains only as the shim's fallback if a radio refuses 2.048.
                ★ Stuart, 2026-09-08: "we dont use 2048 sample rate only 2048 IF filter."
                So on a receiver pinned lower, DAB either borrows the rate or is not offered at all.
                ★ Stuart's design, and the reason it is a choice rather than automatic: "on the
                  xcover I chose 1.2 for reliablility but in this case 2048 may be usable for DAB,
                  however on weaker devices 1.2 may be the genuine ceiling." A borrow the phone
                  cannot sustain is worse than no DAB.
                ★ The threshold WAS 2.048 (DAB alone); since V12 the same switch lets ADS-B take 2.4,
                  so it is shown below 2.4 — see the note on the switch itself. */}
            {/* ★★★ NOW THE GENERAL SWITCH (V12, Stuart: "there should be a check box to change the rate to the
                required rate for the demodulator for DAB and ADSB and any other modes that need it"). ADS-B needs
                2.4 MS/s, so the switch matters below 2.4 now, not only below 2.048 — and with listeners choosing
                their own span (rate 0) the radio may be running below either. ★ Still hidden where it is a no-op:
                a non-RTL pinned at 2.4 or more already carries both modes. On an RTL it stays: the ADS-B 2.56 MS/s
                option is drawn beneath it. ★ Off by default: a live rate change is the 32-bit teardown hazard. */}
            {(isAhf || isRtl || rate === 0 || rate < 2_400_000) && (<>
              {/* ★ NAMED FOR WHAT IT DOES, NOT FOR A NUMBER. Stuart, 2026-09-08: "what are you
                  labelling the boost button as in the UI? Since it can be either 2048 or 2.4m".
                  The rate a mode takes is the receiver's decision, so the hint gives the figures. */}
              {/* ★★ GREYED ON THE AIRSPY HF+ (Stuart, 2026-10-10): it tops out at 912 kS/s and cannot
                  receive DAB or ADS-B at all, so the switch is shown off and does nothing, with the reason. */}
              <OptRow C={C} F={F} active={!isAhf && dabRateBoost} disabled={isAhf}
                label="Change the sample rate when a mode needs it"
                hint={isAhf ? 'Not possible on the Airspy HF+ — it cannot reach 2.048 MS/s, so it cannot receive DAB or ADS-B.' : undefined}
                onPress={() => {
                  const v = !dabRateBoost;
                  setDabRateBoost(v); AsyncStorage.setItem(K.dabRateBoost, v ? '1' : '0');
                }} />
              {/* ★★★ THE RADIO FELL OVER AT A RATE A MODE BOOSTED TO — beside the switch (red while a rate is held back),
                  with the owner's way back (rateGuard.ts; the setup page draws the same line). beta95: the switch keeps
                  the owner's choice; the server only caps the boosts. */}
              {!!rateGuard?.fault && (
                <View style={{ flexDirection: 'row', alignItems: 'center', gap: 10, marginBottom: 8 }}>
                  <Text style={{ flex: 1, color: rateGuardIsBad(rateGuard) ? '#ff6b5e' : C.textDim, fontFamily: F, fontSize: 12, lineHeight: 16 }}>{rateGuardLine(rateGuard)}</Text>
                  <TouchableOpacity style={{ borderWidth: 1, borderColor: C.border, borderRadius: 6, paddingHorizontal: 12, paddingVertical: 5 }}
                    onPress={async () => { const st = await rateGuardClear(); setRateGuard(st); }}>
                    <Text style={{ color: C.key, fontFamily: F, fontSize: 13 }}>Clear</Text>
                  </TouchableOpacity>
                </View>
              )}
              {!isAhf && (
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 8 }]}>
                  DAB takes 2.048 MS/s and ADS-B 2.4 MS/s while they run, and {rate > 0
                    ? `your ${(rate / 1e6).toFixed(3).replace(/0+$/, '').replace(/\.$/, '')} MS/s comes`
                    : 'the rate comes'} back when the mode ends. Off, a mode is offered only when the rate is already
                  enough. Leave it off on a slower device: if it cannot sustain the higher rate the audio will break
                  up, and the rate you picked is the one it can actually keep.
                </Text>
              )}
              {/* ★★ ADS-B AT 2.56 MS/s — AN RTL ONLY, NEVER THE DEFAULT (Stuart, 2026-10-24: "a simple use 2.56MSPS sample
                  rate for ADSB (May Drop some Samples)"). Drawn for the dongle alone (AGENTS.md: an RSP or HackRF takes
                  3 MS/s anyway); its own switch, not tied to the one above. */}
              {isRtl && (<>
                <OptRow C={C} F={F} active={adsb256}
                  label="Use 2.56 MS/s sample rate for ADS-B (may drop some samples)"
                  onPress={() => {
                    const v = !adsb256;
                    setAdsb256(v); AsyncStorage.setItem(K.adsb256, v ? '1' : '0');
                  }} />
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 8 }]}>
                  ADS-B takes the radio to 2.56 MS/s instead of 2.4, and back when it ends. Below 97 % capture in
                  ADS-B the dongle is dropping samples.
                </Text>
                {/* ★★ V12 ISM's twin (Stuart 2026-11-16): the same shape, its own switch */}
                <OptRow C={C} F={F} active={ism256}
                  label="Use 2.56 MS/s sample rate for ISM (may drop some samples)"
                  onPress={() => {
                    const v = !ism256;
                    setIsm256(v); AsyncStorage.setItem(K.ism256, v ? '1' : '0');
                  }} />
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 8 }]}>
                  ISM takes the radio to 2.56 MS/s, and back when it ends, so on 433 MHz MeshCom (433.175 MHz) is
                  heard beside LoRa APRS (433.775 MHz) and the rest of the band.
                </Text>
              </>)}
            </>)}
            {/* ★★ 2026-10-31: on a single-range radio this is drawn UNDER DAB in the modes list (a decoder's options under
                its own switch); here only where that list is not shown (a locked range), so it is never in two places. */}
            {isLite && radioUseEff !== 'single' && (<>
              <OptRow C={C} F={F} active={dabScanLabels === 1}
                label="Read every station's name and text on the multiplex"
                onPress={() => {
                  const v = dabScanLabels === 1 ? 0 : 1;
                  setDabScanLabels(v); AsyncStorage.setItem(K.dabScanLabels, String(v));
                  /* ★★ APPLY IT NOW as well as saving it. A TV server runs for days, so "takes
                   *  effect at the next start" means the switch appears dead to the person who
                   *  just moved it. The engine has always accepted this at runtime. */
                  (NativeModules as any).VibeLocalSDR?.setDabScanLabels?.(v);
                }} />
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 8 }]}>
                Off: listeners see the name and text of the station they are playing. On: every station on
                the multiplex is named and its text kept, at a real cost in processing on a small box.
                Applies straight away, and is remembered for the next start.
              </Text>
            </>)}
            {/* ★ There is no native-2.048 toggle: 2.048 IS the DAB capture rate now (see the shim's
                DAB-on path). A toggle that is always on is a dead control. */}

  </>);

  // ★ beta96 `webServer` is declared above, beside `advanced` (which follows it)
  const [locMode, setLocMode]     = useState<LocationMode>('off');
  const [locCity, setLocCity]     = useState('');
  /** ★★ "Update this server's location as I move about" — vibeServer.ts resolveMovingLocation. Default OFF. */
  const [locMoving, setLocMoving] = useState(false);
  /** ★ beta88: the stored HOME point (LOC_KEY) — sent with the settings so the remote /setup page shows where it is. */
  const [locPoint, setLocPoint] = useState<{ lat: number; lon: number; label?: string } | null>(null);
  /** ★ "Use this phone's location" for HOME — busy while the one-shot look-up runs; a line saying what it found. */
  const [homeFinding, setHomeFinding] = useState(false);
  const [homeNote, setHomeNote] = useState<string | null>(null);
  const pickHomeFromPhone = useCallback(async () => {
    if (homeFinding) return;
    setHomeFinding(true);
    setHomeNote('Finding the nearest town\u2026');
    try {
      const r = await homeFromDevice();
      if (!r.ok) {
        setHomeNote(r.why === 'nofix'
          ? 'This phone could not give a location \u2014 allow location for VibeSDR, or type a town or grid locator instead.'
          : 'The nearest town could not be looked up (it needs an internet connection) \u2014 type a town or grid locator instead.');
        return;
      }
      // ★★ The PLACE's centre is stored — the same town rule as a moving server — and the box shows its
      //    name, so Start sees known.label === city and does not geocode it again.
      await setManualServerLocation(r.loc);
      setLocCity(r.loc.label ?? ''); setLocPoint(r.loc);
      setLocMode('manual');
      setHomeNote(r.region
        ? `No large town nearby, so home is the general region: ${r.loc.label}. Your exact position is not stored or published.`
        : `Home set to ${r.loc.label}, the nearest large town. Your exact position is not stored or published.`);
    } finally {
      setHomeFinding(false);
    }
  }, [homeFinding]);

  /** ★ Did the saved settings actually load? False after a storage failure — the controls below are then
   *  DEFAULTS, not the owner's choices, and must not be written back over what is still on disk. */
  const [prefsRead, setPrefsRead] = useState(false);
  const [prefsError, setPrefsError] = useState<string | null>(null);
  /** ★★★ STILL READING is not FAILED (Kiko's Moto G + Stuart's Sony, 2026-09-30). The red banner was
   *  drawn on `!prefsRead` alone, and prefsRead starts false — so every cold start showed "could not be
   *  read … DEFAULTS" for as long as the read took, and on slow eMMC that was long enough to be seen
   *  (and, past the old 8 s deadline, to become a real failure a refresh then "fixed"). Loading is its
   *  own state; the banner is for a read that has actually given up. start() still refuses both. */
  const [prefsLoading, setPrefsLoading] = useState(true);
  /** ★ The read is past its first few seconds — said plainly, never as an error. */
  const [prefsSlow, setPrefsSlow] = useState(false);
  const [running, setRunning] = useState<VibeServerInfo | null>(null);
  /* ★★ b101 the RUNNING server is a VibeServer Simple (reached through Simple's "Full settings ›"): it is local network only,
   *  so the listing switch would be a dead control — its place says why, with SWITCH TO VIBESERVER FULL (Stuart 12-01). */
  const [runningSimple, setRunningSimple] = useState(false);
  useEffect(() => {
    if (!running) { setRunningSimple(false); return; }
    let gone = false;
    void storeFacts().then((f) => { if (!gone) setRunningSimple(!!f?.simple); }).catch(() => {});
    return () => { gone = true; };
  }, [running]);
  // ★★★ b100 the HF+'s firmware and rate offer, from the running server (see ahfHw above); kept for when it is stopped
  useEffect(() => {
    if (radio?.driver !== 'airspyhf' || !running?.port) return;
    let alive = true;
    const get = async () => {
      try {
        const r = await fetch(`http://127.0.0.1:${running.port}/vibeserver/hardware`, { cache: 'no-store' });
        const j = r.ok ? await r.json() : null;
        const h = ahfHwParse(j && j.ahf ? JSON.stringify(j.ahf) : null);
        if (alive && h) { setAhfHw(h); void AsyncStorage.setItem(AHF_HW_KEY, JSON.stringify(h)); }
      } catch { /* the server is starting: the next look */ }
    };
    void get();
    const t = setInterval(() => { void get(); }, 20_000);
    return () => { alive = false; clearInterval(t); };
  }, [radio?.driver, running?.port]);
  /* ★★ V12 beta90 the PSK Reporter status line ("412 spots sent in the last hour, last 16:40"), from the running server
   *  (its read-only /vibeserver/gallery/spotreport.json), every minute while it runs with reporting on. */
  useEffect(() => {
    if (!running || !pskrOn) { setPskrStatus(''); return; }
    let gone = false;
    const hm = (t: number) => { const d = new Date(t * 1000); return `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`; };
    const look = async () => {
      try {
        const r = await fetch(`http://127.0.0.1:${running.port}/vibeserver/gallery/spotreport.json`, { cache: 'no-store' });
        const j = await r.json() as { on?: boolean; sentHour?: number; droppedHour?: number; lastSent?: number; lastError?: string; wsprnet?: boolean; wsprHour?: number; wsprLast?: number; wsprError?: string };
        if (gone) return;
        if (!j.on) { setPskrStatus(pskrCall.trim() ? '' : 'Not sending: it needs your callsign.'); return; }
        const p = [`${j.sentHour ?? 0} ${j.sentHour === 1 ? 'spot' : 'spots'} sent to PSK Reporter in the last hour` + ((j.lastSent ?? 0) > 0 ? `, last ${hm(j.lastSent!)}` : ', none yet')];
        p.push(`dropped: ${j.droppedHour ?? 0} (queue full)`);   // ★★ beta94 never silent
        if (j.lastError) p.push(`PSK Reporter: ${j.lastError}`);
        if (j.wsprnet) { p.push(`${j.wsprHour ?? 0} WSPR to WSPRnet` + ((j.wsprLast ?? 0) > 0 ? `, last ${hm(j.wsprLast!)}` : '')); if (j.wsprError) p.push(`WSPRnet: ${j.wsprError}`); }
        setPskrStatus(p.join(' · '));
      } catch { if (!gone) setPskrStatus(''); }
    };
    void look();
    const t = setInterval(() => void look(), 60000);
    return () => { gone = true; clearInterval(t); };
  }, [running, pskrOn, pskrCall]);
  /* ★★ V12 beta96 the flight-tracker sharing status line, from the running server (GET /vibeserver/adsb-feed over loopback,
   *  which takes the phone as its owner), every 30 s while it runs with sharing set. */
  useEffect(() => {
    if (!running) { setAfStatus(''); setFeedLines([]); setMapViewersNow(''); return; }
    let gone = false;
    const look = async () => {
      try {
        const r = await fetch(`http://127.0.0.1:${running.port}/vibeserver/adsb-feed`, { cache: 'no-store' });
        const j = await r.json();
        // ★★ beta96 the same read carries the feed sources' lines and the standalone map's viewers
        if (!gone) { setAfStatus(afJson ? adsbFeedStatusLine(j) : ''); setFeedLines(feedStatusLines(j)); setMapViewersNow(mapViewersLine(j)); }
      } catch { if (!gone) { setAfStatus(''); setFeedLines([]); setMapViewersNow(''); } }
    };
    void look();
    const t = setInterval(() => void look(), 30000);
    return () => { gone = true; clearInterval(t); };
  }, [running, afJson]);
  /* ★★★ b97-cpu-budget BACKGROUND DECODING PRIORITY (vibe_bg_budget.h; the Setup page's #bgPrioCard, the same list): from the
   *  running server (GET /vibeserver/bg-priority over loopback = the owner), every 15 s. "active" false = this server runs
   *  no box-wide budget (one process, no shared decoder-slot dir — the phone's own today): the section is not drawn at all,
   *  never a list that does nothing. A reorder is POSTed at once and kept here (vs_bgpriority) for the next start. */
  type BgPrioRow = { key: string; radio: string; label: string; state: string; fixed: boolean };
  const [bgPrio, setBgPrio] = useState<{ active: boolean; saved: boolean; rows: BgPrioRow[] } | null>(null);
  const [bgPrioMsg, setBgPrioMsg] = useState('');
  useEffect(() => {
    if (!running) { setBgPrio(null); return; }
    let gone = false;
    const look = async () => {
      try {
        const r = await fetch(`http://127.0.0.1:${running.port}/vibeserver/bg-priority`, { cache: 'no-store' });
        const j = r.ok ? await r.json() : null;
        if (!gone) setBgPrio(j && Array.isArray(j.rows) ? { active: !!j.active, saved: !!j.saved, rows: j.rows } : null);
      } catch { if (!gone) setBgPrio(null); }
    };
    void look();
    const t = setInterval(() => void look(), 15000);
    return () => { gone = true; clearInterval(t); };
  }, [running]);
  const bgPrioSave = useCallback(async (order: string[]) => {
    if (!running) return;
    setBgPrioMsg('Saving the order…');
    try {
      const r = await fetch(`http://127.0.0.1:${running.port}/vibeserver/bg-priority`, { method: 'POST', body: JSON.stringify({ order }) });
      const j = await r.json();
      if (Array.isArray(j.rows)) setBgPrio({ active: !!j.active, saved: !!j.saved, rows: j.rows });
      AsyncStorage.setItem('vs_bgpriority', order.join(','));
      setBgPrioMsg(order.length ? 'Saved — every radio follows the new order within a few seconds.' : 'Default order.');
    } catch (e: any) { setBgPrioMsg('Could not save the order — ' + String((e && e.message) || e)); }
  }, [running]);
  const bgPrioMove = useCallback((key: string, dir: -1 | 1) => {
    if (!bgPrio) return;
    const keys = bgPrio.rows.filter((r) => !r.fixed).map((r) => r.key);
    const i = keys.indexOf(key), k = i + dir;
    if (i < 0 || k < 0 || k >= keys.length) return;
    [keys[i], keys[k]] = [keys[k], keys[i]];
    const byKey = Object.fromEntries(bgPrio.rows.map((r) => [r.key, r]));
    setBgPrio({ ...bgPrio, rows: [...keys.map((x) => byKey[x]), ...bgPrio.rows.filter((r) => r.fixed)] });
    void bgPrioSave(keys);
  }, [bgPrio, bgPrioSave]);
  /* ★★ V12 beta94 THE ADS-B RANGE OUTLINE (vibe_adsb_range.h; Stuart 11-25: "an option to reset the adsb range ring") —
   *  read from the running server (GET /adsb/range over loopback) when the screen opens and every minute; RESET and the
   *  window go to POST /vibeserver/adsb-range, which takes loopback as the owner (the host is the operator). */
  const [adsbRange, setAdsbRange] = useState<AdsbRangeInfo | null>(null);
  const [adsbRangeBusy, setAdsbRangeBusy] = useState(false);
  const adsbRangeLook = useCallback(async (port: number) => {
    try {
      const r = await fetch(`http://127.0.0.1:${port}/adsb/range`, { cache: 'no-store' });
      setAdsbRange(r.ok ? parseAdsbRange(await r.json()) : null);
    } catch { setAdsbRange(null); }
  }, []);
  useEffect(() => {
    if (!running) { setAdsbRange(null); return; }
    void adsbRangeLook(running.port);
    const t = setInterval(() => void adsbRangeLook(running.port), 60000);
    return () => clearInterval(t);
  }, [running, adsbRangeLook]);
  const adsbRangePost = useCallback(async (q: string) => {
    if (!running) return;
    setAdsbRangeBusy(true);
    try {
      const r = await fetch(`http://127.0.0.1:${running.port}/vibeserver/adsb-range?${q}`, { method: 'POST' });
      if (r.ok) setAdsbRange(parseAdsbRange(await r.json()));
    } catch { /* the next look says what is true */ }
    setAdsbRangeBusy(false);
  }, [running]);
  /* ★★ AN ICOM'S FACTS — read once while stopped (is the permission held? can this Android prove which input it
   *  records?), and every 3 s while serving (capture starting, Android routing it away, the engine's preflight). Only
   *  for an Icom: no other radio's screen makes this call. A reading identical to the last one changes nothing. */
  useEffect(() => {
    if (!isIcom) { setIcomFacts(null); return; }
    let alive = true;
    const read = () => {
      void androidIcomFacts().then((f) => {
        if (!alive) return;
        setIcomFacts((prev) => (JSON.stringify(prev) === JSON.stringify(f) ? prev : f));
      });
    };
    read();
    if (!running) return () => { alive = false; };
    const t = setInterval(read, 3000);
    return () => { alive = false; clearInterval(t); };
  }, [isIcom, running]);
  /* ★★ b104 A TEF's facts, the same way: once while stopped, every 3 s while serving (link, audio, permission). */
  useEffect(() => {
    if (!isTef) { setTefFacts(null); return; }
    let alive = true;
    const read = () => {
      void androidTefFacts().then((f) => {
        if (!alive) return;
        setTefFacts((prev) => (JSON.stringify(prev) === JSON.stringify(f) ? prev : f));
      });
    };
    read();
    if (!running) return () => { alive = false; };
    const t = setInterval(read, 3000);
    return () => { alive = false; clearInterval(t); };
  }, [isTef, running]);
  /* ★ The antenna switch applies LIVE on a running server — a change of antenna names or bands must not need a restart
   *  (and a restart would bounce every listener). Debounced so typing a name is one apply, not one per letter. */
  useEffect(() => {
    if (!running) return;
    const t = setTimeout(() => {
      const f = serverFields(antSwitch);
      try { (NativeModules as any).VibeLocalSDR?.setAntennaSwitch?.(f.antennaSwitch, f.antennaMap, f.antennaLocked); } catch {}
      try { (NativeModules as any).VibeLocalSDR?.setAntennaBands?.(antRanges, antFilters); } catch {}
      try { (NativeModules as any).VibeLocalSDR?.setAntennaPortNames?.(antNames); } catch {}
    }, 800);
    return () => clearTimeout(t);
  }, [antSwitch, antRanges, antFilters, antNames, running]);
  /* ★ V12 THE PORTS TO NAME, FROM THE RADIO — the engine's hwinfo `antennas` while it serves (every 3 s, like the Icom's
   *  facts; a reading identical to the last changes nothing). Fewer than two = nothing to name. While an external
   *  switch is set up `antennas` are the switch's own (already named), so they are not taken. */
  useEffect(() => {
    if (!running) return;
    let alive = true;
    const read = async () => {
      let caps: any = null;
      try { const j = await (NativeModules as any).VibeLocalSDR?.radioCaps?.(); caps = j ? JSON.parse(j) : null; } catch { caps = null; }
      // ★★ An RSP's own answer to "which rows does this model have" (the Setup page's rspCaps reads the same object),
      //    remembered for the settings screen, which is only shown while the server is stopped.
      if (alive && caps && caps.driver === 'sdrplay') {
        const keep = { driver: 'sdrplay', model: caps.model || '', rfNotch: !!caps.rfNotch, dabNotch: !!caps.dabNotch,
                       biasT: !!caps.biasT, hdr: !!caps.hdr, amNotch: !!caps.amNotch, extRef: !!caps.extRef,
                       antennas: Array.isArray(caps.antennas) && !caps.antennaSwitch ? caps.antennas : [] };
        setRspLive((prev: any) => {
          if (JSON.stringify(prev) === JSON.stringify(keep)) return prev;
          void AsyncStorage.setItem(K.rspCaps, JSON.stringify(keep));
          return keep;
        });
      }
      if (!alive || !caps || caps.antennaSwitch) return;
      const ports = Array.isArray(caps.antennas) ? caps.antennas.filter((x: unknown) => typeof x === 'string') as string[] : [];
      if (ports.length < 2) return;
      setAntPorts((prev) => {
        if (prev.join('\n') === ports.join('\n')) return prev;
        void AsyncStorage.setItem(K.antPorts, JSON.stringify(ports));
        return ports;
      });
    };
    void read();
    const t = setInterval(() => { void read(); }, 3000);
    return () => { alive = false; clearInterval(t); };
  }, [running]);
  const [status, setStatus]   = useState<VibeServerStatus | null>(null);
  /** The mDNS hostname the responder actually TOOK — "vibesdr-moto-g35", or with a "-2"
   *  suffix if another phone on the LAN already had the name. Asked for after the server
   *  is up, because the name isn't settled until the responder has probed for a clash. */
  const [mdnsHost, setMdnsHost] = useState('');
  const [starting, setStarting] = useState(false);
  const [error, setError]     = useState<string | null>(null);
  const runningRef = useRef(false);
  /** ★ Consecutive status reads saying the server is not running — see the live-status poll. */
  const stoppedReads = useRef(0);
  /** ★★ A DAB quick scan is running — its PRIVATE engine is up on loopback, and the adoption poll must
   *  not mistake it for a server somebody started (it reads the same native status). 2026-10-06. */
  const scanningRef = useRef(false);
  /* ★★ Set by keepServingAndBrowse(), and PRE-SET when the picker's "Currently serving" row
   *  opened this screen to LOOK at a running server. Read only by the unmount teardown below. */
  const keepServingRef = useRef(!!(route.params as any)?.keepOnExit);

  /** ★ Bumped to run the load again — see the retry note on prefsError. */
  const [prefsTry, setPrefsTry] = useState(0);
  // Load saved preferences + name.
  useEffect(() => {
    let cancelled = false;
    /* ★★★ A READ THAT NEVER ANSWERS IS THE ACTUAL FAULT, and it hid behind the error path for two
     *  days. The screen reported "your saved settings could not be read" with NO REASON attached
     *  (Stuart's Sony, 2026-09-22, photographed) — and an empty reason is the whole diagnosis:
     *  nothing threw. `prefsError` was null and `prefsRead` was false, which is only reachable if
     *  the load never reached either end. AsyncStorage's promises simply never settled.
     *  ★★ EVERY READ IN THIS PATH IS WRAPPED IN try/catch AND THEREFORE IN NOTHING. getServerName,
     *     getServerLocationMode and the rest each swallow a REJECTION and return a default — which
     *     is right — but none of them can do anything about a promise that never settles at all.
     *     The await simply sits there, the effect never finishes, and the screen looks like a
     *     server that has no settings rather than one that could not read them.
     *  ★ So every attempt gets a deadline. A timeout converts an infinite hang into an ordinary
     *    failure, which the retry and the banner below already know how to handle. Eight seconds
     *    is far longer than a healthy read (milliseconds) and far shorter than a person's patience.
     *  ★ It does NOT cancel the underlying read — nothing can — it stops us waiting on it. */
    /* ★★★ PATIENT, NOT QUICK TO GIVE UP — AND NEVER A SECOND READ QUEUED BEHIND THE FIRST (2026-09-30).
     *  The deadline was 8 s per attempt and every retry ISSUED NEW READS. AsyncStorage runs on ONE
     *  serial executor, and the first call of a cold start also opens (and may recover) its SQLite
     *  file — on Kiko's Moto G (2014 eMMC, Android 5.1) and on Stuart's Sony that alone outlasted 8 s.
     *  The retries then queued BEHIND the read that was still grinding, so all three "failed", the
     *  banner went up, and a refresh a minute later "fixed" it because by then the ORIGINAL read had
     *  finished and the file was warm.
     *  ★★ AND THE FIRST READ WAS OUTSIDE THE try. getServerName's deadline threw straight out of
     *     load(), which is called with `void`: no retry, no reason, prefsRead left false — the
     *     reason-less banner of 2026-09-22/26.
     *  ★ So one attempt waits on the SAME promise for up to PREFS_HARD_MS (saying "reading slowly"
     *    after PREFS_SLOW_MS), and only a real REJECTION is retried. A read that settles after we
     *    gave up re-runs the load by itself (the file is warm by then), so nobody has to find the
     *    button.
     *  ★★★ Nothing here ever WRITES. Giving up only keeps start() refusing; the stored settings stay
     *      the owner's until a read has actually returned them.
     *  ★ It does NOT cancel the underlying read — nothing can — it stops us waiting on it. */
    const PREFS_SLOW_MS = 4000, PREFS_HARD_MS = 60000;
    let gaveUp = false;
    const patient = <T,>(p: Promise<T>): Promise<T> => {
      const slow = setTimeout(() => { if (!cancelled) setPrefsSlow(true); }, PREFS_SLOW_MS);
      let hard: ReturnType<typeof setTimeout> | undefined;
      const timeout = new Promise<T>((_, rej) => {
        hard = setTimeout(() => {
          gaveUp = true;
          // ★ The read may still come back — when it does, read again from a warm file.
          p.then(() => { if (!cancelled && gaveUp) setPrefsTry((t) => t + 1); }, () => {});
          rej(new Error(`the settings did not answer in ${PREFS_HARD_MS / 1000} s`));
        }, PREFS_HARD_MS);
      });
      return Promise.race([p, timeout]).finally(() => { clearTimeout(slow); if (hard) clearTimeout(hard); });
    };
    const load = async (attempt: number): Promise<void> => {
      if (!cancelled) { setPrefsLoading(true); setPrefsError(null); }
      try {
        /* ★★★ ONE READ, ONE RENDER (2026-10-06) — see src/services/serverPrefs.ts for the measurement.
         *  This was ~70 getItem calls, most awaited one after another, each followed by its own
         *  setState. On Lite (React Native 0.73, old architecture) a setState after an await is NOT
         *  batched: each one re-rendered this whole screen on the spot — 77 renders to show the
         *  settings, measured on the emulator harness; at the Sony's seconds a render, a minute or more
         *  (Stuart, 2026-10-06: "the settings issue on VibeServer Lite ... an eternity to load").
         *  ★ Now: every key in ONE multiGet (one bridge round trip, one SQLite query), then every
         *    setter inside ONE unstable_batchedUpdates, so the fields arrive in a single render.
         *  ★★ The reading of each value is UNCHANGED — absent stays "never set" and keeps its own
         *     default (several are deliberately ON). Only the delivery changed.
         *  ★ Not storage, so not part of this read and never waited on: the band list and the DAB
         *    block table (engine), the radio and the benchmark (other effects). */
        const t0 = Date.now();
        /* ★★★ beta88: THE SERVER'S SETTINGS FIRST. The page (/setup, "Remote access to server settings") may have changed
         *  some while nobody had this screen open; the server keeps the truth (VibeRemoteSetup.kt). Its values for the
         *  settings the page can change are written into this screen's own storage BEFORE the read below, so the screen
         *  shows them. Never allowed to stop the screen loading: a server that does not answer in 3 s is skipped. */
        if (remoteSettingsSupported()) {
          try {
            const srv = await Promise.race([getServerSettings(),
              new Promise<null>((res) => setTimeout(() => res(null), 3000))]);
            if (srv && !cancelled) {
              setRemoteAccess(srv.remote);
              if (srv.hasStore) {
                const cur = Object.fromEntries(await AsyncStorage.multiGet([...MIRROR_STORAGE_KEYS, K.pinMode]));
                const pairs = storageFromSettings(srv.settings, cur);
                if (pairs.length) await AsyncStorage.multiSet(pairs);
                // ★ A place set on the page: publish it from here too, with its town and country (publishLocation).
                if (pairs.some(([k]) => k === LOC_KEY || k === LOCMODE_KEY || k === LOC_MOVING_KEY)) void publishLocation();
              }
            }
          } catch { /* the screen's own copy stands */ }
        }
        /* ★★★ b101 THE SCREEN'S OWN COPY OF THE ADMIN PASSWORD, PUT BACK FROM THE SERVER'S STORE when it is missing and
         *  the owner did not clear it (adminPwToRecover). Stuart's Sony showed "no admin password" over intact settings
         *  after a USB attach loop (2026-12-04); a screen whose copy is lost must never draw a server as unprotected, and
         *  must never send that empty field on. Never allowed to stop the screen loading. */
        if (remoteSettingsSupported()) {
          try {
            const mine = await Promise.race([AsyncStorage.multiGet([K.adminPw, K.adminPwCleared]),
              new Promise<null>((res) => setTimeout(() => res(null), 5000))]);
            if (mine && !cancelled) {
              const m = Object.fromEntries(mine);
              if (adminPwToRecover(m[K.adminPw], m[K.adminPwCleared])) {
                const pw = await Promise.race([recoverAdminPassword(), new Promise<string>((res) => setTimeout(() => res(''), 10000))]);
                if (pw && !cancelled) {
                  await AsyncStorage.setItem(K.adminPw, pw);
                  console.warn('[server] the admin password was missing from this screen\'s storage — recovered from the server\'s store');
                }
              }
            }
          } catch { /* the stored copy stands; the server keeps its own (VibeConfigGuard) */ }
        }
        const v = await patient(readPrefs(AsyncStorage, [NAME_KEY, LOC_KEY, LOCMODE_KEY, LOC_MOVING_KEY, ...Object.values(K)]));
        if (cancelled) return;
        const g = (k: string) => v[k] ?? null;     // null = never set
        const s = (k: string) => v[k] ?? '';       // '' where the old reader used `?? ''`
        let city = '';
        let point: { lat: number; lon: number; label?: string } | null = null;
        try {
          const raw = g(LOC_KEY); const j = raw ? JSON.parse(raw) : null;
          city = j?.label ?? '';
          if (j && Number.isFinite(Number(j.lat)) && Number.isFinite(Number(j.lon))) point = { lat: Number(j.lat), lon: Number(j.lon), label: j.label };
        } catch { city = ''; }
        unstable_batchedUpdates(() => {
          setName(g(NAME_KEY) || (route.params?.name ?? 'VibeSDR'));
          setMdnsNameSt(g(K.mdnsName) ?? '');   // ★ SC beta96
          const p = g(K.proto);
          if (!vibeServerOnly && (p === 'rtltcp' || p === 'vibeserver')) setProto(p);
          { const a = g(K.advertise); if (a != null) setAdvertise(a !== '0'); }
          { const ws = g(K.webServer); if (ws != null) setWebServer(ws !== '0'); }
          { const apw = g(K.adminPw); if (apw != null) setAdminPw(apw); setAdminPwCleared(g(K.adminPwCleared) === '1'); }
          // ★ beta88: '0' sets 0 too — a re-read after the remote page turned it off must not keep the old value.
          { const unc = g(K.uncomp); if (unc != null) setUncomp(unc === '1' ? 1 : unc === '2' ? 2 : 0); }
          // ★ Absent = AGC OFF. An existing server must not come back with the AGC quietly enabled
          //   by an upgrade — it may raise the gain above what the owner set.
          { const ragc = g(K.rtlAgc); if (ragc != null) setRtlAgc(ragc === '1'); }
          // ★ An Icom's settings; absent or damaged = the setup page's defaults (owner lock ON).
          // ★★ b104 a TEF's two; absent = the phone's region's de-emphasis and the receiver's own AGC
          { const td = g(K.tefDeemph); if (td != null && td !== '') { const n = Number(td); setTefDeemph(n === 75 || n === 0 ? n : 50); } }
          { const ta = g(K.tefAgc); if (ta != null && ta !== '') { const n = Number(ta); setTefAgc(n >= 0 && n <= 3 ? n : -1); } }
          { const ic = g(K.icom); if (ic) { try { const f = icomPhoneFields(JSON.parse(ic)); setIcomSet(f); setIcomCivTxt(fmtCivHex(f.icomCiv)); } catch { /* defaults stand */ } } }
          { const glk = g(K.gainLocks); if (glk != null) setGainLocks(glk); }
          { const gsp = g(K.gainSplits); if (gsp != null) setGainSplits(gsp); }
          { const lim = g(K.limitMin); if (lim != null) setLimitMin(Number(lim) || 0); }
          // ★ beta96 vs_advanced is no longer read: Full is always the full screen (see `advanced` above)
          // — the radio's front end —
          { const tb = g(K.tunerBwAuto); if (tb != null) setTunerBwAuto(tb === '1'); }
          setGainCurves(s(K.gainCurves));
          setIfBwLimits(s(K.ifBwLimits));
          setPpm(s(K.ppm));
          { const d = s(K.directSampling); if (d === 'i' || d === 'q') setDirectSampling(d); }
          setAutoDs(s(K.autoDs) === '1');
          { const m = s(K.autoDsMhz); if (m) setAutoDsMhz(m); }
          setConvOffsetMhz(s(K.convOffsetMhz));
          setConvLoMhz(s(K.convLoMhz));
          setConvHiMhz(s(K.convHiMhz));
          setConvDown(s(K.convDown) === '1');
          // — the server —
          setLandingMsg(s(K.landingMsg));
          setLandingUrl(s(K.landingUrl));
          setLandingLbl(s(K.landingLbl));
          setOtherRows(otherServersOf(s(K.otherServers)));
          setLimitSoft(s(K.limitSoft) === '1');
          setAskFirst(s(K.askFirst) === '1');
          setIdleKick(Number(s(K.idleKick)) || 0);
          setBatteryPauseAt(Number(s(K.batteryPauseAt)) || 0);
          // ★ Absent = never chosen = this device's default (already the initial state), NOT off.
          { const ka = g(K.keepAlive); if (ka === '1' || ka === '0') setKeepAlive(ka === '1'); }
          setRawIq(Number(s(K.rawIq)) || 0);
          setRawIqMax(Number(s(K.rawIqMax)) || 0);
          setRawIqLanMaxHz(Number(s(K.rawIqLanMaxHz)) || 0);
          setDecoderMax(Number(s(K.decoderMax)) || 0);
          setRttySkimWorkers(Number(s(K.rttySkimWorkers)) || 0);
          setLockedCentre(Number(s(K.lockedCentre)) || 0);
          // ★ Absent means "never chosen", which must read as the DEFAULT (on) and not as off —
          //   the same trap as any stored boolean whose default is true.
          { const z = s(K.zoomSpectrum); if (z) setZoomSpec(z === '1'); }
          // ★★★ b101-setup-parity absent = ON (dcRepair, sharedExtras), absent = -1 (dabOwnStation)
          { const v = s(K.dcRepair); if (v) setDcRepair(v !== '0'); }
          { const v = s(K.sharedExtras); if (v) setSharedExtras(v !== '0'); }
          { const v = s(K.dabOwnStation); if (v === '0' || v === '1' || v === '-1') setDabOwnStation(Number(v)); }
          // ★ Absent = refuse, the server's own default — an older install must not read as "allow".
          { const o = s(K.oneRadioPerIp); if (o) setOneRadioPerIp(o === '1'); }
          setSpectrogram(s(K.spectrogram) === '1');
          // ★ Default ON at 300 s — an absent value means "never set", not "off".
          { const ig = s(K.idleGrace); setIdleGrace(ig === '' ? 300 : (Number(ig) || 0));
            // ★★★ b101 absent = an install from before Always on: its switch OFF was saved as a grace of 0, so that is what it meant
            const ao = s(K.alwaysOn); setAlwaysOn(ao !== '' ? ao === '1' : (ig !== '' && !(Number(ig) > 0))); }
          setAntenna(s(K.antenna));
          setAntennaIcon(s(K.antennaIcon));
          { const sw = parseSwitchCfg(s(K.antSwitch)); antSwitchSaved.current = sw.enabled; setAntSwitch(sw); }
          setAntRanges(s(K.antRanges)); setAntFilters(s(K.antFilters));
          setAntNames(s(K.antNames)); setAntCover(s(K.antCover));
          { try { const ap = JSON.parse(s(K.antPorts) || '[]'); if (Array.isArray(ap)) setAntPorts(ap.filter((x: unknown) => typeof x === 'string')); } catch {} }
          setRadioLabel(s(K.radioLabel));
          { const fd = g(K.fmDefaults); if (fd) setFmDefState(readFmDefaults(fd)); }
          { const ch = s(K.landingDabCh);
            if (ch !== '' && Number.isFinite(Number(ch))) setLandingDabCh(Number(ch)); }
          setLandingDabSid(Number(s(K.landingDabSid)) || 0);
          setLandingDabSvc(s(K.landingDabSvc));
          setLandingAdsb(g(K.landingAdsb) === '1'); setAdsbKeep(g(K.adsbKeep) === '1');
          {   // ★★★ beta96 the landing map — beta95's ADS-B pair migrates in once (keepMigrate), unchanged
            setSingleMode(s(K.singleMode));   // ★★★ beta96
            const mig = keepMigrate({ map: g(K.landingMap), landingAdsb: g(K.landingAdsb) === '1', adsbKeep: g(K.adsbKeep) === '1' });
            if (mig) { setMapOn(mig.map); setMapModes(mig.modes); setBgWhole(keepBgMigrate(g(K.bgMode), mig.map, mig.modes, mig.keep)); }
            else {
              const lm = g(K.landingMap);
              const on = lm === MAP_AVMAR || lm === MAP_AMATEUR;
              setMapOn(on); setMapWhich(lm === MAP_AMATEUR ? 'amateur' : 'avmar');
              setMapModes(s(K.landingModes));
              setBgWhole(keepBgMigrate(g(K.bgMode), on, s(K.landingModes), g(K.mapKeep) === '1'));   // ★★★ b96-bgsplit
            }
          }
          { const ru = g(K.radioUse); if (ru === 'locked' || ru === 'single') setRadioUse(ru); }
          { const lhz = g(K.landingHz); if (lhz != null && Number.isFinite(Number(lhz))) setLandingHz(Number(lhz)); }
          { const lmd = g(K.landingMode); if (lmd) setLandingMode(lmd); }
          { const bt = g(K.biasT); if (bt != null) setBiasT(bt === '1'); }
          { const mu = g(K.maxUsers);
            if (mu != null) {
              const n = Math.max(1, Number(mu) || 1);
              // ★ The box's text follows the stored value — otherwise a saved 10 came back showing "1".
              setMaxUsers(n); setUsersText(String(n));
            } }
          { const alw = g(K.allowRanges); if (alw != null) setAllowRanges(alw); }
          { const blk = g(K.blockRanges); if (blk != null) setBlockRanges(blk); }
          { const bmd = g(K.blockedModes); if (bmd != null) setBlockedModes(bmd); }
          { const dbb = g(K.dabRateBoost); if (dbb != null) setDabRateBoost(dbb === '1'); }
          { const vb = g(K.vfoB); if (vb != null) setVfoB(vb !== '0'); }
          // ★★ V12 background decoding + the gallery. Absent = off / the Setup page's defaults (100 MB, yes, yes).
          { const bd = g(K.bgDecode); if (bd != null) { setBgModel(parseBg(bd)); setBgEpoch((e) => e + 1); } }
          { const dx = g(K.dxScan); if (dx != null && dx !== '') { setDxModel(parseDxScan(dx)); setDxWasSet(true); } }   // ★★★ V12
          { const af = g(K.adsbFeed); if (af != null && af !== '') setAfModel(parseAdsbFeed(af)); }   // ★★ V12 beta96
          { const fs2 = g(K.aircraftFeeds); if (fs2 != null) setFeeds(parseFeeds(fs2)); }   // ★★ V12 beta96 feed sources
          { const mv = g(K.mapViewers); if (mv != null && mv !== '') setMapViewers(mapViewersOf(mv)); }
          { const mt = g(K.mapTimeMin); if (mt != null && mt !== '') setMapTimeMin(mapTimeMinOf(mt)); }
          { const lv = g(K.galleryLiveViewers); if (lv != null && lv !== '') setGalleryLiveViewers(galleryLiveViewersOf(lv)); }
          { const hs = g(K.heatShed); if (hs != null) setHeatShed(hs === '1'); }   // ★★★ b101 the heat rule
          { const hc = g(K.heatShedC); if (hc != null && hc !== '' && Number.isFinite(Number(hc))) setHeatShedC(Math.max(40, Math.min(125, Math.round(Number(hc))))); }
          { const gm = g(K.galleryMb); if (gm != null && gm !== '' && Number.isFinite(Number(gm))) setGalleryMb(Math.max(0, Number(gm))); }
          { const gp = g(K.galleryPublic); if (gp != null) setGalleryPublic(gp !== '0'); }
          { const gs = g(K.gallerySaveLive); if (gs != null) setGallerySaveLive(gs !== '0'); }
          { const cm = g(K.communityMap); if (cm != null) setCommunityMap(cm === '1'); }
          { const ll = g(K.landingLinks); if (ll != null) setLandingLinks(normLandingLinks(ll));
            const lw = g(K.landingLinksWhere); if (lw != null) setLandingLinksWhere(normLandingWhere(lw)); }   // ★★ V12 beta98
          { const co = g(K.communityOff); if (co != null) setCommunityOff(co); }
          // ★★ V12 beta90 PSK Reporter / WSPRnet / the DMR ID lookup — absent = off
          setPskrOn(g(K.pskrOn) === '1'); setPskrCall(g(K.pskrCall) ?? ''); setPskrAntenna(g(K.pskrAntenna) ?? '');
          setWsprnetOn(g(K.wsprnetOn) === '1'); setWsprnetCall(g(K.wsprnetCall) ?? ''); setDmrIdLookup(g(K.dmrIdLookup) === '1');
          setPskrStatsOn(g(K.pskrStatsOn) === '1');   // ★★ 12-10 absent = off
          { const rv = g(K.rspVibeAgc); if (rv === '1' || rv === '2' || rv === '0') setRspVibeAgc(Number(rv)); }
          { const nb = g(K.nbWide); if (nb === '0' || nb === '1' || nb === '2') setNbWide(Number(nb)); }
          { const rc = g(K.rsp); if (rc != null) setRspCard(readRspCard(rc)); }
          { const rl = g(K.rspCaps); if (rl) { try { setRspLive(JSON.parse(rl)); } catch { /* re-read at the next serve */ } } }
          { const pb = g(K.ppb); if (pb != null) setPpbText(pb); }
          // ★ beta88: re-read with the rest, so a value the remote page set shows on the next read (it had its own reader).
          { const pn = g(K.publicName); if (pn != null) setPublicName(pn); }
          setPublicOnTour(g(K.publicOnTour) === '1');   // ★★ b101 ON TOUR
          { const dsl = g(K.dabScanLabels); if (dsl === '0' || dsl === '1') setDabScanLabels(Number(dsl)); }
          // ★★ The engine's record of a fall-over at a boosted rate — it switches the saved choice off here too.
          rateGuardState().then((st) => {
            setRateGuard(st);
            if (st?.blocked) { setDabRateBoost(false); AsyncStorage.setItem(K.dabRateBoost, '0'); }
          }).catch(() => { /* an older build without the guard */ });
          { const axt = g(K.adsb256); if (axt != null) setAdsb256(axt === '1'); }
          { const ist = g(K.ism256); if (ist != null) setIsm256(ist === '1'); }
          { const gl = g(K.gainLimits); if (gl != null) setGainLimits(gl); }
          // ★ -1 is "leave it alone" and is a REAL value, so no `|| default` here.
          { const rg = g(K.restGain); if (rg != null && Number.isFinite(Number(rg))) setRestGain(Number(rg)); }
          { const agl = g(K.agcLock); if (agl != null) setAgcLock(agl === '1'); }
          { const px = g(K.proxies); if (px != null) setProxies(px); }
          // ★★★ The retired 'device' mode becomes the MOVING tick, home = the city once typed, if any — the
          //     same answer vibeServer.migrateDeviceMode() writes back (called below, once, idempotent).
          { const lm = g(LOCMODE_KEY);
            if (lm === 'device') {
              setLocMode(city ? 'manual' : 'off'); setLocMoving(true);
              void migrateDeviceMode();
            } else {
              setLocMode(lm === 'manual' ? 'manual' : 'off'); setLocMoving(g(LOC_MOVING_KEY) === '1');
            } }
          setLocCity(city);
          setLocPoint(point);
          { const pm = g(K.pinMode); if (pm === 'random' || pm === 'custom' || pm === 'off') setPinMode(pm); }
          // Restore the saved PIN for BOTH modes so re-opening the server keeps the
          // same code — it only changes when the user taps refresh (↻) or edits it.
          { const sp = g(K.pin); if (sp) setPin(sp); }
          // NB: 0 is a REAL value here (client-controlled), so no `if (r)` / `|| default`
          // — both would silently turn "client-controlled" back into a pinned 2.4 MHz.
          { const r = g(K.rate); if (r != null && Number.isFinite(Number(r))) setRate(Number(r)); }
          { const fp = g(K.fps); if (fp === 'full' || fp === 'half' || fp === 'quarter') setFps(fp); }
          { const cp = g(K.compress); if (cp != null) setCompress(cp !== '0'); }
          // ★★★ prefsRead in the SAME batch as the values: start() can never see it true with a
          //     setting still at its default — the loss prefsRead exists to prevent.
          setPrefsRead(true);
          setPrefsLoading(false);
          setPrefsSlow(false);
        });
        console.log(`[server] settings read in ${Date.now() - t0} ms`);
        if (!g(K.pin)) AsyncStorage.setItem(K.pin, pin);   // first run: persist the generated default
        // ★ Asked for once, from the shim that enforces them. Failure is silent and harmless —
        //   see the note by `bands`. Engine, not storage: never part of the read above.
        void (async () => {
          try {
            const raw = await (NativeModules as any).VibeLocalSDR?.getBands?.();
            if (raw) { const b = JSON.parse(raw); if (Array.isArray(b)) setBands(b); }
          } catch { /* the band chips simply do not appear */ }
        })();
        void (async () => {
          try {
            const raw = await (NativeModules as any).VibeLocalSDR?.getRegionDefaults?.();
            const j = raw ? JSON.parse(raw) : null;
            const out: Record<string, string> = {};
            if (j && Array.isArray(j.regionDefaults)) for (const d of j.regionDefaults)
              if (d && typeof d.id === 'string' && typeof d.why === 'string') out[d.id.replace(/[^0-9a-z+-]/g, '').slice(0, 16)] = d.why.slice(0, 200);
            setRegionDefaults(out);
            setModeGens(NM.parseModeGens(j));   // ★★★ beta96
          } catch { /* an older engine: no region defaults, nothing off by default */ }
        })();
        // ★ The block list comes from the ENGINE's table — the stored value is an index into it.
        void (async () => {
          try { setDabBlocks(await getDabBlocks()); }
          catch (e: any) { setDabScanMsg('Could not read the DAB block list: ' + (e?.message ?? e)); }
        })();
      } catch (e: any) {
        if (cancelled) return;
        /* ★★★ A READ THAT FAILS MUST NOT LOOK LIKE A SERVER WITH NO SETTINGS (Stuart's Sony, 2026-09-20: "for
         *  some reason the sony lost all my preferences today"). This swallowed everything, so one failed
         *  AsyncStorage open — its database had an unflushed 512 kB write-ahead log — left every control at its
         *  default with nothing said. His settings were still on disk, untouched; the screen simply could not
         *  read them.
         *  ★★ AND THE REAL DAMAGE WAS THE NEXT SAVE: starting the server would have written those defaults over
         *     the settings that were still there, turning a failed read into a genuine loss. Now the screen says
         *     so and refuses to persist until it has actually read them — see prefsRead. */
        /* ★★★ AND TRY AGAIN BEFORE GIVING UP, because this failure is TRANSIENT BY NATURE. What
         *  fails is opening AsyncStorage's SQLite while something else still holds it — an
         *  unflushed write-ahead log after an unclean shutdown, which is exactly the state a TV
         *  box is in when it has just been rebooted or had the power pulled. Seconds later it
         *  opens perfectly. The screen was declaring permanent defeat on a lock that clears
         *  itself, and it happened on the Sony twice (2026-09-20, 2026-09-22).
         *  ★★ AND ITS ADVICE WAS IMPOSSIBLE TO FOLLOW THERE. "Close the app and open it again" —
         *     on a TV with no recents and, until today, no close button (see the Cancel note far
         *     below), that instruction could not be carried out by any means the remote has.
         *  ★ Three goes, widening: a lock that is going to clear does so in a second or two, and
         *    a lock that is not going to clear is not helped by hammering it. Only after the last
         *    one does the banner appear — and it now offers to try again, rather than naming an
         *    action the device may not be able to perform. */
        // ★ A TIMEOUT is not retried: a fresh read would only queue behind the one still running.
        //   `patient` re-runs the load by itself if that read ever comes back.
        if (!gaveUp && attempt < 2) { await new Promise(r => setTimeout(r, 800 * (attempt + 1))); return load(attempt + 1); }
        if (cancelled) return;
        setPrefsError(e?.message ? String(e.message) : 'the settings could not be read');
        setPrefsLoading(false);
        setPrefsSlow(false);
      }
    };
    void load(0);
    return () => { cancelled = true; };
  }, [prefsTry]);

  /* ★★★ LEAVING STOPS THE SERVER — UNLESS YOU ASKED IT NOT TO.
   *
   *  Tearing down on unmount is the right default: the dongle is one physical resource and
   *  walking away from this screen normally means you are done with it.
   *
   *  ★ "Return to browse — server remains active" is the deliberate exception, and it has to be
   *    honoured HERE rather than by not navigating, because this cleanup runs on ANY unmount and
   *    cannot tell one exit from another. The ref is set immediately before the navigate; it
   *    cannot leak into a LATER exit because that navigate pops this screen, so the ref dies with
   *    it and coming back builds a fresh false one.
   */
  useEffect(() => () => {
    if (runningRef.current && !keepServingRef.current) { stopAdvertiseRtlTcp(); stopVibeServer(); }
  }, []);

  /** ★★★ ADOPT A SERVER THAT IS ALREADY RUNNING. `running` was set in exactly ONE place — after
   *  the user pressed START — so the screen only ever knew about a server IT had started. The
   *  foreground service outlives the JS process: it is START_STICKY and VibeServerRestore rebuilds
   *  the radio behind it, which is the whole point. Come back to a phone that has restarted the
   *  app and the server is serving, the browser is connected, and this screen says nothing is
   *  happening (Stuart, 2026-08-19: "the server status screen on the phone itself is not showing
   *  any connection").
   *
   *  ★★★ AND ARMING AUTO-RESTORE PERMANENTLY MADE IT MORE LIKELY, not less — that change removed
   *      the one case where a dead app meant a dead server, so from now on the UI and the service
   *      disagree far more often. A recovery feature that the interface cannot see is
   *      indistinguishable from a broken server.
   *
   *  ★ Native is the authority, asked once on mount: it knows whether the radio is open, which is
   *    the only thing that settles it. `ip`/`port` come back with the status, so the screen can
   *    rebuild everything it would have had from start().
   */
  useEffect(() => {
    if (running) return;                    // we started it ourselves; nothing to adopt
    let cancelled = false;
    // ★★★ KEEP LOOKING, DO NOT ASK ONCE. A single check on mount loses every race there is: the
    //     service may still be rebuilding the radio, the USB permission may not have landed, or
    //     the screen may simply have opened first. Miss it and this effect NEVER runs again —
    //     `running` cannot change, so its own dependency cannot retrigger it — and the screen
    //     shows dashes for ever while the server serves happily and the admin page in a browser
    //     shows every detail correctly (Stuart, 2026-08-19: "0 and dashes", with a perfect admin
    //     page on the same server).
    // ★★ That asymmetry is the tell: a fault that shows in ONE of two readers of the same state
    //    is in the reading, not the state. The server was never wrong here.
    // ★ Stops the moment it adopts — setRunning re-runs this effect, which returns at the guard.
    const look = async () => {
      // ★★ Not while a quick scan holds the radio: its private loopback engine reports running too.
      if (scanningRef.current) return;
      const s = await getVibeServerStatus();
      if (cancelled || !s?.running || scanningRef.current) return;
      unstable_batchedUpdates(() => {   // ★ one render — see ONE READ, ONE RENDER on the settings load
        setRunning({ ip: s.ip || '', port: s.port || 0, name });
        setStatus(s);
      });
      // ★★ An adopted server was restored natively with LAST time's location and no 15-minute check.
      watchLocationWhileServing();
    };
    void look();
    const t = setInterval(look, 2000);
    return () => { cancelled = true; clearInterval(t); };
    // ★ `name` deliberately not a dependency: this is a one-shot adoption on mount, and re-running
    //   it every time the owner types a character in the name box would be absurd.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [running]);

  // Poll live status once serving.
  useEffect(() => {
    if (!running) return;
    const t = setInterval(async () => {
      const s = await getVibeServerStatus();
      /* ★★★ THE SERVER CAN STOP WITHOUT THIS SCREEN STOPPING IT. Its radio gone for more than five
       *     minutes stops it natively (VibeServerRestore.RADIO_BLIP_WINDOW_MS — Stuart, 2026-09-29: an
       *     owner who unplugged it for a while may have forgotten they were serving). Only an explicit
       *     `running:false` counts — a failed read (null) says nothing — and only TWICE in a row, so the
       *     moment inside a restart (a settings save stops and starts the engine) is not mistaken for it.
       *     The screen then goes back to the settings and Start, saying why, rather than showing a live
       *     server that is not there. Applies to an ADOPTED server too, hence `running`, not runningRef. */
      stoppedReads.current = s && s.running === false ? stoppedReads.current + 1 : 0;
      if (stoppedReads.current >= 2) {
        stoppedReads.current = 0;
        runningRef.current = false;
        setRunning(null);
        setError('The server has stopped. If its radio was unplugged for more than 5 minutes it is not '
          + 'restarted on its own — plug it in and press Start to serve again.');
        return;
      }
      /* ★★ ONLY A CHANGED STATUS RE-RENDERS (2026-10-06). getVibeServerStatus answers a NEW object
       *  every time, so this re-rendered the whole screen every 1.5 s even when nothing had moved — and
       *  on Lite (old architecture, unbatched) a render costs the Sony seconds, which kept its JS thread
       *  busy for as long as the server ran. An identical reading keeps the previous object. */
      if (s) setStatus((prev) => (prev && JSON.stringify(prev) === JSON.stringify(s) ? prev : s));
      // ★★★ THE LISTING CAN COME BACK WITHOUT THE SCREEN ASKING IT TO. Turning the server on
      //     re-establishes a listing that was left on, and that happens on its own, seconds later,
      //     down in the service — so the switch showed ON with NO ADDRESS under it, which reads as
      //     a listing that half-worked (Stuart, 2026-08-22: "with this auto toggle it is not
      //     showing the friendly address anymore like it did when i toggled it manually").
      //  ★★ Read on the same beat as everything else rather than at one moment on mount: the
      //     tunnel takes several seconds to be given a hostname, and there is no event to wait
      //     for from here. The address simply appears when it exists.
      try {
        const st = await (NativeModules as any).VibeLocalSDR?.tunnelStatus?.();
        if (st) {
          const j = JSON.parse(st);
          // ★ One render for the lot — see the ONE READ, ONE RENDER note on the settings load.
          unstable_batchedUpdates(() => {
            setPublicOn(!!j.running);
            setPublicAddr(j.address || '');
            // ★ The share's real end (see publicUntil). Only while listed: an unlisted server has none.
            const until = j.running ? Number(j.until) || 0 : 0;
            const live = until > Date.now() / 1000;
            setPublicUntil(live ? until : 0);
            if (j.running && live !== publicTempRef.current && Date.now() - tempTouchedAt.current > 8000) { tempFromStatus.current = true; setPublicTemp(live); }
            // ★ CLEARED as well as set — this only ever set it, so one transient failure stuck to
            //   the switch permanently. The status is the whole truth each time it is read.
            setPublicErr(j.error || '');
          });
        }
      } catch { /* the switch simply keeps whatever it last knew */ }
    }, 1500);
    return () => clearInterval(t);
  }, [running]);

  /**
   * ★★★ THE PUBLIC NAME PERSISTS ON ITS OWN, and deliberately NOT via the big Start callback.
   *     That callback carries a twenty-entry dependency list, and this project has already paid
   *     for it twice: one stale closure wrote an empty password over a real one AND made the field
   *     come back blank, and another reverted twelve settings on every start. A list you have to
   *     remember is a list that will eventually be wrong, so a setting that can look after itself
   *     should. (Left as component state it was simply LOST on leaving the screen — 2026-08-22.)
   */
  useEffect(() => {
    let cancelled = false;
    AsyncStorage.getItem(K.publicName)
      .then((v) => { if (!cancelled && v != null) setPublicName(v); })
      .catch(() => { /* a missing name is not an error; the box just starts empty */ });
    return () => { cancelled = true; };
  }, []);

  useEffect(() => {
    // ★ Written as typed. There is no Save button on this screen and there should not be one.
    AsyncStorage.setItem(K.publicName, publicName).catch(() => {});
  }, [publicName]);

  /**
   * ★★★ CHANGING THE OFFER WHILE LISTED, rather than making somebody delist to do it.
   *
   *     These controls were locked once the switch was on, reasoning that altering an offer under
   *     people already relying on it should be deliberate. That was wrong in practice: the listing
   *     RESTORES ITSELF on start, so the lock meant the only way to set a share was to turn
   *     listing off first — which delists, clears the stored id, and loses the listing (Stuart,
   *     2026-08-22: "by default the public mode automatically enables and I have to disable it
   *     straight away to be able to flip the temporary toggle").
   *
   * ★★ ONLY ON A DELIBERATE CHANGE. The periodic refresh sends "unchanged" for the share window,
   *    so it can never extend an offer by accident — an offer that renewed itself every couple of
   *    minutes would never end, which is the one thing a temporary share must not do.
   * ★ Skips the first run: mounting is not somebody changing their mind.
   */
  /* ★★ b101 ON TOUR — the home square (the place set under "Where this receiver is"; the phone follows its moves, so that
   *  place is home) and the switch, handed to the listing whenever either changes while it is up. VibeTunnel.setTour
   *  remembers them in the server process (a listing that restores itself keeps them) and re-pings at once. */
  const tourHome = locMode === 'manual' && locPoint ? latLonToGrid(locPoint.lat, locPoint.lon) : '';
  useEffect(() => {
    if (!publicOn || !running?.port) return;
    void (NativeModules as any).VibeLocalSDR?.tunnelSetTour?.(tourHome, publicOnTour)?.catch?.(() => {});
  }, [publicOn, running?.port, tourHome, publicOnTour]);

  const shareTouched = useRef(false);
  useEffect(() => {
    if (!shareTouched.current) { shareTouched.current = true; return; }
    // ★ The toggle was moved to MATCH the server (publicUntil) — nobody changed their mind.
    if (tempFromStatus.current) { tempFromStatus.current = false; return; }
    if (!publicOn || !running?.port) return;
    const nm = (publicName || name || '').trim();
    if (nm.length < 2) return;
    void (async () => {
      try {
        const where = await getResolvedServerLocation();
        const cov = (allowRanges || '').split(',').map((t) => t.trim()).filter(Boolean)
                      .map((t) => bands.find((b) => b.id === t)?.label || t).join(', ');
        await (NativeModules as any).VibeLocalSDR?.tunnelRepublish?.(
          nm, where?.grid || '', running.port, radioLabel.trim() || radio?.model || '', radio?.driver || '',
          (antenna || '').trim(), cov, radioUseEff === 'locked',
          publicTemp ? shareSeconds() : 0);
      } catch { /* the listing keeps the window it had */ }
    })();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [publicTemp, publicForN, publicForU]);

  /**
   * ★★★ CORRECT A LISTING THAT RESTORED ITSELF. When the server comes back on its own the tunnel
   *     is re-established from values stored the last time the switch was flicked BY HAND — there
   *     is no UI to ask, which is exactly what makes a headless restore possible. The cost is that
   *     the entry can describe the server as it WAS: Stuart's listing still said "fm" hours after
   *     the app had learned to say "FM Broadcast Band" (2026-08-22), and a changed aerial or band
   *     limit would be equally stale.
   *  ★★ So once there IS a screen, it says the current truth once. It is the ordinary ping with
   *     fresh arguments — no tunnel restart, so nobody listening is disturbed.
   *  ★ Deliberately not on every render: it runs when the listing is up and the values it would
   *    send have actually changed.
   */
  const republished = useRef('');
  useEffect(() => {
    if (!publicOn || !running?.port) return;
    const nm = (publicName || name || '').trim();
    if (nm.length < 2) return;
    const cov = (allowRanges || '').split(',').map((t) => t.trim()).filter(Boolean)
                  .map((t) => bands.find((b) => b.id === t)?.label || t).join(', ');
    void (async () => {
      try {
        const where = await getResolvedServerLocation();
        // ★★★ THE LOCATOR IS PART OF WHAT MIGHT HAVE CHANGED. A receiver can be CARRIED — take the
        //     phone away for a week and the map should follow it, which it cannot do if the
        //     position is only read when some other setting is edited (Stuart, 2026-08-22: "if I
        //     were to take my moto and say set it up from a holiday destination would the map move
        //     with it"). Resolved first, then compared, so a move is a change like any other.
        const sig = [nm, cov, (antenna || '').trim(), radioLabel.trim() || radio?.model, radio?.driver,
                     radioUseEff === 'locked', where?.grid || ''].join('|');
        if (republished.current === sig) return;
        republished.current = sig;
        // ★★ AND THE NAME THE RECEIVER ANSWERS TO FOLLOWS THE PUBLIC ONE. publishLocation() runs
        //    at server start and on a location change, so editing the public name left the page
        //    calling itself by the old one until a restart — and the whole point of the public
        //    name is that it is what a stranger arriving from the directory was promised.
        try { await publishLocation(); } catch {}
        await (NativeModules as any).VibeLocalSDR?.tunnelRepublish?.(
          // ★ The owner's "SDR display name" when set, else the USB port's name exactly as before.
          nm, where?.grid || '', running.port, radioLabel.trim() || radio?.model || '', radio?.driver || '',
          // ★★ -1 = leave the share window alone. It was 0, which the server reads as "make this
          //    PERMANENT" — so this correction, which exists only to refresh the aerial and the
          //    band names, would have wiped the end off a temporary share every time it ran.
          //  ★ This runs on a timer: an offer that renewed itself would never end.
          (antenna || '').trim(), cov, radioUseEff === 'locked', -1);
      } catch { /* the listing simply keeps what it had */ }
    })();
    // ★★ AND CHECK AGAIN ON A SLOW BEAT. Every other input here changes because somebody typed
    //    something, so a render tells us to look; a phone being carried changes NOTHING on screen.
    //    Two minutes is far below the 15-minute ping and costs one location read.
    const t = setInterval(() => { republished.current = ''; }, 120_000);
    return () => clearInterval(t);
  }, [publicOn, running, publicName, name, allowRanges, antenna, bands, radio, radioUse, radioLabel]);

  /**
   * Can this build tunnel at all, and are we already listed?
   *
   * ★★★ ITS OWN EFFECT, AND DELIBERATELY NOT GATED ON `running`. This first lived inside the mDNS
   *     hostname effect, which begins `if (!running) return` — correct there, because a .local
   *     name only exists once the responder is up. But a CAPABILITY question has to be answerable
   *     while the server is still being SET UP, which is exactly when somebody goes looking for
   *     the switch. Gated that way, publicSupported stayed false and the whole section rendered as
   *     NOTHING — no error, no log, just an absent control (2026-08-22).
   * ★ Which is the same shape as the missing-@ReactMethod bug: the failure of an optional call is
   *   silence, so anything that decides whether a control EXISTS must be checked on its own.
   */
  useEffect(() => {
    let cancelled = false;
    (async () => {
      const Local = (NativeModules as any).VibeLocalSDR;
      try {
        const ok = !!(await Local?.tunnelSupported?.());
        if (!cancelled) setPublicSupported(ok);
      } catch { if (!cancelled) setPublicSupported(false); }
      try {
        const st = await Local?.tunnelStatus?.();
        if (!cancelled && st) {
          const j = JSON.parse(st);
          // ★ One render, not three — see the ONE READ, ONE RENDER note on the settings load.
          unstable_batchedUpdates(() => {
            setPublicOn(!!j.running); setPublicAddr(j.address || ''); setPublicErr(j.error || '');
          });
        }
      } catch { /* status is a nicety — never let it break the screen */ }
    })();
    return () => { cancelled = true; };
  }, [running]);

  // The NAME the mDNS responder took. Asked for once the server is up, and RETRIED for a
  // few seconds: the responder probes the network for a clash before it commits to a
  // name (that's how a second phone ends up as "-2"), so the answer is not ready the
  // instant the server starts.
  useEffect(() => {
    if (!running) { setMdnsHost(''); return; }
    let cancelled = false;
    let tries = 0;
    const ask = async () => {
      const Local = (NativeModules as any).VibeLocalSDR;
      try {
        const h = await Local?.getMdnsHostname?.();
        if (cancelled) return;
        if (h) { setMdnsHost(String(h)); return; }
      } catch { /* not serving, or no responder on this platform */ }
      if (!cancelled && ++tries < 8) setTimeout(ask, 700);
    };
    void ask();
    return () => { cancelled = true; };
  }, [running]);

  /** ★★ FETCH THE SHORTWAVE SCHEDULE ON DEMAND. It already happens at start-up; this only makes
   *  it visible and repeatable, because a silent step is indistinguishable from a broken one —
   *  nobody could tell "no schedule" from "the phone had no signal that day".
   *  ★ Reports the COUNT, not just success: a schedule that downloads and parses to nothing is
   *    the failure worth catching, and it looks identical to working from the outside. */
  const onRefreshEibi = useCallback(async () => {
    setEibiBusy(true);
    setEibiMsg('');
    try {
      const list = await loadActiveEibi();
      const Local = (NativeModules as any).VibeLocalSDR;
      if (list.length) Local?.setStationsJson?.(JSON.stringify(list));
      // ★★ eibiStatusNote(): "EiBi hasn't published the B26 (winter) schedule yet — using A26 until
      //    it appears." — said plainly, because an unpublished season is not a broken download.
      const note = eibiStatusNote();
      setEibiMsg(list.length
        ? `${list.length} stations loaded — clients will see these names.` + (note ? ` ${note}` : '')
        : note || 'Nothing came back. Check the device has a connection and try again.');
    } catch (e: any) {
      setEibiMsg(e?.message ?? 'Could not download the schedule');
    } finally {
      setEibiBusy(false);
    }
  }, []);

  const effectivePin = pinMode === 'off' ? '' : pin;
  /** ★★★ ADVANCED MODE DOES NOT START WITHOUT AN ADMIN PASSWORD (Stuart, 2026-08-12). It exposes
   *  the admin page — banning, the connection log, per-address monitoring — and every one of those
   *  is decoration if a stranger can reach the page that operates them. Simple mode asks for
   *  nothing and only warns: a home receiver on a home network is a fair thing to run. */
  /**
   * ★★★ NO ADMIN PASSWORD, NO SERVER — IN EITHER MODE. This was `advanced && !adminPw.trim()`, so
   *     Simple mode would start wide open: anybody who could reach the page could change the
   *     radio's hardware settings, and the only thing standing between a Simple server and the
   *     internet was the owner remembering not to put it there.
   * ★★ Stuart, 2026-08-17: make the user set one either way and "simple is basically ready to
   *    serve to the web straight away". The cost is exactly one field; what it buys is a mode that
   *    is safe to expose by DEFAULT rather than safe only on a trusted LAN.
   * ★ Still typed by the owner, never generated — a password minted silently and shown to nobody
   *   is what issue #19 was, and it leaves a stranger being asked for something that does not
   *   exist anywhere they can read it.
   */
  // ★★★ b101 not before the settings have been READ: a default empty field is not the owner's "no password" (start()
  //     refuses until then anyway). Stuart's Sony, 2026-12-04: "its saying no admin password … it had a password".
  const needsAdminPw = prefsRead && !adminPw.trim();

  /* ★★★ beta96 WHAT STOPS A START — Start's own refusals, each with its section (the three-state rules,
   *  src/utils/setupSections.ts RULES.app.block): the admin password, the flight-tracker entry, a background profile the
   *  engine refuses, an Icom CI-V address the radio could not have. One list, read by START (pressStart) and the headers. */
  const civBad = isIcom && parseCivHex(icomCivTxt) === null;
  const startBlocks: Array<{ key: string; group: SectionGroup; title: string; block: string }> = protoEff !== 'vibeserver' ? [] : [
    { key: 'security', group: 'server', title: 'Admin password and PIN',
      block: needsAdminPw ? 'No admin password: the server will not start without one' : '' },
    { key: 'adsbFeed', group: 'server', title: 'Share ADS-B with flight trackers', block: afProblem },
    { key: 'hardware', group: 'radio', title: isIcom ? 'Icom transceiver' : isTef ? 'TEF6686 receiver' : 'This radio\u2019s hardware',
      block: civBad ? 'The Icom\u2019s CI-V address is two hex digits (94 on an IC-7300), or empty for the radio\u2019s own' : '' },
    { key: 'background', group: 'radio', title: 'Background decoding', block: bgProblem },
  ];
  const blockOf = (k: string) => startBlocks.find((b) => b.key === k)?.block ?? '';
  const blockSig = startBlocks.map((b) => b.key + '=' + (b.block ? 1 : 0)).join(',');
  // ★ fixed = forgotten: broken again later is calm until the next START
  useEffect(() => {
    setSecTried((t) => triedPrune(t, (k) => !!blockOf(k)));
    if (!startBlocks.some((b) => b.block)) setStartRefused('');
  }, [blockSig]);   // eslint-disable-line react-hooks/exhaustive-deps

  /**
   * Warn if the OS has BACKGROUND-RESTRICTED us, before we start serving.
   *
   * SDRScreen already checks this — but only for local LISTENING, and it never mounts
   * when you go straight to "Use as server". So a fresh install on a phone that
   * restricts by default (Motorola does) starts a server the OS then quietly starves,
   * with nothing on screen to explain it. That's worse for a server than for audio:
   * nobody is watching it, so the only symptom is "my receiver stopped answering".
   *
   * Resolves true if we should go ahead and start.
   */
  const checkBackgroundAllowed = useCallback(async (): Promise<boolean> => {
    const Local = (NativeModules as any).VibeLocalSDR;
    if (!Local?.isBackgroundRestricted) return true;
    let restricted = false;
    try { restricted = await Local.isBackgroundRestricted(); } catch { return true; }
    if (!restricted) return true;

    return new Promise<boolean>(resolve => {
      Alert.alert(
        'Allow background usage',
        "This device restricts VibeSDR when it isn't on screen, which will starve the server — clients drop out or stop connecting.\n\n" +
        "To fix it:\n" +
        "1. Tap “Open Settings”.\n" +
        "2. Open “App battery usage” (or “Battery”) and turn ON “Allow background usage” (some devices call it “Unrestricted” / “Don't optimise”).\n" +
        "3. Come back and start the server.",
        [
          { text: 'Open Settings', onPress: () => { Local?.openAppSettings?.(); resolve(false); } },
          { text: 'Start anyway', style: 'destructive', onPress: () => resolve(true) },
        ],
        { cancelable: true, onDismiss: () => resolve(false) },
      );
    });
  }, []);

  // ★★★ EVERY VALUE THIS CALLBACK PERSISTS, READ FRESH — because a dependency list is a list you
  //     must remember to update, and it will be wrong. `start()` writes what it is about to send,
  //     so anything missing from its deps was captured STALE and written back over the user's
  //     change: the setting reverted the moment the server started, which looks exactly like a
  //     save bug. Stuart, 2026-08-21: "the hard/soft limit always reverts back and is not
  //     remembered" — and TWELVE settings were in that state, not one (limitSoft, idleKick,
  //     lockedCentre, zoomSpec, spectrogram, idleGrace, antenna, antennaIcon and the
  //     three landing fields).
  //  ★★★ THE FILE HAD ALREADY LEARNED THIS AND FORGOTTEN IT. The note by the deps array describes
  //      the same fault with the admin password — "one stale closure, two symptoms, and an evening
  //      of looking at the server for a fault that was three lines above it". It came back because
  //      the fix was "add the name to the list", and the list grew.
  //  ★ A ref is assigned on every render, so it cannot be stale by construction and a setting added
  //    later is carried without anyone remembering anything. Same reasoning as VibeServerBoot
  //    carrying the whole config rather than a hand-maintained subset.
  /* ── ★★★ THE DAB LANDING STATION (Stuart, 2026-09-28) ──────────────────────────────────────── */
  const setDabLanding = (ch: number, sid: number, svc: string) => {
    setLandingDabCh(ch); setLandingDabSid(sid); setLandingDabSvc(svc);
    AsyncStorage.multiSet([[K.landingDabCh, String(ch)], [K.landingDabSid, String(sid)], [K.landingDabSvc, svc]]);
  };
  const plainLandingWords = () => {
    const m = (landingMode || 'wfm').toUpperCase();
    if (!(landingHz > 0)) return `the radio's own frequency in ${m}`;
    const f = landingHz >= 1e6 ? `${(landingHz / 1e6).toFixed(4).replace(/0+$/, '').replace(/\.$/, '')} MHz`
                               : `${Math.round(landingHz / 1000)} kHz`;
    return `${f} ${m}`;
  };
  /** ★★ ONLY ON A RADIO THAT CAN DO DAB (AGENTS.md: never a control that cannot act). The Airspy HF+
   *   tops out below 2.048 MS/s; a locked centre with its own VFOs cannot move onto a multiplex; a
   *   rate pinned below 2.048 MS/s cannot carry one unless DAB may borrow the rate. The engine
   *   checks all of this again at the moment of landing and falls back to the frequency above. */
  const dabLandCapable = !!radio && radio.driver !== 'airspyhf' && !isAudio && dabBlocks.length > 0
    && !(advanced && radioUseEff === 'locked' && maxUsers > 1)
    && (rate === 0 || rate >= 2_048_000 || dabRateBoost);
  /** ★★ V12: the ADS-B landing, by the same rule as the engine's vsAdsbWhyNot — 1090 MHz in reach (not an HF+, not an
   *   Icom), not a locked centre with its own VFOs, 2.4 MS/s or the rate switch, and ADS-B not switched off. Hidden
   *   otherwise (AGENTS.md); the engine checks again at the moment of landing and falls back to the frequency. */
  const adsbBlockedNow = blockedModes.split(/[,; ]/).some((m) => m.trim().toLowerCase() === 'adsb');
  const adsbLandOffered = !!radio && radio.driver !== 'airspyhf' && !isAudio && !adsbBlockedNow
    && !(advanced && radioUseEff === 'locked' && maxUsers > 1)
    && (rate === 0 || rate >= 2_400_000 || dabRateBoost);
  /* ── ★★★ beta96 THE LANDING MAP — the gate (one mode at a time; ACARS + VDL2 where the capture holds both) on this radio ── */
  const keepFacts = keepAvailLocal({ driver: radio?.driver ?? '', isIcom: isAudio, blockedModes, rate, dabRateBoost,
                                     ismBands: bgReachNow.ismOk && bgCaps ? bgCaps.ismBands : [],
                                     ais8mOk: capsAllowMode(radioCapsNow, 'ais+8m'),
                                     lockedOwnVfos: advanced && radioUseEff === 'locked' && maxUsers > 1 });
  if (!adsbLandOffered) { const a = keepFacts.avail.find((x) => x.id === 'adsb'); if (a && a.hw && !a.why) a.why = 'ADS-B cannot run on this radio with these settings'; }
  const mapOffers = keepGate(keepFacts.avail, keepFacts.comboOk, keepFacts.comboWhy, rate, keepParse(mapModes), mapWhich);
  const mapChosen = mapOffers.filter((o) => o.on).map((o) => o.tok);
  const mapIsmBands = bgReachNow.ismOk && bgCaps ? bgCaps.ismBands : [];
  const mapOffered = !!radio && keepFacts.avail.some((a) => a.hw);
  const mapLandOn = mapOffered && mapOn && mapChosen.length > 0;
  const mapLost = mapOn && keepParse(mapModes).length > 0 && !mapChosen.length;
  /** Write the map; the ADS-B pair mirrors it (an older engine reads the same ADS-B landing). */
  const setMap = (on: boolean, modes: string, _keep?: boolean, which: KeepMap = mapWhich, bg: string = bgWhole) => {
    // ★★★ b96-bgsplit keep-running is the BACKGROUND choice now: mapKeep and the ADS-B pair are mirrors of (landing, background)
    const k = keepMapKeepMirror(on, on ? modes : '', bg);
    setMapOn(on); setMapModes(on ? modes : ''); setMapWhich(which);
    const mir = keepMirror(on && which === 'avmar', on ? modes : '', k);
    setLandingAdsb(mir.landingAdsb); setAdsbKeep(mir.adsbKeepRunning);
    AsyncStorage.multiSet([[K.landingMap, on ? which : ''], [K.landingModes, on ? modes : ''], [K.mapKeep, k ? '1' : '0'],
                           [K.landingAdsb, mir.landingAdsb ? '1' : '0'], [K.adsbKeep, mir.adsbKeepRunning ? '1' : '0']]);
  };
  /** ★★★ b96-bgsplit the BACKGROUND whole-radio mode ('' = manual), gated as the landing's (every map's modes). */
  const bgOffers = keepGate(keepFacts.avail, keepFacts.comboOk, keepFacts.comboWhy, rate, keepParse(bgWhole), '');
  const bgChosen = bgOffers.filter((o) => o.on).map((o) => o.tok);
  const bgWholeOffered = !!radio && bgOffers.some((o) => o.drawn);
  /* ★★★ b96-wholeradio-pick (Stuart 11-27) — as the Setup page: a radio that runs ONE mode at a time draws radio dots (picking
   * another switches straight to it); a row is greyed only for a REAL reason (the gate with nothing chosen), never for another
   * mode being on; a wide radio keeps switches, where a new one joins ACARS/VDL2 as the pair or replaces the rest, and the last
   * one cannot be switched off (that would silently be Manual — the line above says Manual is how it stops). */
  const bgOne = !keepFacts.comboOk;
  const bgFree = keepGate(keepFacts.avail, keepFacts.comboOk, keepFacts.comboWhy, rate, [], '');
  const bgPick = (id: string, on: boolean) => {
    const cur = keepParse(bgWhole);
    const tok = id !== 'ism' ? id : (cur.find((t) => keepBase(t) === 'ism') ?? 'ism:' + ismDefault);
    if (on) {
      const both = [...cur.filter((x) => keepBase(x) !== id), tok];
      const next = !bgOne && keepIsCombo(both.map(keepBase)) ? both : [tok];
      const g = keepGate(keepFacts.avail, keepFacts.comboOk, keepFacts.comboWhy, rate, next, '');
      setBg(g.filter((x) => x.on).map((x) => x.tok).join(',') || tok);
      return;
    }
    const next = cur.filter((x) => keepBase(x) !== id);
    if (bgOne || !next.length) return;   // ★ the mode stays chosen
    setBg(next.join(','));
  };
  const ismOwn = bgCaps?.ismOwn ?? [];
  const ismOrder = keepIsmOrder(mapIsmBands, ismOwn);
  const ismDefault = keepIsmDefault(mapIsmBands, ismOwn) || mapIsmBands[0] || '433';
  const setBg = (v: string) => {
    const bg = keepBgNormal(v);
    setBgWhole(bg);
    AsyncStorage.setItem(K.bgMode, bg);
    setMap(mapOn, mapModes, undefined, mapWhich, bg);   // ★ re-mirror mapKeep / the ADS-B pair
  };
  /* ── ★★★ beta96 RADIO USE: General / Single mode — what THIS radio can do (no dead entries), the ticks' own answer as the
   *  default for a radio single-mode by its ticks (Paul's), the ticks themselves untouched underneath ── */
  const singleOpts = singleOptionsLocal({
    avail: keepFacts.avail, ismBands: mapIsmBands, ismWords: BG_ISM_WORDS, dab: dabLandCapable, ndb: bgReachNow.ndbOk,
    shown: (id) => { const full = modeTree(); const m = full.find((x) => x.id === id); return !!m && modeCapShown(full, m); },
    sat: !isAudio && !!bgCaps && bgCaps.satPasses.length > 0,
  });
  /* ★★ b101 read off the list the engine ENFORCES (the owner's + new-mode defaults), as the server's onlyModeLeft does: a
   *  single-mode list saved before DSB (101) does not name "dsb", and DSB comes in OFF on it — it is still single-mode. */
  const singleDerived = singleMode === ''
    ? singleFromTicks([...NM.enforcedOff(NM.ownSet(blockedModes), regionDefaults, modeGens)].join(','), mapModes, mapIsmBands) : '';
  const singleEff = singleMode && singleMode !== 'general' ? singleMode : singleDerived;
  const setSingle = (v: string) => { setSingleMode(v); AsyncStorage.setItem(K.singleMode, v); };
  const adsbLandOn = mapLandOn && mapChosen.length === 1 && mapChosen[0] === 'adsb';
  const adsbKeepOn = adsbLandOn && mapKeep;
  // ★ One landing at a time: with ADS-B chosen the DAB toggle steps aside (the engine lets ADS-B win the same way).
  // ★ V12 …or off by its region default (the Americas) with the owner not having switched it on ("+dab")
  const dabRegionOff = !!regionDefaults.dab && !dabBlockedNow(blockedModes)
    && !blockedModes.split(/[,;\s]+/).some((t) => t.toLowerCase() === '+dab');
  const dabLandOffered = dabLandCapable && !dabBlockedNow(blockedModes) && !dabRegionOff && !mapLandOn;   // ★★★ beta96 any map landing
  const dabLandOn = dabLandOffered && landingDabCh >= 0 && landingDabCh < dabBlocks.length;
  /* ── ★★★ V12 THE OWNER'S DAB BAND SCAN — "Scan all DAB blocks" (the Setup page's dabBandRender). Every Band III block
   *  on the idle radio, results as they come, every station found added to this server's bookmarks. Offered where DAB
   *  can run here and is not switched off (the setup page: dabLandHwCan && !blocked) — the landing need not be on. */
  const dabBandOffered = dabLandCapable && !dabBlockedNow(blockedModes) && !dabRegionOff && dabBandScanSupported();
  const runDabBandScan = async () => {
    if (bandScanRef.current || dabScanBusy) return;
    bandScanRef.current = true; setDabBandBusy(true); setDabBand({ running: true, done: 0, total: 0, found: [] });
    try { await dabBandScanStart(serverConfigRef.current(name.trim() || 'VibeSDR')); }
    catch (e: any) { setDabBand({ running: false, error: e?.message ?? String(e) }); bandScanRef.current = false; setDabBandBusy(false); }
  };
  const runDabScan = async () => {
    if (bandScanRef.current) return;   // ★ one scan at a time — the band scan holds the radio
    const ch = landingDabCh;
    const b = dabBlocks[ch];
    if (!b || dabScanBusy) return;
    setDabScanBusy(true); setDabScanSecs(0); setDabScanMsg(''); setDabScanStage('');
    scanningRef.current = true;
    const t0 = Date.now();
    /* ★★★ ONE ENDING, THREE WAYS TO REACH IT, AND A CEILING (2026-10-06). Stuart's Sony: the scan
     *  finished natively in 4.7 s ("11A — 30 station(s) (complete)", "+4744 ms — done") while this
     *  screen counted "SCANNING 11A… 38 s" under a line promising 15 s, and went on to 86 s — "well we
     *  are telling a blatant lie". The promise was the only road back and nothing bounded the wait.
     *  ★ Now it ends at the FIRST of: the promise; the outcome the native side keeps (read on the
     *    progress poll, so a lost promise cannot hold the screen); or DAB_SCAN_LIMIT_S, after which it
     *    says plainly that no answer came, and offers the button again.
     *  ★ A real answer that arrives after the ceiling is still shown — the stations are worth having. */
    let ended = false;
    let timedOut = false;
    const show = (j: DabScanResult) => {
      if (!j.ok) { setDabScanMsg('Scan not done: ' + (j.why || 'the radio refused')); return; }
      const list = Array.isArray(j.services) ? j.services : [];
      setDabStations((prev) => ({ ...prev, [ch]: list }));
      const n = list.length;
      setDabScanMsg(j.cancelled
        ? 'A listener arrived, so the scan stopped and handed them the radio. Try again when it is free.'
        : !j.locked ? `Nothing found on ${b.name} — no multiplex locked in ${j.secs} s. Try another block.`
        : n ? `${n} station${n === 1 ? '' : 's'} on ${b.name}${j.ensemble ? ` (${j.ensemble})` : ''}`
              + (j.complete ? '.' : ' — the ensemble had not listed everything yet; scan again for the rest.')
        : `${b.name} locked but named no stations in ${j.secs} s. Scan again, or check the aerial.`);
    };
    const end = (apply: () => void, isTimeout = false) => {
      if (ended) {
        // ★ Late, after the ceiling: a real answer still lands; a second timeout or failure does not.
        if (timedOut && !isTimeout) { scanningRef.current = false; unstable_batchedUpdates(apply); }
        return;
      }
      ended = true; timedOut = isTimeout;
      clearInterval(tick);
      // ★ After the ceiling the private engine may still be winding down — keep the adoption poll off it
      //   a little longer (a late answer clears this at once).
      if (isTimeout) setTimeout(() => { scanningRef.current = false; }, 30_000);
      else scanningRef.current = false;
      unstable_batchedUpdates(() => { apply(); setDabScanBusy(false); setDabScanStage(''); });
    };
    // ★ Progress, because it takes a while: the radio is opened and a receiver started around the
    //   scan itself, then locking a multiplex is 3-6 s and the names follow it. The PHASE is shown
    //   with the seconds, so a slow step is named rather than looking like a hang.
    const tick = setInterval(() => {
      const secs = Math.round((Date.now() - t0) / 1000);
      if (secs >= DAB_SCAN_LIMIT_S) {
        end(() => setDabScanMsg(`No answer from the scan after ${DAB_SCAN_LIMIT_S} s, so this screen stopped `
          + 'waiting. The radio may still be busy for a moment — press the button to scan again.'), true);
        return;
      }
      setDabScanSecs(secs);
      dabScanPhase().then(setDabScanStage).catch((e) => console.warn('[server] scan phase:', e));
      // ★ Only an outcome NEWER than the one standing before this scan began — never the last scan's.
      if (before !== undefined) dabScanOutcome().then((o) => {
        if (!o || o.seq === before) return;
        end(() => (o.ok ? show(o.result) : setDabScanMsg('Scan failed: ' + o.why)));
      }).catch(() => { /* the promise and the ceiling still end it */ });
    }, 500);
    // ★ Read AFTER the ticker is running, so even this read hanging cannot take the ceiling away.
    let before: number | undefined;
    try { before = (await dabScanOutcome())?.seq ?? 0; } catch { before = undefined; }
    try {
      // ★ known=false: the settings are only on screen while the server is stopped, when there is no
      //   running engine holding a memory of heard stations — so it is always a real scan here.
      // ★★ The owner's full config, so a scan with the server stopped runs the radio as the server would.
      const j = await dabQuickScan(b.name, false, serverConfigRef.current(name.trim() || 'VibeSDR'));
      end(() => show(j));
    } catch (e: any) {
      end(() => setDabScanMsg('Scan failed: ' + (e?.message ?? String(e))));
    }
  };

  const live = useRef<any>({});
  live.current = {
    limitSoft, askFirst, idleKick, lockedCentre, zoomSpec, spectrogram, idleGrace, alwaysOn,
    dcRepair, sharedExtras, dabOwnStation,   // ★★★ b101-setup-parity
    antenna, antennaIcon, landingMsg, landingUrl, landingLbl, otherServers, rawIq, rawIqMax, rawIqLanMaxHz,
    landingDabCh, landingDabSid, landingDabSvc, radioLabel, decoderMax, rttySkimWorkers, antSwitch, antRanges, antFilters, antNames, antCover,
    landingAdsb, adsbKeep, fmDef, mapOn, mapModes, mapKeep, mapWhich, bgWhole, singleSend: singleEff || singleMode,
    bgJson, bgProblem, galleryMb, galleryPublic, gallerySaveLive, communityMap, communityOff, rspVibeAgc, nbWide,   // ★★ V12 — read here, never stale
    landingLinks, landingLinksWhere,   // ★★ V12 beta98
    pskrOn, pskrCall, pskrAntenna, wsprnetOn, wsprnetCall, dmrIdLookup, pskrStatsOn,   // ★★ V12 beta90 (+ 12-10 own totals)
    dxJson, afJson, afProblem,   // ★★ beta96
    feedsJson: feedsBlob(feeds), mapViewers, mapTimeMin,   // ★★ beta96 feed sources + the AIR & SEA map's limits
    galleryLiveViewers,   // ★★ b101 LIVE NOW's limit
    heatShed, heatShedC,   // ★★★ b101 the owner's heat rule
    rspCard, ppbText,
  };

  /* ★★★ THE CONFIG THE SERVER STARTS WITH, BUILT IN ONE PLACE (2026-09-29). Start sends it, and so does
   *  the DAB quick scan, whose private engine must run the owner's radio exactly as a server would —
   *  bias-T, ppm, AGC, gain rules (Stuart: "the full set hardware is enabled as Bias-t may be needed to
   *  power an antenna"). Read through a ref, so the Start callback's long dependency list cannot freeze
   *  a stale copy of it. */
  const serverConfig = (n: string): VibeServerConfig => ({
    name: n,
    // rate 0 = client-controlled: start at the full span and let the client
    // narrow it. Anything else both starts AND pins there.
    sampleRate: rate || 2_400_000,
    lockedRate: rate,
    // ★★ WHERE A LISTENER LANDS. 0 = say nothing and let the server keep its own default,
    //    rather than asserting a frequency the owner never chose.
    ...(landingHz > 0 ? { centerFreq: landingHz, mode: landingMode } : {}),

    pin: effectivePin,
    maxFftRate: fpsForTier(fps),
    compressAudio: compress,
    adminPassword: adminPw,
    ...(adminPwEmptyIsOwners(adminPw, adminPwCleared) ? { adminPasswordCleared: true } : {}),   // ★★★ b101
    uncompressedAudio: uncomp,
    sessionLimitMin: limitMin,
    webServer,
    advertise,
    // ★ Always. See the note where the switch used to be.
    autoRestore: true,
    advanced,
    maxUsers, allowRanges, blockRanges,
    // ★ Not gated on `advanced`: what this aerial is good for is a property of the RADIO,
    //   like the resting gain, not of sharing — see the note in VibeServerBoot.
    blockedModes, dabRateBoost,
    vfoB: vfoB ? 1 : 0,   // ★★ V12 VFO A/B — VibeServerBoot reads cfg "vfoB" (1 on, 0 off)
    // ★ Only an RTL's — sent false on any other radio, so a value saved while a dongle was plugged in cannot ride along.
    adsb256: isRtl && adsb256,
    ism256: isRtl && ism256,   // ★ V12 likewise
    // ★★★ THE DAB LANDING STATION — never sent beside a DAB block (the engine refuses it too).
    ...(dabBlockedNow(blockedModes) || live.current.landingDabCh < 0
      ? { landingDabChannel: -1, landingDabSid: 0, landingDabService: '' }
      : { landingDabChannel: live.current.landingDabCh, landingDabSid: live.current.landingDabSid,
          landingDabService: live.current.landingDabSvc }),
    // ★★ V12 — keep-running never without the landing; the engine ignores both where ADS-B cannot run.
    landingAdsb: !!live.current.landingAdsb,
    adsbKeepRunning: !!live.current.landingAdsb && live.current.bgWhole === 'adsb',   // ★ b96-bgsplit a mirror
    // ★★★ beta96 the landing map — the engine reads these off the config (vsMapFromConfigJson); the ADS-B pair above mirrors it
    landingMap: live.current.mapOn && live.current.mapModes ? live.current.mapWhich : '',
    landingModes: live.current.mapOn ? live.current.mapModes : '',
    mapKeep: !!(live.current.mapOn && live.current.mapModes && live.current.mapKeep),   // ★ b96-bgsplit a mirror
    bgMode: live.current.bgWhole ?? '',   // ★★★ b96-bgsplit the background choice — the engine reads it off the config
    singleMode: live.current.singleSend ?? '',   // ★★★ beta96 the engine reads it off the config (vsMapFromConfigJson)
    fmDefaults: live.current.fmDef,
    radioLabel: live.current.radioLabel,
    // ★★★ V12 background decoding (RadioConfig::bgDecode) and the gallery — VibeServerBoot applies them on every start.
    //     Never sent to the private DAB scan engine's profiles (privateScanConfig drops bgDecode).
    bgDecode: live.current.bgJson,
    // ★★★ V12 the idle DX scanner (RadioConfig::dxScan) — VibeServerBoot applies it; the private DAB scan engine drops it
    dxScan: live.current.dxJson,
    // ★★ V12 beta96 sharing ADS-B with flight trackers (RadioConfig::adsbFeed) — VibeServerBoot applies it; the private scan drops it
    adsbFeed: live.current.afJson,
    // ★★ V12 beta96 server-level aircraft feed sources + the standalone AIR & SEA map's limits — VibeServerBoot applies them
    aircraftFeeds: live.current.feedsJson, mapViewers: live.current.mapViewers, mapTimeMin: live.current.mapTimeMin,
    galleryLiveViewers: live.current.galleryLiveViewers,   // ★★ b101 LIVE NOW's limit (VibeServerBoot: setGalleryLiveViewers)
    heatShed: live.current.heatShed, heatShedC: live.current.heatShedC,   // ★★★ b101 the owner's heat rule (VibeServerBoot: setHeatRule)
    galleryMb: live.current.galleryMb, galleryPublic: live.current.galleryPublic, gallerySaveLive: live.current.gallerySaveLive,
    communityMap: live.current.communityMap, communityOff: live.current.communityOff,   // ★★ V12 beta94
    // ★★ V12 beta98 maps + gallery on the landing / directory — VibeServerBoot applies them (setLandingLinks)
    landingLinks: live.current.landingLinks, landingLinksWhere: live.current.landingLinksWhere,
    // ★★ V12 beta90 PSK Reporter / WSPRnet / the DMR ID lookup — VibeServerBoot applies them on every start
    pskrOn: live.current.pskrOn, pskrCall: live.current.pskrCall, pskrAntenna: live.current.pskrAntenna,
    wsprnetOn: live.current.wsprnetOn, wsprnetCall: live.current.wsprnetCall, dmrIdLookup: live.current.dmrIdLookup,
    pskrStatsOn: live.current.pskrStatsOn,   // ★★ 12-10 PSK Reporter's own 24 h totals
    // ★ Only an RSP's — 0 (automatic) on any other radio, so a choice saved while an RSP was plugged in cannot ride along.
    rspVibeAgc: radio?.driver === 'sdrplay' ? live.current.rspVibeAgc : 0,
    nbWide: live.current.nbWide,   // ★ VibeServerBoot: setNbWide(cfg "nbWide"), auto when absent
    // ★★★ The SDRplay card — only an RSP's; the defaults on any other radio, so nothing saved for an RSP rides along.
    rsp: radio?.driver === 'sdrplay' ? live.current.rspCard : RSP_DEFAULTS,
    ppb: radio?.driver === 'airspyhf' ? (parseInt(live.current.ppbText, 10) || 0) : 0,
    /* ★★★ NO LONGER A CONDITIONAL SPREAD, and that is the point rather than a tidy-up. A
     *  `...(cond ? {x} : {})` inside an object literal suppresses TypeScript's excess-property
     *  check for the WHOLE literal, so every setting here could be misspelled or unknown to
     *  VibeServerConfig and nothing would say a word — which is precisely how five settings
     *  came to be sent to a function that does not forward them. Sent plainly, the compiler
     *  checks them; the value is -1 ("decide from the measurement") where there is no control
     *  to set it, which is what absent meant anyway. */
    dabScanLabels,
    // ★ The rest of the server's settings — the phone runs the same server, one radio at a
    //   time, so everything the desktop can set is set from here.
    sessionLimitSoft: live.current.limitSoft,
    askBeforeTuning: live.current.askFirst,
    idleKickMin: live.current.idleKick,
    batteryPauseAt, batteryResumeAt: batteryPauseAt > 0 ? batteryPauseAt + 20 : 40,
    keepRadioAlive: keepAlive,
    // ★ Raw IQ out. Default OFF, like uncompressed audio. Sent as set; the SERVER refuses it
    //   on a shared dial, so the card stays visible everywhere (Stuart, 2026-09-09: "the card
    //   should be in the GUI on the app screen on the phone").
    rawIq: (advanced && maxUsers > 1 && radioUseEff !== 'locked') ? 0 : live.current.rawIq,
    // ★ One stream on a one-listener radio; the count only means something on a locked window.
    rawIqMax: radioUseEff === 'locked' ? live.current.rawIqMax : (live.current.rawIq > 0 ? 1 : 0),
    rawIqLanMaxHz: radioUseEff !== 'locked' ? live.current.rawIqLanMaxHz : 0,
    // ★ Decoders at once — the benchmark's figure unless the owner chose another; 0 = the default.
    decoderMax: live.current.decoderMax,
    rttySkimWorkers: live.current.rttySkimWorkers,   // ★ V12 0 = this device's default
    idleGraceSec: live.current.idleGrace,
    alwaysOn: live.current.alwaysOn,   // ★★★ b101 — VibeServerBoot applies it (setVibeServerAlwaysOn)
    antenna: live.current.antenna, antennaIcon: live.current.antennaIcon,
    // ★ The external antenna switch: antennaSwitch / antennaMap / antennaLocked — VibeServerBoot applies them.
    // ★★ …and on an RSP with no external switch, the card's "Switch aerial by band" + "Only I may change the aerial" —
    //    the same two keys (RadioConfig::antennaMap / antennaPortLocked → setRspAntennaMap / setAntennaLocked).
    ...(() => {
      const f = serverFields(live.current.antSwitch);
      return radio?.driver === 'sdrplay' && !f.antennaSwitch
        ? { ...f, antennaMap: live.current.rspCard.antennaMap.trim(), antennaLocked: live.current.rspCard.antennaPortLocked }
        : f;
    })(),
    antennaRanges: live.current.antRanges, antennaFilters: live.current.antFilters,
    antennaNames: live.current.antNames,   // ★ V12 — VibeServerBoot applies it (setAntennaPortNames)
    antennaPorts: live.current.antCover,   // ★★ b101 — VibeServerBoot applies it (setAntennaPorts)
    landingMessage: live.current.landingMsg, landingLinkUrl: live.current.landingUrl, landingLinkLabel: live.current.landingLbl,
    otherServers: live.current.otherServers,
    // ★★ Locked mode only. In single-user mode the centre follows the listener, which is what
    //    the phone has always done and is right for one person retuning the radio themselves.
    ...(advanced && radioUseEff === 'locked'
      ? { lockedCentre: live.current.lockedCentre, spectrogram: live.current.spectrogram }
      : {}),
    // ★ Sent in EVERY mode — see the ZOOM DETAIL card's note.
    zoomSpectrum: live.current.zoomSpec,
    // ★★★ b101-setup-parity (VibeServerBoot: setDcSpikeRepair / setSharedExtras / setDabOwnStation)
    dcRepair: live.current.dcRepair, sharedExtras: live.current.sharedExtras, dabOwnStation: live.current.dabOwnStation,
    gainLimits, gainLocks, gainSplits, gainCurves, restGain, agcLock,
    // ★ The per-band IF filter — only a dongle has the filter it sets, so nothing is sent for others.
    ifBwLimits: isRtl ? ifBwLimits : '',
    /* ★★★ THE SCREEN ALREADY SAID "PINNED — listeners cannot change it" whenever a rate was
     *   chosen, and the server only ever treated `lockedRate` as a CEILING: anything narrower
     *   was allowed. So the words on this screen have been ahead of the behaviour. rateLock
     *   makes the claim true, and it is derived rather than a second switch — the app's model
     *   is already "0 = listener's choice, anything else = pinned". */
    rateLock: rate > 0,
    trustedProxies: proxies, oneRadioPerIp,
    rtlAgc,
    tunerBwAuto,
    // ★ The front end (see the state block). Absent/0 = leave the radio alone, as on Linux.
    ...(ppm.trim() !== '' && Number.isFinite(Number(ppm)) ? { ppm: Math.round(Number(ppm)) } : {}),
    directSampling: directSampling === 'i' ? 1 : directSampling === 'q' ? 2 : 0,
    autoDirectSampling: autoDs,
    directSamplingBelowHz: (Number(autoDsMhz) || 24) * 1e6,
    // ★ Sign as the setup page stores it: an UP-converter (HF moved up to the tuner) is NEGATIVE,
    //   a down-converter (LNB, transverter block) positive — see vibe_setup_page.h's convDown.
    converterOffsetHz: (convDown ? 1 : -1) * (Number(convOffsetMhz) || 0) * 1e6,
    converterInputLoHz: (Number(convLoMhz) || 0) * 1e6,
    converterInputHiHz: (Number(convHiMhz) || 0) * 1e6,
    // ★★ The bias-T now travels with the rest (it was a separate call after start, so a restore, an
    //    attach resume and the scan engine all ran with no DC on the aerial). Radios with none send nothing.
    biasT: hasBiasT ? biasT : undefined,
    // ★★★ An Icom's five (VibeIcom.prepareStart reads them only for an Icom) — see nativeServerConfig.
    icomBaud: icomSet.icomBaud, icomCiv: icomSet.icomCiv, icomScopeSpeed: icomSet.icomScopeSpeed,
    icomTuneLock: icomSet.icomTuneLock, icomPowerOn: icomSet.icomPowerOn,
    icomAutoOff: icomSet.icomAutoOff, icomOffDelayMin: icomSet.icomOffDelayMin,
    // ★★ b104 a TEF's two (VibeTef.prepareStart reads them only for a TEF)
    tefDeemph: tefDeemph ?? undefined, tefAgc,
    // ★★ beta88: for the remote /setup page (the engine does not read them) — see VibeServerConfig.
    radioUse: radioUseEff,
    serverLocation: locMode === 'manual' && locPoint
      ? { mode: 'manual', lat: locPoint.lat, lon: locPoint.lon, label: locPoint.label ?? locCity, moving: locMoving }
      : { mode: 'off', moving: locMoving },
    publicName,
    publicOnTour,   // ★★ b101 ON TOUR
    mdnsName: mdnsName.trim(),   // ★ SC beta96 the address on this network
  });
  const serverConfigRef = useRef(serverConfig);
  serverConfigRef.current = serverConfig;

  /* ★★★ beta88: THE MIRROR, BOTH WAYS ("Remote access to server settings").
   *  → The server keeps what this screen would start with, so the /setup page always shows the phone's settings: sent
   *    a moment after the owner stops changing things (never before the settings have been read — a default must never
   *    be sent over the owner's real values).
   *  ← The page saved: the server tells us, the values go into this screen's storage, and the screen reads them again. */
  const remoteSnapshot = remoteSettingsSupported() && prefsRead
    ? JSON.stringify(nativeServerConfig(serverConfig(name.trim() || 'VibeSDR'))) : '';
  useEffect(() => {
    if (!remoteSnapshot) return;
    const t = setTimeout(() => { void putServerSettings(JSON.parse(remoteSnapshot), landingHz <= 0); }, 800);
    return () => clearTimeout(t);
  }, [remoteSnapshot, landingHz]);
  useEffect(() => onServerSettings((settings) => {
    void (async () => {
      try {
        const cur = Object.fromEntries(await AsyncStorage.multiGet([...MIRROR_STORAGE_KEYS, K.pinMode]));
        const pairs = storageFromSettings(settings, cur);
        if (pairs.length) await AsyncStorage.multiSet(pairs);
        if (pairs.some(([k]) => k === LOC_KEY || k === LOCMODE_KEY || k === LOC_MOVING_KEY)) void publishLocation();
      } catch { /* the next open reads them from the server */ }
      setPrefsTry((t) => t + 1);
    })();
  }), []);

  const start = useCallback(async () => {
    /* ★★ V12 the owner's DAB band scan holds the radio in a private engine — Start waits for it (or Cancel). */
    if (bandScanRef.current) {
      Alert.alert('A DAB scan is running', 'Wait for "Scan all DAB blocks" to finish, or cancel it, then start the server.');
      return;
    }
    /* ★★★ NEVER WRITE DEFAULTS OVER SETTINGS WE COULD NOT READ. If the load failed, every control on this
     *  screen is a default rather than the owner's choice, and this multiSet would make that permanent — which
     *  is how "it lost my preferences" becomes true instead of merely looking true. */
    if (!prefsRead && prefsLoading) {
      // ★ Still reading, not failed — the same split the banner makes. Refused all the same.
      Alert.alert('Still reading your saved settings',
        'This device\'s storage is slow to answer. Start will work as soon as your settings have loaded.');
      return;
    }
    if (!prefsRead) {
      /* ★★ ONE RULE, TWO READERS — this Alert and the banner at the top of the screen say the same
       *  thing, and only the banner was corrected. It still told a TV owner to close and reopen an
       *  app that had no close button, and it still implied the settings were in danger from the
       *  failure rather than from pressing Start. Both now point at the button that re-reads. */
      Alert.alert('Your saved settings could not be read',
        (prefsError ? prefsError + '\n\n' : '')
        + 'Everything here is a default, so starting now would overwrite what is still stored on this '
        + 'device — which is untouched. Use "Try reading them again" at the top of this screen.');
      return;
    }
    if (!(await checkBackgroundAllowed())) return;
    setError(null);
    setStarting(true);
    const n = name.trim() || 'VibeSDR';
    saveServerName(n);
    await AsyncStorage.multiSet([
      [K.proto, proto], [K.advertise, advertise ? '1' : '0'],
      [K.pinMode, pinMode], [K.pin, pin], [K.rate, String(rate)],
      [K.fps, fps], [K.compress, compress ? '1' : '0'],
      [K.webServer, webServer ? '1' : '0'],
      [K.adminPw, adminPw], [K.adminPwCleared, adminPwEmptyIsOwners(adminPw, adminPwCleared) ? '1' : ''], [K.uncomp, String(uncomp)], [K.limitMin, String(limitMin)],
      [K.advanced, advanced ? '1' : '0'], [K.maxUsers, String(maxUsers)],
      [K.landingMsg, live.current.landingMsg], [K.landingUrl, live.current.landingUrl], [K.landingLbl, live.current.landingLbl],
      [K.otherServers, live.current.otherServers],
      [K.limitSoft, live.current.limitSoft ? '1' : '0'], [K.askFirst, live.current.askFirst ? '1' : '0'], [K.idleKick, String(live.current.idleKick)], [K.batteryPauseAt, String(batteryPauseAt)],
      [K.keepAlive, keepAlive ? '1' : '0'],
      [K.rawIq, String(live.current.rawIq)], [K.rawIqMax, String(live.current.rawIqMax)], [K.rawIqLanMaxHz, String(live.current.rawIqLanMaxHz)],
      [K.decoderMax, String(live.current.decoderMax)], [K.rttySkimWorkers, String(live.current.rttySkimWorkers)],
      [K.lockedCentre, String(live.current.lockedCentre)],
      [K.zoomSpectrum, live.current.zoomSpec ? '1' : '0'], [K.spectrogram, live.current.spectrogram ? '1' : '0'],
      [K.dcRepair, live.current.dcRepair ? '1' : '0'], [K.sharedExtras, live.current.sharedExtras ? '1' : '0'], [K.dabOwnStation, String(live.current.dabOwnStation)],
      [K.idleGrace, String(live.current.idleGrace)], [K.alwaysOn, live.current.alwaysOn ? '1' : '0'], [K.antenna, live.current.antenna], [K.antennaIcon, live.current.antennaIcon], [K.antSwitch, JSON.stringify(live.current.antSwitch)], [K.antRanges, live.current.antRanges], [K.antFilters, live.current.antFilters],
      [K.antNames, live.current.antNames], [K.antCover, live.current.antCover],
      [K.allowRanges, allowRanges], [K.blockRanges, blockRanges],
      [K.blockedModes, blockedModes], [K.dabRateBoost, dabRateBoost ? '1' : '0'], [K.vfoB, vfoB ? '1' : '0'],
      [K.adsb256, adsb256 ? '1' : '0'], [K.ism256, ism256 ? '1' : '0'],
      [K.gainLimits, gainLimits], [K.gainLocks, gainLocks], [K.gainSplits, gainSplits],
      [K.gainCurves, gainCurves], [K.ifBwLimits, ifBwLimits],
      [K.restGain, String(restGain)],
      [K.rtlAgc, rtlAgc ? '1' : '0'],
      [K.tunerBwAuto, tunerBwAuto ? '1' : '0'],
      [K.ppm, ppm], [K.directSampling, directSampling], [K.autoDs, autoDs ? '1' : '0'], [K.autoDsMhz, autoDsMhz],
      [K.convOffsetMhz, convOffsetMhz], [K.convLoMhz, convLoMhz], [K.convHiMhz, convHiMhz], [K.convDown, convDown ? '1' : '0'],
      [K.agcLock, agcLock ? '1' : '0'], [K.proxies, proxies],
      [K.oneRadioPerIp, oneRadioPerIp ? '1' : '0'],
      [K.landingDabCh, String(live.current.landingDabCh)], [K.landingDabSid, String(live.current.landingDabSid)],
      [K.landingDabSvc, live.current.landingDabSvc], [K.radioLabel, live.current.radioLabel],
      [K.landingAdsb, live.current.landingAdsb ? '1' : '0'], [K.adsbKeep, live.current.adsbKeep ? '1' : '0'],
      [K.landingMap, live.current.mapOn ? live.current.mapWhich : ''], [K.landingModes, live.current.mapOn ? live.current.mapModes : ''],
      [K.mapKeep, live.current.mapKeep ? '1' : '0'], [K.bgMode, live.current.bgWhole ?? ''],
      [K.bgDecode, live.current.bgJson], [K.dxScan, live.current.dxJson], [K.adsbFeed, live.current.afJson], [K.aircraftFeeds, live.current.feedsJson],
      [K.mapViewers, String(live.current.mapViewers)], [K.mapTimeMin, String(live.current.mapTimeMin)], [K.galleryLiveViewers, String(live.current.galleryLiveViewers)],
      [K.heatShed, live.current.heatShed ? '1' : '0'], [K.heatShedC, String(live.current.heatShedC)], [K.galleryMb, String(live.current.galleryMb)],
      [K.galleryPublic, live.current.galleryPublic ? '1' : '0'], [K.gallerySaveLive, live.current.gallerySaveLive ? '1' : '0'],
      [K.communityMap, live.current.communityMap ? '1' : '0'], [K.communityOff, live.current.communityOff],
      [K.landingLinks, live.current.landingLinks], [K.landingLinksWhere, live.current.landingLinksWhere],   // ★★ V12 beta98
      [K.pskrOn, live.current.pskrOn ? '1' : '0'], [K.pskrCall, live.current.pskrCall], [K.pskrAntenna, live.current.pskrAntenna],
      [K.wsprnetOn, live.current.wsprnetOn ? '1' : '0'], [K.wsprnetCall, live.current.wsprnetCall], [K.dmrIdLookup, live.current.dmrIdLookup ? '1' : '0'],
      [K.pskrStatsOn, live.current.pskrStatsOn ? '1' : '0'],   // ★★ 12-10
      [K.rspVibeAgc, String(live.current.rspVibeAgc)], [K.nbWide, String(live.current.nbWide)],
      [K.rsp, JSON.stringify(live.current.rspCard)], [K.ppb, live.current.ppbText],
    ]);
    if (Platform.OS === 'android' && Platform.Version >= 33) {
      try { await PermissionsAndroid.request(PermissionsAndroid.PERMISSIONS.POST_NOTIFICATIONS); } catch {}
    }

    // Resolve the location BEFORE starting, so the very first client to connect
    // already sees it. A typed city is geocoded once, here — never per client.
    if (locMode === 'manual') {
      const city = locCity.trim();
      const known = await getManualServerLocation();
      if (city && known?.label !== city) {
        const geo = await resolveLocation(city);
        if (!geo) {
          setStarting(false);
          setError(`Couldn't find "${city}". Check the spelling, or enter a Maidenhead locator (e.g. IO92nh) — that needs no internet.`);
          return;
        }
        await setManualServerLocation(geo);
        setLocPoint(geo);
      }
    }
    await setServerLocationMode(locMode);

    /* ★★ V12 BACKGROUND PROFILES THE ENGINE WOULD REFUSE ARE REFUSED HERE TOO — the Setup page will not save them, and a
     *  server started with them would quietly run none (the engine keeps its old settings and logs why). Its own words. */
    if (live.current.afProblem) {   // ★★ beta96 the Setup page refuses the same entry at its save
      setStarting(false);
      setError('Share ADS-B with flight trackers — ' + live.current.afProblem + '.');
      return;
    }
    if (live.current.bgProblem) {
      setStarting(false);
      setError('Background Decoding — ' + live.current.bgProblem
        + ' Change the profile under WHEN NOBODY IS LISTENING, or switch Background Decoding off.');
      return;
    }

    try {
      const info = await startVibeServer(serverConfigRef.current(n));
      setRunning(info);
      runningRef.current = true;
      setStarting(false);
      // ★ An Icom Android would not name before the owner allowed it is named now — the screen and the directory
      //   say "Icom IC-7300" rather than "Icom radio?". Cheap: USB descriptors only, nothing is opened.
      void getConnectedRadio().then(setRadio);
      // ★★★ BIAS-T THE MOMENT THE RADIO IS UP — now carried IN the config (serverConfig) and applied by
      //     VibeServerBoot once the radio is open, on every start path, not only this one.
      // ★★ beta88: on Android the SERVER registers itself (VibeServerOps.advertise, in its own process), so the listing
      //    outlives this screen — and a second registration here would only rename one of them "(2)".
      if (advertise && Platform.OS !== 'android') advertiseServer(n, info.port, 'vibeserver', effectivePin !== '');
    } catch (e: any) {
      setStarting(false);
      void getConnectedRadio().then(setRadio);   // ★ e.g. "that USB serial device is not an Icom" — say what IS there
      setError(e?.message ?? ('Could not start VibeServer. Is a supported radio plugged in via USB OTG? ' + SERVABLE_RADIOS));
    }
  // ★★★ EVERY PIECE OF STATE THIS READS MUST BE LISTED. adminPw, uncomp and limitMin were
  // missing, so `start` was frozen with their INITIAL values — '' and 0 — and no amount of
  // typing changed what it sent. The server dutifully applied an empty password and no limit,
  // and reported exactly that.
  // ★★ IT ALSO ATE THE SETTINGS. This callback persists what it is about to send, so every
  // Start wrote the STALE '' over the real password in storage — which is why the field came
  // back BLANK next time and made it look like a save bug. One stale closure, two symptoms,
  // and an evening of looking at the server for a fault that was three lines above it
  // (Stuart, 2026-07-27).
  // ★★ prefsRead/prefsLoading/prefsError were MISSING (2026-09-30): start() is the one reader that must
  //    see the read land, and a load whose values all equalled the defaults changed no other dependency,
  //    so start kept refusing on the initial `false` it was created with.
  }, [prefsRead, prefsLoading, prefsError,
      name, proto, advertise, pinMode, pin, rate, fps, compress, effectivePin,
      webServer, locMode, locCity, checkBackgroundAllowed,
      adminPw, adminPwCleared, uncomp, limitMin, advanced, maxUsers, allowRanges, blockRanges,
      blockedModes, dabRateBoost, vfoB, adsb256, ism256, dabScanLabels, isLite,
      gainLimits, gainLocks, gainSplits, gainCurves, ifBwLimits, isRtl, restGain, agcLock, proxies, rtlAgc, tunerBwAuto,
      oneRadioPerIp, ppm, directSampling, autoDs, autoDsMhz, convOffsetMhz, convLoMhz, convHiMhz, convDown,
      keepAlive]);

  const stopAndBack = useCallback(() => {
    stopAdvertiseRtlTcp();
    stopVibeServer();
    runningRef.current = false;
    navigation.goBack();
  }, [navigation]);

  /* ★★ STOPPING THE SERVER IS NOT ONE INTENTION — hence two exits, not one.
   *
   *  There was only "stop & back to servers", and it is the WRONG one for the commonest reason to
   *  stop: you want to change a setting and start again. That was reachable only by stopping,
   *  landing on the picker, re-entering Server mode and scrolling the whole settings page back
   *  down to Start — exactly the walk it took to restart this phone after a test.
   *  ★ Named for where they LAND, not for what they stop: the stop is the same in both and the
   *    destination is the entire difference.
   */
  const stopAndSetup = useCallback(() => {
    stopAdvertiseRtlTcp();
    stopVibeServer();
    runningRef.current = false;
    // ★ Stay on this screen: `running` is what chooses the status view over the config form, so
    //   clearing it drops straight back into the settings with everything as it was.
    setRunning(null);
  }, []);

  /* ★★★ THE ONE EXIT THAT LEAVES THE RECEIVER ON.
   *
   *  Discovered by accident on the Xcover (2026-09-03): serving and listening on one phone is
   *  already within budget. Measured — serving alone 82% of 800% available, serving AND listening
   *  to itself 277%, iqDrops 0 throughout, on a mid-range Android 11 handset. Stuart: "running a
   *  server and listening to it on the same phone is childs play."
   *
   *  ★ Not the default: stopping stays the ordinary way out for a phone that is warm or on
   *    battery. This one says what it does before the press, because it is the only exit here
   *    that does not free the dongle.
   */
  const keepServingAndBrowse = useCallback(() => {
    keepServingRef.current = true;
    navigation.navigate('InstancePicker', { noAutoConnect: true } as never);
  }, [navigation]);

  const toggleCompress = useCallback((on: boolean) => {
    setCompress(on);
    if (runningRef.current) setVibeServerCompressAudio(on);   // live toggle
  }, []);

  const regenPin = useCallback(() => {
    const p = randomPin(Date.now());
    setPin(p);
    AsyncStorage.setItem(K.pin, p);   // persist immediately so it survives re-open
  }, []);

  /* ★★★ SC beta96 — the top START runs the bottom START's checks (one closure, so they cannot drift); the device-only
   *  admin password / PIN change (no old password: the device is the proof) and RESET ALL SETTINGS sit at the bottom. */
  const pressStart = () => {
    if (protoEff !== 'vibeserver') { navigation.replace('RtlTcpServer', { name: name.trim() || 'VibeSDR RTL-SDR', advertise }); return; }
    /* ★★★ beta96 (Stuart 11-26) START WITH A SETTING MISSING: refused with one line naming it; that tab is selected, its
     *  section opened and marked red with "!" and the reason (and any other blocker red too). Never shown while browsing. */
    const ref = startRefusal(startBlocks);
    if (ref) {
      const keys = ref.all.map((b) => b.key);
      setSecTried((t) => triedAfterStart(t, keys));
      setSecMemo((m) => reopenFor(m, keys));
      setFullTab(ref.first.group);
      setStartRefused(ref.line);
      setError(ref.line);
      return;
    }
    setStartRefused('');
    if (!starting) void start();
  };
  const scInk = { text: C.text, textDim: C.textDim, key: C.key, keyAct: C.keyAct, border: C.border, borderBright: C.borderBright,
                  placeholder: C.placeholder, bad: C.danger, ok: C.ok, fontFamily: F };
  const scDeviceCreds = (
    <DeviceCredentials ink={scInk} hasPassword={!needsAdminPw}
      onSavePassword={async (pw) => { setAdminPw(pw); await saveAdminPasswordOnDevice(pw); }}
      onSavePin={async (p) => { setPinMode(p ? 'custom' : 'off'); if (p) setPin(p); await savePinOnDevice(p); }} />
  );
  const scReset = (
    <DeviceReset ink={scInk} hasPassword={!needsAdminPw} danger={C.danger}
      onDone={() => { runningRef.current = false; setRunning(null); navigation.replace('ServerChoice', {}); }} />
  );
  /** Running view (not sectioned): both at the bottom. Setup view: the password / PIN in its section, RESET last. */
  const scCredentials = (<>{scDeviceCreds}{scReset}</>);

  if (Platform.OS !== 'android' || !vibeServerSupported) {
    return (
      <SafeAreaView style={[styles.root, { backgroundColor: C.bg }]}>
        <ScrollView contentContainerStyle={{ padding: 18 }}>
          <Text style={[styles.h1, { color: C.text, fontFamily: F }]}>Server mode</Text>
          <Text style={[styles.sub, { color: C.textDim, fontFamily: F }]}>
            Sharing a local USB dongle isn&rsquo;t available on this device.
          </Text>
          <TouchableOpacity style={[styles.stopBtn, { borderColor: C.border }]} onPress={() => navigation.goBack()}>
            <Text style={{ color: C.key, fontFamily: F, fontSize: 16 }}>‹ Back</Text>
          </TouchableOpacity>
        </ScrollView>
      </SafeAreaView>
    );
  }

  // ── Running view (live telemetry) ─────────────────────────────────────────
  if (running) {
    const spec = status?.specBytesPerSec ?? 0;
    const aud = status?.audioBytesPerSec ?? 0;
    const client = status?.client;
    const listeners = status?.listeners ?? 0;
    const maxUsers = status?.maxUsers ?? 1;
    return (
      <SafeAreaView style={[styles.root, { backgroundColor: C.bg }]}>
        <ScrollView contentContainerStyle={{ padding: 18, paddingBottom: 40 }}>
          {/* ★ SC beta96 STOP first, and how to change settings from another device */}
          <ServerTopBar C={C} F={F} running={running} mdnsHost={mdnsHost} starting={false} onStart={() => {}}
            onStop={stopAndSetup} hasAdminPassword={!needsAdminPw} remoteOn={remoteAccess} />
          <Text style={[styles.h1, { color: C.text, fontFamily: F }]}>VibeServer</Text>
          <Text style={[styles.sub, { color: C.textDim, fontFamily: F }]}>
            {isIcom
              ? `Serving this device's ${icomRadioNow?.model ? 'Icom ' + icomRadioNow.model : radio?.model || 'Icom'} \u2014 receive only.`
              : isTef ? 'Serving this device\u2019s TEF6686 receiver \u2014 its own audio and RDS, one dial.'
              : `Serving this device's ${radio?.model ?? 'SDR'} with server-side DSP.`} Leaving this screen
            stops the server and frees the {isAudio ? 'radio' : 'dongle'} — except with "Return to browse", which leaves it
            running so you can listen to it yourself over loopback.
          </Text>

          <View style={[styles.card, { borderColor: C.borderBright }]}>
            {/* BOTH WAYS IN. The IP is the one that always works; the NAME is the one a
                human can actually retype, and it survives the router handing this phone a
                different address tomorrow — which the IP does not. Showing only the IP
                hid the better of the two. */}
            <Row C={C} F={F} k="ADDRESS" v={`${running.ip}:${running.port}`} vc={C.text} />
            {!!mdnsHost && (
              <Row C={C} F={F} k="NAME" v={`${mdnsHost}.local:${running.port}`} vc={C.text} />
            )}
            <Row C={C} F={F} k="ACCESS" v={effectivePin ? `PIN ${effectivePin}` : 'Open (no PIN)'} vc={effectivePin ? C.ok : C.warn} />
            {/* ★★ A RADIO THAT NEEDS A HAND ON THE CABLE (2026-10-05) — a wedged Airspy HF+ that no fresh
                USB handle will open. The engine's own sentence; shown only while it is true. Its own
                wrapping line rather than a Row: a Row's value is one line, and this is a sentence. */}
            {!!status?.radioProblem && (
              <Text style={[styles.value, { ...meaningText(C.m, C.bad), fontFamily: F, marginTop: 8 }]}>
                {status.radioProblem}
              </Text>
            )}
          {/* ─── ADVERTISE ON VIBESDR.NET ──────────────────────────────────────────────────
              ★★★ TWO FIELDS AND NOTHING ELSE (Stuart, 2026-08-22): a public name, and the switch.
                  Everything else the directory needs — the locator, the place, the radios — the
                  server already holds, so asking again would be asking twice.
              ★★ VibeServer only: RTL-TCP has no landing page, no PIN and no session limits, so it
                 has nothing to put in front of the public. */}
            {publicSupported && protoEff === 'vibeserver' && runningSimple ? (
            <View style={[styles.card, { borderColor: C.border, marginTop: 14 }]} testID="full-simple-listing">
              <Text style={[styles.section, { color: C.section, fontFamily: F, marginTop: 0 }]}>{SIMPLE_LIST_HEAD}</Text>
              <Text style={[styles.value, { color: C.textMuted, fontFamily: F, marginTop: 6 }]}>{SIMPLE_LIST_TEXT}</Text>
              {/* ★★ b101 stops the Simple server and leaves the owner here, on Full's settings, to press Start */}
              <ServerKey title={SIMPLE_TO_FULL_KEY} color={C.text} dim={C.textMuted} border={C.border} fontFamily={F}
                testID="full-switch-full" sub="Stops the Simple server; set VibeServer Full up below and press Start."
                onPress={() => { void setChoice('full'); setRunningSimple(false); stopAndSetup(); }} />
            </View>
            ) : publicSupported && protoEff === 'vibeserver' ? (
            <View style={[styles.card, { borderColor: C.border, marginTop: 14 }]}>
              <Text style={[styles.section, { color: C.section, fontFamily: F, marginTop: 0 }]}>
                ADVERTISE ON VIBESDR.NET
              </Text>
              <TextInput value={publicName} onChangeText={setPublicName}
                editable={!publicOn}
                placeholder={name || 'My VibeServer'} placeholderTextColor={C.placeholder}
                style={[styles.input, { color: C.text, borderColor: C.border, fontFamily: F }]} />
              {/* ★★★ A SHARE THAT ENDS. "Hans is lending me his laptop for two hours" and a club
                  server up for the week of a contest are one idea: an offer with a deadline, which
                  expires on its own so nobody has to remember to take it down (Stuart, 2026-08-22).
                  ★★ Permanent stays the default — an exception should have to be chosen — and the
                     controls lock once listed, because changing the offer under people who are
                     already relying on it is a different act from making one. */}
              <View style={[styles.rowBetween, { marginTop: 12 }]}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                  Temporary — ends by itself
                </Text>
                <Switch value={publicTemp} disabled={publicBusy} onValueChange={(v) => { tempTouchedAt.current = Date.now(); setPublicTemp(v); }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              {publicTemp && publicUntil > 0 ? (
                <Text style={[styles.value, { color: C.textMuted, fontFamily: F, marginTop: 6 }]}>
                  {`Ends ${new Date(publicUntil * 1000).toLocaleString([], { weekday: 'short', hour: '2-digit', minute: '2-digit' })} \u2014 switch off to keep it listed`}
                </Text>
              ) : null}
              {publicTemp ? (
                <View style={{ flexDirection: 'row', gap: 8, marginTop: 8, alignItems: 'center' }}>
                  <TextInput value={publicForN} onChangeText={setPublicForN}
                    editable={!publicBusy} keyboardType="number-pad"
                    placeholder="1" placeholderTextColor={C.placeholder}
                    style={[styles.input, { flex: 1, color: C.text, borderColor: C.border, fontFamily: F }]} />
                  {/* ★ Pills, not a native picker: five choices, and a picker would be the only one
                      of its kind on this screen. */}
                  <View style={{ flex: 3, flexDirection: 'row', flexWrap: 'wrap', gap: 6 }}>
                    {(['minutes', 'hours', 'days', 'weeks', 'months'] as const).map((u) => (
                      <Pill key={u} C={C} F={F} active={publicForU === u} label={u}
                        onPress={() => { if (!publicBusy) setPublicForU(u); }} />
                    ))}
                  </View>
                </View>
              ) : null}
              <View style={[styles.rowBetween, { marginTop: 12 }]}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                  {publicBusy ? 'Working\u2026' : 'List this server publicly'}
                </Text>
                <Switch value={publicOn} disabled={publicBusy || !running.port}
                  onValueChange={async (v) => {
                    const Local = (NativeModules as any).VibeLocalSDR;
                    setPublicBusy(true); setPublicErr('');
                    try {
                      if (v) {
                        const nm = (publicName || name || '').trim();
                        // ★★ An unnamed server must not be listed: the directory would have to fall
                        //    back to "vibeserver", and every unnamed server would collide on it.
                        if (nm.length < 2) {
                          setPublicErr('Give this server a public name first.');
                          setPublicBusy(false); return;
                        }
                        // ★★★ ASK FOR THE RESOLVED LOCATION, NEVER THE RAW BOX. This read locCity,
                        //     which is EMPTY on the device path (there is no locator box at all in
                        //     that mode) and holds a TOWN on the manual one — so listing was refused
                        //     with "a valid Maidenhead locator is required" by a server that knew
                        //     exactly where it was. getResolvedServerLocation() is the same
                        //     resolution publishLocation() has always done: device fix or city,
                        //     coarsened, then latLonToGrid(). ★ And it is why a CITY works — it
                        //     becomes coordinates here, so the directory never geocodes anything.
                        const where = await getResolvedServerLocation();
                        if (!where?.grid) {
                          // ★ Opted out of publishing a location, or no fix yet. Say which thing to
                          //   go and do — a bare refusal here would be a puzzle.
                          setPublicErr('Set this receiver\u2019s location first (Where this receiver is, above) \u2014 the directory places servers on a map.');
                          setPublicBusy(false); return;
                        }
                        // ★★★ THE REAL PORT, AND ONLY WHILE THE SERVER IS UP. This passed 0, so
                        //     cloudflared was told to reach http://127.0.0.1:0 — the tunnel came up
                        //     perfectly, the listing appeared on the map, and every visitor got a
                        //     502 from a receiver that was never on the other end (2026-08-22).
                        //  ★★ A tunnel to a stopped server can ONLY 502, so the switch requires a
                        //     running one rather than publishing a dead address.
                        if (!running.port) {
                          setPublicErr('Start the server first — the listing points at a receiver that has to be running.');
                          setPublicBusy(false); return;
                        }
                        // ★★ WHAT THE LISTING ACTUALLY SAYS ABOUT THIS RECEIVER. The antenna and the
                        //    tuning range are the two things a listener judges a server on before
                        //    clicking, and both are already configured here — the directory should
                        //    not be the one place they are missing. The machine it runs on is added
                        //    natively, where Build.MODEL and the SoC live.
                        // ★★ b101 ON TOUR first, so the very first register carries it
                        try { await Local?.tunnelSetTour?.(tourHome, publicOnTour); } catch { /* an older native side */ }
                        const st = await Local?.tunnelStart?.(nm, where.grid, running.port, '',
                                                            radioLabel.trim() || radio?.model || '', radio?.driver || '',
                                                            (antenna || '').trim(),
                                                            // ★★★ THE BANDS IN WORDS, FROM THE
                                                            //   SERVER'S OWN PLAN. allowRanges is
                                                            //   the owner's shorthand — "fm" — and
                                                            //   publishing that made the directory
                                                            //   read "fm" where the receiver's own
                                                            //   landing page says "FM broadcast"
                                                            //   (Stuart, 2026-08-22). `bands` comes
                                                            //   from vibe_bands.h via getBands, so
                                                            //   this is the SAME vocabulary, not a
                                                            //   second copy that can drift.
                                                            // ★ An id with no match is passed
                                                            //   through: an owner's arbitrary range
                                                            //   is real and unnameable, and its
                                                            //   figures beat a vague label.
                                                            (allowRanges || '').split(',')
                                                              .map((t) => t.trim()).filter(Boolean)
                                                              .map((t) => bands.find((b) => b.id === t)?.label || t)
                                                              .join(', '),
                                                            // ★ 'locked' = each listener gets their
                                                            //   own VFO in a fixed window; anything
                                                            //   else with room for several is ONE
                                                            //   shared dial.
                                                            radioUseEff === 'locked',
                                                            // ★★★ HOW LONG THE SHARE IS OFFERED
                                                            //   FOR, in seconds — 0 = permanent.
                                                            //   Converted here where the words
                                                            //   are, so the wire carries one
                                                            //   number and no vocabulary to keep
                                                            //   in step at both ends.
                                                            publicTemp ? shareSeconds() : 0);
                        const j = st ? JSON.parse(st) : {};
                        setPublicOn(!!j.address); setPublicAddr(j.address || ''); setPublicErr(j.error || '');
                      } else {
                        const st = await Local?.tunnelStop?.('');
                        const j = st ? JSON.parse(st) : {};
                        setPublicOn(false); setPublicAddr(''); setPublicErr(j.error || '');
                      }
                    } catch (e: any) {
                      setPublicOn(false);
                      setPublicErr(String(e?.message || e));
                    } finally { setPublicBusy(false); }
                  }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              {publicOn && publicAddr ? (
                <Text style={[styles.hint, { color: C.good, fontFamily: F, marginTop: 8 }]}>
                  Anyone can listen at {publicAddr} — share that address, it stays the same.
                </Text>
              ) : (
                /* ★★ HOW LISTENERS REACH IT, SAID THE SAME WAY AS THE SETUP PAGE (2026-11-12). The phone has one way:
                      Automatic. The setup page's other two (own address, own domain with HTTPS) and its "also give it a
                      vibesdr.net address" switch are not drawn here — this server only ever registers a tunnel
                      (VibeTunnel.kt), so they would be controls that do nothing (AGENTS.md). Said in one line instead. */
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                  Publishes this receiver on vibesdr.net so anyone can find it and listen. Listeners reach it
                  automatically through a free Cloudflare tunnel, at name.vibeserver.vibesdr.net with HTTPS. There's
                  nothing to set up, it works on mobile data, and your home address is never published. Using your own
                  address or domain needs VibeServer on a computer or a Pi.
                </Text>
              )}
              {publicErr ? (
                <Text style={[styles.hint, { ...meaningText(C.m, C.badPublish), fontFamily: F, marginTop: 8 }]}>
                  {publicErr}
                </Text>
              ) : null}
            </View>
          ) : null}

            {/* ★★ SAY HOW MANY, not just yes/no — a shared receiver has a number, and this row is
                   the host's whole view of who is on. `listeners` and `client` come from the same
                   count in the shim (specListenerCount), so they cannot disagree with the admin
                   page the way the old spectrum-socket test did. */}
            <Row C={C} F={F} k="STATUS"
              v={client
                   ? (listeners > 1
                        ? `${listeners} listening${maxUsers > 1 ? ` of ${maxUsers}` : ''}`
                        : (status?.clientAddr ? `Connected: ${status.clientAddr}` : 'Client connected'))
                   : 'Waiting for a client…'}
              vc={client ? C.ok : C.textMuted} />
            <Row C={C} F={F} k="WATERFALL" v={`${fmtRate(spec)}`} vc={client ? C.text : C.textMuted} />
            <Row C={C} F={F} k="AUDIO" v={`${fmtRate(aud)}${status?.compressed ? '' : ' (raw)'}`} vc={client ? C.text : C.textMuted} />
            {/* The client drives the capture rate (and the frame rate) live. Showing
                them here is how the HOST sees the server answering the client —
                otherwise a remote change is invisible from this end. */}
            {/* ★ An Icom has no sample rate — its waterfall is the radio's scope (see the ICOM card below). */}
            {!isAudio && <Row C={C} F={F} k="SAMPLE RATE"
              v={status?.sampleRate ? `${(status.sampleRate / 1e6).toFixed(3).replace(/0+$/, '').replace(/\.$/, '')} MS/s` : '—'}
              vc={client ? C.text : C.textMuted} />}
            <Row C={C} F={F} k="FRAME RATE"
              v={status?.fftRate ? `${Math.round(status.fftRate)} fps` : '—'}
              vc={client ? C.text : C.textMuted} />
            {/* CPU — a phone serving on a shelf for hours invites "what is this costing me",
                and the honest answer beats guessing from how warm it feels. Percent of ONE
                core, so it stays comparable with the DSP benchmark figures; the core count is
                shown alongside so 120% reads as "1.2 of 8" rather than as an error. */}
            <Row C={C} F={F} k="CPU"
              v={status?.cpu ? `${status.cpu.toFixed(0)}% of 1 core${status?.cores ? ` (of ${status.cores})` : ''}` : '—'}
              vc={client ? C.text : C.textMuted} />
          </View>

          {/* ★★★ AN ICOM WHILE SERVING — the facts the engine found (model, CI-V, baud, the transmit-safety check
              with each menu path) and the one thing only the owner can fix from here: the radio's audio. Android
              counts the radio's USB audio as a microphone, so a refusal is offered again here (icomAskForAudio
              repeats the explained ask; it does nothing unless an Icom is being served). */}
          {isIcom && (
            <View style={[styles.card, { borderColor: C.border, marginTop: 10, gap: 0 }]}>
              <Text style={[styles.section, { color: C.section, fontFamily: F, marginTop: 0 }]}>ICOM — RECEIVE ONLY</Text>
              {icomRadioNow
                ? <IcomFacts icom={icomRadioNow} styles={icomStyles} audio={false} portNote={false} />
                : <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                    {'Its details appear once VibeServer has reached the radio.'}
                  </Text>}
              <Text style={icomStyles.fieldLbl}>The radio&rsquo;s audio</Text>
              {icomFacts?.audioRunning ? (
                <Text style={[styles.hint, { color: C.text, fontFamily: F }]}>
                  {`Recording ${icomFacts.audioDevice || 'the radio\u2019s USB audio'} \u2014 listeners hear the radio.`}
                </Text>
              ) : (icomFacts?.audioProblem || icomRadioNow?.audioProblem) ? (
                <Text style={[styles.hint, { ...meaningText(C.m, C.badSoft), fontFamily: F }]}>
                  {capFirst(icomFacts?.audioProblem || icomRadioNow?.audioProblem || '')}
                </Text>
              ) : (
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>Not started yet.</Text>
              )}
              {icomMicMissing && icomFacts?.audioSupported !== false && (
                <TouchableOpacity onPress={() => icomAskForAudio()}
                  style={[styles.regen, { borderColor: C.keyBorderAct, marginLeft: 0, marginTop: 10, alignSelf: 'flex-start' }]}>
                  <Text style={{ color: C.keyAct, fontFamily: F, fontSize: 13 }}>ALLOW THE RADIO&rsquo;S AUDIO</Text>
                </TouchableOpacity>
              )}
            </View>
          )}
          {/* ★★ b104 A TEF WHILE SERVING: is the receiver answering (XDR), and is its line-in being recorded? */}
          {isTef && (
            <View style={[styles.card, { borderColor: C.border, marginTop: 10, gap: 0 }]}>
              <Text style={[styles.section, { color: C.section, fontFamily: F, marginTop: 0 }]}>TEF6686 RECEIVER</Text>
              {(() => {
                const r = (tefFacts?.radio || {}) as { linkUp?: boolean; linkWhy?: string; audioProblem?: string };
                return r.linkUp
                  ? <Text style={[styles.hint, { color: C.text, fontFamily: F }]}>The receiver is answering.</Text>
                  : <Text style={[styles.hint, { ...meaningText(C.m, C.warn), fontFamily: F }]}>
                      {capFirst(r.linkWhy || 'Waiting for the receiver to answer.')}
                    </Text>;
              })()}
              <Text style={icomStyles.fieldLbl}>The receiver&rsquo;s audio</Text>
              {tefFacts?.audioRunning ? (
                <Text style={[styles.hint, { color: C.text, fontFamily: F }]}>
                  {`Recording ${tefFacts.audioDevice || 'the USB sound card'} in stereo \u2014 listeners hear the receiver.`}
                </Text>
              ) : tefFacts?.audioProblem ? (
                <Text style={[styles.hint, { ...meaningText(C.m, C.badSoft), fontFamily: F }]}>{capFirst(tefFacts.audioProblem)}</Text>
              ) : (
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>Not started yet.</Text>
              )}
              {tefMicMissing && tefFacts?.audioSupported !== false && (
                <TouchableOpacity onPress={() => icomAskForAudio()}
                  style={[styles.regen, { borderColor: C.keyBorderAct, marginLeft: 0, marginTop: 10, alignSelf: 'flex-start' }]}>
                  <Text style={{ color: C.keyAct, fontFamily: F, fontSize: 13 }}>ALLOW THE RECEIVER&rsquo;S AUDIO</Text>
                </TouchableOpacity>
              )}
            </View>
          )}

          <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
            The PIN protects tuning control — it is not audio encryption. Use a VPN
            for privacy on untrusted networks.
          </Text>

          {/* ★ The live compressed-audio toggle went with the one in the settings form — see the
              note there. Uncompressed audio is the setting that decides this now. */}

          {/* ★★ TWO WAYS OUT, NOT THREE. The stop is identical in both; the DESTINATION is the
              whole difference, so each is named for where it lands.
              ★ There were briefly three: "back to servers" and "browse the directory" both went
                to the picker — the second merely opened a sheet on arrival — so the screen offered
                the same exit twice under two names. Stuart spotted the duplicate on the device.
              ★ Setup is first because it is the one you want mid-session (change a setting, start
                again); the red one is "I have finished serving, take me back to listening". */}
          {/* ★★★ THREE EXITS, and the THIRD is the whole of serve-and-listen. Wording and order
              are Stuart's (2026-09-03). The first two stop the server and differ only in where
              they land; the third leaves the receiver ON, so it is green and its label does not
              begin with "Stop" — it must not read as a third variety of stopping. */}
          <TouchableOpacity style={[styles.stopBtn, { borderColor: C.keyBorderAct }]} onPress={stopAndSetup}>
            <Text style={{ color: C.keyAct, fontFamily: F, fontSize: 16 }}>■ Stop server & return to config</Text>
          </TouchableOpacity>

          {/* ★★ LITE IS A SERVER AND NOTHING ELSE — there is no browser to return to, so its exits are the
              server's own (Stuart, 2026-09-19): stop and close, or leave it running and get out of the way. */}
          {isLite ? (<>
            <TouchableOpacity style={[styles.stopBtn, { borderColor: C.danger, marginTop: 10 }]}
                              onPress={() => { stopAdvertiseRtlTcp(); stopVibeServer(); runningRef.current = false; BackHandler.exitApp(); }}>
              <Text style={{ color: C.danger, fontFamily: F, fontSize: 16 }}>■ Stop server & close app</Text>
            </TouchableOpacity>
            <TouchableOpacity style={[styles.stopBtn, { borderColor: C.ok, marginTop: 10 }]}
                              onPress={() => { (NativeModules as any).VibeLocalSDR?.minimise?.(); }}>
              <Text style={{ color: C.ok, fontFamily: F, fontSize: 16 }}>▶ Run server in the background — minimise app</Text>
            </TouchableOpacity>
          </>) : (<>
          <TouchableOpacity style={[styles.stopBtn, { borderColor: C.danger, marginTop: 10 }]}
                            onPress={stopAndBack}>
            <Text style={{ color: C.danger, fontFamily: F, fontSize: 16 }}>■ Stop server & return to browse</Text>
          </TouchableOpacity>

          <TouchableOpacity style={[styles.stopBtn, { borderColor: C.ok, marginTop: 10 }]}
                            onPress={keepServingAndBrowse}>
            <Text style={{ color: C.ok, fontFamily: F, fontSize: 16 }}>▶ Return to browse — server remains active</Text>
          </TouchableOpacity>
          </>)}
          {/* ★★ EXPORT LOGS ON THE SERVER SCREEN (2026-10-07) — here and on the setup view below, in the main
              app AND Lite (which renders this screen). The phone that crashed is the one that HOSTS the
              server; NickB's report came from his listener phone because About was the only door.
              `server` adds the server section (version, radio, uptime) even when it is stopped. */}
          <ExportLogsLink color={C.keyQuiet} fontFamily={F} style={{ marginTop: 14 }} />
          {scCredentials}{/* ★ SC beta96 */}
          <LiteUpdate C={C} F={F} />
        </ScrollView>
      </SafeAreaView>
    );
  }

  /* ══ ★★★ beta96 b96-setupux THE SCREEN IN SECTIONS (Stuart 11-26) — each block below is one section's body, cut
   *  unchanged from where it stood (its old heading is the section's header now). Each keeps its own condition: a
   *  body that is null is not drawn as a section at all. Order and open/closed: src/utils/setupSections.ts. ══ */
  const secBody_bench = (<>
        {/* ★★★ A TV SCROLLS BY MOVING FOCUS, so a block of text ABOVE the first focusable thing on
            the page is unreachable with a remote: the results sat over the Measure button and the
            D-pad had nothing to travel to, so nobody using the app the way it is meant to be used
            on a TV could read their own measurement (Stuart, 2026-09-22: "I cannot scroll up
            further than the measure again button so i cannot see the results" — and the diagnosis
            is his: "if there is no selectable option above the block of text ... the remote has
            nothing to move the scroll on").
            ★★ So the results become a focusable element in their own right. `focusable` makes the
               D-pad able to land on them, and landing is what makes the ScrollView bring them into
               view — the scrolling is a consequence of the focus, not something asked for
               separately. It is not a button and does nothing when pressed; it only needs to be a
               place focus can rest.
            ★ Harmless on a phone: `focusable` does nothing to a touch scroll, which was never
              the broken case. */}
        {benchRows.length > 0 && (
          <View focusable={Platform.OS === 'android'} accessible
                accessibilityLabel="Measurement results"
                style={{ marginBottom: 8 }}>
            {benchRows.map((r: any) => (
              <View key={r.id} style={{ flexDirection: 'row', justifyContent: 'space-between', paddingVertical: 2 }}>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, flex: 1, marginBottom: 0 }]}
                      numberOfLines={1}>{r.label || r.id}</Text>
                <Text style={[styles.hint, { fontFamily: F, marginBottom: 0,
                              ...meaningText(C.m, r.grade === 'red' ? C.badSoft : r.grade === 'amber' ? C.gradeWarn
                                   : r.grade === 'none' ? C.textDim : C.gradeGood) }]}>
                  {r.grade === 'none' ? 'not measured' : `${Math.round(r.pct)}% of a core`}
                </Text>
              </View>
            ))}
            {benchSec > 0 && (
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 4, marginBottom: 0 }]}>
                {`The measurement took ${Math.round(benchSec)} seconds.`}
              </Text>
            )}
            {/* ★★★ V12 THE LOCKED-RANGE PROFILES — "CPU/RAM:" then a line each, as on the setup page. */}
            {benchProfiles.map((b, i) => (
              <View key={'prof' + i} style={{ marginTop: 6 }}>
                <Text style={[styles.hint, { color: b.unusable ? C.badSoft : C.text, fontFamily: F, marginBottom: 0 }]}>{b.head}</Text>
                {b.lines.map((l, k) => (
                  <Text key={k} style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 0,
                                                     textDecorationLine: b.unusable ? 'line-through' : 'none' }]}>{l}</Text>
                ))}
                {!!b.usb && (
                  <Text style={[styles.hint, { fontFamily: F, marginBottom: 0,
                                ...meaningText(C.m, b.unusable ? C.badSoft : C.textDim) }]}>{b.usb}</Text>
                )}
              </View>
            ))}
          </View>
        )}
        {/* ★ The bar, while it runs — see runBench. Steps rather than seconds, because the engine
            counts steps and a made-up time estimate on an unknown box would be a guess presented
            as a measurement. Falls back to an indeterminate-looking full-width track until the
            first reading arrives, so it never flashes empty. */}
        {benchBusy && !!benchProg && benchProg.steps > 0 && (
          <View style={{ marginBottom: 8 }}>
            <View style={{ height: 6, borderRadius: 3, backgroundColor: C.border, overflow: 'hidden' }}>
              <View style={{ height: 6, borderRadius: 3, backgroundColor: C.fill,
                             width: `${Math.max(2, Math.min(100, (benchProg.step / benchProg.steps) * 100))}%` }} />
            </View>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 4, marginBottom: 0 }]}
                  numberOfLines={1}>
              {`${benchProg.step} of ${benchProg.steps}${benchProg.label ? ' — ' + benchProg.label : ''}`}
            </Text>
          </View>
        )}
        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 8 }]}>
          {benchBusy
            ? 'Measuring this device with the real receiver. A few minutes — leave it be.'
            : benchNote || 'Measures this device with the real receiver, so the settings below match what it '
              + 'can keep up with. Every decoder is timed on a test signal it decodes. The radio is off the air '
              + 'while it runs (a few minutes).'}
        </Text>
        <OptRow C={C} F={F} active={false}
          label={benchBusy ? 'Measuring…' : (benchRows.length ? 'Measure again' : 'Measure this device')}
          onPress={() => {
            if (benchBusy) return;
            /* ★★ NOT WHILE IT IS SERVING. The measurement needs the cores to itself — sharing them measures the
             *  two fighting each other — and it would break every listener's audio for two minutes. */
            if (running) {
              Alert.alert('Stop the server first',
                'Measuring needs the radio to itself. Stop the server, measure, then start it again.');
              return;
            }
            runBench(true);
          }} />
  </>);
  const secBody_protocol = (!vibeServerOnly) ? (<>
        {/* ★★★ PERSISTED THE MOMENT IT IS CHOSEN, not only when the server starts.
             Every other setting on this screen is written by start()'s multiSet, which means a
             choice you make and do not start is simply lost — and the hint two hundred lines
             below says "Settings are saved as you change them", which was not true of any of
             them. It matters most for the PROTOCOL because that is the one the owner rarely
             revisits: a public receiver that comes back on the wrong protocol is off the air in
             a way nothing on the phone reports (Stuart, 2026-08-27: "it should remember it
             always did").
             ★★ It also removes a dependence on surviving the start handoff. start() writes and
                then hands over to the foreground service; a write that has resolved but not yet
                been committed by AsyncStorage's SQLite when the process churns is lost, which
                fits the one start tonight that did not stick while the next one did. Writing on
                selection means the value is already on disk long before any of that. */}
        <ProtoCard C={C} F={F} active={protoEff === 'vibeserver'}
          onPress={() => { setProto('vibeserver'); void AsyncStorage.setItem(K.proto, 'vibeserver'); }}
          title="VibeServer" tag="Recommended"
          desc="More secure, less data. Server-side DSP, compressed audio + waterfall, PIN protected." />
        {/* ★★ NOT FOR AN ICOM: RTL-TCP is the radio's raw IQ, and an Icom gives none — its scope and its audio
            only exist through VibeServer. The stored choice is kept for the next radio (protoEff). */}
        {isAudio ? (
          <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 0, marginBottom: 8 }]}>
            {isTef ? 'A TEF6686' : 'An Icom'} is shared through VibeServer only: RTL-TCP sends a radio&rsquo;s raw IQ, and {isTef ? 'a TEF6686' : 'an Icom'} has none.
          </Text>
        ) : (
        <ProtoCard C={C} F={F} active={proto === 'rtltcp'}
          onPress={() => { setProto('rtltcp'); void AsyncStorage.setItem(K.proto, 'rtltcp'); }}
          title="RTL-TCP" tag="Compatible"
          desc="Raw IQ for SDR#, SDR++ or SDR Console, with VibeAGC. Local network only. Needs a fast, stable network. No PIN." />
        )}
  </>) : null;
  /* ★★★ b100 SERVER NAME FIRST (Stuart 11-30: "Server name and admin password always at the top") — the Setup page's
   *  #serverNameCard. The LOCAL NAME box moved here from Local Network, which keeps the .local address and discovery. */
  const secBody_serverName = (<>
        <Text style={[styles.section, { color: C.section, fontFamily: F }]}>LOCAL NAME</Text>
        <TextInput value={name} onChangeText={setName}
          placeholder="VibeSDR" placeholderTextColor={C.placeholder}
          style={[styles.input, { color: C.text, borderColor: C.border, fontFamily: F }]} />
        <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
          What this server is called in VibeSDR apps on your network, and the start of its .local address (Local Network,
          under Networking).
        </Text>
  </>);
  const secBody_localName = (<>
        {/* ★★ "LOCAL NAME", not "advertised name" — it names this server ON THIS NETWORK, and
            the .local address is derived from it. It was renamed when public listing arrived
            (Stuart, 2026-08-22): with a PUBLIC name a few rows below, "advertised" no longer said
            WHICH audience, and two name boxes that both claim to be the advertised one is exactly
            the ambiguity that makes somebody type their callsign into the wrong one. */}
        {/* ★ SC beta96 THE ADDRESS ON THIS NETWORK — VibeServer Simple's second field, shown here too (Simple ↔ Full keep it). */}
        <Text style={[styles.section, { color: C.section, fontFamily: F }]}>ADDRESS ON THIS NETWORK</Text>
        <TextInput value={mdnsName} onChangeText={(v) => { setMdnsNameSt(v); AsyncStorage.setItem(K.mdnsName, v); }}
          placeholder={mdnsLabel(name)} placeholderTextColor={C.placeholder} autoCapitalize="none" autoCorrect={false}
          style={[styles.input, { color: C.text, borderColor: C.border, fontFamily: F }]} />
        <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
          {`Other devices can open ${mdnsLabel(mdnsName || name)}.local. Empty = made from the local name.`}
        </Text>

        {/* Shared: auto-discovery */}
        <View style={[styles.card, { borderColor: C.border, marginTop: 14 }]}>
          <View style={styles.rowBetween}>
            <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
              Server auto-discovery
            </Text>
            <Switch value={advertise} onValueChange={setAdvertise}
              trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
          </View>
          <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
            {advertise
              ? 'This server appears automatically on other VibeSDR devices on the network.'
              : "Hidden — clients must enter this device's address by hand. Good on a public hotspot" +
                (protoEff === 'rtltcp' ? ' (RTL-TCP has no PIN).' : '.')}
          </Text>
        </View>
  </>);
  const secBody_security = (<>
            {/* ★★ SECURITY — the PIN and the admin password TOGETHER, because they are two
                secrets with two different jobs and having them in separate parts of the screen
                invited the reading that one replaces the other (Stuart, 2026-07-27).
                The distinction in one line each: the PIN is the DOOR, the password is the
                CONTROLS INSIDE. */}
            <View style={[styles.card, { borderColor: C.border }]}>
              <Text style={[styles.value, { color: C.text, fontFamily: F, fontSize: 14 }]}>
                Two separate protections
              </Text>
              {/* ★★ SHORT ON PURPOSE. This ran to a dozen lines and pushed everything else off the
                  screen; the club example carries the whole distinction in one sentence and is
                  the thing people remember (Stuart, 2026-08-17: the explanations "are super long
                  winded and makes the GUI long to scroll"). */}
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                <Text style={{ color: C.text }}>Password — the SETTINGS.</Text> Bias-T, direct
                sampling, calibration, the admin page.{'\n\n'}
                <Text style={{ color: C.text }}>PIN — the CONNECTION.</Text> Who may listen at all.
                {'\n\n'}
                A radio club keeps the password and hands out the PIN. A public receiver has a
                password and no PIN.
              </Text>
            </View>

            {/* ★★ SECURITY, IN ONE PLACE AND IN THE RIGHT ORDER: the password that protects the
                SETTINGS first, then the PIN that gates ACCESS. They answer two different
                questions and were a screen apart, which is how an owner ends up setting one
                believing it did the other's job. Stuart's example is the one that makes it
                land: a radio club keeps the admin password and hands the PIN to members. */}
            <Text style={[styles.section, { color: C.section, fontFamily: F }]}>PASSWORD — WHO MAY CHANGE THINGS</Text>
            <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8 }}>
              <TextInput value={adminPw}
                onChangeText={(v) => { setAdminPw(v); AsyncStorage.setItem(K.adminPw, v);
                                       // ★★★ b101 emptied by the owner's own hand — the one empty the server accepts
                                       setAdminPwCleared(v === ''); AsyncStorage.setItem(K.adminPwCleared, v === '' ? '1' : '');
                                       if (runningRef.current) setVibeServerAdminSecret(v); }}
                placeholder="none — controls are open" placeholderTextColor={C.placeholder}
                autoCapitalize="none" autoCorrect={false}
                // ★ Dots by default: this gets typed at a rally or a club night with people
                // stood behind you (Stuart, 2026-07-27).
                secureTextEntry={!showAdminPw}
                style={[styles.input, { color: C.text, borderColor: C.border, fontFamily: F, flex: 1 }]} />
              <TouchableOpacity onPress={() => setShowAdminPw(v => !v)}
                style={[styles.card, { borderColor: C.border, paddingVertical: 10, paddingHorizontal: 12 }]}>
                <Text style={{ color: C.keyQuiet, fontFamily: F, fontSize: 12 }}>
                  {showAdminPw ? 'HIDE' : 'SHOW'}
                </Text>
              </TouchableOpacity>
            </View>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              Required. Protects the SETTINGS — bias-T, direct sampling, calibration, the admin
              page. A club owner keeps this; members get the PIN below.
            </Text>

            {/* ★★★ beta88 REMOTE ACCESS TO SERVER SETTINGS (Stuart: "expose the android server settings via the /setup page
                like we do on linux servers"). Off by default; needs the admin password above (the page asks for it, with
                the same lock-out as Linux). What the page changes shows here too. */}
            {remoteSettingsSupported() && (
              <>
                <View style={[styles.rowBetween, { marginTop: 14 }]}>
                  <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                    Remote access to server settings
                  </Text>
                  <Switch value={remoteAccess}
                    onValueChange={(v) => {
                      setRemoteMsg(null);
                      if (v && !adminPw) { setRemoteMsg('Set an admin password first — the settings page asks for it.'); return; }
                      setRemoteAccess(v);
                      void (async () => {
                        // ★ The server needs the password the owner just typed before it can open the door with it.
                        await putServerSettings(nativeServerConfig(serverConfigRef.current(name.trim() || 'VibeSDR')), landingHz <= 0);
                        const r = await setRemoteAccessNative(v);
                        if (!r.ok) { setRemoteAccess(!v); setRemoteMsg(r.message ?? 'The server would not change it.'); }
                      })();
                    }}
                    trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
                </View>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 4 }]}>
                  {remoteAccess
                    ? 'On: while the server runs, open its address with /setup on the end (http://<this phone\u2019s address>:<port>/setup) and sign in with the admin password. Changes made there show here too, and saving there restarts the server. Battery, start-up and the radio\u2019s USB permission stay on this phone.'
                    : 'Off: the server’s settings can only be changed on this phone. On: from a browser at the server’s address /setup, with the admin password.'}
                </Text>
                {remoteMsg ? <Text style={[styles.hint, { ...meaningText(C.m, C.warn), fontFamily: F, marginTop: 4 }]}>{remoteMsg}</Text> : null}
              </>
            )}

            {/* PIN */}
            <Text style={[styles.section, { color: C.section, fontFamily: F }]}>PIN — WHO MAY CONNECT</Text>
            <View style={styles.pillRow}>
              {(['random', 'custom', 'off'] as PinMode[]).map(m => (
                <Pill key={m} C={C} F={F} active={pinMode === m}
                  label={m === 'random' ? 'Random' : m === 'custom' ? 'Custom' : 'No PIN'}
                  onPress={() => setPinMode(m)} />
              ))}
            </View>
            {pinMode !== 'off' && (
              <View style={styles.rowBetween}>
                <TextInput value={pin}
                  onChangeText={t => { setPin(t.replace(/[^0-9]/g, '').slice(0, 12)); if (pinMode === 'random') setPinMode('custom'); }}
                  editable={pinMode === 'custom'}
                  keyboardType="number-pad"
                  style={[styles.input, { flex: 1, color: C.text, borderColor: C.border, fontFamily: F }]} />
                {pinMode === 'random' && (
                  <TouchableOpacity onPress={regenPin} style={[styles.regen, { borderColor: C.border }]}>
                    <Text style={{ color: C.key, fontFamily: F, fontSize: 18 }}>↻</Text>
                  </TouchableOpacity>
                )}
              </View>
            )}
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
              {pinMode === 'off'
                ? 'Anyone on the network can connect and tune. Use only on a trusted LAN.'
                : 'Clients enter this PIN once. It authenticates control without ever crossing the wire (HMAC challenge-response).'}
            </Text>
  </>);
  const secBody_location = (<>
            {/* Receiver location. A SEPARATE consent from the app's own location
                permission: granting location to sort the instance list by distance is
                not consent to BROADCAST that position to every client. So this is
                opt-in, and 'off' is the default. */}
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 6 }]}>
              HOME — where the receiver normally lives.
            </Text>
            <View style={styles.pillRow}>
              {(['off', 'manual'] as LocationMode[]).map(m => (
                <Pill key={m} C={C} F={F} active={locMode === m}
                  label={m === 'off' ? 'Not set' : 'Enter city'}
                  onPress={() => { setLocMode(m); setHomeNote(null); }} />
              ))}
            </View>
            <View style={styles.pillRow}>
              {/* ★★★ HOME FROM THE PHONE, one shot (Stuart, 2026-11-01). Not a mode — it fills "Enter city"
                  with the nearest large town, which the owner can see and change. */}
              <Pill C={C} F={F} active={false}
                label={homeFinding ? 'Finding\u2026' : 'Use this phone\u2019s location'}
                onPress={() => { void pickHomeFromPhone(); }} />
            </View>
            {homeNote ? (
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 4 }]}>{homeNote}</Text>
            ) : null}
            {locMode === 'manual' && (
              <TextInput value={locCity} onChangeText={setLocCity}
                placeholder="Town, or grid locator (Northampton / IO92nh)" placeholderTextColor={C.placeholderDim}
                style={[styles.input, { color: C.text, borderColor: C.border, fontFamily: F }]} />
            )}
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
              {locMode === 'off'
                ? (locMoving
                  ? 'No home location. While a nearby place can be found (see below) that is published; otherwise nothing is, and clients show "receiver location not set".'
                  : 'No location is published. Clients show "receiver location not set" and go without spot distances, map centring and the regional band plan.')
                : 'A town or city needs an internet connection when you press Start (looked up once, then stored). A Maidenhead locator works OFFLINE — use it if this server has no internet. Published to every client; set it if the receiver lives somewhere other than where you are.'}
            </Text>
            {/* ★★★ ON THE MOVE — the nearest large population centre, NEVER the phone's position (Stuart,
                2026-10-11, RC39). Replaces the old "Use device" pill, which published the phone's own
                6-character square. The wording is Stuart's brief, point for point: what is published,
                the region fallback, WHY, what "off" means, and where the name comes from. Applies at once
                (a running server republishes) and is remembered. */}
            <View style={[styles.rowBetween, { marginTop: 12 }]}>
              <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                Update this server's location as I move about
              </Text>
              <Switch value={locMoving}
                onValueChange={(v) => { setLocMoving(v); void setServerLocationMoving(v); }}
                trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
            </View>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              {'It will only ever be tagged with the nearest large population centre — a large village, town or city — to maintain your privacy, never where you actually are. '
                + "Where there isn't one nearby (the middle of the outback, say) it shows a general region instead. "
                + 'This protects your privacy in case you make the server publicly accessible while you are on the move. '
                + 'With this off, the server always shows its home location. '
                + "It uses this phone's location, and the place name is looked up from OpenStreetMap, so it needs an internet connection — without one it keeps the last place it found, or shows the home location. "
                + 'It is checked again every 15 minutes while the server runs.'}
            </Text>
            {/* ★★ b101 ON TOUR (Stuart 12-02) — beside the location, as on the Setup page. The automatic half is the
                directory's (directory/src/tour.js); this is the owner's own switch. */}
            <View style={[styles.rowBetween, { marginTop: 12 }]}>
              <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                List it as On tour
              </Text>
              <Switch value={publicOnTour}
                onValueChange={(v) => { setPublicOnTour(v); AsyncStorage.setItem(K.publicOnTour, v ? '1' : '0').catch(() => {}); }}
                trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
            </View>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              {'In the vibesdr.net directory a server away from home is listed "On tour · home <country>", with a parasol over its radio on the map. '
                + 'It happens by itself while the place this server shows is more than 25 km from the home location above, and clears when it is back. '
                + 'The distance is measured between grid squares, never exact positions, and the home location is never published — only its country, while away. '
                + 'Switch this on to list it as on tour whatever the distance.'}
            </Text>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              Distances and band edges are properties of the ANTENNA, not the listener —
              80m is 3.5–3.8 MHz in Region 1 but 3.5–4.0 in Region 2.
            </Text>
  </>);
  /* ★★★ beta98 its own section in NETWORKING, after the proxy (it sat inside "Behind a reverse proxy") — server-wide, and it
   *  leans on the proxy naming real addresses (Stuart 11-28). The Setup page's same move. */
  const secBody_connections = (<>
            {/* ★★★ SEVERAL RADIOS FROM ONE ADDRESS. Alongside the proxy setting because they are
                the same subject — what the server takes an ADDRESS to mean — and an owner thinking
                about one is thinking about the other.
                ★★ Default REFUSE, which is what a public receiver needs: a single visitor once
                   took BOTH radios of one by opening a tab on each. But it is also what makes a
                   phone and its watch look like one greedy visitor, since they leave by the same
                   address (GitHub #21), and on a SHARED receiver it is the difference between a
                   household being one listener and being three — which is why the switch exists
                   rather than the rule simply being hard-wired.
                ★ Wired through VibeServerBoot like every other server setting, so it survives a
                  restart and a crash-restore by construction. */}
            <View style={[styles.rowBetween, { marginTop: 14 }]}>
              <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                Allow several connections from one browser
              </Text>
              <Switch value={!oneRadioPerIp}
                onValueChange={(v) => { setOneRadioPerIp(!v);
                                        AsyncStorage.setItem(K.oneRadioPerIp, !v ? '1' : '0'); }}
                trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
            </View>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              {oneRadioPerIp
                ? 'Off — a second tab from a browser that is already listening is refused, and told '
                  + 'so. Counted per browser, not per address, so a household or a mobile network '
                  + 'sharing one address still gets in. Right for a public receiver: one person cannot '
                  + 'open a tab per slot.'
                : 'On — one browser may hold several connections at once (several tabs, several '
                  + 'VFOs). Unwise on a public receiver, where one person could occupy every slot you '
                  + 'have.'}
            </Text>
  </>);
  const secBody_proxy = (<>
            {/* ★★★ NOT AN ADVANCED SETTING. This lived under Advanced, but a SIMPLE server put on
                the internet through a tunnel needs it just as much — and without it every visitor
                arrives as 127.0.0.1, which counts as the owner, so the time limit switches itself
                OFF and the ban list cannot tell two people apart. We hit exactly that on the demo
                (2026-08-11). It belongs wherever the server is reachable from outside. */}
            <TextInput value={proxies}
              onChangeText={(v) => { setProxies(v); AsyncStorage.setItem(K.proxies, v); }}
              placeholder="e.g. 127.0.0.1, 10.0.0.0/8  (empty = direct)" placeholderTextColor={C.placeholder}
              autoCapitalize="none" autoCorrect={false}
              style={[styles.input, { color: C.text, borderColor: C.border, fontFamily: F }]} />
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              Only if you reach this device through a tunnel (Cloudflare, nginx, Tailscale). List the
              addresses you trust. Empty otherwise — without it everyone behind the tunnel looks
              like you, so the time limit and the ban list stop working.
            </Text>
            {/* ★★★ SAY THAT THE LISTING ALREADY DID THIS, because otherwise the box reads EMPTY on a
                server that is publicly listed — which looks exactly like the misconfiguration this
                setting exists to prevent (Stuart, 2026-08-22: "I thought when public listing was
                enabled it automatically filled out the reverse proxy box").
                ★★ It is NOT written INTO the box on purpose. This field is what the OWNER trusts;
                   the loopback entry is what the tunnel needs, and it lasts exactly as long as the
                   tunnel does. Merging them would mean guessing, when listing is switched off,
                   whether 127.0.0.1 was ours to remove or something they typed themselves — and
                   guessing wrong either strips a real setting or silently leaves loopback trusted
                   on a directly reachable server.
                ★ So the effective list is owner + loopback while listed, and this line is the only
                  honest way to show a value that is real but not stored here. */}
            {publicOn ? (
              <Text style={[styles.hint, { color: C.good, fontFamily: F, marginTop: 6 }]}>
                127.0.0.1 is trusted automatically while this server is listed on VibeSDR.net — the
                tunnel reaches it from loopback. You do not need to add it, and it goes again when
                you turn the listing off.
              </Text>
            ) : null}

            {/* Bookmarks. The server LEARNS stations from RDS as clients tune, so the
                list grows on its own — which means it also needs a way to be emptied,
                and a way to be seeded from a list you already have. */}
            {/* ★★ THE BOOKMARK IMPORT LIVED HERE AND HAS GONE. The server still learns stations
                from RDS as clients tune, still shares them with every client, and still accepts
                an imported list — through the web client or the app, signed in as admin, which
                is where somebody actually has a file to hand (Stuart, 2026-08-19). A second
                importer on a phone screen was a control for a job nobody does there. */}

            {/* ★★★ THE "RESTART IF IT CRASHES" SWITCH HAS GONE, THE BEHAVIOUR HAS NOT. It is
                always armed now: the foreground service is START_STICKY, so Android brings the
                SERVICE back on its own, and VibeServerRestore.arm() is what rebuilds the RADIO
                behind it — without which the notification claims a server that is not there.
                ★★ Nobody would rationally choose "do not come back after a crash", so the switch
                   was a decision that could only be got wrong (Stuart, 2026-08-19). The old
                   argument for it was a shim crashing REPEATEDLY and crash-looping; that is a bug
                   to fix, not a setting to offer.
                ★ The long-term warning it carried was real and moved to LEAVING IT RUNNING below
                  — a reboot needs the dongle replugged by hand, and Samsung ships scheduled
                  restarts ON, which kills an unattended receiver every few days. */}

  </>);
  const secBody_gallery = (<>
            {/* ★★ V12 THE GALLERY (2026-10-22) — what the decoders heard: background decoding's, and a listener's own.
                The Setup page's Server tab, its words; the size is the limit (the oldest go first) with the space left
                on this device beside it. Drawn for every radio, as on the Setup page: a listener's own decodes go there
                too. VibeServerBoot applies it (setGallery) on every start. */}
            <View style={[styles.card, { borderColor: C.border }]}>
              <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
                <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>Gallery size</Text>
                <TextInput
                  value={String(galleryMb)}
                  onChangeText={(t) => {
                    const v = Math.max(0, Math.min(100000, parseInt(t.replace(/[^0-9]/g, ''), 10) || 0));
                    setGalleryMb(v); AsyncStorage.setItem(K.galleryMb, String(v));
                  }}
                  keyboardType="number-pad" placeholderTextColor={C.placeholderDim}
                  style={[styles.input, { width: 96, textAlign: 'center', color: C.text, borderColor: C.border, fontFamily: F }]} />
                <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>MB</Text>
                {!!galDisk && galDisk.freeBytes > 0 && (
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 0 }]}>
                    {(galDisk.freeBytes / 1073741824).toFixed(1) + ' GB free on this device'
                      + (galDisk.usedBytes > 0 ? ' · the gallery holds ' + (galDisk.usedBytes >= 1048576
                        ? (galDisk.usedBytes / 1048576).toFixed(1) + ' MB' : Math.max(1, Math.round(galDisk.usedBytes / 1024)) + ' KB') : '')}
                  </Text>
                )}
              </View>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                NAVTEX messages, RTTY and later charts and pictures, kept for anyone to look back through (GALLERY under
                VIEWS {'—'} Mode {'→'} VIEWS in the app, VIEWS in the web page{'’'}s DECODERS menu). The gallery keeps everything until this space is full, then removes the
                oldest items first, so the newest night is always there. There is no limit on the number of items, only
                on the space (which counts the gallery{'’'}s own index too). 0 keeps nothing. On a small phone or an SD
                card a modest figure is kind to it: 100 MB holds about 50,000 NAVTEX messages.
              </Text>
              <View style={styles.rowBetween}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                  Everyone may see the gallery
                </Text>
                <Switch value={galleryPublic}
                  onValueChange={(v) => { setGalleryPublic(v); AsyncStorage.setItem(K.galleryPublic, v ? '1' : '0'); }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              <View style={styles.rowBetween}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                  Keep listeners{'’'} decodes in the gallery too
                </Text>
                <Switch value={gallerySaveLive}
                  onValueChange={(v) => { setGallerySaveLive(v); AsyncStorage.setItem(K.gallerySaveLive, v ? '1' : '0'); }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                Off: only background decoding is kept. Each item says whether it was decoded in the background or by a
                listener. Nothing in the gallery says where this server is beyond what the stations themselves sent.
              </Text>
            </View>
  </>);
  /* ★★ V12 beta98 MAPS AND GALLERY ON THE LANDING SCREEN AND THE DIRECTORY — the Setup page's card (#landingLinksCard), the
   *  same words: one choice, and "Where?" once it is not Off. Saved on the next Start, like its neighbours. */
  const llNote = landingLinksNote(landingLinks, galleryPublic);
  const secBody_landingLinks = (<>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
              The landing screen can offer this server{'’'}s AIR &amp; SEA MAP and its GALLERY to anyone, without taking a radio {'—'} and
              the VibeSDR.net directory can link straight to them.
            </Text>
            <Text style={[styles.section, { color: C.section, fontFamily: F }]}>SHOW MAPS AND GALLERY ON THE LANDING SCREEN AND DIRECTORY?</Text>
            {LANDING_LINKS_OPTIONS.map(([v, label]) => (
              <OptRow key={v} C={C} F={F} active={landingLinks === v} label={label}
                onPress={() => { setLandingLinks(v); AsyncStorage.setItem(K.landingLinks, v); }} />
            ))}
            {!!llNote && <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]} testID="landingLinksNote">{llNote}</Text>}
            {landingLinks !== 'off' && (<>
              <Text style={[styles.section, { color: C.section, fontFamily: F }]}>WHERE?</Text>
              {LANDING_WHERE_OPTIONS.map(([v, label]) => (
                <OptRow key={v} C={C} F={F} active={landingLinksWhere === v} label={label}
                  onPress={() => { setLandingLinksWhere(v); AsyncStorage.setItem(K.landingLinksWhere, v); }} />
              ))}
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                Each button appears only once there is something to show. The directory links (MAPS, GALLERY beside LISTEN) need
                this server listed (Advertise on VibeSDR.net) and go straight to this server{'’'}s own page. A PIN on the whole server
                hides both buttons and the directory links until the PIN is given; a radio{'’'}s own PIN does not (the map and the
                gallery take no radio).
              </Text>
            </>)}
  </>);
  const secBody_community = (<>
            {/* ★★ V12 beta94 THE VibeSDR COMMUNITY MAP (docs/v12/COMMUNITY-MAP.md) — the Setup page's card, the same words.
                Off by default; saved on the next Start, like its neighbours. */}
            <View style={[styles.card, { borderColor: C.border }]}>
              <View style={styles.rowBetween}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                  Share to the VibeSDR community map
                </Text>
                <Switch value={communityMap}
                  onValueChange={(v) => { setCommunityMap(v); AsyncStorage.setItem(K.communityMap, v ? '1' : '0'); }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              {/* ★ the modes it shares — every one this server runs unless the owner leaves it out (Setup's tick boxes) */}
              {communityMap && (
                <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6, marginTop: 6 }}>
                  {COMMUNITY_MODES.map(([id, label]) => {
                    const on = !communityOff.split(',').includes(id);
                    return (
                      <Pressable key={id} accessibilityRole="checkbox" accessibilityState={{ checked: on }}
                        onPress={() => {
                          const set = new Set(communityOff.split(',').filter(Boolean));
                          if (on) set.add(id); else set.delete(id);
                          const v = [...set].join(','); setCommunityOff(v); AsyncStorage.setItem(K.communityOff, v);
                        }}
                        style={{ borderWidth: 1, borderColor: on ? C.trackOn : C.border, borderRadius: 999, paddingVertical: 4, paddingHorizontal: 10, opacity: on ? 1 : 0.55 }}>
                        <Text style={{ color: C.text, fontFamily: F, fontSize: 12 }}>{on ? '\u2713 ' : ''}{label}</Text>
                      </Pressable>
                    );
                  })}
                </View>
              )}
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                One world map of aircraft and shipping that every VibeServer owner can add to, linked from the directory page.
                Shared: what the stations themselves broadcast {'—'} aircraft and ships{'’'} own positions, the NAVTEX stations
                and NDB beacons heard, positions sent in DSC calls {'—'} with this server{'’'}s name and its four-character grid
                square. Never this server{'’'}s exact position. Only what this server{'’'}s radio actually decodes appears. A PIN
                shares nothing; a gallery only you may see shares aircraft only. The server must be listed in the directory.
              </Text>
            </View>
  </>);
  const secBody_adsbFeed = (!!radio && !isAudio && adsbFeedOffered(radio.driver)) ? (<>
            {/* ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS (docs/v12/ADSB-FEED.md) — the Setup page's card, the same words, only
                where this radio could run ADS-B (AGENTS.md). Saved on the next Start, like its neighbours. */}
                <View style={[styles.card, { borderColor: C.border }]}>
                  <AdsbFeedSetup C={C} F={F} model={afModel} onChange={onAfChange} status={afStatus} error={afProblem}
                                 keepRunning={adsbKeepOn} />
                </View>
  </>) : null;
  /* ★★ V12 beta96 SERVER-LEVEL AIRCRAFT FEEDS (docs/v12/ADSB-FEED.md) — the Setup page's card, the same words. Every radio,
   *  no driver gate: nothing is tuned (AGENTS.md: a feed does not depend on the radio). Saved on the next Start. */
  const onFeeds = (l: FeedSource[]) => { setFeeds(l); void AsyncStorage.setItem(K.aircraftFeeds, feedsBlob(l)); };
  /* ★★ beta96 follow-up TEST / FIND before saving (docs/v12/FEED-TEST.md): the engine's feed test, in the running server's
   *  process when there is one (it owns the feeds), else in the app's own. Only where the engine has it — no dead buttons. */
  const feedTestNative = (NativeModules as any).VibeLocalSDR?.feedTest as ((json: string) => Promise<string>) | undefined;
  const feedTest = feedTestNative
    ? async (body: object) => { const t = await feedTestNative(JSON.stringify(body)); try { return t ? JSON.parse(t) : null; } catch { return null; } }
    : undefined;
  const secBody_aircraftFeeds = (<>
                <View style={[styles.card, { borderColor: C.border }]}>
                  <AircraftFeedsSetup C={C} F={F} list={feeds} onChange={onFeeds} status={feedLines} error="" test={feedTest} />
                </View>
  </>);
  /* ★★ V12 beta96 THE STANDALONE AIR & SEA MAP's LIMITS — the Setup page's "Air & sea map" card, the same words. */
  const secBody_airSeaMap = (<>
                <View style={[styles.card, { borderColor: C.border }]}>
                  <AirSeaMapLimits C={C} F={F} viewers={mapViewers} minutes={mapTimeMin} status={mapViewersNow}
                    onViewers={(n) => { setMapViewers(n); void AsyncStorage.setItem(K.mapViewers, String(n)); }}
                    onMinutes={(n) => { setMapTimeMin(n); void AsyncStorage.setItem(K.mapTimeMin, String(n)); }}
                    liveViewers={galleryLiveViewers}
                    onLiveViewers={(n) => { setGalleryLiveViewers(n); void AsyncStorage.setItem(K.galleryLiveViewers, String(n)); }} />
                </View>
  </>);
  /* ★★★ b100 MAPS AND GALLERY — ONE SECTION (Stuart 11-30: "air and sea map and the maps/gallery on landing screen should be 1
   *  tab ... Gallery storage gets moved and added to [it], but goes at the top to indicate these are the server main settings
   *  the stuff below is optional to set"). The Setup page's #galleryCard, in its order: GALLERY STORAGE, then the two optional
   *  parts. The three bodies are the old sections', unchanged (same keys, same saving). */
  const secBody_mapsGallery = (<>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
              What the decoders keep, and what anyone may look at without taking a radio. Gallery storage, at the top, is the one to
              set; the map viewers and the landing screen below are optional {'—'} their defaults suit most servers.
            </Text>
            <Text style={[styles.section, { color: C.section, fontFamily: F }]}>GALLERY STORAGE</Text>
            {secBody_gallery}
            <Text style={[styles.section, { color: C.section, fontFamily: F }]}>AIR &amp; SEA MAP VIEWERS (OPTIONAL)</Text>
            {secBody_airSeaMap}
            <Text style={[styles.section, { color: C.section, fontFamily: F }]}>ON THE LANDING SCREEN AND THE DIRECTORY (OPTIONAL)</Text>
            {secBody_landingLinks}
  </>);
  const secBody_pskr = (<>
            {/* ★★ V12 beta90 PSK REPORTER / WSPRnet / THE DMR ID LOOKUP (docs/v12/PSK-REPORTER.md, DMR-ID.md) — the Setup
                page's card, the same words. Saved on the next Start, like its neighbours. */}
            <View style={[styles.card, { borderColor: C.border }]}>
              {/* ★ V12 beta90: which decoders report — the Setup page's #pskrWhat, the same words */}
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 6 }]}>
                Only error-checked digital modes are sent: FT8, FT4, FT2, WSPR, JS8, Q65, FST4, FST4W, MSK144, JT65, JT9 and QPSK.
                Each carries a checksum or error-correcting code, so a misheard signal is thrown away, never reported. CW, RTTY,
                plain PSK (BPSK31/63/125) and JTTY are never sent {'—'} they have no error check, and one misread letter becomes a
                callsign that was never on the air, a false spot that pollutes PSK Reporter{'\u2019'}s data for everyone. They are
                still decoded and shown on this server{'\u2019'}s own maps and lists. Spots go whether a listener was running a
                decoder or Background Decoding was (its per-band skimmers report all day).
              </Text>
              <View style={styles.rowBetween}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                  Send this server{'’'}s digital spots to PSK Reporter
                </Text>
                <Switch value={pskrOn}
                  onValueChange={(v) => { setPskrOn(v); AsyncStorage.setItem(K.pskrOn, v ? '1' : '0'); }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              <TextInput
                value={pskrCall}
                onChangeText={(t) => { const v = t.replace(/[^A-Za-z0-9/-]/g, '').slice(0, 20); setPskrCall(v); AsyncStorage.setItem(K.pskrCall, v); }}   // ★ the receiver's NAME as typed (vibe_spot_report.h cleanCall)
                placeholder="Receiver name (required), e.g. G4ABC or G4ABC-SDR" placeholderTextColor={C.placeholder} autoCapitalize="none" autoCorrect={false}
                style={[styles.input, { color: C.text, borderColor: pskrOn && !pskrCall ? C.warn : C.border, fontFamily: F }]} />
              <TextInput
                value={pskrAntenna}
                onChangeText={(t) => { const v = t.slice(0, 64); setPskrAntenna(v); AsyncStorage.setItem(K.pskrAntenna, v); }}
                placeholder="Antenna (blank = the radio's antenna name)" placeholderTextColor={C.placeholder}
                style={[styles.input, { color: C.text, borderColor: C.border, fontFamily: F, marginTop: 8 }]} />
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                Each station the decoders hear {'—'} its callsign, its own grid if it sent one, mode, frequency,
                signal-to-noise, time {'—'} reported under your callsign and the grid of RECEIVER LOCATION above, at most
                once every five minutes. Nothing about your listeners is ever sent. With reporting on, the gallery shows
                this server{'’'}s place in PSK Reporter{'’'}s rankings.
              </Text>
              <View style={styles.rowBetween}>
                <Text style={[styles.value, { color: pskrOn ? C.text : C.textDim, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                  Also send WSPR spots to WSPRnet
                </Text>
                <Switch value={wsprnetOn} disabled={!pskrOn}
                  onValueChange={(v) => { setWsprnetOn(v); AsyncStorage.setItem(K.wsprnetOn, v ? '1' : '0'); }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              {pskrOn && wsprnetOn && (() => {
                // ★ WSPRnet takes a callsign: its own box, else the PSK Reporter name when that is one (the server's rule)
                const callOk = (s: string) => /^[A-Z0-9/]{3,15}$/.test(s) && /[A-Z]/.test(s) && /[0-9]/.test(s) && !/^\/|\/$|\/\//.test(s);
                const usable = wsprnetCall ? callOk(wsprnetCall) : callOk(pskrCall.toUpperCase());
                return (
                  <>
                    <TextInput
                      value={wsprnetCall}
                      onChangeText={(t) => { const v = t.toUpperCase().replace(/[^A-Z0-9/]/g, '').slice(0, 15); setWsprnetCall(v); AsyncStorage.setItem(K.wsprnetCall, v); }}
                      placeholder="Callsign for WSPRnet (empty = same as above)" placeholderTextColor={C.placeholder} autoCapitalize="characters" autoCorrect={false}
                      style={[styles.input, { color: C.text, borderColor: usable ? C.border : C.warn, fontFamily: F, marginTop: 8 }]} />
                    <Text style={[styles.hint, { color: usable ? C.textDim : C.warn, fontFamily: F }]}>
                      {usable
                        ? 'WSPRnet takes a callsign. Empty uses the PSK Reporter name above when that is a callsign.'
                        : 'WSPRnet needs a callsign \u2014 the name above is not one. Enter your callsign here, or nothing goes to WSPRnet.'}
                    </Text>
                  </>
                );
              })()}
              {/* ★★ 12-10 PSK Reporter's own 24 h totals (vibe_spot_report.h OwnStats) — the Setup page's words */}
              <View style={styles.rowBetween}>
                <Text style={[styles.value, { color: pskrOn ? C.text : C.textDim, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                  Show this server{'’'}s own 24-hour totals from PSK Reporter
                </Text>
                <Switch value={pskrStatsOn} disabled={!pskrOn}
                  onValueChange={(v) => { setPskrStatsOn(v); AsyncStorage.setItem(K.pskrStatsOn, v ? '1' : '0'); }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                Once an hour, this server asks PSK Reporter for its own report and country totals for the last 24 hours
                {' — '}the figures PSK Reporter{'’'}s map shows for this receiver{' — '}so the gallery{'’'}s PSK REPORTER tab can
                show them even when this server is not in PSK Reporter{'’'}s top 50. Each ask downloads about 0.3 MB from PSK
                Reporter (1.6 MB unpacked {'—'} PSK Reporter always sends its list of active receivers with the totals). Only
                the totals are kept, for 24 hours.
              </Text>
              {!!pskrStatus && (
                <Text style={[styles.hint, { color: C.text, fontFamily: F }]}>{pskrStatus}</Text>
              )}
              {!isAudio && (
                <>
                  <View style={styles.rowBetween}>
                    <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                      Show callsigns for DMR IDs (RadioID.net)
                    </Text>
                    <Switch value={dmrIdLookup}
                      onValueChange={(v) => { setDmrIdLookup(v); AsyncStorage.setItem(K.dmrIdLookup, v ? '1' : '0'); }}
                      trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                    DMR sends numbers, not callsigns. With this on, the DV ID box looks each new number up once at
                    RadioID.net and shows {'“'}G4ABC (2355254) {'→'} TG 2351{'”'}, on the amateur bands only. A talker alias still
                    comes first. RadioID.net asks that a public service using its data has its approval: leave this off on a
                    public server until that is given.
                  </Text>
                </>
              )}
            </View>
  </>);
  const secBody_audio = (<>
            {/* Web server. Turning this OFF means a browser gets nothing — only the
                VibeSDR app can connect. It's the blunt lock for a server you don't
                want a stranger stumbling into via a URL. */}
            <Text style={[styles.section, { color: C.section, fontFamily: F }]}>UNCOMPRESSED AUDIO</Text>
            {([
              [0, 'Off', 'Never send raw audio. Listeners who cannot decode Opus are turned away with a reason.'],
              [1, "Listener's choice", 'An UNCOMPRESSED button appears in each listener’s audio menu. Defaults to Opus.'],
              [2, 'Compatibility only', 'Raw only as a fallback for a client that cannot decode Opus — no user-facing switch.'],
            ] as const).map(([v, label, hint]) => (
              <OptRow key={v} C={C} F={F} active={uncomp === v} label={label} hint={hint}
                onPress={() => { setUncomp(v as 0 | 1 | 2); AsyncStorage.setItem(K.uncomp, String(v));
                                 if (runningRef.current) setVibeServerUncompressedAudio(v as 0 | 1 | 2); }} />
            ))}
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
              Whatever you choose, listeners arriving through the Cloudflare tunnel always get Opus:
              raw audio is about twenty times the bytes, less reliable over the tunnel, and outside
              its usage terms. Your own network, and direct connections to a port you forward
              yourself, follow this setting.
            </Text>
            {/* ★ Not in Lite: Lite does not play audio, so there is no "listening on this device". */}
            {!isLite && (
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              This device always gets uncompressed audio from its own server — the setting rations
              your UPLINK, and listening on the same device never touches it.
            </Text>
            )}

            {/* ★★ AUDIO, NOT IQ (Sloper, 2026-11-25: he took this section for raw IQ). One line saying where the IQ is. */}
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              This is audio, not IQ. For SDR#, SDR++ or SDR Console, use the RTL-TCP protocol above, or RAW IQ OUT below.
            </Text>
  </>);
  const secBody_rawIq = (!isLite && !isAudio && capsAllowSetting(radioCapsNow, 'rawIq')) ? (<>
            {/* ★ Not in Lite: an rtl_tcp stream for external decoders — Lite is a VibeServer only (Stuart, 2026-09-18),
                and the extra IQ stream is weight a small box should not carry. */}
            {/* ★ …nor for an Icom, which has no IQ to send. */}
            {/* ★★★ RAW IQ OUT. A listener on the web client or the app can ask for the
                channel they are tuned to as an rtl_tcp stream — 48 kHz over the tunnel, up to
                250 kHz on the local network — for a decoder the browser cannot run (DSD, a
                DMR/P25 decoder, a data mode). Never on a shared dial: an rtl_tcp client's
                tune would move everybody (Stuart, 2026-09-09).
                ★★★ IN SIMPLE MODE TOO (Sloper and Stuart, 2026-11-25: neither could find it — it sat inside the
                Advanced sections, so Simple showed no trace of it, and Sloper took UNCOMPRESSED AUDIO for it).
                The choice is here in both modes; the local-network ceiling and the locked window's stream count
                stay Advanced. */}
            <View style={[styles.card, { borderColor: C.border }]}>
              <View style={{ flexDirection: 'row', gap: 8, flexWrap: 'wrap' }}>
                {/* ★ On a shared dial the server refuses it, so the choice is held at Off and
                    the buttons are inert — shown, so the owner sees why, never enable-able. */}
                {([[0, 'Off'], [1, 'Local only'], [2, 'Local & public']] as const).map(([n, lbl]) => {
                  const shared = rawIqShared;
                  const sel = (shared ? 0 : rawIq) === n;
                  return (
                  <TouchableOpacity key={n} disabled={shared} onPress={() => setRawIq(n)}
                    style={[styles.card, { borderColor: sel ? C.keySelBorder : C.border,
                                           backgroundColor: sel ? C.keySelBg : 'transparent',
                                           paddingHorizontal: 14, opacity: shared && !sel ? 0.4 : 1 }]}>
                    <Text style={{ color: sel ? C.keySel : C.key, fontFamily: F, fontSize: 14 }}>
                      {lbl}
                    </Text>
                  </TouchableOpacity>);
                })}
              </View>
              {advanced && rawIq > 0 && !rawIqShared && radioUseEff !== 'locked' && (
                <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
                  <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>Local network up to</Text>
                  {/* ★ The radio's own rates — no choice needs a resampler. */}
                  {rateOptions.filter(o => o.value > 0).map(o => {
                    const sel = (rawIqLanMaxHz || rateOptions[rateOptions.length - 1]?.value) === o.value;
                    return (
                    <TouchableOpacity key={o.value} onPress={() => setRawIqLanMaxHz(o.value)}
                      style={[styles.card, { borderColor: sel ? C.keySelBorder : C.border,
                                             backgroundColor: sel ? C.keySelBg : 'transparent',
                                             paddingHorizontal: 12, paddingVertical: 8, marginBottom: 0 }]}>
                      <Text style={{ color: sel ? C.keySel : C.key, fontFamily: F, fontSize: 12 }}>{o.label}</Text>
                    </TouchableOpacity>); })}
                </View>
              )}
              {advanced && rawIq > 0 && radioUseEff === 'locked' && (
                <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8 }}>
                  <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>Streams at once</Text>
                  <TextInput
                    value={rawIqMax > 0 ? String(rawIqMax) : ''}
                    onChangeText={(t) => setRawIqMax(Math.max(0, Math.min(16, parseInt(t.replace(/[^0-9]/g, ''), 10) || 0)))}
                    keyboardType="number-pad" placeholder="1" placeholderTextColor={C.placeholderDim}
                    style={[styles.input, { width: 64, textAlign: 'center', color: C.text, borderColor: C.border, fontFamily: F }]} />
                  <TouchableOpacity onPress={() => setRawIqMax(0)}
                    style={[styles.card, { borderColor: C.border, paddingHorizontal: 12, paddingVertical: 8, marginBottom: 0 }]}>
                    <Text style={{ color: C.key, fontFamily: F, fontSize: 12 }}>Default</Text>
                  </TouchableOpacity>
                </View>
              )}
              {/* ★★ b100 (Stuart 11-30) a shared dial: the choices greyed (above) with ONE line; the technical hint only where it can be offered */}
              {rawIqShared ? (
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                Not available in shared mode {'—'} set users to 1 to enable.
              </Text>
              ) : (
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                A listener can take the channel they are tuned to as an rtl_tcp stream, for a
                decoder that does not run in a browser — they switch it on under RAW IQ OUT in the
                audio menu of the web page or the app. Always 48 kHz through the tunnel, paired
                by a six-character code in the VibeIQ bridge — that is the rate that stays
                reliable end to end. On your own network the ceiling is yours: 250 kHz suits any
                device and any Wi-Fi; the full span is about 40 Mb/s at 2.4 MHz and wants a wired
                link. The port only opens while somebody has it on, and closes with their session.
              </Text>
              )}
            </View>
  </>) : null;
  const secBody_fps = (!isAudio) ? (<>
            {/* Waterfall frame rate */}
            {/* ★ Not on an Icom: its waterfall is the radio's own scope, as fast as the CI-V baud lets it sweep
                (the ICOM TRANSCEIVER card's baud and scope speed), so an FFT rate would be a dead control. */}
            {FPS_TIERS.map(t => (
              <OptRow key={t.key} C={C} F={F} active={fps === t.key} label={t.label} onPress={() => setFps(t.key)} />
            ))}
  </>) : null;
  const secBody_webClient = (<>
            {/* ★★★ NO "COMPRESSED AUDIO" SWITCH — UNCOMPRESSED AUDIO above supersedes it. That
                three-way setting already says what this server sends: Off (Opus only), Listener's
                choice, or Compatibility. A separate switch for the same decision meant two
                controls that could contradict each other — "compressed off" plus "uncompressed
                off" is a receiver that sends nothing anyone asked for — and the browser's setup
                page has only ever had the three-way (Stuart, 2026-08-21: "the compressed audio
                switch has been superceded ... which assumes Compressed audio is the default").
                ★ Opus stays ON at the server, always: it is the default the three-way is written
                  around, and raw is reached through that setting rather than by turning Opus off.
                ★ The stored key and the wire field are untouched, so an existing config that
                  carries `compress:false` still starts — it simply no longer has a control that
                  can set it. */}

            {/* ★★ UNCOMPRESSED AUDIO — the owner's UPLINK policy, three-way.
                Raw is 48 kHz stereo int16: ~187 KB/s per listener, which is why this is not
                a plain switch. Hans asked for it after hearing Opus on a good system. */}
            <View style={[styles.card, { borderColor: C.border }]}>
              <View style={styles.rowBetween}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                  Serve the web client
                </Text>
                <Switch value={webServer} onValueChange={(v) => {
                  setWebServer(v);
                  // ★★★ NO WEB CLIENT, NO ADVANCED MODE. Everything Advanced adds beyond sharing —
                  //     the connection log, per-address monitoring, banning, the country map — is
                  //     ON THE ADMIN PAGE, and the admin page is the web client. Leaving Advanced
                  //     selected with the web client off would offer a management surface with no
                  //     way to reach it (Stuart, 2026-08-19).
                  // ★ Switched back rather than left dangling: a mode that silently does nothing
                  //   is worse than one that visibly turns itself off.
                  // ★ beta96 `advanced` follows this switch (no toggle any more)
                }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                {webServer
                  ? 'Anyone on the network can open this server in a browser (the PIN still applies).'
                  : 'Browsers get nothing — only the VibeSDR app can connect. Advertised on VibeSDR.net, it is listed in the app only, not on the web directory.'}
              </Text>
            </View>
  </>);
  const secBody_landingMsg = (<>
            {/* ★★★ THE OWNER'S STANDING MESSAGE — the same field the Pi and the Mac carry, so a
                phone server can say the same things: house rules, a donation link, or an
                explanation of behaviour that looks wrong and is not.
                ★★ NOT the temporary maintenance notice, which expires and can be dismissed. This
                   one stays up and sits on the landing screen before anybody connects. */}
            <View style={[styles.card, { borderColor: C.border }]}>
              <TextInput value={landingMsg} onChangeText={setLandingMsg}
                placeholder="e.g. Shared receiver — please retune before you leave" multiline
                placeholderTextColor={C.placeholderDim} maxLength={500}
                style={[styles.input, { color: C.text, fontFamily: F, borderColor: C.border,
                                        minHeight: 74, textAlignVertical: 'top' }]} />
              {/* ★ V12 (2026-11-12): the markup the landing screens draw — the same words as the setup page's hint. */}
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                {LANDING_MARKUP_HINT}
              </Text>
              <View style={[styles.rowBetween, { marginTop: 8, gap: 8 }]}>
                <TextInput value={landingUrl} onChangeText={setLandingUrl}
                  placeholder="https://… (optional link)" placeholderTextColor={C.placeholderDim}
                  autoCapitalize="none" keyboardType="url"
                  style={[styles.input, { flex: 1, color: C.text, fontFamily: F, borderColor: C.border }]} />
              </View>
              <TextInput value={landingLbl} onChangeText={setLandingLbl}
                placeholder="Link text — e.g. Support this server" placeholderTextColor={C.placeholderDim}
                maxLength={60}
                style={[styles.input, { marginTop: 8, color: C.text, fontFamily: F, borderColor: C.border }]} />
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                Shown to everybody who opens this server, so nothing private here.
                {'\n'}Only http:// and https:// links are kept — the server drops anything else.
              </Text>
              {/* ★★★ "OTHER SERVERS I HOST" — the setup page's rows: type, link, what it serves; + adds another. */}
              <Text style={[styles.value, { color: C.text, fontFamily: F, marginTop: 16 }]}>Other servers you host</Text>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 4 }]}>
                Any SDR servers you run, on this device or anywhere else. Visitors see the description and the server’s logo
                under your radio, here and on VibeSDR.net, and a tap opens that server.
              </Text>
              {otherRows.map((o, i) => {
                const why = otherServerRowWhy(o), t = otherServersOf([{ type: o.type, url: 'https://x' }])[0].type;
                return (
                  <View key={i} style={{ marginTop: 12, paddingTop: 12, borderTopWidth: 1, borderTopColor: C.border }} testID={`otherRow${i}`}>
                    <TouchableOpacity style={{ flexDirection: 'row', alignItems: 'center', gap: 10 }} accessibilityRole="button"
                      accessibilityLabel={`Server type: ${otherServerName(t)}. Change`} onPress={() => setOtherTypeFor(otherTypeFor === i ? -1 : i)}>
                      <Image source={SERVER_LOGOS[t]} style={{ width: 30, height: 30 }} />
                      <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1 }]}>{otherServerName(t)}</Text>
                      <Text style={{ color: C.textDim }}>{otherTypeFor === i ? '▲' : '▼'}</Text>
                    </TouchableOpacity>
                    {otherTypeFor === i && OTHER_SERVER_TYPES.map(([k, label]) => (
                      <OptRow key={k} C={C} F={F} active={t === k} label={label}
                        onPress={() => { setOtherRow(i, { type: k }); setOtherTypeFor(-1); }} />
                    ))}
                    <TextInput value={o.url} onChangeText={(v) => setOtherRow(i, { url: v })} placeholder="https://…" maxLength={300}
                      placeholderTextColor={C.placeholderDim} autoCapitalize="none" autoCorrect={false} keyboardType="url"
                      style={[styles.input, { marginTop: 8, color: C.text, fontFamily: F, borderColor: C.border }]} />
                    <TextInput value={o.desc} onChangeText={(v) => setOtherRow(i, { desc: v })} placeholder="What it serves — e.g. 0-30MHz RX888"
                      placeholderTextColor={C.placeholderDim} maxLength={80}
                      style={[styles.input, { marginTop: 8, color: C.text, fontFamily: F, borderColor: C.border }]} />
                    {!!why && <Text style={[styles.hint, { color: C.text, fontFamily: F, marginTop: 6 }]}>{why}</Text>}
                    <TouchableOpacity style={{ alignSelf: 'flex-start', paddingVertical: 8 }} accessibilityRole="button"
                      onPress={() => { setOtherRows((v) => v.filter((_, j) => j !== i)); setOtherTypeFor(-1); }}>
                      <Text style={{ color: C.textDim, fontFamily: F, textDecorationLine: 'underline' }}>Remove</Text>
                    </TouchableOpacity>
                  </View>
                );
              })}
              {otherRows.length < OTHER_SERVERS_MAX && (
                <TouchableOpacity testID="otherServersAdd" accessibilityRole="button"
                  style={{ marginTop: 12, borderWidth: 1, borderColor: C.border, borderRadius: 8, paddingVertical: 11, paddingHorizontal: 12 }}
                  onPress={() => { setOtherRows((v) => [...v, { type: 'ubersdr', url: '', desc: '' }]); setOtherTypeFor(-1); }}>
                  <Text style={{ color: C.text, fontFamily: F, textAlign: 'center' }}>+ Add link to your other online SDR servers</Text>
                </TouchableOpacity>
              )}
            </View>
  </>);
  const secBody_eibi = (<>
            {/* ★★ EiBi: the shortwave schedule, fetched from eibispace.de and handed to the shim so
                every client sees station names. It has always happened silently at start-up, which
                meant nobody could tell "no schedule" from "the phone had no signal that day". */}
            <View style={[styles.card, { borderColor: C.border }]}>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                {eibiMsg || 'The EiBi schedule names shortwave stations for every client. Downloaded '
                          + 'automatically when the server starts; refresh it here if you want the '
                          + 'newest season now.'}
              </Text>
              <TouchableOpacity onPress={onRefreshEibi} disabled={eibiBusy}
                style={[styles.regen, { borderColor: C.border, marginTop: 10, alignItems: 'center',
                                        opacity: eibiBusy ? 0.5 : 1 }]}>
                <Text style={{ color: C.key, fontFamily: F, fontSize: 13 }}>
                  {eibiBusy ? 'DOWNLOADING…' : 'DOWNLOAD NOW'}
                </Text>
              </TouchableOpacity>
            </View>
  </>);
  const secBody_name = (<>
            {/* ★★★ SDR DISPLAY NAME — the same card, the same words, as the Linux setup page (5.6.75),
                just above the Simple/Advanced toggle (Stuart, 2026-09-28). Kiko's S8 listed its radio
                as "Realtek RTL2838UHIDIR" in the directory with no way to change it. Display only:
                nothing is written to the hardware, and blank is exactly today's name. */}
            <View style={[styles.card, { borderColor: C.border }]}>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                Changes the displayed name of this SDR in the server and directory listings. This makes
                no changes to the hardware, and if left clear the default name obtained from the USB
                port will be used.
              </Text>
              <TextInput value={radioLabel} maxLength={60} autoCorrect={false}
                onChangeText={(v) => { setRadioLabel(v); AsyncStorage.setItem(K.radioLabel, v); }}
                placeholder="Default: the name obtained from the USB port" placeholderTextColor={C.placeholder}
                style={[styles.input, { marginTop: 8, color: C.text, fontFamily: F, borderColor: C.border }]} />
            </View>
  </>);
  const secBody_howUsed = (advanced && !isAudio) ? (<>
            {/* ★★★ IN ADVANCED, THIS QUESTION COMES FIRST BECAUSE IT DECIDES THE REST. A shared
                radio has a locked range and a listener count; a single-user one has neither and
                gets the allow/block lists instead. Asked last, as the web page once did, the
                owner answers questions the next answer makes irrelevant. */}
              <Text style={[styles.section, { color: C.section, fontFamily: F }]}>HOW WILL IT BE USED?</Text>
              <View style={{ flexDirection: 'row', gap: 8 }}>
                {/* ★★★ NAMED FOR WHAT ACTUALLY DIFFERS: whether the centre is pinned, and so
                    whether listeners share one dial or each get their own VFO. The old names
                    described a USER COUNT, which is the separate question below — and that made
                    the multi-listener UNLOCKED receiver (the FM-DX one) look like a third mode it
                    never was (Stuart, 2026-08-20). Same words as the browser's setup page. */}
                {([['single', 'Unlocked radio — one dial', 'It really retunes; 1 or many listeners'],
                   ['locked', 'Locked centre — own VFOs', 'You set the window, they tune inside it']] as const)
                  .map(([v, title, sub]) => (
                  <TouchableOpacity key={v}
                    onPress={() => { setRadioUse(v); AsyncStorage.setItem(K.radioUse, v); }}
                    style={[styles.card, { flex: 1, borderColor: radioUse === v ? C.keySelBorder : C.border,
                                           backgroundColor: radioUse === v ? C.keySelBg : 'transparent' }]}>
                    <Text style={{ color: radioUse === v ? C.keySel : C.key, fontFamily: F, fontSize: 13 }}>
                      {title}
                    </Text>
                    <Text style={[styles.hint, { color: radioUse === v ? C.textOnSel : C.textDim, fontFamily: F, marginTop: 4 }]}>{sub}</Text>
                  </TouchableOpacity>
                ))}
              </View>
  </>) : null;
  const secBody_fmDefaults = (!isAudio && !blockedModes.split(/[,;\s]+/).includes('wfm') && capsAllowSetting(radioCapsNow, 'fmDefaults')) ? (<>
            {/* ★★★ BROADCAST FM DEFAULTS — what a listener starts with in the audio menu's BROADCAST FM row, and whether the
                server remembers the last listener's or returns to these (vibe_fm_defaults.h; the browser's Setup page has
                the same card). Not on an Icom (it demodulates in the radio) or with WFM blocked: nothing to act on. */}
            <View style={[styles.card, { borderColor: C.border, marginBottom: 8 }]}>
              <Text style={{ color: C.text, fontFamily: F, fontSize: 13 }}>FM de-emphasis</Text>
              <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6, marginTop: 6 }}>
                {([[-1, 'By region'], [50, '50 µs'], [75, '75 µs'], [0, 'Off']] as const).map(([v, l]) => (
                  <TouchableOpacity key={v} onPress={() => setFmDef({ deemphUs: v })}
                    style={[styles.card, { paddingVertical: 6, paddingHorizontal: 10, marginBottom: 0,
                                           borderColor: fmDef.deemphUs === v ? C.keySelBorder : C.border,
                                           backgroundColor: fmDef.deemphUs === v ? C.keySelBg : 'transparent' }]}>
                    <Text style={{ color: fmDef.deemphUs === v ? C.keySel : C.key, fontFamily: F, fontSize: 13 }}>{l}</Text>
                  </TouchableOpacity>
                ))}
              </View>
              {fmDef.deemphUs === -1 && (
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                  75 µs in the Americas (ITU Region 2), 50 µs everywhere else — from the receiver's location.
                </Text>
              )}
              {/* ★★★ 12-12 no NR default (Stuart): the FM 'NR' left the listener's row (the NR slider runs G on FM stereo), so an
                  owner's ON would be a treatment listeners cannot turn off — the server ignores a saved one. */}
              {([['stereo', 'ST — stereo'], ['ims', 'IMS — multipath suppression'],
                 ['ceq', 'CEQ — channel equaliser'], ['autobw', 'AUTO BW — automatic bandwidth'], ['nb', 'NB — noise blanker']] as const)
                .map(([k, l]) => (
                <View key={k} style={{ flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', marginTop: 8 }}>
                  <Text style={{ color: C.text, fontFamily: F, fontSize: 13, flex: 1 }}>{l}</Text>
                  <Switch value={fmDef[k]} onValueChange={(v) => setFmDef({ [k]: v } as Partial<FmDefaults>)} />
                </View>
              ))}
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                Out of the box everything is on. Listeners can still change any of these for themselves.
              </Text>
              {([[false, 'Return to these defaults for each new listener'], [true, 'Remember the last listener\u2019s settings']] as const)
                .map(([v, l]) => (
                <TouchableOpacity key={String(v)} onPress={() => setFmDef({ remember: v })}
                  style={[styles.card, { marginTop: 8, marginBottom: 0, borderColor: fmDef.remember === v ? C.keySelBorder : C.border,
                                         backgroundColor: fmDef.remember === v ? C.keySelBg : 'transparent' }]}>
                  <Text style={{ color: fmDef.remember === v ? C.keySel : C.key, fontFamily: F, fontSize: 13 }}>{l}</Text>
                </TouchableOpacity>
              ))}
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                {fmPolicyWords(fmDef.remember, radioUseEff === 'locked' && maxUsers > 1, maxUsers > 1)}
              </Text>
            </View>
  </>) : null;
  const secBody_landing = (!isAudio) ? (<>
            {/* ★★ NOT ON AN ICOM: the server never tunes it (plan, decision 7) — a new listener hears wherever its
                owner left it — so a landing frequency would be a setting that does nothing. */}
            {/* ★★★ A DAB STATION AS THE LANDING — Stuart's words, 2026-09-28: "just above the entry for
                frequency and demod selector have a use DAB station as landing station? tap yes and then
                a block selector pops up and you choose a block … then next to that a quick station
                scan and then a selection box for the station". Only on a radio that can do DAB. */}
            {/* ★★ V12: ADS-B AS THE LANDING, and the keep-running box beneath it (Stuart, 2026-10-24: "a new connection
                instantly sees a list of planes and a full map"). Only where ADS-B can run on this radio. */}
            {/* ★★★ beta96 THE LANDING MAP AND ITS KEEP-RUNNING MODES (Stuart 11-26: "I thought I'd be able to set VDL2 as the
                Sony's background mode"). The Setup page's card, the same rule (utils/keepRun.ts): one mode at a time at an
                ordinary rate, the rest greyed WITH the reason; ACARS + VDL2 where the capture holds both. Picking VDL2 is the
                whole setup — the centre and every channel come from the mode. ADS-B (beta95's toggle) is one of its modes. */}
            {mapOffered && (
              <View style={[styles.card, { borderColor: mapLandOn ? C.keySelBorder : C.border, marginBottom: 8 }]}>
                <View style={{ flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between' }}>
                  <Text style={{ color: C.text, fontFamily: F, fontSize: 13, flex: 1 }}>
                    Start new listeners on a map?
                  </Text>
                  <Switch value={mapOn}
                    onValueChange={(v) => {
                      setMap(v, v ? mapModes : '');
                      if (v) setDabLanding(-1, 0, '');   // ★ one landing at a time
                    }} />
                </View>
                {mapOn && (<>
                  <View style={{ flexDirection: 'row', gap: 8, marginTop: 8 }}>
                    {([['avmar', 'Aviation & Maritime'], ['amateur', 'Amateur']] as [KeepMap, string][])
                      .filter(([m]) => keepFacts.avail.some((a) => a.hw && (a.id === 'ism') === (m === 'amateur')))
                      .map(([m, label]) => (
                        <TouchableOpacity key={m} onPress={() => setMap(true, '', false, m)}
                          style={[styles.card, { borderColor: mapWhich === m ? C.keySelBorder : C.border, paddingVertical: 6 }]}>
                          <Text style={{ color: mapWhich === m ? C.keySel : C.keyQuiet, fontFamily: F, fontSize: 12 }}>{label}</Text>
                        </TouchableOpacity>
                      ))}
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    Tick the mode the map opens in. The radio is set up from the mode itself {'\u2014'} VDL2 is every 25 kHz
                    channel from 136.700 to 136.975 MHz {'\u2014'} so there are no frequencies to type. EXIT takes a listener
                    to the frequency below.
                  </Text>
                  {rate > 0 && (
                    <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                      {keepFacts.comboOk ? `${keepRateWords(rate)} detected: one mode at a time, or ACARS & VDL2 together (this capture holds both).`
                                         : `${keepRateWords(rate)} detected: you can choose one of these modes.`}
                    </Text>
                  )}
                  {mapOffers.filter((o) => o.drawn).map((o, i, arr) => (
                    <React.Fragment key={o.id}>
                      {(i === 0 || arr[i - 1].group !== o.group) && (
                        <Text style={{ color: C.section, fontFamily: F, fontSize: 11, marginTop: 8 }}>{KEEP_GROUP_WORDS[o.group] ?? o.group}</Text>
                      )}
                      <View style={{ flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', marginTop: 4, opacity: o.enabled ? 1 : 0.5 }}>
                        <View style={{ flex: 1 }}>
                          <Text style={{ color: C.text, fontFamily: F, fontSize: 13 }}>{o.name}</Text>
                          {!!o.why && <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>{o.why}</Text>}
                        </View>
                        <Switch value={o.on} disabled={!o.enabled}
                          onValueChange={(v) => {
                            const cur = keepParse(mapModes);
                            // ★ ISM: the band from its own plan — 868 (MeshCore in Europe) where this radio has it, else 433, else the first
                            const tok = o.id !== 'ism' ? o.id : 'ism:' + ismDefault;   // ★★ worldwide: the region's own band first
                            const next = v ? [tok, ...cur.filter((x) => keepBase(x) !== o.id)] : cur.filter((x) => keepBase(x) !== o.id);
                            const g = keepGate(keepFacts.avail, keepFacts.comboOk, keepFacts.comboWhy, rate, next, mapWhich);
                            setMap(true, g.filter((x) => x.on).map((x) => x.tok).join(','));
                          }} />
                      </View>
                      {o.id === 'ism' && o.on && (
                        <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6, marginTop: 4, marginLeft: 12 }}>
                          {ismOrder.map(({ id: b, own }) => (
                            <TouchableOpacity key={b} onPress={() => setMap(true, 'ism:' + b)}
                              style={[styles.card, { borderColor: o.tok === 'ism:' + b ? C.keySelBorder : C.border, paddingVertical: 4, opacity: own || !ismOwn.length ? 1 : 0.75 }]}>
                              <Text style={{ color: o.tok === 'ism:' + b ? C.keySel : C.keyQuiet, fontFamily: F, fontSize: 12 }}>{BG_ISM_WORDS[b] ?? b + ' MHz'}</Text>
                            </TouchableOpacity>
                          ))}
                        </View>
                      )}
                    </React.Fragment>
                  ))}
                  {/* ★★★ b96-bgsplit keep-running is BACKGROUND DECODING now (its own section, below) — say how the two meet */}
                  {mapChosen.length > 0 && (
                    <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 10 }]}>
                      {bgChosen.join(',') === mapChosen.join(',')
                        ? `${keepName(mapChosen, BG_ISM_WORDS)} is also this radio's background decoding, so a new listener finds the map already populated.`
                        : bgChosen.length
                          ? `While nobody is connected this radio runs ${keepName(bgChosen, BG_ISM_WORDS)} (BACKGROUND DECODING, below); the first listener pauses it and lands here in ${keepName(mapChosen, BG_ISM_WORDS)}. What it stored stays on the map.`
                          : `To have the map populated before anybody arrives, choose ${keepName(mapChosen, BG_ISM_WORDS)} under BACKGROUND DECODING, below.`}
                    </Text>
                  )}
                </>)}
              </View>
            )}
            {mapLost && !isAudio && (
              <Text style={[styles.hint, { color: C.warn, fontFamily: F, marginBottom: 8 }]}>
                {`This radio cannot run ${keepName(keepParse(mapModes))} with these settings, so it will not be the landing \u2014 listeners will start on ${plainLandingWords()} instead.`}
              </Text>
            )}
            {/* ★★ V12 beta94 THE ADS-B RANGE OUTLINE — only while the server runs and has one (an older engine answers 404),
                on a radio that can reach 1090 MHz (AGENTS.md). The window it is drawn over and RESET, confirmed. */}
            {running && adsbRange && !!radio && radio.driver !== 'airspyhf' && !isAudio && (
              <View style={[styles.card, { borderColor: C.border, marginBottom: 8 }]}>
                <Text style={{ color: C.text, fontFamily: F, fontSize: 13 }}>ADS-B range outline</Text>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                  {adsbRangeLine(adsbRange, Date.now() / 1000)}
                </Text>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>Drawn over</Text>
                <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6, marginTop: 4 }}>
                  {([[7, '7 days'], [30, '30 days'], [90, '90 days'], [0, 'All time']] as const).map(([d, l]) => (
                    <TouchableOpacity key={d} disabled={adsbRangeBusy} accessibilityRole="button" accessibilityState={{ selected: adsbRange.window === d }}
                      style={{ borderWidth: 1, borderRadius: 6, paddingHorizontal: 10, paddingVertical: 5,
                               borderColor: adsbRange.window === d ? C.keySelBorder : C.border }}
                      onPress={() => { if (adsbRange.window !== d) void adsbRangePost(`window=${d}`); }}>
                      <Text style={{ color: adsbRange.window === d ? C.text : C.textDim, fontFamily: F, fontSize: 12 }}>{l}</Text>
                    </TouchableOpacity>
                  ))}
                </View>
                <TouchableOpacity disabled={adsbRangeBusy} accessibilityRole="button"
                  style={{ alignSelf: 'flex-start', borderWidth: 1, borderColor: C.border, borderRadius: 6, paddingHorizontal: 12, paddingVertical: 6, marginTop: 10 }}
                  onPress={() => Alert.alert('Reset range outline',
                    `Clear the range outline for ${radioLabel.trim() || 'this radio'}? It starts again from the next aircraft heard.`,
                    [{ text: 'Cancel', style: 'cancel' }, { text: 'Reset', style: 'destructive', onPress: () => void adsbRangePost('reset=1') }])}>
                  <Text style={{ color: C.text, fontFamily: F, fontSize: 12 }}>Reset range outline</Text>
                </TouchableOpacity>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                  The map's RANGE outline: the furthest aircraft heard on each bearing over that many days, so one day's
                  exceptional range fades out again. The furthest catch ever is kept until you reset it.
                </Text>
              </View>
            )}
            {mapLandOn && (
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 6 }]}>
                {adsbLandOn ? 'EXIT ADS-B goes here, and listeners start here whenever ADS-B cannot be opened:'
                            : 'EXIT goes here, and listeners start here whenever the map\u2019s mode cannot be opened:'}
              </Text>
            )}
            {dabLandOffered && (
              <View style={[styles.card, { borderColor: dabLandOn ? C.keySelBorder : C.border, marginBottom: 8 }]}>
                <View style={{ flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between' }}>
                  <Text style={{ color: C.text, fontFamily: F, fontSize: 13, flex: 1 }}>
                    Use a DAB station as the landing station?
                  </Text>
                  <Switch value={dabLandOn}
                    onValueChange={(v) => {
                      setDabScanMsg(''); setDabLandNote('');
                      if (!v) { setDabLanding(-1, 0, ''); return; }
                      const i12b = dabBlocks.findIndex((b) => b.name === '12B');
                      setDabLanding(i12b >= 0 ? i12b : 0, 0, '');
                    }} />
                </View>
                {dabLandOn && (<>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 10 }]}>Block</Text>
                  <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6, marginTop: 6 }}>
                    {dabBlocks.map((b, i) => (
                      <TouchableOpacity key={b.name}
                        onPress={() => { if (i !== landingDabCh) { setDabLanding(i, 0, ''); setDabScanMsg(''); } }}
                        style={{ paddingVertical: 6, paddingHorizontal: 9, borderRadius: 6, borderWidth: 1,
                                 borderColor: i === landingDabCh ? C.keySelBorder : C.border,
                                 backgroundColor: i === landingDabCh ? C.keySelBg : 'transparent' }}>
                        <Text style={{ color: i === landingDabCh ? C.keySel : C.keyQuiet, fontFamily: F, fontSize: 12 }}>
                          {b.name}
                        </Text>
                      </TouchableOpacity>
                    ))}
                  </View>
                  <TouchableOpacity onPress={() => { void runDabScan(); }} disabled={dabScanBusy}
                    style={[styles.regen, { borderColor: C.border, marginTop: 10, alignItems: 'center',
                                            opacity: dabScanBusy ? 0.5 : 1 }]}>
                    <Text style={{ color: C.key, fontFamily: F, fontSize: 13 }}>
                      {dabScanBusy ? `SCANNING ${dabBlocks[landingDabCh]?.name ?? ''}… ${dabScanSecs} s`
                                   : `QUICK STATION SCAN — ${dabBlocks[landingDabCh]?.name ?? ''}`}
                    </Text>
                  </TouchableOpacity>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                    {dabScanBusy
                      ? (dabScanStage ? `${dabScanStage.charAt(0).toUpperCase()}${dabScanStage.slice(1)}\u2026 ` : '')
                        + 'The radio is started for the scan, locks onto the multiplex in a few seconds, then '
                        // ★★ The number shown is the number ENFORCED — see DAB_SCAN_LIMIT_S (2026-10-06).
                        + `the station names arrive. Gives up after ${DAB_SCAN_LIMIT_S} s.`
                      : dabScanMsg || 'Tunes the radio to this block for a few seconds and lists its stations.'}
                  </Text>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 10 }]}>Station</Text>
                  <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6, marginTop: 6 }}>
                    {[{ sid: 0, label: 'No station — listeners choose from the list' },
                      ...(landingDabSid > 0 && !(dabStations[landingDabCh] || []).some((x) => x.sid === landingDabSid)
                          ? [{ sid: landingDabSid, label: landingDabSvc || `Service ${landingDabSid.toString(16).toUpperCase()}` }]
                          : []),
                      ...(dabStations[landingDabCh] || [])].map((st) => (
                      <TouchableOpacity key={st.sid}
                        onPress={() => setDabLanding(landingDabCh, st.sid, st.sid > 0 ? st.label : '')}
                        style={{ paddingVertical: 6, paddingHorizontal: 10, borderRadius: 6, borderWidth: 1,
                                 borderColor: st.sid === landingDabSid ? C.selected : C.border,
                                 backgroundColor: st.sid === landingDabSid ? C.selectedBg : 'transparent' }}>
                        <Text style={{ color: st.sid === landingDabSid ? C.selected : C.keyQuiet, fontFamily: F, fontSize: 12 }}>
                          {st.label}
                        </Text>
                      </TouchableOpacity>
                    ))}
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    A new listener is put straight onto this station. DAB takes a few seconds to lock
                    onto a multiplex, so they hear it shortly after they arrive. Where several people
                    share one dial it keeps whatever it was left on, but after the server restarts
                    the first listener always starts here.
                  </Text>
                </>)}
              </View>
            )}
            {!!dabLandNote && (
              <Text style={[styles.hint, { color: C.warn, fontFamily: F, marginBottom: 8 }]}>{dabLandNote}</Text>
            )}
            {/* ★★ V12 THE DAB BAND SCAN, FOR THE OWNER (Stuart, 2026-10-26: "DAB scan I will add for initial setup") — the
                Setup page's words. The engine walks every Band III block (dabBandScanRun); here the radio is opened for
                it on a private loopback engine (the server is stopped while this screen shows), as the quick scan does. */}
            {dabBandOffered && (() => {
              const s = dabBand, running = dabBandBusy;
              const found = (s?.found ?? []).slice().sort((a, b) => a.channel - b.channel);
              const ens = found.length, st = found.reduce((a, h) => a + (h.services || []).length, 0);
              const pl = (n: number, w: string) => n + ' ' + (n === 1 ? w : w === 'multiplex' ? 'multiplexes' : w + 's');
              const msg = !s
                ? 'Steps through all 41 Band III blocks (about two minutes, longer for each multiplex found) while nobody is '
                  + 'listening, and adds every station found to this server’s bookmarks.'
                : s.error ? 'Scan not started: ' + s.error
                : running ? (s.total ? `Scanning ${s.done} / ${s.total} blocks${s.current ? ' · ' + s.current : ''}` : 'Starting the radio for the scan…')
                    + (ens ? ` — ${pl(ens, 'multiplex')} so far` : '')
                : s.finished ? (s.cancelled ? `Scan stopped at ${s.done} / ${s.total}${s.why ? ' (' + s.why.replace(/^stopped — /, '') + ')' : ''} — ` : '')
                    + (ens ? `${pl(ens, 'multiplex')}, ${pl(st, 'station')} — ${pl(s.added || 0, 'station')} added to bookmarks.`
                           : (s.cancelled ? 'nothing found yet.' : `No DAB found on any of the ${s.total} blocks. Check the aerial is up and connected.`))
                : (s.why || '');
              return (
                <View style={[styles.card, { borderColor: C.border, marginBottom: 8 }]}>
                  <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
                    <Text style={{ color: C.text, fontFamily: F, fontSize: 13, flex: 1 }}>Find the DAB multiplexes this aerial hears</Text>
                    <TouchableOpacity onPress={() => { void runDabBandScan(); }} disabled={running || dabScanBusy}
                      style={[styles.regen, { borderColor: C.border, opacity: running || dabScanBusy ? 0.5 : 1 }]}>
                      <Text style={{ color: C.key, fontFamily: F, fontSize: 13 }}>Scan all DAB blocks</Text>
                    </TouchableOpacity>
                    {running && (
                      <TouchableOpacity onPress={() => { void dabBandScanCancel(); }}
                        style={[styles.regen, { borderColor: C.border }]}>
                        <Text style={{ color: C.key, fontFamily: F, fontSize: 13 }}>Cancel</Text>
                      </TouchableOpacity>
                    )}
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>{msg}</Text>
                  {found.map((h) => {
                    const word = h.fib > 0.9 ? 'STRONG' : h.fib > 0.6 ? 'GOOD' : 'WEAK';
                    return (
                      <View key={h.channel} style={{ borderTopWidth: 1, borderTopColor: C.border, paddingTop: 6, gap: 3 }}>
                        <Text style={{ color: C.text, fontFamily: F, fontSize: 13 }}>
                          {`${h.block}  ${h.ensemble || 'Unnamed multiplex'}  · ${(h.hz / 1e6).toFixed(3)} MHz · ${pl((h.services || []).length, 'station')} · ${word}`}
                        </Text>
                        {!!(h.services || []).length && (
                          <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 0 }]}>
                            {h.services.map((v) => v.label).join(' · ')}
                          </Text>
                        )}
                        {dabLandOn && !running && (
                          <TouchableOpacity onPress={() => { setDabLanding(h.channel, 0, ''); setDabScanMsg(''); }}
                            style={[styles.regen, { borderColor: h.channel === landingDabCh ? C.keySelBorder : C.border, marginLeft: 0, alignSelf: 'flex-start' }]}>
                            <Text style={{ color: h.channel === landingDabCh ? C.keySel : C.key, fontFamily: F, fontSize: 12 }}>
                              {`Use ${h.block} as the landing block`}
                            </Text>
                          </TouchableOpacity>
                        )}
                      </View>
                    );
                  })}
                </View>
              );
            })()}
            {!dabLandOffered && landingDabCh >= 0 && !dabBlockedNow(blockedModes) && (
              <Text style={[styles.hint, { color: C.warn, fontFamily: F, marginBottom: 8 }]}>
                {`This radio cannot reach DAB with these settings, so its DAB landing station will not be used \u2014 listeners will start on ${plainLandingWords()} instead.`}
              </Text>
            )}
            {dabLandOn && (
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 6 }]}>
                If the DAB station cannot be opened, listeners start here instead:
              </Text>
            )}
            <View style={{ flexDirection: 'row', gap: 8, alignItems: 'center', opacity: dabLandOn ? 0.55 : 1 }}>
              <TextInput value={landingHz ? String(Math.round(landingHz / 1000)) : ''}
                onChangeText={(v) => { const hz = Math.round((Number(v.replace(/[^0-9.]/g, '')) || 0) * 1000);
                                       setLandingHz(hz); AsyncStorage.setItem(K.landingHz, String(hz)); }}
                placeholder="kHz — blank leaves it to the server" placeholderTextColor={C.placeholder}
                keyboardType="numeric"
                style={[styles.input, { color: C.text, borderColor: C.border, fontFamily: F, flex: 1 }]} />
            </View>
            <View style={{ flexDirection: 'row', gap: 8, marginTop: 8, flexWrap: 'wrap', opacity: dabLandOn ? 0.55 : 1 }}>
              {(['wfm', 'nfm', 'am', 'usb', 'lsb'] as const).map(m => (
                <TouchableOpacity key={m}
                  onPress={() => { setLandingMode(m); AsyncStorage.setItem(K.landingMode, m); }}
                  style={[styles.card, { borderColor: landingMode === m ? C.keySelBorder : C.border,
                                         backgroundColor: landingMode === m ? C.keySelBg : 'transparent',
                                         paddingVertical: 8, paddingHorizontal: 12 }]}>
                  <Text style={{ color: landingMode === m ? C.keySel : C.keyQuiet, fontFamily: F, fontSize: 12 }}>
                    {m.toUpperCase()}
                  </Text>
                </TouchableOpacity>
              ))}
            </View>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              Where a listener is tuned when they first open the page. Their browser remembers where
              they were after that, so this mostly affects first-time visitors.
            </Text>
  </>) : null;
  const secBody_hardware = (<>
            {isIcom ? icomSetupBlock : isTef ? tefSetupBlock : isRtl ? (<>
            {/* ★★★ THE GAIN THE RADIO STARTS AT, and returns to when the last listener leaves.
                It was buried in Advanced beside the gain LIMITS, which is a different idea —
                limits are what a listener may not exceed, this is where the radio sits by default.
                Simple mode needs it more than Advanced does: set it here and the receiver is right
                the moment it goes live, with no client attached to fix it afterwards.
                ★ One control, one value — it was not duplicated into Advanced, because two fields
                  writing one setting is how they end up disagreeing. */}
            {/* ★★★ A SLIDER, NOT A TYPING BOX. Tuner gain is not a continuous number — an R820T
                offers 29 fixed steps and nothing between them — so a text field invites a value
                the radio cannot take and then silently snaps it somewhere else. The same mistake
                was made on the Pi's setup page and fixed there for the same reason (Stuart,
                2026-08-17: "we had this issue before on the Pi").
                ★★ GainSlider is the control the hardware panel already uses: it snaps to the
                   supported list, shows the value, and owns the AUTO position — so the server
                   screen and the listener's panel behave identically rather than being two
                   different ideas of the same setting. */}
            <GainSlider ink={tokens ? gainSliderInk(tokens) : undefined}
              gains={RTL_GAINS}
              gainTenthDb={restGain < 0 ? 157 : restGain}
              auto={restGain < 0}
              onAuto={(a) => { const v = a ? -1 : 157;
                               setRestGain(v); AsyncStorage.setItem(K.restGain, String(v)); }}
              onGain={(t) => { setRestGain(t); AsyncStorage.setItem(K.restGain, String(t)); }}
              modeButtons={false}
              label="STARTING GAIN" />
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              {rtlAgc
                ? 'Where the AGC starts. It moves up and down from here as the band demands.'
                : 'Where the radio sits before anyone connects, and where it returns when they leave — '
                  + 'so somebody who winds it up does not leave it up for the next person.'}
            </Text>

            {/* ★★★ ONE SLIDER, TWO MEANINGS — Stuart, 2026-08-21: "the current return to/starting
                gain slider applies in manual mode and with overload protection on it raises and
                lowers to the gain a listener sets at the time, in AGC mode that same slider just
                becomes the starting gain and the AGC will either increase or decrease as it sees
                fit." So the slider above never moves; only what it MEANS changes, and the hint
                changes with it.
                ★★ The dongle is the only radio that needs any of this: the Airspy HF+ and the
                   SDRplay have their own AGC and their own lock. */}

            <View style={[styles.rowBetween, { marginTop: 12 }]}>
              <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                VibeAGC
              </Text>
              <Switch value={rtlAgc} onValueChange={setRtlAgc}
                trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
            </View>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              VibeAGC — VibeSDR's own AGC for RTL-SDR. Lets the radio use its whole gain range, starting
              from the figure above: it measures how close the signal is to overloading the
              converter and moves the tuner a step at a time.{'\n\n'}
              This is NOT the dongle's built-in AGC — that one is unreliable and known broken on
              the RTL-SDR Blog v4, and VibeServer never uses it. Anything you have read about RTL
              automatic gain being no good is about the hardware one, not this.
            </Text>

            {/* ★★★ THE LOCK BELONGS UNDER THE THING IT LOCKS. It lived in GAIN LIMITS, in Advanced,
                which is a different subject entirely — an owner who had just switched the AGC on
                had no reason to look there, and the two settings only make sense read together.
                Stuart, 2026-08-21: "it should be on with the ability to lock it on underneath it."
                ★★ It only means anything while the AGC is ON, so it is disabled and dimmed when it
                   is off rather than offered as a switch that governs nothing — the same rule as
                   everywhere else here. */}
            <View style={[styles.rowBetween, { marginTop: 12, opacity: rtlAgc ? 1 : 0.4 }]}>
              <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                Lock VibeAGC on
              </Text>
              <Switch value={agcLock && rtlAgc} disabled={!rtlAgc}
                onValueChange={(v) => { setAgcLock(v); AsyncStorage.setItem(K.agcLock, v ? '1' : '0'); }}
                trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
            </View>
            {/* ★★ THE OTHER SETTING AN OWNER SETS ONCE AND EXPECTS TO STAY SET, and the phone's
                   half of the web setup page's "IF filter follows the zoom" — the two GUIs are
                   meant to offer the same things (see memory/android_server_gui_parity). RTL only:
                   the R820T has a real IF filter and the other radios have nothing like it. */}
            <View style={[styles.rowBetween, { marginTop: 12 }]}>
              <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                IF filter follows the zoom
              </Text>
              <Switch value={tunerBwAuto}
                onValueChange={(v) => { setTunerBwAuto(v); AsyncStorage.setItem(K.tunerBwAuto, v ? '1' : '0'); }}
                trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
            </View>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              The tuner has a real IF filter, and it is the only selectivity ahead of the mixer.
              Narrowing it as somebody zooms into a station keeps strong neighbours out of the
              front end, where cross-modulation is made — it widens again automatically when they
              zoom out. Only for a free-tuning receiver: on a locked-frequency one you choose
              selectivity with the sample rate instead, once, at setup.
            </Text>
            {/* ★★ THE FRONT END — the same controls the browser setup page has (parity pass,
                   2026-09-17). Direct sampling and ppm are RTL things; a converter can sit in front
                   of any radio. Wording follows the setup page so the two GUIs read as one server. */}
            {isRtl && (<>
              <Text style={[styles.section, { color: C.section, fontFamily: F, marginTop: 16 }]}>DIRECT SAMPLING (HF)</Text>
              <View style={[styles.rowBetween, { marginTop: 8 }]}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                  Automatic Direct Sampling for HF
                </Text>
                <Switch value={autoDs}
                  onValueChange={(v) => { setAutoDs(v); AsyncStorage.setItem(K.autoDs, v ? '1' : '0'); }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              {autoDs && (
                <TextInput value={autoDsMhz} onChangeText={(t) => { setAutoDsMhz(t); AsyncStorage.setItem(K.autoDsMhz, t); }}
                  placeholder="Switch below (MHz) — 24" placeholderTextColor={C.placeholderDim} keyboardType="numeric"
                  style={[styles.input, { color: C.text, fontFamily: F, borderColor: C.border, marginTop: 8 }]} />
              )}
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                Below the switch-over the tuner is bypassed and the ADC samples HF directly (Q branch);
                above it the tuner is back. An RTL-SDR Blog V4 has its own up-converter and hears HF
                through the tuner with gain control, so it does not need this. Or pick a fixed branch:
              </Text>
              <View style={{ flexDirection: 'row', gap: 8, marginTop: 8 }}>
                {(['off', 'i', 'q'] as const).map((m) => (
                  <TouchableOpacity key={m} onPress={() => { setDirectSampling(m); AsyncStorage.setItem(K.directSampling, m); }}
                    style={[styles.chip, { borderColor: directSampling === m ? C.keyBorderAct : C.border }]}>
                    <Text style={{ color: directSampling === m ? C.keyAct : C.keyQuiet, fontFamily: F, fontSize: 12 }}>
                      {m === 'off' ? 'Leave alone' : m === 'i' ? 'I branch' : 'Q branch'}
                    </Text>
                  </TouchableOpacity>
                ))}
              </View>
            </>)}
            {/* ★ ppm on an RSP too — the engine applies it there (SdrplaySource::setPpm); only direct sampling is RTL's. */}
            {(isRtl || isRsp) && (<>
              <Text style={[styles.section, { color: C.section, fontFamily: F, marginTop: 16 }]}>FREQUENCY CORRECTION</Text>
              <TextInput value={ppm} onChangeText={(t) => { setPpm(t); AsyncStorage.setItem(K.ppm, t); }}
                placeholder="ppm — 0 for a TCXO dongle" placeholderTextColor={C.placeholderDim} keyboardType="numbers-and-punctuation"
                style={[styles.input, { color: C.text, fontFamily: F, borderColor: C.border, marginTop: 8 }]} />
            </>)}
            {hasHwSetup && (<>
              <Text style={[styles.section, { color: C.section, fontFamily: F, marginTop: 16 }]}>CONVERTER IN FRONT OF THE RADIO</Text>
              <TextInput value={convOffsetMhz} onChangeText={(t) => { setConvOffsetMhz(t); AsyncStorage.setItem(K.convOffsetMhz, t); }}
                placeholder="Offset (MHz) — e.g. 125 for an HF up-converter; blank = none" placeholderTextColor={C.placeholderDim} keyboardType="numbers-and-punctuation"
                style={[styles.input, { color: C.text, fontFamily: F, borderColor: C.border, marginTop: 8 }]} />
              <View style={{ flexDirection: 'row', gap: 8 }}>
                <TextInput value={convLoMhz} onChangeText={(t) => { setConvLoMhz(t); AsyncStorage.setItem(K.convLoMhz, t); }}
                  placeholder="Passes from (MHz)" placeholderTextColor={C.placeholderDim} keyboardType="numeric"
                  style={[styles.input, { color: C.text, fontFamily: F, borderColor: C.border, marginTop: 8, flex: 1 }]} />
                <TextInput value={convHiMhz} onChangeText={(t) => { setConvHiMhz(t); AsyncStorage.setItem(K.convHiMhz, t); }}
                  placeholder="to (MHz)" placeholderTextColor={C.placeholderDim} keyboardType="numeric"
                  style={[styles.input, { color: C.text, fontFamily: F, borderColor: C.border, marginTop: 8, flex: 1 }]} />
              </View>
              <View style={[styles.rowBetween, { marginTop: 8 }]}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                  This is a down-converter (an LNB or transverter block)
                </Text>
                <Switch value={convDown}
                  onValueChange={(v) => { setConvDown(v); AsyncStorage.setItem(K.convDown, v ? '1' : '0'); }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                The dial then shows the real frequency and the converter's range is what listeners can tune.
                A converter and automatic direct sampling are two different ways to reach HF and will fight — use one.
              </Text>
            </>)}
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              {rtlAgc
                ? 'Listeners get the AGC already on and can leave it on, but cannot switch it off '
                  + '— the same promise the SDRplay and Airspy locks have always kept. Without '
                  + 'this, any listener can turn it off and set their own gain, which on a shared '
                  + 'receiver changes it for everybody.'
                : 'Turn the AGC on above to lock it.'}
            </Text>
            </>) : (
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 12 }]}>
                {isAhf
                  ? 'The Airspy HF+ sets its own gain and its AGC stays on, so there is no starting '
                    + 'gain to choose and nothing to lock. It has no tuner IF filter either — '
                    + 'selectivity comes from the sample rate.'
                  /* ★ The R2 / Mini fell through to the HackRF's sentence below — "else means
                   *   dongle", in prose. Its gain is its own, and lives in the hardware panel. */
                  /* ★★ And the RSP, which fell through to the HackRF's sentence too (2026-10-22). */
                  : isRsp
                  ? 'The RSP\'s gain is two stages — an RF (LNA) state and an IF gain reduction — run by '
                    + 'SDRplay\'s own IF AGC with the RF stage following it. A listener sets them, and the '
                    + 'RSP\'s notch filters, aerial socket and other front-end switches, from the hardware '
                    + 'panel while listening; each appears only on the models that have it.'
                  : radio?.driver === 'airspy'
                  ? 'The Airspy R2 / Mini sets its gain from the hardware panel: Linear or Sensitive '
                    + 'move one preset position (0–21) along that curve, and Free sets the LNA, mixer '
                    + 'and VGA by hand with the radio\'s own AGC on the first two. VibeAGC is for '
                    + 'RTL-SDR only, and there is no tuner IF filter to follow the zoom.'
                  : 'The HackRF has no AGC at all — its gain is two manual stages (LNA and VGA) that '
                    + 'a listener sets from the hardware panel, so there is no starting gain, no '
                    + 'AGC to lock, and no tuner IF filter to follow the zoom.'}
              </Text>
            )}

            {radioUseEff !== 'locked' && !isAudio && rateBlock}

            {/* ★★★ HARDWARE, AND ONLY WHERE THERE IS ANY. See isAhf: the HF+ has no rate to choose,
                no bias-T and a locked AGC, so it gets a sentence instead of a panel of dead
                switches. */}
            {hasBiasT ? (<>
              <Text style={[styles.section, { color: C.section, fontFamily: F }]}>BIAS-T</Text>
              <TouchableOpacity onPress={() => { const v = !biasT; setBiasT(v);
                                                 AsyncStorage.setItem(K.biasT, v ? '1' : '0'); }}
                style={[styles.card, { borderColor: biasT ? C.keySelBorder : C.border,
                                       backgroundColor: biasT ? C.keySelBg : 'transparent' }]}>
                <Text style={{ color: biasT ? C.keySel : C.key, fontFamily: F, fontSize: 14 }}>
                  {biasT ? 'ON — DC on the feedline' : 'OFF'}
                </Text>
              </TouchableOpacity>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                Powers an antenna amplifier or an active loop. Leave it off for anything else — DC
                into the wrong antenna can damage it.
              </Text>
            </>) : isAhf ? (
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                The Airspy HF+ has nothing to set up here — one fixed sample rate, no bias-T, and
                its AGC stays on.
              </Text>
            ) : null /* ★ an RSP1: simply no bias-T, and nothing to say about it */}

            {/* ★★★ THE SDRplay CARD (Stuart, 2026-11-04: "since SDRPlay is now on android all the sdrplay settings need
                porting over") — the Setup page's, in its order and words, VibeAGC included (components/RspSetupCard).
                Drawn ONLY for an RSP (AGENTS.md: a control for one radio is not drawn on the others), and inside it each
                row only on the models that have it (rspCaps — the radio's own hwinfo answer once it has served, else its
                model from the USB name). VibeServerBoot applies all of it on every start (setRspFrontEnd). */}
            {radio?.driver === 'sdrplay' && (<>
              <Text style={[styles.section, { color: C.section, fontFamily: F }]}>SDRPLAY</Text>
              <View style={[styles.card, { borderColor: C.border }]}>
                <RspSetupCard C={C} F={F} card={rspCard} onChange={onRspCard} caps={rspCapsNow}
                  vibeAgc={rspVibeAgc} onVibeAgc={(v) => { setRspVibeAgc(v); AsyncStorage.setItem(K.rspVibeAgc, String(v)); }} />
              </View>
            </>)}
            {/* ★★ THE AIRSPY HF+'s CALIBRATION in parts per BILLION (RadioConfig::ppb) — the Setup page's "Calibration (ppb)",
                drawn only for an HF+ (the only radio calibrated that way). 0 = the radio's own. */}
            {radio?.driver === 'airspyhf' && (<>
              <Text style={[styles.section, { color: C.section, fontFamily: F }]}>CALIBRATION (PPB)</Text>
              <TextInput value={ppbText}
                onChangeText={(t) => {
                  const clean = t.replace(/[^0-9-]/g, '').replace(/(?!^)-/g, '').slice(0, 7);
                  setPpbText(clean); AsyncStorage.setItem(K.ppb, clean);
                }}
                keyboardType="numbers-and-punctuation" placeholder="0" placeholderTextColor={C.placeholderDim}
                style={[styles.input, { color: C.text, borderColor: C.border, fontFamily: F, width: 140 }]} />
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                The Airspy HF+ is calibrated in parts per BILLION. 0 unless you have measured it.
              </Text>
            </>)}

  </>);
  /* ★★ b100 (Stuart 11-30: "inpulse noise blanker goes to hardware along with brodcast FM defaults") its own section in
   *  HARDWARE & DISPLAY, beside the FM defaults — the Setup page's #nbCard. */
  /* ★★ b100 LISTENER OPTIONS (Stuart 11-30): the time limit and VFO A/B in one section (the phone's PIN is the server's,
   *  under Admin password and PIN). VFO A/B moved here from the listener count. */
  const secBody_vfoB = (!isAudio && capsAllowSetting(radioCapsNow, 'vfoB')) ? (<>
                {/* ★★ V12 VFO A/B — the owner's switch, in LISTENER OPTIONS (b100); a VFO B takes a listener's place.
                    ★ Not on an Icom (one physical receiver — watchAvailable) nor wherever the caps say no (vibe_radio_caps.h). */}
                {!isAudio && capsAllowSetting(radioCapsNow, 'vfoB') && (
                <OptRow C={C} F={F} active={vfoB}
                  label="Let listeners use VFO A/B"
                  hint={'A second frequency on the radio, heard at the same time (lower in the left ear, higher in the right). '
                    + 'Each VFO B costs about one more listener\u2019s processing, and with a listener limit it takes a listener\u2019s '
                    + 'place — it gives way when somebody new arrives.\n\nBandwidth: a listener who records both VFOs at once is sent '
                    + 'two extra stereo audio streams of up to 96 kbit/s each, on top of the one they are listening to \u2014 for as long '
                    + 'as VFO A/B is on if they keep the record buffer on. If this '
                    + 'server\u2019s upload is limited, switch VFO A/B off.'}
                  onPress={() => { const v = !vfoB; setVfoB(v); AsyncStorage.setItem(K.vfoB, v ? '1' : '0'); }} />
                )}
  </>) : null;
  const secBody_nb = (!isAudio && capsAllowSetting(radioCapsNow, 'nbWide')) ? (<>
            {/* ★★ THE WIDE IMPULSE BLANKER (RadioConfig::nbWide: 0 off, 1 auto below 30 MHz — the default, 2 on), the Setup
                page's words. VibeServerBoot has always applied cfg "nbWide"; the screen never sent it, so every phone ran
                the default. Not on an Icom: it blanks the IQ capture, which an Icom does not send (AGENTS.md). */}
            
              {([[0, 'Off'], [1, 'Auto (below 30 MHz)'], [2, 'On']] as const).map(([v, label]) => (
                <OptRow key={v} C={C} F={F} active={nbWide === v} label={label}
                  onPress={() => { setNbWide(v); AsyncStorage.setItem(K.nbWide, String(v)); }} />
              ))}
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                Blanks impulse noise {'—'} distant lightning, power-line hash, ignition, switch-mode supplies {'—'} on
                the whole capture, before the waterfall and before any listener{'’'}s channel, so everybody benefits at
                once. Impulses are microseconds long and wideband, which is why this works far better here than after a
                channel filter has smeared them. On a clean signal it blanks nothing. Auto engages it only when the radio is
                below 30 MHz: on a strong VHF broadcast band a blanker trades clicks for damage. Each listener also has their
                own blanker on their own channel, in the audio menu.
              </Text>
  </>) : null;
  const secBody_timeLimit = (<>
            {/* ★★ TIME LIMIT — only earns its place on a PUBLIC receiver. */}
            {([[0, 'Unlimited'], [15, '15 minutes'], [30, '30 minutes'],
               [60, '1 hour'], [120, '2 hours']] as const).map(([v, label]) => (
              <OptRow key={v} C={C} F={F} active={limitMin === v} label={label}
                onPress={() => { setLimitMin(v); AsyncStorage.setItem(K.limitMin, String(v));
                                 if (runningRef.current) setVibeServerSessionLimit(v); }} />
            ))}
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              For a receiver you have put on the internet. This server serves ONE listener at a
              time, so without a limit the first person to connect can hold it all evening and
              everyone else just sees IN USE.{'\n\n'}
              A listener is warned at two minutes and again at thirty seconds, then disconnected
              with an explanation. Their address is then held off for two minutes — otherwise
              their client would simply reconnect and carry on, and the limit would achieve
              nothing.{'\n\n'}
              You are not affected: listening on this device is exempt, and so is any session
              unlocked with the admin password. Leave it Unlimited for a private receiver.
            </Text>

            {/* ★★ WHAT THE LIMIT MEANS. Offered in BOTH modes, because a private receiver with a
                limit wants the same choice: soft turns the number into a guarantee rather than a
                deadline — you keep the radio past it until somebody else wants it, then get a few
                seconds' notice. Hard is what a limit has always meant here and stays the default. */}
            {limitMin > 0 && (
              <View style={{ flexDirection: 'row', gap: 8, marginTop: 10 }}>
                {([false, true] as const).map(v => (
                  <TouchableOpacity key={String(v)} onPress={() => setLimitSoft(v)}
                    style={[styles.card, { flex: 1, borderColor: limitSoft === v ? C.keySelBorder : C.border,
                                           backgroundColor: limitSoft === v ? C.keySelBg : 'transparent' }]}>
                    <Text style={{ color: limitSoft === v ? C.keySel : C.key, fontFamily: F, fontSize: 13 }}>
                      {v ? 'Soft limit' : 'Hard limit'}
                    </Text>
                    <Text style={[styles.hint, { color: limitSoft === v ? C.textOnSel : C.textDim, fontFamily: F, marginTop: 4 }]}>
                      {v ? 'Kept until somebody else wants it' : 'Disconnected at the limit'}
                    </Text>
                  </TouchableOpacity>
                ))}
              </View>
            )}
  </>);
  const secBody_antenna = (advanced) ? (<>
            {/* ★★★ WHAT IS BOLTED TO THIS RADIO — ADVANCED ONLY. It exists to set a stranger's
                expectations on a landing page they are choosing from, and a Simple server is one
                person sharing a receiver with people who already know what is on the end of it
                (Stuart, 2026-08-19: "remove the antenna details as its not really needed in simple
                mode"). Same reasoning as everything else Advanced adds: it is about being read by
                somebody who has never seen your receiver. */}
            {/* ★★ An external antenna switch, above the aerial's own details (Stuart's design, 2026-10-09). */}
            {(ANT_SWITCH_SETUP || antSwitchSaved.current) && <AntennaSwitchSetup value={antSwitch} onChange={setAntSwitch} C={C} F={F} />}
            <TextInput value={antenna} onChangeText={setAntenna}
              placeholder="e.g. Discone in the loft, good to 300 MHz"
              placeholderTextColor={C.placeholderDim} maxLength={120}
              style={[styles.input, { color: C.text, fontFamily: F, borderColor: C.border }]} />
            <View style={{ flexDirection: 'row', gap: 8, flexWrap: 'wrap', marginTop: 8 }}>
              {ANT_ICONS.map(a => (
                <TouchableOpacity key={a.key} onPress={() => setAntennaIcon(antennaIcon === a.key ? '' : a.key)}
                  style={[styles.card, { borderColor: antennaIcon === a.key ? C.keySelBorder : C.border,
                                         backgroundColor: antennaIcon === a.key ? C.keySelBg : 'transparent',
                                         paddingHorizontal: 12, paddingVertical: 8 }]}>
                  <Text style={{ color: antennaIcon === a.key ? C.keySel : C.key, fontFamily: F, fontSize: 12 }}>
                    {a.label}
                  </Text>
                </TouchableOpacity>
              ))}
            </View>
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
              Shown to everybody who visits, so keep it about the aerial — not about where you
              live. Tap a picture again to choose none; a radio without one simply shows the
              description.
            </Text>
            {/* ★★ What it covers and which filters are fitted (Stuart, 2026-10-09: "no option to say it has an FM filter"). */}
            {/* ★★★ b101-setup-parity ONE BLOCK PER AERIAL, as the Setup page's antDetailBlocks: an HF+ Dual Port's two band inputs, or
                each port in use on a radio with several (rows tagged [port]); else the single block. */}
            {(() => {
              const ap = antPortsParse(antCover);
              const blocks = radio?.driver === 'airspyhf' && ap.hfDual ? [{ port: 'HF', title: 'HF Antenna' }, { port: 'VHF', title: 'VHF Antenna' }]
                : antPorts.length >= 2 && !antSwitch.enabled ? antPorts.filter((p) => antInUse(ap, p)).map((p) => ({ port: p, title: 'Antenna ' + p })) : [];
              if (!blocks.length) return (
                <AntennaBandsEditor ranges={antRanges} filters={antFilters} C={C} F={F}
                  onChange={(r, f) => { setAntRanges(r); setAntFilters(f); }} />);
              return blocks.map((b) => (
                <View key={b.port} style={{ borderTopWidth: 1, borderTopColor: C.border, marginTop: 10, paddingTop: 8 }}>
                  <Text style={[styles.hint, { color: C.text, fontFamily: F }]}>{b.title}</Text>
                  <AntennaBandsEditor port={b.port} ranges={antRanges} filters={antFilters} C={C} F={F}
                    onChange={(r, f) => { setAntRanges(r); setAntFilters(f); }} />
                </View>));
            })()}
            {/* ★★ V12 A NAME FOR EACH OF THE RADIO'S OWN PORTS — one box per port the radio listed (hwinfo `antennas`), for
                every driver with more than one input. Listeners then pick "Discone (RX2)". Not with an external switch:
                its antennas are named in the switch section above. Applied live while serving. */}
            {antPorts.length >= 2 && !antSwitch.enabled && (<>
              <Text style={[styles.hint, { color: C.text, fontFamily: F, marginTop: 12 }]}>Name each port (optional)</Text>
              {antPorts.map((port) => {
                const names = portNamesFrom((() => { try { return JSON.parse(antNames || '{}'); } catch { return {}; } })());
                return (
                  <View key={port} style={{ flexDirection: 'row', alignItems: 'center', gap: 8, marginTop: 6 }}>
                    <Text style={{ color: C.textDim, fontFamily: F, minWidth: 92 }}>{port}</Text>
                    <TextInput value={names[port] ?? ''} placeholder="e.g. Discone" placeholderTextColor={C.placeholderDim}
                      accessibilityLabel={`Name for port ${port}`}
                      onChangeText={(t) => {
                        const next: Record<string, string> = { ...names };
                        const v = clampPortName(t);
                        if (v.trim()) next[port] = v; else delete next[port];
                        setAntNames(Object.keys(next).length ? JSON.stringify(next) : '');
                      }}
                      style={[styles.input, { flex: 1, color: C.text, fontFamily: F, borderColor: C.border }]} />
                  </View>
                );
              })}
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                What is plugged into each socket. Listeners see "{portLabel(antPorts[0], { [antPorts[0]]: 'Discone' })}" instead of
                the bare port; an empty box shows just the port.
              </Text>
            </>)}
            {/* ★★★ b101-setup-parity THE ANTENNA PORTS CARD (the Setup page's #antPortCard) — in use, default, automatic switching,
                return to default; the HF+ Dual Port tick. Not with an external switch (its antennas are the switch section's). */}
            {!antSwitch.enabled && (
              <AntennaPortsSetup C={C} F={F} json={antCover} onChange={setAntCover} ports={antPorts} driver={radio?.driver ?? 'rtl'}
                names={portNamesFrom((() => { try { return JSON.parse(antNames || '{}'); } catch { return {}; } })())} />)}
  </>) : null;
  const secBody_power = (<>
            {/* ★★★ POWER DOWN WHEN NOBODY IS LISTENING — ON by default, and it never lets the
                dongle go. The capture parks so the phone stops burning power on a radio nobody is
                hearing; the device stays CLAIMED, so it starts again instantly.
                ★★ NOT the Linux "release when idle", which hands the dongle to another program:
                   Android's permission model means nothing else can pick it up anyway, so
                   releasing would cost the restart and buy nothing (Stuart, 2026-08-19). */}
            {/* ★★★ START WHEN POWER RETURNS — BACK, BUT ONLY WHERE ANDROID MAY ALLOW IT (2026-10-03). Removed on
                2026-09-28 because modern Android refuses the radio to anything started at boot (the Sony, the
                XCover). Android 5.0–7.0 with no lock screen gives it back (Kiko's Moto G), so the switch shows
                there only; everywhere else the line below says what actually happens. Wording: Stuart's, tidied. */}
            {startOnPowerSupported ? (<>
              <View style={[styles.card, { borderColor: C.border }]}>
                <View style={styles.rowBetween}>
                  <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                    Start automatically when power returns
                  </Text>
                  <Switch value={startOnPower} onValueChange={setStartOnPower}
                    trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
                </View>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                  This Android version should let the radio work again after a restart, but that isn't confirmed
                  on every phone. Leaving it on can't break anything — if Android still blocks the radio, just
                  start the server by hand.
                </Text>
              </View>
            </>) : (
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 14 }]}>
              After this {isTv ? 'TV' : 'device'} restarts, open this app and press Start: Android does not
              let an app take a USB radio by itself while the {isTv ? 'TV' : 'device'} is starting up.
            </Text>
            )}
  </>);
  const secBody_idle = (<>
            <View style={[styles.card, { borderColor: C.border }]}>
              <View style={styles.rowBetween}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                  Power down the radio
                </Text>
                <Switch value={!alwaysOn}
                  onValueChange={(v) => { setAlwaysOn(!v); if (v) { setIdleGrace((g) => (g > 0 ? g : 300)); setSpectrogram(false); } }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                {!alwaysOn
                  /* ★ WHAT IT REALLY DOES (2026-10-05, Kiko asked why Lite "never powers down the dongle"): parking stops
                   *  the PROCESSING — nearly all the CPU and battery — but every radio keeps streaming and the samples are
                   *  dropped (pauseCaptureIdle: stopping a stream is what crashed libusb and froze RSPs). "Draws much less
                   *  power" read as the dongle switching off, which it never does. */
                  ? `${idleGraceWords(idleGrace)} with nobody connected the server stops processing the radio, `
                    + 'so this device does far less work. The radio itself stays plugged in and '
                    + 'powered, so the next listener starts it again immediately.'
                  : 'Always on: the radio keeps capturing whether or not anybody is listening, so the waterfall is '
                    + 'there at once for the first listener — warmer device, flatter battery, and the only way to draw '
                    + 'the 24-hour spectrogram.'}
              </Text>
            </View>
            {/* ★★ THE SPECTROGRAM AND THE POWER SAVER CANNOT BOTH BE ON, and the reason is
                physical rather than a rule: a radio that stops capturing cannot picture a band it
                is not listening to. Same on Linux. */}
            {alwaysOn && advanced && radioUseEff === 'locked' && (
              <View style={[styles.card, { borderColor: C.border, marginTop: 10 }]}>
                <View style={styles.rowBetween}>
                  <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                    Draw the 24-hour spectrogram
                  </Text>
                  <Switch value={spectrogram} onValueChange={setSpectrogram}
                    trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
                </View>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                  The landing page shows what this receiver has actually been hearing all day —
                  which says more about whether it is worth connecting to than any description.
                  Only possible while the radio keeps capturing.
                </Text>
              </View>
            )}
  </>);
  const secBody_bg = (<>
            {/* ★★★ V12 BACKGROUND DECODING (Stuart, 2026-10-22) — beside the power save, as on the Setup page's Radio tab:
                the same question, what this radio does when nobody is listening. The Setup page's editor and words
                (components/BackgroundDecodingSetup), the engine's own decoders. Not on an Icom: one physical receiver,
                no IQ to cut channels from (AGENTS.md — not drawn where it cannot work). Not drawn at all on an engine
                that does not offer it (bgCaps null), never drawn empty. */}
            {/* ★★★ b96-bgsplit BACKGROUND DECODING — one choice per radio: MANUAL (the profiles, below) or ONE WHOLE-RADIO MODE
                (AIS, AIS + DSC, ADS-B, VDL2 / ACARS, the VOR map, ISM on any band of its plan), gated by the rate as the landing's
                modes — greyed WITH the reason, never dead. The first listener pauses it and lands where WHERE LISTENERS START
                says; the last one leaving brings it back. Stored as bgMode (the engine reads it off the config). */}
            {!isAudio && bgWholeOffered && (<>
              <View style={[styles.card, { borderColor: bgWhole ? C.keySelBorder : C.border, marginBottom: 8 }]}>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                  What this radio does when nobody is connected. When the first listener arrives it pauses and they land where
                  WHERE LISTENERS START says; when the last one leaves it carries on.
                </Text>
                <View style={{ flexDirection: 'row', gap: 8, marginTop: 8, flexWrap: 'wrap' }}>
                  {([['', 'Manual'], ['whole', 'A whole-radio mode']] as [string, string][]).map(([k, label]) => {
                    const sel = k ? !!bgWhole : !bgWhole;
                    return (
                      <TouchableOpacity key={label} onPress={() => {
                          if (!k) { setBg(''); return; }
                          if (bgWhole) return;
                          const first = bgOffers.find((o) => o.drawn && o.enabled);
                          setBg(mapChosen.length ? mapChosen.join(',') : first ? (first.id === 'ism' ? 'ism:' + ismDefault : first.id) : '');
                        }}
                        style={[styles.card, { borderColor: sel ? C.keySelBorder : C.border, paddingVertical: 6 }]}>
                        <Text style={{ color: sel ? C.keySel : C.keyQuiet, fontFamily: F, fontSize: 12 }}>{label}</Text>
                      </TouchableOpacity>
                    );
                  })}
                </View>
                {!!bgWhole && (<>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                    {bgOne ? (rate > 0 ? `${keepRateWords(rate)}: this radio runs one of these at a time.` : 'This radio runs one of these at a time.')
                           : `${rate > 0 ? keepRateWords(rate) + ': ' : ''}one of these at a time, or ACARS & VDL2 together (this capture holds both). `
                             + 'A new one replaces what it cannot run beside; to stop, choose Manual above.'}
                  </Text>
                  {bgOffers.filter((o) => o.drawn).map((o, i, arr) => {
                    const fr = bgFree.find((x) => x.id === o.id) ?? o;
                    return (
                    <React.Fragment key={'bg' + o.id}>
                      {(i === 0 || arr[i - 1].group !== o.group) && (
                        <Text style={{ color: C.section, fontFamily: F, fontSize: 11, marginTop: 8 }}>{KEEP_GROUP_WORDS[o.group] ?? o.group}</Text>
                      )}
                      {bgOne ? (
                        <TouchableOpacity disabled={!fr.enabled} onPress={() => bgPick(o.id, true)} accessibilityRole="radio"
                          accessibilityState={{ checked: o.on, disabled: !fr.enabled }}
                          style={{ flexDirection: 'row', alignItems: 'center', gap: 10, marginTop: 6, opacity: fr.enabled ? 1 : 0.5 }}>
                          <View style={{ width: 18, height: 18, borderRadius: 9, borderWidth: 2, borderColor: o.on ? C.keySelBorder : C.border,
                                         alignItems: 'center', justifyContent: 'center' }}>
                            {o.on && <View style={{ width: 8, height: 8, borderRadius: 4, backgroundColor: C.keySel }} />}
                          </View>
                          <View style={{ flex: 1 }}>
                            <Text style={{ color: C.text, fontFamily: F, fontSize: 13 }}>{o.name}</Text>
                            {!!fr.why && <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>{fr.why}</Text>}
                          </View>
                        </TouchableOpacity>
                      ) : (
                      <View style={{ flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', marginTop: 4, opacity: fr.enabled ? 1 : 0.5 }}>
                        <View style={{ flex: 1 }}>
                          <Text style={{ color: C.text, fontFamily: F, fontSize: 13 }}>{o.name}</Text>
                          {!!fr.why && <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>{fr.why}</Text>}
                        </View>
                        <Switch value={o.on} disabled={!fr.enabled} onValueChange={(v) => bgPick(o.id, v)} />
                      </View>
                      )}
                      {o.id === 'ism' && o.on && (
                        <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6, marginTop: 4, marginLeft: 12 }}>
                          {ismOrder.map(({ id: b, own }) => (
                            <TouchableOpacity key={'bg' + b} onPress={() => setBg('ism:' + b)}
                              style={[styles.card, { borderColor: o.tok === 'ism:' + b ? C.keySelBorder : C.border, paddingVertical: 4, opacity: own || !ismOwn.length ? 1 : 0.75 }]}>
                              <Text style={{ color: o.tok === 'ism:' + b ? C.keySel : C.keyQuiet, fontFamily: F, fontSize: 12 }}>{BG_ISM_WORDS[b] ?? b + ' MHz'}</Text>
                            </TouchableOpacity>
                          ))}
                        </View>
                      )}
                    </React.Fragment>
                    );
                  })}
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    {singleEff && singleEff !== 'general'
                      ? `This radio is single use (${singleWords(singleEff, BG_ISM_WORDS)}): that runs instead, whatever is chosen here.`
                      : !bgChosen.length
                        ? (keepParse(bgWhole).length ? `This radio cannot run ${keepName(keepParse(bgWhole), BG_ISM_WORDS)} with these settings, so it idles until it can.` : `${bgOne ? 'Choose' : 'Switch on'} the mode the radio runs with nobody connected.`)
                        : 'It costs CPU (and battery) all the time, and the radio never idles or powers down while it is chosen; the manual profiles do not run. '
                          + (mapLandOn && mapChosen.join(',') === bgChosen.join(',')
                            ? `New listeners land on the map in ${keepName(bgChosen, BG_ISM_WORDS)} too, so they join it already populated.`
                            : `When the first listener arrives ${keepName(bgChosen, BG_ISM_WORDS)} pauses and they land where WHERE LISTENERS START says; what it stored (ships, aircraft, the day's logs) stays, and it carries on when the last one leaves.`)}
                  </Text>
                  {bgChosen.length > 0 && (
                    <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 4 }]}>{keepSatWords(bgChosen.join(','), true, BG_ISM_WORDS)}</Text>
                  )}
                </>)}
              </View>
            </>)}
            {/* ★★★ b100 with a whole-radio mode chosen only its UNATTENDED SATELLITE PASSES (satOnly) — they still run */}
            {!isAudio && !!bgCaps && (!bgWhole || bgCaps.satPasses.length > 0) && (
              <View key={`bg${bgEpoch}`} style={[styles.card, { borderColor: C.border }]}>
                <BackgroundDecodingSetup C={C} F={F} model={bgModel} onChange={onBgChange} caps={bgCaps} satOnly={!!bgWhole}
                  driver={bgDriver} ismOk={bgReachNow.ismOk} aisOk={bgReachNow.aisOk} ndbOk={bgReachNow.ndbOk}
                  ndbBlocked={false} bandOk={true}
                  dscOk={true} rate={bgRate} lockCentre={bgLockCentre}
                  skimOk={() => !isAudio}
                  users={advanced ? maxUsers : 1} decoderMax={decoderMax}
                  adsbKeeps={bgWhole === 'adsb'} keepName={bgChosen.length ? keepName(bgChosen, BG_ISM_WORDS) : ''}
                  keepSat={bgChosen.length ? keepSatWords(bgChosen.join(','), true, BG_ISM_WORDS) : ''} problem={bgProblem}
                  satSingle={singleEff === 'sat'}
                  /* ★★★ b101-setup-parity Decode everything in range: a pinned CAPTURE WIDTH is the page's "Lock the rate" */
                  rateLock={rate > 0} rateOptions={rateOptionsAll.filter((o) => o.value > 0)} bench={benchAll}
                  lat={locMode === 'manual' && locPoint ? locPoint.lat : undefined} lon={locMode === 'manual' && locPoint ? locPoint.lon : undefined} />
              </View>
            )}

            {/* ★★★ V12 THE IDLE DX SCANNER (2026-11-04) — beside Background Decoding, as on the Setup page's Radio tab. Not on
                an Icom (no IQ to sweep). Lite too: the engine is the same shim; the benchmark's dec_dxscan row sets how many
                stations a weak box decodes at once, so a TV box sweeps in smaller steps rather than falling behind. */}
            {!isAudio && (
              <View style={[styles.card, { borderColor: C.border }]}>
                <DxScanSetup C={C} F={F} model={dxModel} onChange={onDxChange} driver={bgDriver} rate={bgRate} />
              </View>
            )}
  </>);
  const secBody_dropout = (<>
            {/* ★★★ KEEP RADIO ALIVE (2026-10-06). Stuart's idea and his wording — "use if USB ports go into powersave
                mode when no traffic detected" — after the Sony dropped its dongle in standby and the five-minute rule
                stopped the server six seconds before the radio came back. Android only, like this whole screen.
                ★ It does not contradict "Power down the radio" above: on Android parking never stops the stream
                  (that card already says the radio stays powered), so both can be on — the processing rests, the
                  USB stays busy. What this changes is what happens when the radio GOES: wait for ever and take it
                  straight back, instead of stopping after five minutes. And the battery floor parks, not releases. */}
            <View style={[styles.card, { borderColor: C.border }]}>
              <View style={styles.rowBetween}>
                <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                  Keep radio alive
                </Text>
                <Switch value={keepAlive}
                  onValueChange={(v) => {
                    setKeepAlive(v); AsyncStorage.setItem(K.keepAlive, v ? '1' : '0');
                    // ★ Applied to the running server too: a TV server runs for days (see setDabScanLabels).
                    void setKeepRadioAlive(v);
                  }}
                  trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
              </View>
              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                {'Use if this ' + (isTv ? 'TV' : 'device') + "'s USB ports power down when idle (TVs, TV boxes, some phones). "}
                {keepAlive
                  ? 'The radio is never let go while the server runs. If the ' + (isTv ? 'TV' : 'device')
                    + ' drops it anyway, the server waits for it — however long it takes — and takes it straight back '
                    + 'when it reappears. Applies straight away.'
                  : 'Off: if the radio disappears for more than five minutes the server stops, and you press Start '
                    + 'when you want it again. Applies straight away.'}
              </Text>
            </View>
  </>);
  const secBody_idleListeners = (advanced && radioUseEff === 'locked') ? (<>
                {/* ★★★ THE LISTENER WHO WENT AWAY. Shared radios only — a one-at-a-time receiver
                    has nobody to reclaim the slot for, which is why this sits inside `advanced`
                    AND behind the listener count.
                    ★★ It ASKS before it acts: "no interaction" is not "not listening", and
                       somebody sitting on one frequency for an hour is the best listener there
                       is. Watching a decoder counts as using the radio, so a weather-fax image is
                       never interrupted. */}
                <Text style={[styles.section, { color: C.section, fontFamily: F }]}>IDLE LISTENERS</Text>
                <View style={[styles.card, { borderColor: C.border }]}>
                  <View style={{ flexDirection: 'row', gap: 8, flexWrap: 'wrap' }}>
                    {[0, 15, 30, 60].map(n => (
                      <TouchableOpacity key={n} onPress={() => setIdleKick(n)}
                        style={[styles.card, { borderColor: idleKick === n ? C.keySelBorder : C.border,
                                               backgroundColor: idleKick === n ? C.keySelBg : 'transparent',
                                               paddingHorizontal: 14 }]}>
                        <Text style={{ color: idleKick === n ? C.keySel : C.key, fontFamily: F, fontSize: 14 }}>
                          {n === 0 ? 'Off' : `${n} min`}
                        </Text>
                      </TouchableOpacity>
                    ))}
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    Release a listener who has stopped using the radio, so somebody else can have
                    it. They are ASKED first — a "still listening?" prompt with a countdown, and
                    anything they do answers it.{'\n\n'}
                    Somebody watching a decoder is never interrupted: a weather-fax image takes ten
                    minutes to draw and RTTY runs for hours.{'\n\n'}
                    Fifteen minutes is the shortest offered — long enough to hear a block of music
                    before the ad break. Off by default.
                  </Text>
                </View>
  </>) : null;
  const secBody_battery = (advanced && !isTv) ? (<>
                {/* ★★★ THE BATTERY FLOOR. A phone on a solar panel at the allotment: on a grey day
                    the battery drains under use, and a phone that shuts down flat does not come
                    back without a hand on it. At the floor the server warns listeners (VTS at
                    +10, +5 and at the floor), suspends every connection, releases the radio, and
                    comes back 20 points higher (Stuart, 2026-09-17). */}
                {/* ★ Not on a TV: it has no battery, whatever its battery service claims — a floor there could never fire. */}
                <View style={[styles.card, { borderColor: C.border }]}>
                  <View style={{ flexDirection: 'row', gap: 8, flexWrap: 'wrap' }}>
                    {[0, 10, 15, 20, 25, 30].map(n => (
                      <TouchableOpacity key={n} onPress={() => setBatteryPauseAt(n)}
                        style={[styles.card, { borderColor: batteryPauseAt === n ? C.keySelBorder : C.border,
                                               backgroundColor: batteryPauseAt === n ? C.keySelBg : 'transparent',
                                               paddingHorizontal: 14 }]}>
                        <Text style={{ color: batteryPauseAt === n ? C.keySel : C.key, fontFamily: F, fontSize: 14 }}>
                          {n === 0 ? 'Never' : `${n}%`}
                        </Text>
                      </TouchableOpacity>
                    ))}
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    Suspend the server when the device's battery falls to this level, to stop it
                    shutting down flat. Listeners are warned 10 and 5 points before, and told at
                    the floor; every connection is then suspended and the radio {keepAlive
                      ? 'parked — Keep radio alive is on, so it goes on streaming'
                      : 'released'}. The
                    server comes back on its own once the battery is {batteryPauseAt > 0 ? `${batteryPauseAt + 20}%` : '20 points higher'}.
                    The level is shown on the admin page and beside this server in the directory.
                  </Text>
                </View>
  </>) : null;
  // ★★★ b97-cpu-budget the background decoding priority list — the Setup page's card, the same rows, ▲▼ for a remote
  const secBody_bgPriority = bgPrio && bgPrio.active ? (<>
                <View style={[styles.card, { borderColor: C.border }]}>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 8 }]}>
                    When this machine runs short of CPU, background decoding on all its radios gives way in this order — the
                    bottom row first: decode depth first, then extra modes, then the decoder pauses; it comes back by itself.
                  </Text>
                  <Text style={{ color: C.text, fontFamily: F, fontSize: 13, marginBottom: 6 }}>🔒 Listeners and satellite passes — always first</Text>
                  {bgPrio.rows.filter((r) => r.fixed).map((r) => (
                    <Text key={r.key} style={{ color: C.textDim, fontFamily: F, fontSize: 12, marginBottom: 4 }}>🔒 {r.radio} · {r.label} — {r.state}</Text>))}
                  {bgPrio.rows.filter((r) => !r.fixed).map((r, i, all) => (
                    <View key={r.key} style={{ flexDirection: 'row', alignItems: 'center', gap: 6, paddingVertical: 4 }}>
                      <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12, minWidth: 18 }}>{i + 1}</Text>
                      <View style={{ flex: 1 }}>
                        <Text style={{ color: C.text, fontFamily: F, fontSize: 13 }}>{r.radio} · {r.label}</Text>
                        <Text style={{ color: C.textDim, fontFamily: F, fontSize: 11 }}>{r.state}</Text>
                      </View>
                      <TouchableOpacity disabled={i === 0} onPress={() => bgPrioMove(r.key, -1)} accessibilityLabel={`Move ${r.label} up`}
                        style={[styles.card, { borderColor: C.border, paddingHorizontal: 10, paddingVertical: 6, marginBottom: 0, opacity: i === 0 ? 0.4 : 1 }]}>
                        <Text style={{ color: C.key, fontFamily: F }}>▲</Text></TouchableOpacity>
                      <TouchableOpacity disabled={i === all.length - 1} onPress={() => bgPrioMove(r.key, 1)} accessibilityLabel={`Move ${r.label} down`}
                        style={[styles.card, { borderColor: C.border, paddingHorizontal: 10, paddingVertical: 6, marginBottom: 0, opacity: i === all.length - 1 ? 0.4 : 1 }]}>
                        <Text style={{ color: C.key, fontFamily: F }}>▼</Text></TouchableOpacity>
                    </View>))}
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    {bgPrio.saved ? 'Your order (saved for every radio on this machine).' : 'Default order — all-band skimmers first, pictures last.'}
                  </Text>
                  {bgPrio.saved ? (
                    <TouchableOpacity onPress={() => void bgPrioSave([])} style={[styles.card, { borderColor: C.border, paddingVertical: 8, marginTop: 6, marginBottom: 0 }]}>
                      <Text style={{ color: C.key, fontFamily: F, fontSize: 12 }}>Back to the default order</Text></TouchableOpacity>) : null}
                  {bgPrioMsg ? <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>{bgPrioMsg}</Text> : null}
                </View>
  </>) : null;
  const secBody_decoders = (advanced) ? (<>
                {/* ★★★ DECODERS AT ONCE (B6). Every listener on a locked range runs their OWN decoder on their
                    OWN frequency now, so the device's CPU — not the listener count — is what limits
                    them. The benchmark times each decoder here and sets this at first setup; the
                    next decoder past it is refused with a message the listener sees. */}
                <View style={[styles.card, { borderColor: C.border }]}>
                  <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8 }}>
                    <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>At once</Text>
                    <TextInput
                      value={decoderMax > 0 ? String(decoderMax) : ''}
                      onChangeText={(t) => setDecoderMax(Math.max(0, Math.min(64, parseInt(t.replace(/[^0-9]/g, ''), 10) || 0)))}
                      keyboardType="number-pad" placeholder="auto" placeholderTextColor={C.placeholderDim}
                      style={[styles.input, { width: 64, textAlign: 'center', color: C.text, borderColor: C.border, fontFamily: F }]} />
                    <TouchableOpacity onPress={() => setDecoderMax(0)}
                      style={[styles.card, { borderColor: C.border, paddingHorizontal: 12, paddingVertical: 8, marginBottom: 0 }]}>
                      <Text style={{ color: C.key, fontFamily: F, fontSize: 12 }}>Default</Text>
                    </TouchableOpacity>
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    How many decoders — RTTY, NAVTEX, WEFAX, SSTV, time signals, FT8 — this server runs
                    at once. On a locked range every listener decodes their own frequency; on a shared
                    dial everyone shares one. The next one past the limit is refused, and the listener
                    is told why. The benchmark sets this from what this device measured.
                  </Text>
                  {/* ★★ V12 the RTTY skimmer's search workers (docs/v12/RTTY-SKIMMER.md §3) */}
                  <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8, marginTop: 12 }}>
                    <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>RTTY skimmer</Text>
                    <TextInput
                      value={rttySkimWorkers > 0 ? String(rttySkimWorkers) : ''}
                      onChangeText={(t) => setRttySkimWorkers(Math.max(0, Math.min(8, parseInt(t.replace(/[^0-9]/g, ''), 10) || 0)))}
                      keyboardType="number-pad" placeholder="auto" placeholderTextColor={C.placeholderDim}
                      style={[styles.input, { width: 64, textAlign: 'center', color: C.text, borderColor: C.border, fontFamily: F }]} />
                    <TouchableOpacity onPress={() => setRttySkimWorkers(0)}
                      style={[styles.card, { borderColor: C.border, paddingHorizontal: 12, paddingVertical: 8, marginBottom: 0 }]}>
                      <Text style={{ color: C.key, fontFamily: F, fontSize: 12 }}>Default</Text>
                    </TouchableOpacity>
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    The RTTY skimmer lists every RTTY signal at once, then works out each one's speed, shift and
                    polarity in turn — this is how many at the same time. One suits an older phone, two a recent one.
                    The benchmark sets it from what this device measured.
                  </Text>
                  {/* ★★★ b101 (audit 12-05) THE OWNER'S HEAT RULE — the Setup page's "Reduce Decoder Load when system gets warm"
                      (vibe_thermal.h; Stuart's words and defaults: OFF, 90 °C). On a phone it reads the CPU temperature where
                      Android lets an app read it ('sensor'), else Android's own thermal status ('status' — the number is not
                      used, and this says so); neither ('none') = greyed with the reason (AGENTS.md: never a dead control). */}
                  <View style={[styles.rowBetween, { marginTop: 12, opacity: heatSrc === 'none' ? 0.5 : 1 }]}>
                    <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                      Reduce decoder load when the device gets warm
                    </Text>
                    <Switch value={heatShed} disabled={heatSrc === 'none'}
                      onValueChange={(v) => { setHeatShed(v); void AsyncStorage.setItem(K.heatShed, v ? '1' : '0'); }}
                      trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
                  </View>
                  {heatSrc !== 'status' && heatSrc !== 'none' ? (
                    <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8, marginTop: 8, opacity: heatShed ? 1 : 0.5 }}>
                      <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>Triggers at (°C)</Text>
                      <TextInput
                        editable={heatShed}
                        value={String(heatShedC)}
                        onChangeText={(t) => { const n = parseInt(t.replace(/[^0-9]/g, ''), 10); if (Number.isFinite(n)) setHeatShedC(Math.min(125, n)); }}
                        onEndEditing={() => { const n = Math.max(40, Math.min(125, heatShedC)); setHeatShedC(n); void AsyncStorage.setItem(K.heatShedC, String(n)); }}
                        keyboardType="number-pad"
                        style={[styles.input, { width: 64, textAlign: 'center', color: C.text, borderColor: C.border, fontFamily: F }]} />
                    </View>) : null}
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    {heatSrc === 'none'
                      ? 'This device gives apps no temperature reading and no thermal status (that needs Android 11 or later), so this cannot trigger here.'
                      : heatSrc === 'status'
                        ? 'This device gives apps no temperature reading, so here it goes by Android\u2019s own thermal status instead: it starts when Android reports the device as severely hot, and eases back once Android says it has cooled. Background decoding gives way first (depth, then one decoder a minute) \u2014 never a listener.'
                        : 'Some devices tolerate running hot for long periods; others get too warm and shut down. Set this if the device is unstable from heat while serving. At or above the temperature, background decoding gives way (depth first, then one decoder a minute) at the cost of missing some decodes \u2014 never a listener. It comes back 5 \u00b0C below.'}
                  </Text>
                </View>
  </>) : null;
  const secBody_howMany = (advanced) ? (<>
                {/* ★★★ HOW MANY — ON EITHER KIND OF RECEIVER, and on an unlocked one this is the
                    control that turns it into an FM-DX receiver. It used to live inside the
                    locked-range block, so an unlocked radio was stuck at one listener and the
                    shared dial had no switch at all (Stuart, 2026-08-20: "you forgot the most
                    important control"). The browser's setup page had the identical fault. */}
                <Text style={[styles.section, { color: C.section, fontFamily: F }]}>HOW MANY LISTENERS</Text>
                {/* ★★★ A NUMBER THE OWNER TYPES, not six the app happens to offer. The chips were
                    1/2/3/4/6/8, so a receiver that could serve ten could not be TOLD ten — and the
                    figure is a judgement about somebody's UPLINK, which no fixed list can guess.
                    The browser's setup page has always had a box here; this is the same control
                    (Stuart, 2026-08-21: "User Limit needs to be an actual type box not an
                    arbitury 2/4/6/8 selection").
                    ★ Held as TEXT while editing so the field can be empty mid-type — parsing on
                      every keystroke would turn a cleared box into "1" under the user's fingers. */}
{/* ★★ − / + BESIDE THE BOX (2026-10-08, Kiko: on a Chinese Android TV box, Lite, clean install, Advanced mode, "the
                    listener count stays locked" while every other field edits — and the same box works on his Moto G). The
                    box asks for a NUMBER-PAD keyboard, which cheap TV-box keyboards often cannot give a remote. Two keys a
                    remote, a mouse or a finger can press need no keyboard at all; the box stays for typing. */}
                <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8 }}>
                  <TouchableOpacity accessibilityLabel="One listener fewer"
                    onPress={() => { const n = Math.max(1, maxUsers - 1); setMaxUsers(n); setUsersText(String(n)); }}
                    style={[styles.card, { borderColor: C.border, paddingHorizontal: 16, paddingVertical: 8, marginBottom: 0 }]}>
                    <Text style={{ color: C.key, fontFamily: F, fontSize: 16 }}>−</Text>
                  </TouchableOpacity>
                                <TextInput value={usersText}
                  onChangeText={(v) => {
                    const digits = v.replace(/[^0-9]/g, '').slice(0, 3);
                    setUsersText(digits);
                    const n = Number(digits);
                    if (n >= 1) setMaxUsers(Math.min(64, n));
                  }}
                  onBlur={() => {
                    // ★ Empty or 0 is not a receiver anybody can use — settle on 1 when the field
                    //   is left, rather than refusing the keystroke while they are still typing.
                    const n = Math.max(1, Math.min(64, Number(usersText) || 1));
                    setMaxUsers(n); setUsersText(String(n));
                  }}
                  keyboardType="number-pad" placeholder="1" placeholderTextColor={C.placeholder}
                  style={[styles.input, { flex: 1, textAlign: 'center', color: C.text, borderColor: C.border, fontFamily: F }]} />
                  <TouchableOpacity accessibilityLabel="One listener more"
                    onPress={() => { const n = Math.min(64, maxUsers + 1); setMaxUsers(n); setUsersText(String(n)); }}
                    style={[styles.card, { borderColor: C.border, paddingHorizontal: 16, paddingVertical: 8, marginBottom: 0 }]}>
                    <Text style={{ color: C.key, fontFamily: F, fontSize: 16 }}>+</Text>
                  </TouchableOpacity>
                </View>
                {/* ★★ WHAT IT COSTS, in the units that actually run out. The DSP is nearly free —
                    listeners share one FFT — and it is the UPLINK that decides how many a phone
                    can really serve. Same arithmetic as the browser's bwNote(). */}
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                  About {(maxUsers * (uncomp !== 0 ? 2.0 : 0.2)).toFixed(1)} Mb/s of your upload with{' '}
                  {maxUsers} listener{maxUsers === 1 ? '' : 's'} connected
                  {uncomp !== 0
                    ? ', because uncompressed audio is switched on — roughly ten times the '
                      + 'compressed cost.'
                    : '.'}
                </Text>
                {/* ★★★ WHAT THE NUMBER MEANS DEPENDS ON THE MODE ABOVE, and the difference is the
                    whole feature: pinned centre = everybody tunes independently; unpinned = one
                    dial everybody hears, which is how FM-DX receivers work. Said here because
                    this is where the owner is standing when it matters. */}
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                  {maxUsers === 1
                    ? 'One listener at a time, each with the full settings surface — the second '
                      + 'person sees IN USE and waits. Right for a receiver you mostly use yourself.'
                    : radioUseEff === 'locked'
                    ? `Up to ${maxUsers} listeners share the radio, each with their own tuning inside `
                      + 'what the radio is receiving.\n\nThe extra DSP is close to nothing — they '
                      + 'share one FFT. What actually runs out is UPLINK, so on a small device this is a '
                      + 'question about your connection, not about the hardware.'
                    : `ONE DIAL, SHARED. Up to ${maxUsers} listeners hear the same frequency and `
                      + 'anybody may move it — the way FM-DX receivers work. They get a small set '
                      + 'of fixed messages ("Can I tune?", "Please hold — chasing DX") to agree who '
                      + 'goes next; there is no free text and nobody has a name, so there is nothing '
                      + 'to moderate.\n\nOne VFO means the DSP cost barely moves with the number of '
                      + 'listeners. What runs out is UPLINK.'}
                </Text>
                {/* ★★★ ASK BEFORE TUNING (Stuart, 2026-10-21) — directly after the count, as on the browser's setup page,
                    and only on a shared dial: locked = everybody has their own VFO, one listener = nobody to ask, so
                    the switch would do nothing there (AGENTS.md). Off by default. */}
                {maxUsers > 1 && radioUseEff !== 'locked' && (
                  <View style={[styles.card, { borderColor: C.border, marginTop: 8 }]}>
                    <View style={styles.rowBetween}>
                      <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                        Ask before tuning
                      </Text>
                      <Switch value={askFirst} onValueChange={setAskFirst}
                        trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
                    </View>
                    <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                      When somebody else is already listening, a newcomer's tuning controls — and the gain and receiver settings everybody hears — are dimmed until they
                      ask in the chat. A "yes" lets them in at once, and so does no answer within 15 seconds. A "no"
                      holds for five minutes at most, so nobody can keep the radio to themselves. Once in, the dial is
                      theirs while they use it; three minutes without changing anything and they ask again. Your answer as
                      admin always counts first, then whoever has been listening longest.
                    </Text>
                  </View>
                )}
  </>) : null;
  const secBody_zoom = (advanced && !isAudio) ? (<>
                {/* ★★★ EVERY MODE, NOT LOCKED ONLY (2026-09-18). The zoom FFT engages whenever a listener's view
                    is finer than the wide FFT's bins — in single-user and shared-VFO modes as much as
                    locked — but this switch only showed (and was only SENT) in locked mode, so the
                    XCover's shared dial ran with it off and went blocky at depth (Stuart: "really
                    blocky… like there isnt enough bins at the highest zoom rate"). */}
                {/* ★ Not on an Icom: its zoom is the radio's own span ladder, never our FFT. */}
                {/* ★★★ REAL BINS AT DEEP ZOOM. Without it a shared receiver interpolates, and the
                    waterfall turns to blocks the moment anybody zooms in — which a listener reads
                    as a poor receiver rather than a setting. */}
                <View style={[styles.card, { borderColor: C.border }]}>
                  <View style={styles.rowBetween}>
                    <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12 }]}>
                      {/* ★★★ NOT "KA9Q" — that is OUR internal name for the technique, and it
                          means nothing to an owner reading this screen. It named the implementation
                          rather than the effect, which is the one thing a label must not do
                          (Stuart, 2026-08-21). Worded as the browser's setup page words it. */}
                      Keep the spectrum sharp when zoomed in
                    </Text>
                    <Switch value={zoomSpec} onValueChange={setZoomSpec}
                      trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    {zoomSpec
                      ? 'Recomputes real detail as listeners zoom, instead of magnifying what is '
                        + 'already on screen. Uses slightly more CPU, and is what makes a shared '
                        + 'receiver worth zooming into.'
                        /* ★ Stuart, 2026-10-24: off the locked range each deeper zoom is recomputed on the spot,
                            and on a slow machine that shows as a pause. Not in locked range, where the window's
                            full detail is computed for everyone already. */
                        + (radioUseEff === 'locked' ? '' : ' On a slower machine there may be a slight delay '
                          + 'when zooming in at the higher zoom levels, while the detail is recalculated.')
                      : 'Without it a close-in view goes blocky — the wide picture is magnified '
                        + 'rather than recomputed.'}
                  </Text>
                </View>
                {/* ★★★ b101-setup-parity (Stuart 12-05: "The setup screens need full feature parity regardless if on the phone tv
                    or web") HIDE DC SPIKE — the Setup page's row (vibe_dc_bin_repair.h, display only, live), drawn only where
                    the page draws it (dcSpikeDriver: an RTL, an RSP, a HackRF, an Airspy = hasHwSetup) — AGENTS.md: no
                    dead control on an HF+ or an Icom. The same words as the page. */}
                {hasHwSetup && (
                <View style={[styles.card, { borderColor: C.border }]}>
                  <View style={styles.rowBetween}>
                    <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                      Hide DC spike
                    </Text>
                    <Switch value={dcRepair} onValueChange={(v) => { setDcRepair(v); void AsyncStorage.setItem(K.dcRepair, v ? '1' : '0'); }}
                      trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    Most SDRs show a narrow spike in the middle of their spectrum. It comes from the radio itself: it mixes the
                    signal straight down to zero frequency, and tiny mismatches between its two signal paths (I and Q) leave a
                    small offset that shows up exactly at the tuned centre. VibeSDR already tunes the radio slightly to one side
                    of where you are listening, so the spike never lands on the station you hear. This also hides it from the
                    spectrum and waterfall, by filling that one spot in from the signal either side. Switch it off if you
                    would rather see the raw display.
                  </Text>
                </View>)}
                {/* ★★★ b101-setup-parity A SHARED DIAL'S PER-LISTENER EXTRAS (sharedExtras) — off the locked range only, as the
                    page (a locked range has no one dial to share). The page's words. */}
                {radioUseEff !== 'locked' && (
                <View style={[styles.card, { borderColor: C.border }]}>
                  <View style={styles.rowBetween}>
                    <Text style={[styles.value, { color: C.text, fontFamily: F, flex: 1, paddingRight: 12, textAlign: 'left', marginLeft: 0 }]}>
                      Noise reduction for older apps, and each listener's own noise blanker
                    </Text>
                    <Switch value={sharedExtras} onValueChange={(v) => { setSharedExtras(v); void AsyncStorage.setItem(K.sharedExtras, v ? '1' : '0'); }}
                      trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} />
                  </View>
                  <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 8 }]}>
                    On one dial: older VibeSDR apps share one noise reduction made here, and a listener who wants the noise
                    blanker the other way gets a second copy of the audio, and in AM a second detector makes Binaural AM's two
                    ears for the listeners who choose it. Costs a little CPU; off, older apps have no noise reduction here, the
                    noise blanker is the dial's, for everyone, and Binaural AM is not offered on this dial.
                  </Text>
                </View>)}

  </>) : null;
  const secBody_whereTune = (advanced && radioUseEff === 'single') ? (<>
                {/* ★★★ NOT IN LOCKED-RANGE MODE. The window IS the limit there, so an allow/block
                    list is a second answer to a question already answered — and two ways to say
                    the same thing is how they end up disagreeing. The web setup page gates it the
                    same way, for the same reason. */}
                {/* ★★ PICK A BAND OR TYPE A RANGE — the browser's shape, and the same string on
                    the wire. The free-text box asked the owner to remember a syntax and told them
                    nothing until the server refused it. */}
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 4 }]}>
                  Allowed — only these, if you list any
                </Text>
                <BandLimitEditor C={C} F={F} bands={bands} kind="range"
                  value={allowRanges}
                  onChange={(v) => { setAllowRanges(v); AsyncStorage.setItem(K.allowRanges, v); }}
                  placeholder="or 87.5M-108M"
                  emptyText="Empty — this radio can tune anywhere it hears." />
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 12 }]}>
                  Blocked — never these
                </Text>
                <BandLimitEditor C={C} F={F} bands={bands} kind="range"
                  value={blockRanges}
                  onChange={(v) => { setBlockRanges(v); AsyncStorage.setItem(K.blockRanges, v); }}
                  placeholder="or 108M-137M"
                  emptyText="Empty — nothing is blocked." />
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                  Band names or frequency pairs, comma separated — &quot;fm&quot;, &quot;airband&quot;,
                  &quot;88M-108M&quot;. Blocked always wins over allowed.{'\n\n'}
                  You are exempt: listening on this phone, and any session unlocked with the admin
                  password, tune anywhere the radio can hear.
                </Text>
  </>) : null;
  const secBody_radioUse = (advanced && radioUseEff === 'single') ? (<>
                {/* ★★★ WHAT THIS RECEIVER IS FOR, under WHERE it can tune. Stuart: "basically just
                    list all modes and decoders and allow the server owner to block them as needed"
                    — an RSP1B locked to HF has no business offering WFM or Adv RDS, and an aerial
                    that suits FM may be quite wrong for a DAB transmitter two miles away.
                    ★ A blocked entry is never OFFERED, in any client, rather than shown and then
                      refused: a control whose every use fails reads as a broken receiver instead
                      of somebody's decision (AGENTS.md). The server enforces it too, so it holds
                      for an old client or a hand-rolled tool. */}
                {/* ★★★ beta96 RADIO USE (Stuart 11-26) — the Setup page's radioUseWrap, the same choice */}
                {singleOpts.length > 0 && (
                  <View style={{ marginTop: 14 }}>
                    <Text style={[styles.section, { color: C.section, fontFamily: F }]}>RADIO USE</Text>
                    {([['general', 'General: listeners choose from the modes ticked below'], ['single', 'Single mode']] as const).map(([k, label]) => {
                      const on = k === 'general' ? !singleEff : !!singleEff;
                      return (
                        <TouchableOpacity key={k} onPress={() => setSingle(k === 'general' ? 'general' : (singleEff || (singleOpts.find((o) => !o.why)?.tok ?? 'general')))}
                          style={[styles.card, { borderColor: on ? C.keySelBorder : C.border, marginBottom: 6 }]}>
                          <Text style={{ color: on ? C.keySel : C.keyQuiet, fontFamily: F, fontSize: 13 }}>{label}{k === 'single' && singleEff ? ': ' + singleWords(singleEff, BG_ISM_WORDS) : ''}</Text>
                        </TouchableOpacity>
                      );
                    })}
                    <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                      Use this to lock the radio to a single mode such as ADS-B / AIS / VDL2. Only the selected decoder is available.
                    </Text>
                    {!!singleEff && (<>
                      <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6, marginTop: 6 }}>
                        {singleOpts.map((o) => (
                          <TouchableOpacity key={o.tok} disabled={!!o.why} onPress={() => setSingle(o.tok)}
                            style={[styles.card, { borderColor: singleEff === o.tok ? C.keySelBorder : C.border, paddingVertical: 4, opacity: o.why ? 0.5 : 1 }]}>
                            <Text style={{ color: singleEff === o.tok ? C.keySel : C.keyQuiet, fontFamily: F, fontSize: 12 }}>{o.label}</Text>
                          </TouchableOpacity>
                        ))}
                      </View>
                      <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                        {`This radio is single mode: ${singleWords(singleEff, BG_ISM_WORDS)}. `
                          + (singleDerived && !singleMode ? '(Worked out from the modes ticked below — kept when you next change it.) ' : '')
                          + (singleEff === 'sat' ? 'It follows the satellite passes itself; listeners land in SATELLITE and watch.'
                             : 'Listeners land in it and cannot leave it; new modes from updates never appear on this radio. The ticks below stay as they were for General.')}
                      </Text>
                    </>)}
                  </View>
                )}
  </>) : null;
  const secBody_modes = (advanced && radioUseEff === 'single') ? (<>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 14 }]}>
                  Modes and decoders — tap to switch off. A decoder's options sit under it.
                </Text>
                {/* ★★ V12 what the owner could change to get more (direct sampling, an upconverter) — the engine's words */}
                {(radioCapsNow?.hints ?? []).map((h) => (
                  <Text key={h} style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>{h}</Text>
                ))}
                <View style={singleEff ? { opacity: 0.4 } : undefined} pointerEvents={singleEff ? 'none' : 'auto'}>
                {(() => {
                  /* ★★★ THE TREE (2026-10-31) — the setup page's, drawn the same way: a decoder's options indented under
                   *  its switch, greyed with the reason while it is off (never hidden). */
                  // ★★ V12 and only what THIS radio can run (vibe_radio_caps.h — the Setup page's answer, radioCapsNow)
                  const full = modeTree();
                  const tree = full.filter((m) => !(isIcom && ICOM_NEVER_MODES.includes(m.id)) && !(isTef && TEF_NEVER_MODES.includes(m.id))).filter((m) => modeCapShown(full, m));
                  /* ★★★ beta96 the list with its "seen@" fixed first (NM.freeze — the same enforced list): every edit below starts
                   *  from it, so a "+id" tick can never move which switches count as new (a "+vormap" would read as a 93 list) */
                  const ownCsv = NM.freeze(blockedModes, modeGens);
                  const own = NM.ownSet(ownCsv);
                  // ★★ V12 off here only by its REGION DEFAULT — the owner has said nothing either way
                  // ★ the list as the server ENFORCES it: the owner's, plus the region and new-mode defaults, minus their words
                  const off = NM.enforcedOff(own, regionDefaults, modeGens);
                  const kids = (id: string) => tree.filter((m) => m.parent === id && !modeOwnRow(m));   // ★ b101 RDS is drawn in VHF
                  const deepOwn = own.has('ft8+deep') ? 1 : own.has('ft8-deep') ? -1 : 0;
                  const deepAuto = ft8DeepAutoFrom(benchRows);
                  const deepOn = deepOwn > 0 || (!deepOwn && deepAuto === true);
                  const airmOwn = own.has('wefax+airm') ? 1 : own.has('wefax-airm') ? -1 : 0;
                  const airmAuto = airmAutoFrom(benchRows);
                  const airmOn = airmOwn > 0 || (!airmOwn && airmAuto === true);
                  const setAirm = (to: 'on' | 'off' | 'auto') => {
                    const set = new Set(own); set.delete('wefax+airm'); set.delete('wefax-airm');
                    if (to !== 'auto') set.add(to === 'on' ? 'wefax+airm' : 'wefax-airm');
                    const v = [...set].join(',');
                    setBlockedModes(v); AsyncStorage.setItem(K.blockedModes, v);
                  };
                  const setDeep = (to: 'on' | 'off' | 'auto') => {
                    const set = new Set(own); set.delete('ft8+deep'); set.delete('ft8-deep');
                    if (to !== 'auto') set.add(to === 'on' ? 'ft8+deep' : 'ft8-deep');
                    const v = [...set].join(',');
                    setBlockedModes(v); AsyncStorage.setItem(K.blockedModes, v);
                  };
                  /* ★★★ b104 Automatic / On / Off said as three keys, as on the setup page (Stuart 12-13: "ticking that box does it
                   *  force it on or does it stay in auto mode?") — never a tick that cannot show which of the three it is. */
                  const triKeys = (m: ModeEntry, inert: ModeEntry | null, own: number, auto: boolean | null, set: (to: 'on' | 'off' | 'auto') => void) => (
                    <View style={{ flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 6, opacity: inert ? 0.45 : 1 }}>
                      <Text style={{ color: C.keyAct, fontFamily: F, fontSize: 12 }}>{m.label}</Text>
                      {([['auto', `Automatic${auto === null ? '' : auto ? ' (on here)' : ' (off here)'}`, own === 0], ['on', 'On', own > 0], ['off', 'Off', own < 0]] as const).map(([k, t, lit]) => (
                        <TouchableOpacity key={k} disabled={!!inert} onPress={() => set(k)} accessibilityLabel={`${m.label}: ${t}`}
                          accessibilityState={{ selected: lit }}
                          style={{ paddingVertical: 6, paddingHorizontal: 10, borderRadius: 6, borderWidth: 1,
                                   borderColor: lit ? C.keyBorderAct : C.keyBorder, opacity: lit ? 1 : 0.6 }}>
                          <Text style={{ color: lit ? C.keyAct : C.keyQuiet, fontFamily: F, fontSize: 12 }}>{t}</Text>
                        </TouchableOpacity>
                      ))}
                    </View>
                  );
                  const toggle = (m: ModeEntry) => {
                    if (m.id === 'ft8+deep') { setDeep(deepOn ? 'off' : 'on'); return; }   // ★ the owner's own choice wins
                    if (m.id === 'wefax+airm') { setAirm(airmOn ? 'off' : 'on'); return; }   // ★★★ b101 the same
                    const set = new Set(own);
                    // ★ CHECKED means OFFERED (the CSV lists what is OFF) — except a "+" option, IN the CSV when on.
                    //   Turning one off removes that token and nothing else.
                    // ★★ V12 a REGION-DEFAULT switch records the owner's word either way ("+id" on, "id" off), so the
                    //    default never overwrites it.
                    const wasOff = m.on ? !set.has(m.id) : off.has(m.id);
                    NM.splitExpand(set);   // ★★ b101 a plain "dsc" becomes its bands first, so one band can come back on
                    if (m.on) { if (wasOff) set.add(m.id); else set.delete(m.id); }
                    else if (wasOff) { set.delete(m.id); if (regionDefaults[m.id] || NM.modeIsNew(m.id, set, modeGens)) set.add('+' + m.id); }
                    else { set.delete('+' + m.id); set.add(m.id); }
                    NM.splitCanon(set);
                    // ★★★ beta96 a tap = the owner has seen this list (stamp), and never a radio with no modes at all
                    const v = NM.stamp([...set].join(','), modeGens, regionDefaults);
                    if (!m.on && !wasOff && NM.noneLeft(v, regionDefaults, modeGens)) {
                      setModeAllNote(`Not switched off \u2014 ${m.label} is the last mode on, and a server needs one.`);
                      return;
                    }
                    setModeAllNote('');
                    setBlockedModes(v); AsyncStorage.setItem(K.blockedModes, v);
                    // ★★★ BLOCKING DAB REMOVES THE DAB LANDING STATION — and says so.
                    if (m.id === 'dab' && !wasOff && landingDabCh >= 0) {
                      setDabLanding(-1, 0, '');
                      setDabLandNote('DAB is blocked on this radio, so its DAB landing station has been '
                        + `removed \u2014 listeners will start on ${plainLandingWords()} instead.`);
                    } else if (m.id === 'dab' && wasOff) setDabLandNote('');
                  };
                  const chip = (m: ModeEntry, inert: ModeEntry | null) => {
                    const isOff = m.id === 'ft8+deep' ? !deepOn : m.id === 'wefax+airm' ? !airmOn : m.on ? !off.has(m.id) : off.has(m.id);
                    return (
                      <TouchableOpacity key={m.id} disabled={!!inert} onPress={() => toggle(m)}
                        accessibilityLabel={inert ? `${m.label}: ${inert.label} is off` : m.label}
                        style={{
                          paddingVertical: 6, paddingHorizontal: 10, borderRadius: 6,
                          borderWidth: 1,
                          borderColor: isOff ? C.keyBorder : C.keyBorderAct,
                          opacity: isOff || inert ? 0.45 : 1,
                        }}>
                        <Text style={{ color: isOff ? C.keyQuiet : C.keyAct, fontFamily: F, fontSize: 12 }}>
                          {m.label}
                        </Text>
                      </TouchableOpacity>
                    );
                  };
                  const draw = (m: ModeEntry): React.ReactNode => {
                    const inert = modeOffAncestor(tree, m.id, off);
                    if (m.node === 'dabScan') {
                      // ★ DAB's whole-multiplex label scan — only on Lite, the only place it is a choice (as before)
                      if (!isLite) return null;
                      return (
                        <View key={m.id} style={{ flexBasis: '100%', opacity: inert ? 0.45 : 1 }}>
                          <OptRow C={C} F={F} active={dabScanLabels === 1} disabled={!!inert}
                            label="Read every station's name and text on the multiplex"
                            onPress={() => {
                              const v = dabScanLabels === 1 ? 0 : 1;
                              setDabScanLabels(v); AsyncStorage.setItem(K.dabScanLabels, String(v));
                              (NativeModules as any).VibeLocalSDR?.setDabScanLabels?.(v);   // ★★ applied now as well as saved
                            }} />
                        </View>
                      );
                    }
                    if (m.node === 'dabOwn') {
                      /* ★★★ b101-setup-parity DAB: EACH LISTENER THEIR OWN STATION (RadioConfig::dabOwnStation; the Setup page's
                       *  select and note, utils/dabOwnStation.ts the same rule as its dabOwnText). Greyed with DAB. */
                      const limit = Math.max(1, parseInt(usersText, 10) || 1);
                      const pick = (v: number) => { setDabOwnStation(v); void AsyncStorage.setItem(K.dabOwnStation, String(v)); };
                      return (
                        <View key={m.id} style={{ flexBasis: '100%', gap: 6, opacity: inert ? 0.45 : 1 }}>
                          <Text style={[styles.hint, { color: C.text, fontFamily: F }]}>DAB: each listener their own station</Text>
                          <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6 }}>
                            {([[-1, 'As the benchmark says'], [1, 'On'], [0, 'Off']] as [number, string][]).map(([v, l]) => (
                              <TouchableOpacity key={v} disabled={!!inert} onPress={() => pick(v)}
                                style={{ paddingVertical: 6, paddingHorizontal: 10, borderRadius: 6, borderWidth: 1,
                                         borderColor: dabOwnStation === v ? C.keyBorderAct : C.keyBorder }}>
                                <Text style={{ color: dabOwnStation === v ? C.keyAct : C.key, fontFamily: F, fontSize: 12 }}>{l}</Text>
                              </TouchableOpacity>))}
                          </View>
                          <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                            On, every listener on a shared dial can pick their own station inside the multiplex, and the rest keep
                            theirs. Listeners on the same station share one decode. The multiplex itself stays shared. Off, a pick
                            changes the station for everyone, as before.
                          </Text>
                          <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>{dabOwnText(dabOwnStation, dabOwnN, limit)}</Text>
                        </View>
                      );
                    }
                    if (m.node === 'bandModes') {
                      /* ★★ V12 Band, mode by mode — the setup page's bandModeRender: Auto lets the governor decide, Always
                       *  decodes the mode every period, Off never runs it in Band. Greyed with its switch, never hidden. */
                      const modes = Object.keys(DIGI_MODE_STYLE);
                      if (!modes.length) return null;
                      const word = (id: string) => (own.has('spotsband-' + id) ? 'off' : own.has('spotsband+' + id) ? 'always' : 'auto');
                      const pick = (id: string, w: 'auto' | 'always' | 'off') => {
                        const s = new Set(own);
                        s.delete('spotsband-' + id); s.delete('spotsband+' + id);
                        if (w === 'off') s.add('spotsband-' + id);
                        if (w === 'always') s.add('spotsband+' + id);
                        const v = [...s].join(',');
                        setBlockedModes(v); AsyncStorage.setItem(K.blockedModes, v);
                      };
                      return (
                        <View key={m.id} style={{ flexBasis: '100%', gap: 6, opacity: inert ? 0.45 : 1 }}>
                          <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                            Band skimmer, mode by mode. The band skimmer reads every mode on a band at once. To keep that affordable
                            it decodes a mode only while its window has something in it, drops depth (extra passes) before it
                            drops a mode, and when the CPU is short it drops the least-used modes first. Auto lets it decide.
                            Always decodes the mode every period, even when its window looks empty and even over budget. Off
                            never runs it in Band. Listeners see each mode{'’'}s state in the spots box.
                          </Text>
                          {modes.map((sm) => {
                            const id = sm.toLowerCase(), w = word(id);
                            return (
                              <View key={id} style={{ flexDirection: 'row', alignItems: 'center', gap: 6, flexWrap: 'wrap' }}>
                                <Text style={{ color: C.text, fontFamily: F, fontSize: 12, minWidth: 48 }}>{sm}</Text>
                                {(['auto', 'always', 'off'] as const).map((o) => (
                                  <TouchableOpacity key={o} disabled={!!inert} onPress={() => pick(id, o)}
                                    accessibilityLabel={`${sm} in Band: ${o}`}
                                    style={{ paddingVertical: 5, paddingHorizontal: 9, borderRadius: 6, borderWidth: 1,
                                             borderColor: w === o ? C.keyBorderAct : C.keyBorder }}>
                                    <Text style={{ color: w === o ? C.keyAct : C.keyQuiet, fontFamily: F, fontSize: 12 }}>
                                      {o === 'auto' ? 'Auto' : o === 'always' ? 'Always' : 'Off'}
                                    </Text>
                                  </TouchableOpacity>
                                ))}
                              </View>
                            );
                          })}
                        </View>
                      );
                    }
                    // ★★★ b104 Off / Admin only / Everybody (utils/textReach.ts) — the reusable choice, greyed with its mode
                    if (m.reach) return (
                      <TextReachChoice key={m.id} C={C} F={F} hint={styles.hint} entry={m} csv={blockedModes} inert={!!inert}
                        capOk={(id) => capsAllowMode(radioCapsNow, id)}
                        onChange={(v) => { setBlockedModes(v); AsyncStorage.setItem(K.blockedModes, v); }} />
                    );
                    const k = kids(m.id);
                    const self = !m.on && off.has(m.id) ? m : null;
                    const rdWhy = m.on ? undefined : regionDefaults[m.id]
                      || (NM.modeIsNew(m.id, own, modeGens)   // ★★★ beta96 a switch this update added
                        ? (NM.newModeOff(m.id, own, modeGens) ? 'NEW (off until you tick it)' : 'NEW in this update') : undefined);
                    const box = rdWhy ? (
                      <View key={m.id} style={{ flexDirection: 'row', alignItems: 'center', gap: 6, flexShrink: 1 }}>
                        {chip(m, inert)}
                        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, flexShrink: 1 }]}>{rdWhy}</Text>
                      </View>
                    ) : m.id === 'lora+all' ? (
                      <View key={m.id} style={{ flexBasis: '100%', gap: 4 }}>
                        {chip(m, inert)}
                        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, opacity: inert ? 0.45 : 1 }]}>
                          Off, LoRa still listens: always on the default channels (on 868 MHz Meshtastic LongFast, MeshCore and
                          LoRaWAN 868.1, 868.3 and 868.5; on 433 MHz Meshtastic LongFast and MeshCore), plus as many more of the
                          band plan's channels as the benchmark says this phone can afford. On, it listens on every channel the
                          capture holds.
                        </Text>
                      </View>
                    ) : m.id === 'ft8+deep' ? (
                      <View key={m.id} style={{ flexBasis: '100%', gap: 4 }}>
                        {triKeys(m, inert, deepOwn, deepAuto, setDeep)}
                        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, opacity: inert ? 0.45 : 1 }]}>
                          {FT8_DEEP_HINT}{' '}
                          {deepOwn ? `Set ${deepOwn > 0 ? 'On' : 'Off'} by you \u2014 pick Automatic to hand it back.`
                            : `Automatic: ${deepAuto === null ? 'this server measures itself once, when it is idle, and decides'
                              : `${deepAuto ? 'on' : 'off'} \u2014 from this phone\u2019s benchmark`}.`}
                        </Text>
                      </View>
                    ) : m.id === 'wefax+airm' ? (
                      <View key={m.id} style={{ flexBasis: '100%', gap: 4 }}>
                        {triKeys(m, inert, airmOwn, airmAuto, setAirm)}
                        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, opacity: inert ? 0.45 : 1 }]}>
                          {AIRM_HINT}{' '}
                          {airmOwn ? `Set ${airmOwn > 0 ? 'On' : 'Off'} by you \u2014 pick Automatic to hand it back.`
                            : `Automatic: ${airmAuto === null ? 'this server measures itself once and decides'
                              : `${airmAuto ? 'on' : 'off'} \u2014 from this phone\u2019s benchmark`}.`}
                        </Text>
                      </View>
                    ) : m.id === 'lora-meshlog' ? (
                      <View key={m.id} style={{ flexBasis: '100%', gap: 4 }}>
                        {chip(m, inert)}
                        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, opacity: inert ? 0.45 : 1 }]}>{MESHLOG_NOTICE}</Text>
                      </View>
                    ) : m.id === 'avdata+8m' ? (
                      <View key={m.id} style={{ flexBasis: '100%', gap: 4 }}>
                        {chip(m, inert)}
                        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, opacity: inert ? 0.45 : 1 }]}>{AVDATA_8M_NOTICE}</Text>
                      </View>
                    ) : m.id === 'ais+8m' ? (
                      <View key={m.id} style={{ flexBasis: '100%', gap: 4 }}>
                        {chip(m, inert)}
                        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, opacity: inert ? 0.45 : 1 }]}>{AIS_8M_NOTICE}</Text>
                      </View>
                    ) : chip(m, inert);
                    if (!k.length) return box;
                    return (
                      <View key={m.id + ':group'} style={{ flexBasis: '100%', gap: 6 }}>
                        <View style={{ flexDirection: 'row' }}>{box}</View>
                        <View style={{ marginLeft: 10, paddingLeft: 12, borderLeftWidth: 2, borderLeftColor: C.border,
                                       flexDirection: 'row', flexWrap: 'wrap', gap: 8, opacity: self || inert ? 0.6 : 1 }}>
                          {self && !inert && (
                            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, flexBasis: '100%' }]}>
                              Off while {self.label} is off — switch {self.label} on to use these.
                            </Text>
                          )}
                          {k.map(draw)}
                        </View>
                      </View>
                    );
                  };
                  /* ★★★ beta96 NEW MODES + ALL ON / ALL OFF (docs/v12/NEW-MODES-OFF.md). Every tap here is kept at once (this
                   *  screen has no Save), so ALL ON / ALL OFF leave an UNDO beside them — a mis-tap is one tap back. */
                  const nmState = NM.newModesState(own, modeGens);
                  const added = NM.newModeIds(own, modeGens).filter((id) => tree.some((m) => m.id === id));
                  const addedOff = added.filter((id) => NM.newModeOff(id, own, modeGens));
                  const label = (id: string) => (full.find((m) => m.id === id) || { label: id }).label;
                  const keepCsv = (v: string) => { setBlockedModes(v); AsyncStorage.setItem(K.blockedModes, v); };
                  const plainIds = (all: boolean) => (all ? full : tree).filter((m) => !m.on && !m.node).map((m) => m.id);
                  // ★★★ beta96 the landing map's mode first (VDL2 / ACARS → avdata, AIS, the VOR map, ISM; ADS-B as before)
                  const mapSwitch = mapOn ? keepModeSwitch(mapModes) : '';
                  const landingId = mapSwitch || (landingAdsb ? 'adsb' : landingDabCh >= 0 ? 'dab' : (landingMode === 'cw' ? 'cwu' : landingMode));
                  const allSet = (on: boolean, gid?: ModeGroupId) => {
                    // ★ ON: what this radio draws; OFF: every switch (hidden ones too, so one whole-radio mode left IS single-mode)
                    // ★★★ b101 `gid`: one band group's ALL ON / ALL OFF — only the switches drawn in that group
                    const bgSwitch = bgWhole ? keepModeSwitch(bgWhole) : '';   // ★★★ b96-bgsplit the background mode stays on too
                    const ids = gid ? tree.filter((m) => !m.on && !m.node && modeGroupOf(full, m) === gid).map((m) => m.id) : plainIds(!on);
                    const v0 = NM.allSet(ownCsv, on, ids, landingId, regionDefaults, modeGens, bgSwitch, !!gid);
                    if (v0 == null) { setModeAllNote('Not changed \u2014 a radio needs one mode left on. Set where new listeners start, then All off keeps that one.'); return; }
                    const v1 = NM.stamp(v0, modeGens, regionDefaults);
                    if (gid && !on && NM.noneLeft(v1, regionDefaults, modeGens)) {
                      setModeAllNote('Not changed \u2014 that would leave this radio with no mode at all.'); return;
                    }
                    setModeUndo(blockedModes);
                    keepCsv(v1);
                    const gname = gid ? (MODE_GROUPS.find((g) => g.id === gid)?.label ?? gid) + ': ' : '';
                    const kept = gid ? ids.filter((id) => id === landingId || id === bgSwitch) : [];
                    setModeAllNote(gid ? (on ? `${gname}every mode switched on.` : `${gname}everything off${kept.length ? ' except ' + kept.map(label).join(' and ') + ' (where new listeners start, or the background decoding)' : ''}.`)
                      : on ? 'Every mode switched on.' : `Everything off except ${label(landingId)}, where new listeners start`
                      + (bgSwitch && bgSwitch !== landingId ? `, and ${label(bgSwitch)}, the background decoding.` : '.'));
                    if (!on && landingId !== 'dab' && landingDabCh >= 0 && (!gid || ids.includes('dab'))) setDabLanding(-1, 0, '');
                  };
                  const btn = (key: string, text: string, onPress: () => void, active = false, disabled = false) => (
                    <TouchableOpacity key={key} onPress={onPress} disabled={disabled} accessibilityRole="button" accessibilityLabel={text}
                      accessibilityState={{ selected: active, disabled }}
                      style={{ paddingVertical: 6, paddingHorizontal: 10, borderRadius: 6, borderWidth: 1,
                               borderColor: active ? C.keyBorderAct : C.keyBorder, opacity: disabled ? 0.45 : 1 }}>
                      <Text style={{ color: active ? C.keyAct : C.keyQuiet, fontFamily: F, fontSize: 12 }}>{text}</Text>
                    </TouchableOpacity>
                  );
                  const polOn = !nmState.single && (nmState.policy > 0 || (nmState.policy === 0 && !nmState.restricted));
                  return (
                    <View>
                      {added.length > 0 && (
                        <View style={{ marginTop: 8, gap: 6 }}>
                          <Text style={[styles.hint, { color: C.text, fontFamily: F }]}>
                            {`This update added ${added.length === 1 ? 'a new switch' : added.length + ' new switches'}: ${added.map(label).join(', ')}. `
                              + (addedOff.length === added.length ? 'They are off until you tap them (marked NEW below).'
                                 : addedOff.length ? 'Those marked NEW below are off until you tap them.' : 'They are on.')}
                          </Text>
                          <View style={{ flexDirection: 'row' }}>
                            {btn('nmKeep', 'Keep as shown', () => keepCsv(NM.stamp(ownCsv, modeGens, regionDefaults)))}
                          </View>
                        </View>
                      )}
                      <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 8, marginTop: 8, alignItems: 'center' }}>
                        {btn('allOn', 'All on', () => allSet(true))}
                        {btn('allOff', 'All off', () => allSet(false))}
                        {modeUndo != null && btn('allUndo', 'Undo', () => { keepCsv(modeUndo); setModeUndo(null); setModeAllNote(''); })}
                      </View>
                      {!!modeAllNote && (
                        <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 4 }]}>{modeAllNote}</Text>
                      )}
                      {/* ★ On an Icom, WFM, DAB and Advanced RDS do not exist (an IQ demodulator's, and no Icom row in
                          icom_models.h has a WFM mode), so a chip to block them would block nothing.
                          ★★★ b101 GROUPED BY BAND (MODE_GROUPS), each with its own ALL ON / ALL OFF; a group this radio has
                          nothing in is not drawn. */}
                      {MODE_GROUPS.map((gr) => {
                        const rows = modeGroupRows(tree, gr.id);
                        if (!rows.length) return null;
                        return (
                          <View key={'grp:' + gr.id} accessibilityRole="none" accessibilityLabel={gr.label}
                                style={{ marginTop: 10, borderWidth: 1, borderColor: C.border, borderRadius: 8, padding: 8, gap: 6 }}>
                            <View style={{ flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 8 }}>
                              <Text style={{ color: C.text, fontFamily: F, fontSize: 12, fontWeight: '700', letterSpacing: 0.5 }}>{gr.label.toUpperCase()}</Text>
                              <Text style={[styles.hint, { color: C.textDim, fontFamily: F, flexShrink: 1 }]}>{gr.what}</Text>
                              <View style={{ flexDirection: 'row', gap: 6, marginLeft: 'auto' }}>
                                {btn('gOn:' + gr.id, 'All on', () => allSet(true, gr.id))}
                                {btn('gOff:' + gr.id, 'All off', () => allSet(false, gr.id))}
                              </View>
                            </View>
                            <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 8 }}>{rows.map(draw)}</View>
                          </View>
                        );
                      })}
                      {modeGens.now > 0 && (
                        <View style={{ marginTop: 10, gap: 6 }}>
                          <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>When an update adds new modes</Text>
                          <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 8 }}>
                            {btn('nmOn', 'Switch them on', () => keepCsv(NM.setPolicy(ownCsv, 'on')), polOn, nmState.single)}
                            {btn('nmOff', 'Leave them off until I tap them', () => keepCsv(NM.setPolicy(ownCsv, 'off')), !polOn, nmState.single)}
                          </View>
                          <Text style={[styles.hint, { color: C.textDim, fontFamily: F }]}>
                            {nmState.single
                              ? 'This radio offers one mode, so new modes always stay off \u2014 listeners cannot leave that mode.'
                              : nmState.policy ? 'Your choice.'
                              : nmState.restricted ? 'Automatic: you have switched some modes off, so new ones stay off until you tap them.'
                              : 'Automatic: nothing is switched off, so new ones come in on.'}
                          </Text>
                        </View>
                      )}
                    </View>
                  );
                })()}
                </View>
                {/* ★★★ b101 (Stuart 12-01) ONE TEXT, TWO READERS: vibe_setup_page.h #modeListenersNote */}
                <Text style={[styles.hint, { color: C.text, fontFamily: F, marginTop: 6 }]}>
                  These switches are what LISTENERS may use. Background decoding (below) is yours and is not limited by them.
                </Text>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                  Dimmed means switched off — listeners are never offered it at all. An option under a switch that is off
                  stays here, dimmed, until its switch is on again.
                </Text>
  </>) : null;
  const secBody_ceilings = (advanced && radioUseEff === 'single' && !isAudio) ? (<>
                {/* ★★★ NOT IN LOCKED-RANGE MODE. A pinned window is ONE band, so a per-band
                    ceiling has no second band to differ from — the whole receiver takes the one
                    gain. The web page hides it in this mode for the same reason (Stuart,
                    2026-08-21: "per band gain isnt needed in this mode as it is a locked range").*/}
                {/* ★ Not on an Icom: these are ceilings on OUR gain stages; an Icom's RF gain is the radio's own,
                    and who may touch it is the ICOM TRANSCEIVER card's "listeners may change its RF settings". */}
                <BandLimitEditor C={C} F={F} bands={bands} kind="gain" allowAll
                  /* ★★★ THE AIRSPY R2 / MINI's LIMIT IS A CURVE AND A POSITION ON IT, not dB — its
                       22 preset positions in the server's tenths, a Linearity / Sensitivity choice
                       and LIMIT / LOCK (Stuart, 2026-09-28). Every other radio: exactly as before. */
                  gainSteps={radio?.driver === 'airspy' ? ASP_POSITIONS : RTL_GAINS}
                  curveable={radio?.driver === 'airspy'}
                  curves={gainCurves}
                  onCurvesChange={(v) => { setGainCurves(v); AsyncStorage.setItem(K.gainCurves, v); }}
                  value={gainLimits}
                  onChange={(v) => { setGainLimits(v); AsyncStorage.setItem(K.gainLimits, v); }}
                  /* ★★ THE LOCK, PER BAND — the phone's half of the setup page's "Lock this band".
                       Pick "All bands" and lock that and the whole radio is fixed, which is how a
                       radio-wide lock is spelled: "all bands" was always just another band. */
                  lockable
                  locks={gainLocks}
                  onLocksChange={(v) => { setGainLocks(v); AsyncStorage.setItem(K.gainLocks, v); }}
                  /* ★★★ THE HACKRF NEEDS A SECOND NUMBER TO BE SET WITH. LNA + VGA = 30 dB describes
                       a family of radios, not one — so a FIXED HackRF band carries where between the
                       two stages that total sits. Only on a HackRF, and only when the band is being
                       locked: as a limiter the listener still chooses their own split, which is
                       today's behaviour and stays. The SDRplay's IF ceiling has no equivalent here
                       on purpose — there is no SDRplay on Android, and a control with no radio to
                       act on is one to leave out rather than ship inert (AGENTS.md). */
                  splittable={radio?.driver === 'hackrf'}
                  splits={gainSplits}
                  onSplitsChange={(v) => { setGainSplits(v); AsyncStorage.setItem(K.gainSplits, v); }}
                  /* ★★★ THE TUNER'S IF FILTER, PER BAND — the setup page's "IF filter for this band",
                       which the phone and the TV never had (Stuart, 2026-09-28: the Sony's FM band at
                       1.4 MHz). RTL only: it is the R820T's filter, written through
                       rtlsdr_set_tuner_bandwidth, and on any other radio the menu would accept a width
                       and change nothing (AGENTS.md). A width stored earlier stays in the config. */
                  ifable={isRtl}
                  ifLimits={ifBwLimits}
                  onIfLimitsChange={(v) => { setIfBwLimits(v); AsyncStorage.setItem(K.ifBwLimits, v); }}
                  placeholder="max, e.g. 25 dB"
                  emptyText="No ceilings — listeners have the full range." />
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                  {radio?.driver === 'airspy'
                    ? 'On this Airspy a band rule is a gain mode and a position on it: pick Linearity '
                      + 'or Sensitivity, then the position. In that band listeners get only that '
                      + 'mode\'s slider — up to your position with Limit, fixed at it with Lock — and '
                      + 'no Free mode, manual stages or AGCs. Other bands keep every control.\n\n'
                    : ''}
                  Cap the bands that overload and leave the rest open — a strong local FM
                  transmitter is the usual reason, while HF wants everything the radio has.
                  &quot;all&quot; caps everywhere; a tighter per-band ceiling still wins.{'\n\n'}
                  Lock a band and its ceiling becomes the SETTING: the gain sits exactly there and
                  listeners get no gain controls at all on it. Leave it unlocked and they keep the
                  controls and simply cannot go past it — so FM can be held at one figure while HF
                  stays adjustable underneath a ceiling.{'\n\n'}
                  The return gain is applied when the LAST listener leaves, so somebody who turns it
                  up does not leave it up for the next person. Tuning into a capped band brings the
                  gain down automatically.
                  {isRtl
                    ? '\n\nIF filter: left on Automatic, the filter is as wide as the sample rate needs. '
                      + 'Narrow it for a band whose aerial hands the tuner too much at once — a long wire '
                      + 'on FM is the usual case, where 1.4 MHz can be worth many dB of clean signal. The '
                      + 'gain can be left alone and only the filter set. Unlocked it is a limit the '
                      + 'automatic filter still narrows under; locked, it is the width, fixed.'
                    : ''}
                </Text>
  </>) : null;
  /* ── ★★★ beta96 b96-setupux the sections: title, the one line, the RED "!" (the refusals start() and the server make —
   *     the admin password Start insists on, the flight-tracker entry Start refuses, PSK Reporter's "Not sending: it needs
   *     your callsign", the satellite engine's "no location set"), and the body above. ── */
  /* ★★★ beta96 three states: `must` = what STOPS a start (startBlocks — red only after a START it stopped), `advise` = worth
   *  setting, the server runs without it (amber). Neither = green. */
  type SecDef = { key: string; title: string; summary: string; must: string; advise?: string; body: React.ReactNode };
  /* ★★★ b96-serverchoice HOOKS: `serverChoiceTop` is drawn at the very top of the screen (the TOP BAR); a section put in
   *  `serverChoiceSections.devicePassword` is drawn in SERVER_GROUPS' Security group at its 'devicePassword' slot (after the
   *  benchmark and protocol, before the admin password and PIN). Both empty on this branch. */
  // ★ SC beta96 filled: START first (the same checks as the bottom START — pressStart) and the device-only password / PIN.
  const serverChoiceTop: React.ReactNode = (
    <ServerTopBar C={C} F={F} running={null} mdnsHost="" starting={starting}
      refusal={startRefused || undefined}
      onStart={pressStart} onStop={() => {}} hasAdminPassword={!needsAdminPw} remoteOn={remoteAccess}
      onServerType={!vibeServerOnly ? undefined : () => navigation.replace('ServerChoice', { choose: true })} />
  );
  const serverChoiceSections: { devicePassword?: SecDef } = {
    devicePassword: { key: 'devicePassword', title: 'Change admin password / PIN', body: scDeviceCreds,
                      summary: 'On this device \u2014 no old password needed', must: '' },
  };
  const vs = protoEff === 'vibeserver';
  const n = (v: any) => Number(v) || 0;
  const rangeCount = (csv: string) => String(csv || '').split(',').map((x) => x.trim()).filter(Boolean).length;
  const serverSecs: SecDef[] = [
    { key: 'bench', title: 'What this device can carry', body: secBody_bench,
      summary: benchBusy ? 'Measuring…' : benchRows.length ? `Measured · ${benchRows.length} decoders timed` : 'Not measured yet', must: '' },
    { key: 'protocol', title: 'Protocol', body: secBody_protocol, summary: protoEff === 'vibeserver' ? 'VibeServer' : 'RTL-TCP', must: '' },
    ...(serverChoiceSections.devicePassword ? [serverChoiceSections.devicePassword] : []),
    { key: 'security', title: 'Admin password and PIN', body: vs ? secBody_security : null,
      summary: [!prefsRead ? 'Reading…' : adminPw.trim() ? 'Admin password set' : 'No admin password', pinMode === 'off' ? 'no PIN' : 'PIN on'].join(' · '),
      must: blockOf('security'),
      advise: remoteAccess ? '' : 'Remote settings off: settings can only be changed on this device' },
    { key: 'serverName', title: 'Server name', body: secBody_serverName, summary: name.trim() || 'VibeSDR', must: '' },
    { key: 'network', title: 'Local Network', body: secBody_localName,   // ★ b100 the Setup page's new name (Stuart 11-30)
      summary: (advertise ? 'Advertised as ' : 'Hidden · ') + (name.trim() || 'VibeSDR'), must: '' },
    { key: 'location', title: 'Where this receiver is', body: vs ? secBody_location : null,
      summary: (locMoving ? 'On the move' : locMode === 'manual' ? locCity.trim() : 'Not set') + (publicOnTour ? ' · On tour' : ''),
      must: '', advise: locationMust(locMode, !!locCity.trim(), !!locMoving) },
    { key: 'webClient', title: 'Web client', body: vs ? secBody_webClient : null,
      summary: webServer ? 'Browsers can connect' : 'The app only', must: '' },
    // ★★★ b100 MAPS AND GALLERY — the Setup page's one card (Stuart 11-30): the gallery's storage first, then the optional
    //    air & sea map viewers and the landing screen. One line: the size, who sees it, where it shows.
    { key: 'mapsGallery', title: 'Maps and gallery', body: vs ? secBody_mapsGallery : null,
      summary: [`${n(galleryMb)} MB`, galleryPublic ? 'everyone sees it' : 'only you',
                landingLinksSummary(landingLinks, landingLinksWhere, galleryPublic)].join(' · '), must: '' },
    { key: 'community', title: 'VibeSDR community map', body: vs ? secBody_community : null,
      summary: communityMap ? 'Sharing to the community map' : 'Not sharing', must: '' },
    { key: 'aircraftFeeds', title: 'Aircraft feeds from other receivers', body: vs ? secBody_aircraftFeeds : null,
      summary: feeds.length ? feeds.map(feedTitle).join(' · ') : 'None', must: '' },
    { key: 'adsbFeed', title: 'Share ADS-B with flight trackers', body: vs ? secBody_adsbFeed : null,
      summary: [afModel.serve ? `Beast out :${afModel.port}` : '', afModel.push ? 'Feeding trackers' : ''].filter(Boolean).join(' · ') || 'Off',
      must: blockOf('adsbFeed') },
    { key: 'pskr', title: 'PSK Reporter', body: vs ? secBody_pskr : null,
      summary: pskrOn ? 'On · ' + (pskrCall || '?') + (wsprnetOn ? ' · WSPRnet' : '') + (pskrStatsOn ? ' · 24 h totals' : '') : 'Off',
      must: '', advise: pskrAdvice(pskrOn, pskrCall) },
    { key: 'audio', title: 'Audio', body: vs ? secBody_audio : null,
      summary: (['Off — everyone gets Opus', 'Listener’s choice', 'Only as a fallback for old browsers'] as const)[uncomp] ?? '', must: '' },
    { key: 'frameRate', title: 'Frame rate', body: vs ? secBody_fps : null,
      summary: (FPS_TIERS.find((t) => t.key === fps) || { label: '' }).label, must: '' },
    { key: 'eibi', title: 'Shortwave schedule', body: vs ? secBody_eibi : null,
      summary: (eibiMsg || 'Downloaded when the server starts').split('\n')[0], must: '' },
    // ★★★ b100 (Stuart 11-30: "decoders at once needs to go up with the processor governor and benchmark") THIS SERVER, after
    //    the benchmark — setupSections places them; the CPU priority stays beside them
    { key: 'decoders', title: 'Decoders at once', body: vs ? secBody_decoders : null,
      summary: (decoderMax > 0 ? `${decoderMax} at once` : 'Automatic') + (rttySkimWorkers > 0 ? ` · RTTY skimmer ${rttySkimWorkers} at a time` : ''), must: '' },
    // ★★★ b97-cpu-budget (setupSections 'bgPriority', straight after the limits): drawn only where the box-wide budget runs
    { key: 'bgPriority', title: 'Background decoding priority', body: vs ? secBody_bgPriority : null,
      summary: bgPrio && bgPrio.active ? (bgPrio.saved ? 'Your order' : 'Default order') + ` · ${bgPrio.rows.filter((r) => !r.fixed).length} decoders` : '', must: '' },
    // ★★ b100 CONNECTIONS — the Setup page's one card (Stuart 11-30): the trusted proxies, then the per-browser rule
    { key: 'connections', title: 'Connections', body: vs ? (<>{secBody_proxy}{secBody_connections}</>) : null,
      summary: [proxies.trim() ? 'Proxy ' + proxies.trim() : 'No proxy', oneRadioPerIp ? '1 per browser' : 'several per browser'].join(' · '), must: '' },
    { key: 'landingMsg', title: 'Landing screen message', body: vs ? secBody_landingMsg : null,
      summary: [landingMsg.trim().slice(0, 60), otherServers ? (otherServersOf(otherServers).length === 1 ? '1 other server' : `${otherServersOf(otherServers).length} other servers`) : ''].filter(Boolean).join(' · ') || 'None', must: '' },
    { key: 'battery', title: 'Battery', body: vs ? secBody_battery : null,
      summary: batteryPauseAt > 0 ? `Suspend at ${batteryPauseAt}%` : 'Never suspend', must: '' },
  ];
  const radioSecs: SecDef[] = !vs ? [] : [
    { key: 'name', title: 'SDR display name', body: secBody_name, summary: radioLabel.trim() || radio?.model || 'The name from the USB port', must: '' },
    { key: 'opMode', title: 'Operating mode',
      body: (secBody_howUsed || radioUseEff === 'locked' || secBody_radioUse)
        ? (<>{secBody_howUsed}{radioUseEff === 'locked' && centreBlock}{secBody_radioUse}</>) : null,
      summary: opModeSummary(radioUseEff, singleEff || '', singleEff ? singleWords(singleEff) : '', lockedCentre, rate), must: '' },
    { key: 'listeners', title: 'Listeners', body: (secBody_howMany || secBody_idleListeners) ? (<>{secBody_howMany}{secBody_idleListeners}</>) : null,
      summary: `${maxUsers} ${maxUsers === 1 ? 'listener' : 'listeners'}` + (askFirst ? ' · ask before tuning' : ''), must: '' },
    { key: 'antenna', title: 'Antenna', body: secBody_antenna, summary: antenna.trim() ? antenna.trim().slice(0, 60) : 'Not described', must: '' },
    // ★★ b100 (Stuart 11-30: "spectrum detail goes with the sample rate and fps settings") Zoom detail is part of this section
    //    now, after the rate; the RSP's notches and gain (RspSetupCard, in secBody_hardware) follow — "the sdrplay notch filters
    //    go with the gain"
    { key: 'hardware', title: isIcom ? 'Icom transceiver' : isTef ? 'TEF6686 receiver' : 'This radio’s hardware',
      body: (<>{radioUseEff === 'locked' && rateBlock}{secBody_zoom}{secBody_hardware}</>),
      summary: isTef ? `De-emphasis ${tefDeemph == null ? 'for this region' : tefDeemph === 0 ? 'off' : tefDeemph + ' \u00b5s'}` : isIcom ? (radio?.model || '') : [rate > 0 ? benchRateWords(rate) : 'Listeners choose the span', isRtl ? (rtlAgc ? 'AGC' : 'gain set') : '',
        secBody_zoom && zoomSpec ? 'sharp when zoomed' : ''].filter(Boolean).join(' · '),
      must: blockOf('hardware') },
    { key: 'whereTune', title: 'Where listeners may tune', body: secBody_whereTune,
      summary: !rangeCount(allowRanges) && !rangeCount(blockRanges) ? 'Anywhere the radio reaches'
        : [rangeCount(allowRanges) ? `${rangeCount(allowRanges)} allowed` : '', rangeCount(blockRanges) ? `${rangeCount(blockRanges)} blocked` : ''].filter(Boolean).join(' · '),
      must: '' },
    { key: 'gainLimits', title: 'Gain limits', body: secBody_ceilings,
      summary: rangeCount(gainLimits) ? `${rangeCount(gainLimits)} band ${rangeCount(gainLimits) === 1 ? 'limit' : 'limits'}` : 'No limits', must: '' },
    { key: 'modes', title: 'Modes and decoders', body: secBody_modes,
      summary: singleEff ? 'Only ' + singleWords(singleEff) : (() => { const off = blockedModes.split(/[,;\s]+/).filter((t) => t && !/[+@-]/.test(t)).length; return off ? `${off} switched off` : 'Everything on'; })(),
      must: '' },
    { key: 'rawIq', title: 'Raw IQ', body: secBody_rawIq, summary: rawIq ? 'On' : 'Off', must: '' },
    { key: 'landing', title: 'Where new listeners land', body: secBody_landing,
      summary: mapLandOn ? 'Map · ' + (mapWhich === 'amateur' ? 'Amateur' : 'Aviation & Maritime') : dabLandOn ? 'A DAB station'
        : landingHz > 0 ? `${Math.round(landingHz / 100) / 10} kHz ${String(landingMode).toUpperCase()}` : 'Where the last listener left it',
      must: '' },
    { key: 'background', title: 'Background decoding', body: !isAudio ? secBody_bg : null,
      summary: bgWhole ? (bgChosen.length ? keepName(bgChosen, BG_ISM_WORDS) : String(bgWhole)) : 'Manual', must: blockOf('background') },
    { key: 'fmDefaults', title: 'Broadcast FM defaults', body: secBody_fmDefaults,
      summary: fmDef.remember ? 'Remembers the last listener’s' : 'Returns to these', must: '' },
    // ★★ b100 LISTENER OPTIONS: the time limit and VFO A/B, one section (the Setup page's "PIN, time limit and VFO A/B" — the
    //    phone has no per-radio PIN: its PIN is the server's, under Admin password and PIN)
    { key: 'timeLimit', title: secBody_vfoB ? 'Time limit and VFO A/B' : 'Time limit per listener',
      body: (<>{secBody_timeLimit}{secBody_vfoB && (<><Text style={[styles.section, { color: C.section, fontFamily: F }]}>VFO A/B</Text>{secBody_vfoB}</>)}</>),
      summary: [limitMin > 0 ? (limitMin >= 60 ? `${limitMin / 60} h` : `${limitMin} min`) : 'Unlimited', secBody_vfoB ? (vfoB ? 'VFO A/B on' : 'VFO A/B off') : ''].filter(Boolean).join(' · '), must: '' },
    { key: 'nb', title: 'Impulse noise blanker', body: secBody_nb,
      summary: (['Off', 'Auto (below 30 MHz)', 'On'] as const)[nbWide] ?? '', must: '' },
    { key: 'power', title: 'When power returns', body: secBody_power,
      summary: startOnPowerSupported ? (startOnPower ? 'Starts by itself' : 'Waits for Start') : 'Press Start after a restart', must: '' },
    { key: 'idle', title: 'When nobody is listening', body: secBody_idle,
      summary: !alwaysOn ? `Power down ${idleGraceWords(idleGrace).toLowerCase()}` : 'Always on', must: '' },
    { key: 'dropout', title: 'If the radio drops out', body: secBody_dropout,
      summary: keepAlive ? 'Keep radio alive' : 'Stop after five minutes', must: '' },
  ];
  /* ★★★ beta96 the TAB in front of you (SERVER | RADIO); RTL-TCP has no radio tab (no radio settings of its own). */
  const tabNow: FullTab = vs ? fullTab : 'server';
  const redOf = (s: SecDef) => secState({ summary: s.summary, block: s.must, advise: s.advise ?? '', tried: !!secTried[s.key] });
  const secShownNow = (tabNow === 'server' ? serverSecs : radioSecs).filter((s) => !!s.body);
  // ★★★ beta98 b98-setup-groups the sections under their group headings — the web Setup page's groups, names and order
  const secRender = (list: SecDef[], groups: readonly SetupGroup[]) => groupSections(list.filter((s) => !!s.body), groups).map(({ group, items }, gi) => (
    <React.Fragment key={'grp-' + group.id}>
      <SetupGroupHead C={C} F={F} title={group.title} first={gi === 0} />
      {items.map((s) => {
        const st = redOf(s);
        return (
        <SetupSection key={s.key} sectionKey={s.key} title={s.title} summary={st.line} must={st.must} tone={st.tone}
          open={sectionOpen(secMemo, s.key, st.must)}
          onToggle={(k) => secPersist(toggleSection(secMemo, k, st.must))}
          onMustCleared={(k) => setSecMemo((m) => mustCleared(m, k))} C={C} F={F}>{s.body}</SetupSection>
        );
      })}
    </React.Fragment>
  ));
  /** The tab's mark: red when a START was refused for a section on it, amber when one advises, green otherwise. */
  const tabTone = (t: FullTab) => {
    const tones = (t === 'server' ? serverSecs : radioSecs).filter((s) => !!s.body).map((s) => redOf(s).tone);
    return tones.includes('red') ? 'red' : tones.includes('amber') ? 'amber' : 'green';
  };

  // ── Config view ───────────────────────────────────────────────────────────
  return (
    <SafeAreaView style={[styles.root, { backgroundColor: C.bg }]}>
      <ScrollView contentContainerStyle={{ padding: 18, paddingBottom: 40 }}>
        <Text style={[styles.h1, { color: C.text, fontFamily: F }]}>Server mode</Text>
        <Text style={[styles.sub, { color: C.textDim, fontFamily: F }]}>
          {!radio
            ? `Share a radio plugged into this device over your network. ${SERVABLE_RADIOS}`
            : icomHere === 'maybe'
            ? 'Share this device\u2019s radio over your network \u2014 if it is an Icom, press Start and allow it.'
            : isTef
            ? 'Share this device\u2019s TEF6686 receiver over your network \u2014 press Start and allow it; VibeServer then asks it over its USB lead.'
            : `Share this device's ${radio.model || 'SDR'} over your network.`}
        </Text>

        {/* ★★★ b96-serverchoice SLOT — THE TOP BAR (START / STOP SERVER first, the status with the /setup address) goes HERE,
            above everything else; the first-open choice (SET UP HERE / REMOTE SETUP) and the Simple / Full / RTL-TCP entry
            replace or precede the sections. `serverChoiceTop` is that branch's to fill; nothing else is drawn above it. */}
        {serverChoiceTop}
        {/* ★★★ WHAT THIS BOX CAN CARRY — at the top, because every setting below is a promise about work this
            device will have to do (Stuart, 2026-09-19). Lite measures ITSELF the first time; the main app
            offers the button, since a phone big enough to run the app is assumed to cope.
            ★★ It costs the radio about two minutes off the air, so the panel says so before it is pressed. */}
        {/* ★★★ THE SAME CONDITION AS THE ALERT IN start(), AND IT WAS NOT. The Alert fires on
            `!prefsRead`; this banner rendered on `!!prefsError`. Those are DIFFERENT failures: a read
            that never settles leaves prefsError NULL (see the deadline note on the load effect), so the
            Alert told the owner to press "Try reading them again" and the banner holding that button was
            never drawn at all. Stuart's Sony, 2026-09-26: *"it says reread your settings from the top of
            the screen there is no button to do that"* — and his photograph proves the case, because the
            dialog carried NO reason before "Everything here is a default", which only happens when
            prefsError is null.
            ★★ ONE RULE, TWO READERS, for the THIRD time in this one pair — the comment in start() already
               records correcting the wording in both places and still left the CONDITIONS apart. Wording
               is not the rule; the rule is "the read failed". ✗ Whoever changes one of these changes both.
            ★ `!prefsRead` is the authority: it is what start() refuses on, so it is what must offer the
              way out. prefsError, when there is one, only adds the reason.
            ★★★ BUT NOT WHILE THE READ IS STILL RUNNING (2026-09-30) — prefsRead starts false, so this
               drew "could not be read" on every cold start until the read landed; on slow storage that
               was seconds. start() splits the same two cases the same way. */}
        {!prefsRead && prefsLoading && prefsSlow && (
          <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginBottom: 12 }]}>
            {'Reading your saved settings — this device\'s storage is slow to answer. Start will work as '
             + 'soon as they have loaded.'}
          </Text>
        )}
        {!prefsRead && !prefsLoading && (
          <View style={{ borderLeftWidth: 3, borderLeftColor: C.badSoft, paddingLeft: 10, marginBottom: 12 }}>
            <Text style={[styles.hint, { ...meaningText(C.m, C.badSoft), fontFamily: F, marginBottom: 0 }]}>
              {`Your saved settings could not be read${prefsError ? ` (${prefsError})` : ''}. What you see `
               + `below are DEFAULTS — your settings are still stored on this device and have not been `
               + `touched, so do not start the server until this is fixed, or they will be overwritten.`}
            </Text>
            {/* ★★ AN ACTION, not an instruction the device may be unable to carry out. It already
                retried three times on its own; this is for the case where something was genuinely
                holding the database and has since let go. */}
            <TouchableOpacity onPress={() => setPrefsTry((n) => n + 1)}
                              style={{ marginTop: 8, alignSelf: 'flex-start', paddingVertical: 6,
                                       paddingHorizontal: 14, borderWidth: 1, borderColor: C.badSoft,
                                       borderRadius: 6 }}>
              <Text style={{ ...meaningText(C.m, C.badSoft), fontFamily: F, fontSize: 14 }}>↻ Try reading them again</Text>
            </TouchableOpacity>
          </View>
        )}
        {/* ★★★ beta96 b96-setupux OPEN ALL / CLOSE ALL — every section on this screen */}
        {/* ★★★ beta96 (Stuart 11-26) SERVER | RADIO — the web Setup page's tabs: one switch at the top, each tab its own
            collapsible sections in Stuart's order. The RADIO tab is this device's radio. */}
        {vs && (
          <SetupTabs C={C} F={F} tab={tabNow} onTab={setFullTab}
            tabs={FULL_TABS.map((t) => ({ id: t.id, label: t.id === 'radio' ? radioTabLabel(radioLabel.trim() || radio?.model || '') : t.label,
                                          tone: tabTone(t.id) }))} />
        )}
        <SectionAllRow C={C} F={F}
          onAll={(open) => secPersist(setAllSections(secMemo, secShownNow.map((s) => ({ key: s.key, must: redOf(s).must })), open))} />
        {tabNow === 'server' && secRender(serverSecs, SERVER_GROUPS)}
        {protoEff === 'vibeserver' ? (
          <>
            {tabNow === 'radio' && secRender(radioSecs, RADIO_GROUPS)}
            {/* ★★★ WARN WHILE SERVING, AND ONLY THEN. The phone is a SIMPLE-mode server: plug in
                and share, which is the behaviour people like, so a password is NOT forced here.
                But an owner who never opened this screen met the consequence as a stranger's
                demand for a password they had never set (issue #19, on the Mac, where one was
                being generated silently). Nothing is generated anywhere now — so the honest thing
                is to say plainly, at the moment it is true, that this receiver is unprotected.
                ★ Advice, not an error: it is a perfectly reasonable way to run a radio on your own
                  network, and the colour says "read this", not "you did something wrong". */}
            {running && needsAdminPw && (
              <View style={[styles.card, { borderColor: C.warnBorder, marginTop: 14 }]}>
                <Text style={{ color: C.warn, fontFamily: F, fontSize: 13 }}>
                  No admin password set
                </Text>
                <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 6 }]}>
                  Recommended if you are on a PUBLIC NETWORK, or intend to port forward this and
                  serve it to the internet — anyone who can reach the server can otherwise change
                  the gain, switch on the bias-T or alter the calibration. On your own home network
                  that is usually nobody but you, and no password is needed.{'\n\n'}
                  A listening PIN above is the other half: the PIN decides who may LISTEN, the
                  password decides who may CHANGE the radio.{'\n\n'}
                  Serving to the internet? Keep the web client on: it brings the controls that go
                  with being public — per-address monitoring and banning, tuning and gain limits,
                  and a connection log you can read from a browser wherever you are.
                </Text>
              </View>
            )}

            {error && (
              <View style={[styles.card, { borderColor: C.bad, marginTop: 14 }]}>
                <Text style={{ ...meaningText(C.m, C.bad), fontFamily: F, fontSize: 14 }}>{error}</Text>
              </View>
            )}

            {/* ★ SAY THERE IS NO SAVE BUTTON. Every setting here persists the moment it is
                changed and START applies them — but a settings screen with no Save invites the
                reasonable worry that nothing was kept (Stuart: "there is no save button but I
                assumed pressing start server was the save button", 2026-07-27). He was right,
                and having to assume is the problem. */}
            <Text style={[styles.hint, { color: C.textDim, fontFamily: F, marginTop: 16, textAlign: 'center' }]}>
              Settings are saved as you change them. Starting the server applies them.
            </Text>
            {/* ★★★ FULL MODE WILL NOT START WITHOUT AN ADMIN PASSWORD (Stuart, 2026-08-12). Not a
                generated one — issue #19 was a stranger being asked for a password that had been
                minted silently and shown to nobody. The owner types it or Full mode does not run.
                ★★ The button says WHY it is unavailable. A greyed-out control with no reason reads
                   as a broken app, and the reason is two lines above where nobody rereads. */}
            {/* ★★★ IT REFUSES WITH A REASON, rather than greying out. A disabled button explains
                nothing: the owner cannot tell "not allowed yet" from "this app is broken", and the
                remedy is a section away. Pressing it says what to do (Stuart, 2026-08-12: "it will
                give an error stating to setup an admin password first"). */}
            {/* ★★ THE BUTTON IS THE INSTRUCTION. Red and saying what is missing, rather than
                   green-and-refusing or greyed-out-and-silent: a disabled control cannot be told
                   apart from a broken app, and an error raised on tap puts the reason at the top
                   of the screen while the remedy is at the bottom. Stuart, 2026-08-17: "keep the
                   green serve now button red with the text set an admin password to serve".
                ★ Still pressable, and pressing it says where to go — the password field is far
                  enough down that "set one" is not obviously actionable on a phone. */}
            {/* ★★★ beta96 (Stuart 11-26) NOT RED WHILE BROWSING ANY MORE: the bottom START is green and runs the top one's
                checks (pressStart) — a missing setting is said when START is pressed: its tab selected, its section opened
                red with "!" and the reason, and one line naming it (above, and here). */}
            <TouchableOpacity
              style={[styles.startBtn, { borderColor: C.ok, backgroundColor: C.okBg }]}
              onPress={pressStart} disabled={starting}>
              {starting
                ? <ActivityIndicator color={C.ok} />
                : <Text style={{ color: C.ok, fontFamily: F, fontSize: 16 }}>▶ Start VibeServer</Text>}
            </TouchableOpacity>
          </>
        ) : (
          <TouchableOpacity style={[styles.startBtn, { borderColor: C.keyBorderAct, backgroundColor: C.keyBgStart }]}
            onPress={() => navigation.replace('RtlTcpServer', { name: name.trim() || 'VibeSDR RTL-SDR', advertise })}>
            <Text style={{ color: C.keyAct, fontFamily: F, fontSize: 16 }}>▶ Start RTL-TCP server</Text>
          </TouchableOpacity>
        )}

        {/* ★★★ ON LITE THIS IS THE ONLY SCREEN, so "Cancel" went back to nowhere: goBack() on the
            root of the stack does nothing at all, and the button sat there looking like the way
            out while being the one thing on the page that could not act. On a phone you would
            never notice — you leave with the system back gesture or by swiping the app away.
            ★★ A TV HAS NEITHER. Stuart, 2026-09-22: "on the sony TV there is no multitasking
               anymore so I cannot close the app". No recents to swipe, and back on the root of a
               single-screen app just sits there — so the app could not be closed by any means the
               remote has. The running screen has had "Stop server & close app" all along; the
               screen you are on BEFORE you start had nothing.
            ★ So on Lite it closes the app and says so. Nothing is running at this point — this is
              the pre-start screen — so there is no server to stop and no warning to give. */}
        <TouchableOpacity style={[styles.stopBtn, { borderColor: C.border }]}
          onPress={() => { if (isLite) BackHandler.exitApp(); else navigation.goBack(); }}>
          <Text style={{ color: C.key, fontFamily: F, fontSize: 15 }}>{isLite ? '✕ Close app' : '‹ Cancel'}</Text>
        </TouchableOpacity>
        {/* ★ The setup view is where an owner lands after a crash took the server down — see the note above. */}
        <ExportLogsLink color={C.keyQuiet} fontFamily={F} style={{ marginTop: 14 }} />
        {scReset}{/* ★ SC beta96 RESET ALL SETTINGS — the very bottom, after every section */}
        <LiteUpdate C={C} F={F} />
      </ScrollView>
    </SafeAreaView>
  );
}

function Row({ C, F, k, v, vc }: any) {
  return (
    <View style={styles.rowBetween}>
      <Text style={[styles.label, { color: C.textDim, fontFamily: F }]}>{k}</Text>
      <Text style={[styles.value, { color: vc, fontFamily: F }]}>{v}</Text>
    </View>
  );
}

function ProtoCard({ C, F, active, onPress, title, tag, desc }: any) {
  return (
    <TouchableOpacity onPress={onPress}
      style={[styles.protoCard, { borderColor: active ? C.keyBorderAct : C.border, backgroundColor: active ? C.keyBgCard : 'transparent' }]}>
      <View style={styles.rowBetween}>
        <Text style={{ color: active ? C.keyAct : C.key, fontFamily: F, fontSize: 17 }}>{title}</Text>
        <Text style={{ color: active ? C.keyAct : C.keyDim, fontFamily: F, fontSize: 11 }}>{tag}</Text>
      </View>
      <Text style={{ color: active ? C.textOnSel : C.textDim, fontFamily: F, fontSize: 12, lineHeight: 16, marginTop: 6 }}>{desc}</Text>
    </TouchableOpacity>
  );
}

function Pill({ C, F, active, label, onPress }: any) {
  return (
    <TouchableOpacity onPress={onPress}
      style={[styles.pill, { borderColor: active ? C.keyBorderAct : C.border, backgroundColor: active ? C.keyBgAct : 'transparent' }]}>
      <Text style={{ color: active ? C.keyAct : C.key, fontFamily: F, fontSize: 14 }}>{label}</Text>
    </TouchableOpacity>
  );
}

function OptRow({ C, F, active, label, hint, onPress, disabled }: any) {
  return (
    <TouchableOpacity style={[styles.optRow, { borderColor: active ? C.keyBorderAct : C.border },
                              disabled && { opacity: 0.45 }]}
                      onPress={disabled ? undefined : onPress} disabled={!!disabled}>
      {/* ★ The label column must FLEX and the tick stay fixed — a three-way policy choice
          needs a sentence to be choosable at all, and without the flex a long hint pushes
          the tick off the row. */}
      <View style={{ flex: 1, paddingRight: 10 }}>
        <Text style={{ color: active ? C.keyAct : C.key, fontFamily: F, fontSize: 15 }}>{label}</Text>
        {!!hint && (
          <Text style={{ color: C.textDim, fontFamily: F, fontSize: 11, marginTop: 3, lineHeight: 15 }}>
            {hint}
          </Text>
        )}
      </View>
      {active && <Text style={{ color: C.keyAct, fontFamily: F }}>✓</Text>}
    </TouchableOpacity>
  );
}

const styles = StyleSheet.create({
  root: { flex: 1 },
  h1: { fontSize: 24, marginBottom: 6 },
  sub: { fontSize: 13, lineHeight: 18, marginBottom: 16 },
  card: { borderWidth: 1, borderRadius: 10, padding: 14, marginBottom: 8, gap: 10 },
  protoCard: { borderWidth: 1, borderRadius: 10, padding: 14, marginBottom: 10 },
  rowBetween: { flexDirection: 'row', justifyContent: 'space-between', alignItems: 'center' },
  label: { fontSize: 11, letterSpacing: 1 },
  value: { fontSize: 15, flexShrink: 1, textAlign: 'right', marginLeft: 8 },
  section: { fontSize: 11, letterSpacing: 1, marginTop: 16, marginBottom: 6 },
  input: { borderWidth: 1, borderRadius: 8, paddingHorizontal: 12, paddingVertical: 10, fontSize: 16 },
  chip: { borderWidth: 1, borderRadius: 14, paddingHorizontal: 12, paddingVertical: 6 },
  regen: { borderWidth: 1, borderRadius: 8, paddingHorizontal: 14, paddingVertical: 8, marginLeft: 8 },
  hint: { fontSize: 11.5, lineHeight: 16, marginTop: 6 },
  pillRow: { flexDirection: 'row', gap: 8, marginBottom: 8 },
  pill: { borderWidth: 1, borderRadius: 8, paddingHorizontal: 16, paddingVertical: 9 },
  optRow: {
    borderWidth: 1, borderRadius: 8, paddingHorizontal: 14, paddingVertical: 12,
    marginBottom: 8, flexDirection: 'row', justifyContent: 'space-between', alignItems: 'center',
  },
  startBtn: { borderWidth: 1, borderRadius: 10, paddingVertical: 15, alignItems: 'center', marginTop: 20 },
  stopBtn: { borderWidth: 1, borderRadius: 10, paddingVertical: 14, alignItems: 'center', marginTop: 12 },
});

/** ★★★ b104 OFF / ADMIN ONLY / EVERYBODY — the reusable choice (utils/textReach.ts; the Setup page's textReachHtml). One row
 *  per message type of the group, the note, the warning ALWAYS beside it, and a confirm showing the warning again before
 *  Everybody. A new mode plugs in with a TEXT_REACH entry and a BLOCKABLE row carrying `reach` — nothing here changes. */
function TextReachChoice({ C, F, hint, entry, csv, inert, capOk, onChange }: {
  C: any; F: string | undefined; hint: any; entry: ModeEntry; csv: string; inert: boolean;
  capOk: (modeId: string) => boolean; onChange: (csv: string) => void;
}) {
  const key = entry.reach!;
  const g = TEXT_REACH[key];
  if (!g) return null;
  const mine = entry.only ? g.rows.filter((r) => entry.only!.includes(r.id)) : g.rows;   // ★★★ b104 this entry's rows
  const rows = mine.filter((r) => !r.cap || capOk(r.cap));
  if (!rows.length) return null;
  const multi = mine.length > 1;   // ★ one row drawn here (HFDL under HFDL): the row IS the label
  const pick = (rowId: string, lv: TextReachLevel) => {
    if (inert) return;
    const now = textReachLevel(key, rowId, csv);
    if (lv === now) return;
    const apply = () => onChange(textReachSet(csv, key, rowId, lv));
    if (lv < 2) { apply(); return; }
    const name = multi ? `${rows.find((r) => r.id === rowId)?.label ?? rowId} message text` : entry.label;
    Alert.alert(`Show to everybody?`, `${name}\n\n${g.warning}`, [
      { text: 'Cancel', style: 'cancel' },
      { text: 'Show it to everybody', style: 'destructive', onPress: apply },
    ]);
  };
  return (
    <View style={{ flexBasis: '100%', gap: 4, opacity: inert ? 0.45 : 1 }}>
      {multi && <Text style={{ color: C.text, fontFamily: F, fontSize: 12 }}>{entry.label}</Text>}
      {rows.map((r) => {
        const lv = textReachLevel(key, r.id, csv);
        return (
          <View key={r.id} style={{ flexDirection: 'row', alignItems: 'center', flexWrap: 'wrap', gap: 6 }}>
            <Text style={{ color: C.text, fontFamily: F, fontSize: 12, minWidth: multi ? 48 : undefined, flexShrink: 1 }}>
              {multi ? r.label : entry.label}
            </Text>
            {TEXT_REACH_WORDS.map((w, i) => (
              <TouchableOpacity key={w} disabled={inert} onPress={() => pick(r.id, i as TextReachLevel)}
                accessibilityRole="radio" accessibilityState={{ checked: lv === i, disabled: inert }}
                accessibilityLabel={`${multi ? r.label + ' message text' : entry.label}: ${w}`}
                style={{ paddingVertical: 5, paddingHorizontal: 9, borderRadius: 6, borderWidth: 1,
                         borderColor: lv === i ? C.keyBorderAct : C.keyBorder }}>
                <Text style={{ color: lv === i ? C.keyAct : C.keyQuiet, fontFamily: F, fontSize: 12 }}>{w}</Text>
              </TouchableOpacity>
            ))}
          </View>
        );
      })}
      <Text style={[hint, { color: C.textDim, fontFamily: F }]}>{g.note}</Text>
      <Text style={[hint, { color: C.textDim, fontFamily: F, fontWeight: '700' }]}>{g.warning}</Text>
    </View>
  );
}
