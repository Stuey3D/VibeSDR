/**
 * DecoderPanel — floating panel above the control bar.
 *
 * Appears when a decoder is active. Positioned dynamically:
 *   bottom = pillBottom + 8  (passed as prop from SDRScreen)
 *
 * Header row: status dot · decoder title · decoder type buttons (scrollable) · status text · ✕
 * Body: scrollable text output, character-drip style from decoder service.
 * Tap header to minimise/restore. ✕ to close.
 *
 * Matches VibeSDR_Mockup_SAVE.html #lsv-decoder-panel exactly.
 */

import { spotBandCell, spotViaText } from '../services/satTune';   // ★★★ beta97 spots via a satellite
import { plainEnglish } from '../utils/cwVocab';
// ★★ beta98 EXPLAIN for every amateur messaging mode — the web's explainer (web/client/src/main.ts spotMsgHtml)
import { explainSpot, explainFreeText, showRawUnder } from '../utils/amateurExplain';
import { countryForCallsign } from '../services/callsignCountry';
import React, { useCallback, useEffect, useLayoutEffect, useRef, useState } from 'react';
import { spotRowKey, skimWaitKey, spotsNavKey, spotsNavFollow, type SpotsZone } from '../utils/spotsNav';
import { digiModeStyle } from '../utils/digiModes';
import { fmtSpotTime } from '../utils/spotTime';   // ★ HH:MM:SS UTC, the slot's start (one helper, web + app)
import { spotDetailLine, spotMsgLine } from '../utils/spotMessage';   // ★★ beta94 the expanded row's message line
import {
  Animated,
  FlatList,
  Platform,
  Pressable,
  ScrollView,
  Share,
  StyleSheet,
  Text,
  TouchableOpacity,
  View,
  useWindowDimensions,
} from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { screenNavRef, screenNavFocus } from './ScreenNav';
import { captureRegion, useAnnounce, useKeyboardMode, noteTouchInteraction, useRepeatingKeys, NAV_REPEAT_KEYS, PANEL_IDLE_MS, useNavFocus, NAV_ADJUST } from './PanelNav';
import DecoderImageCanvas, { type DecoderImageHandle } from './DecoderImageCanvas';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { File, Paths } from 'expo-file-system';
import { NavtexQualityRow, SnrStripText, SnrTimeline } from './NavtexQuality';
import { SnrChip } from './SnrChip';   // ★ beta96 the colour-coded SNR per message
import { spotSnrMode } from '../utils/snrColour';   // ★★ beta96 decode quality + SNR
import { bodyTextBase, snrRanges } from '../utils/navtexQuality';
import { type NavtexAssembler, type NavtexMessage, navtexTitle, navtexLostPct, navtexBody, navtexFileName,
         navtexFileText } from '../utils/navtex';
import { SLANT_STEP, parseAlign, wefaxAlignKey, wefaxFormat, wefaxPreset, type WefaxAlign } from '../utils/wefaxAlign';
import { type MorseQuality, type SpotRow, type SpotsKind } from '../services/DecoderClient';
import { abbrCountry } from '../assets/countryAbbr';
import AircraftPanel from './AircraftPanel';
import CwView, { CallLink, cwItems } from './CwView';
import TranscriptText from './TranscriptText';   // ★ V12 callsigns in the captions
import JttyView, { jttyItems } from './JttyView';
import NcdxfView from './NcdxfView';   // ★ V12 NCDXF beacons
import BalloonView, { type BalloonPic } from './BalloonView';   // ★ V12 balloons
import type { BalloonReport } from '../services/balloons';
import type { NcdxfReport } from '../services/ncdxf';
import { gridToLatLon } from '../services/grid';
import { SvgXml } from 'react-native-svg';
import { navCardXml, NAV_SEARCHING, SARSAT_NOTE, vorStateText, type VorStatus } from '../services/navaids';   // ★ V12 VOR / ILS card, 406 MHz note
import DscView, { dscHasPos, type DscBoxKey } from './DscView';
import AprsView from './AprsView';   // ★ V12 APRS
import { pageRowView, pagingTimeUtc, type PageRow } from '../services/paging';   // ★★★ b104 PAGE: one row per page
import type { AprsBoxRow } from '../services/tracks';
import type { CwList, CwSpot } from '../services/cwList';
import type { JttySignal, JttySpot } from '../services/jtty';
import type { DscCall } from '../services/dsc';
import { spotFilterModes, spotModeMatches, spotChipText, type SpotModeState } from '../services/spotsBand';
import { bandSkimPending, bandSkimSignalFor, bandSkimText, BAND_SKIM_WAITING, type BandSkim, type BandSkimSignal } from '../services/bandSkim';   // ★★ beta92 the BAND SKIMMER
import { CW_Q_COLOURS } from '../services/cwList';
import { cwWpmText } from '../utils/cwFormat';
import { DecoderShell, DecoderHeader, DecoderTitle, DecoderKey, DecoderKeyLabel, DecoderBody,
         DECODER_FONT, decoderBodyInset, useDecoderSplit, useFlow, FlowUpper, FlowLower, usePanelSlot, PanelSlotOutlet, engraveStyle, useDecoderTokens, useDecoderStyles,
         type DecoderTokens } from './DecoderShell';
import StationLogo from './StationLogo';
import { scrollLane } from '../constants/popupTokens';
import type { Aircraft } from '../services/SDRBackend';
import { useRenderBank } from '../utils/renderBank';
import ScannerPanel, { type ScannerPanelProps, type ScannerNav } from './ScannerPanel';
import { useLinkedList } from './LinkedList';   // ★ beta96 DSC's one list across the crease
import { bigOffered } from '../utils/decoderShellLayout';
import type { ScanSource } from '../services/scanner';
import { SAME_IDLE } from '../services/alertDecoders';   // ★★ b101 SAME's empty-window words (the web's)
/** ★ A tuning move this large (Hz) while WEFAX or NAVTEX is open is a different transmission — see the retune effects.
 *  It is wider than a USB passband, so the tones have left it; fine-tuning a station onto its tones stays under it. */
const RETUNE_NEW_CHART_HZ = 3000;


// ── Types ──────────────────────────────────────────────────────────────────────

export type DecoderType = 'rtty' | 'navtex' | 'wefax' | 'sstv' | 'morse' | 'whisper' | 'ft8'
                        | 'time' | 'transcribe' | 'cw' | 'psk' | 'jtty' | 'ncdxf' | 'balloon' | 'tones' | 'lrpt' | 'vor' | 'sarsat' | 'dsc' | 'sitora' | 'same' | 'selcal' | 'ale' | 'mfsk' | 'hell' | 'paging' | 'scanner' | 'aprs' | 'hfdl' | 'fctlm' | 'orbcomm' | 'xpdr' | null;
// ★ V12 FELD HELL is drawn, so it is a picture here (PREV, SAVE, CLR, zoom) — plainly, without WEFAX's ADJ
const IMAGE_DECODERS: DecoderType[] = ['wefax', 'sstv', 'hell'];   // ★★★ beta98 METEOR's picture is the SATELLITES panel's

export interface DecoderPanelProps {
  /** Called with true while the box is open and not minimised — the screen hides the station strip then. */
  onShownChange?: (shown: boolean) => void;
  /** ★ On a short portrait window (SDRScreen boxTopLimit): the box fills from here down to the controls,
   *  and BIG / SMALL go. */
  topLimit?: number;
  /** ★ BIG's ceiling — just below the status row (SDRScreen boxTopSafe). */
  topSafe?: number;
  /** ★ Opens the tune box. Needed because on DAB this panel owns the keyboard outright, so
   *  Enter never reaches the main screen — see the T shortcut below. */
  onOpenFreq?: () => void;
  activeDecoder: DecoderType;
  decoderText:   string;
  /** ★★★ b104 PAGE: one row per page (paging.ts pageRowsAdd) — drawn in place of the text flow; [] = the text as ever. */
  pageRows?:     PageRow[];
  /** ADS-B: the structured aircraft table. When present it REPLACES the text body —
   *  the records carry far more than the flattened "CALLSIGN 39700ft 434kt -25dB"
   *  line ever could (registry country, vertical trend, range and bearing). */
  aircraft?:     Aircraft[];
  decoderStatus: string;   // 'listening…' | 'decoding…' | custom
  /** ★★★ b101 the clean-up strip under the live WEFAX picture ("Auto Interference Removal Active · radar 40 Hz −16 dB" /
   *  "… Standing By"); "" = none (decoderInput.ts cleanupStripText). Never drawn into the picture: SAVE keeps the chart. */
  cleanupText?:  string;
  cleanupActive?: boolean;
  decoding:      boolean;  // true = green dot
  /** The tuned (dial) frequency, Hz — WEFAX SHIFT / SLANT are remembered per frequency. */
  tunedHz?:      number;
  bottomOffset:  number;   // distance from bottom of screen (pillTop - 8)
  /** Clear the text output (skin CLR — text decoders only). */
  onClear?:      () => void;
  /** ★ A line with one action key above the text (TRANSCRIBE: "this station is believed to be Mandarin … DOWNLOAD"). */
  notice?:       { text: string; action?: string; onAction?: () => void } | null;
  /** ★★ b101 RTTY's TONE LINE (utils/rttyTones — "Searching for tones…", "Tones 147.343 / 147.258 kHz · 85 Hz shift ·
   *  50 Bd"): pinned at the top of the text area, above the text and outside it, so it stays put while the text scrolls
   *  and CLR / copy / save never include it (Stuart 12-03: not the header — it will not fit there on a small screen).
   *  '' / absent = no line (another decoder, the skimmer, or an older server that sends no 0x09). */
  toneLine?:     string;
  /** ★ beta98-2 the app's own mute ("audio muted" — a silent decoder, PAGE, Band): inline after the status, tap = unmute
   *  (the old banner's action; the listener's unmute ends the hold — services/silentDecoder.ts). Never a banner. */
  muteNote?:     string;
  onUnmute?:     () => void;
  /** ★ NAVTEX: the stream cut into messages (utils/navtex), fed by SDRScreen as text arrives. */
  navtex?:       NavtexAssembler | null;
  /** ★ V12 2026-11-01: MAP — the NAVTEX stations this server has received (its gallery). Null = no key (no map, or a
   *  server that keeps no NAVTEX). */
  onNavtexMap?:  (() => void) | null;
  /** ★ V12 HFDL: MAP in the box's header — the AVIATION MAP, HFDL first (through openHfdlMap; the web's
   *  #hfdlMapBtn). Without it, once that map was closed nothing in the box opened it again. Null = no key. */
  onHfdlMap?:    (() => void) | null;
  /** ★ V12 digital spots / band skimmer: MAP in the header (the web's #sfMap) — the menu's spots-map opener. Drawn only
   *  while a listed spot (filters applied) has a grid that places it: a map with nothing on it is a dead control. */
  onSpotsMap?:   (() => void) | null;
  /** ★ V12: the RECEIVING server's position — with the dial, what names a NAVTEX station ("B · Oostende, Belgium 🇧🇪").
   *  null/absent → the letter only ("Station B"), as before. */
  receiverPos?:  { lat: number; lon: number } | null;
  onClose:       () => void;
  /** Image canvas (WEFAX/SSTV) — SDRScreen drives lines via this ref. */
  imageRef?:      React.RefObject<DecoderImageHandle | null>;
  /** Canvas status messages ("done — tap SAVE") → SDRScreen decoderStatus. */
  onImageStatus?: (s: string) => void;
  /** Morse quality filter (skin header dropdown — cycles ALL/LOW+/MED+/HIGH). */
  morseQuality?:   MorseQuality;
  onMorseQuality?: (q: MorseQuality) => void;
  /** Digital/CW spots mode — when set, the panel shows the spots table. */
  spotsKind?:      SpotsKind | null;
  spots?:          SpotRow[];
  onTuneHz?:       (hz: number) => void;
  /** ★ V12 CW (VibeServer): the signals list and spots for the CW view (CwView), and its tune (in CW). Set only while CW
   *  is the decoder; `skim` = the skimmer is what is attached. */
  cw?:             { skim: boolean; list: CwList | null; spots: CwSpot[]; onTune: (hz: number) => void } | null;
  /** ★ V12 PSK31/63 (VibeServer): CW's list exactly (CwView with its mode where CW has its speed) — set while PSK runs. */
  psk?:            { skim: boolean; list: CwList | null; spots: CwSpot[]; onTune: (hz: number) => void } | null;
  /** ★ V12 the RTTY skimmer (VibeServer 'rttyskim'): CW's list again, each signal's whole text by id (`history`) for its
   *  card — set only while RTTY runs as the SKIMMER (ONE SIGNAL is the ordinary RTTY text body). */
  rtty?:           { skim: boolean; list: CwList | null; spots: CwSpot[]; history: Record<number, string>; onTune: (hz: number) => void } | null;
  /** ★ V12 JTTY (VibeServer): the stations and spots (JttyView) and its tune (USB, 1500 Hz below) — set while JTTY runs. */
  jtty?:           { list: JttySignal[]; spots: JttySpot[]; onTune: (rfHz: number) => void } | null;
  /** ★ V12 NCDXF beacons (VibeServer): the propagation grid (NcdxfView) — set while the tracker runs. */
  ncdxf?:          { report: NcdxfReport | null } | null;
  /** ★ V12 VOR / ILS (VibeServer): the reading for the compass card / ILS needle (navaids.ts navCardXml) and the FIX line — set while VOR runs. */
  nav?:            { vor: VorStatus | null; fix: string } | null;
  /** ★ V12 balloons (VibeServer): the payloads and the SSDV pictures so far (BalloonView) — set while it runs. */
  balloon?:        { report: BalloonReport | null; pictures: BalloonPic[] } | null;
  /** ★ V12 DSC (VibeServer): the calls newest first (DscView) and MAP for a position — set while DSC runs. */
  dsc?:            { calls: DscCall[]; onMap?: (c: DscCall) => void; keys?: DscBoxKey[] } | null;
  /** ★ V12 digital spots: the modes THIS server decodes (vibeserver.json spotModes — the MODE filter's choices, matched by
   *  family: PSK31/PSK63 → PSK). Undefined = not a VibeServer that says (UberSDR's four). */
  spotModes?:      string[];
  /** ★ V12 BAND: the title while Band runs ("DIGITAL SPOTS · 20 M BAND") and the governor's per-mode chips. */
  spotsTitle?:     string;
  spotModeStates?: SpotModeState[];
  /** ★★ beta92 THE BAND SKIMMER's CW / RTTY rows (services/bandSkim.ts) — null = not Band, or an older server. */
  bandSkim?: BandSkim | null;
  /** ★ V12 APRS (VibeServer): the station rows, messages and packets for the APRS view (AprsView), and MAP — the station
   *  map, on a station when a key is given (null where there is no map: Apple TV). Set only while APRS is the decoder. */
  aprs?:           { rows: AprsBoxRow[]; messages: string[]; log: { t: number; line: string }[]; baud: 1200 | 300;
                     onMap: ((key?: string) => void) | null;
                     /** ★ V12 the frame log, the packet choice's idle words, 9600 for the title */
                     frames?: { f: import('../services/packet').PacketFrame; t: number }[]; idle?: string; is9600?: boolean } | null;
  /** OWRX DAB (§5.2): when an ensemble is tuned the panel shows the service list with logos;
   *  the speed-correction control (§4.5) rides in the header. NOT a decoder. */
  dabProgrammes?:  { id: number; name: string }[];
  /** Ensemble (multiplex) label from OWRX's `ensemble_label`. Shown in the header
   *  beside DAB, mirroring the watch's DabView. Empty until the ensemble decodes. */
  dabEnsemble?:    string;
  activeDabId?:    number;
  onSelectDab?:    (id: number) => void;
  dabSpeed?:       number;
  onDabSpeed?:     (v: number) => void;
  /** ★★ V12 THE SCANNER (docs/v12/SCANNER.md) — "another decoder box item" (Stuart). Set while SCANNER is the decoder: the
   *  body is ScannerPanel, the header carries BAND · BOOKMARKS · MANUAL, and the box's list zone walks its controls. */
  scanner?:        (Omit<ScannerPanelProps, 'focusIdx' | 'navRef' | 'bodyStyle'> & { onSource: (s: ScanSource) => void }) | null;
}

const DAB_SPEEDS = [
  { v: 1, l: 'Off' }, { v: 0.6667, l: '×0.67' }, { v: 0.5, l: '×0.5' },
  { v: 0.3333, l: '×0.33' }, { v: 0.25, l: '×0.25' },
];

/** ★ V12: the CW box's PLAIN key, remembered on this device. */
const CW_PLAIN_KEY = 'vibe_cw_plain';

const MORSE_QUALITIES: MorseQuality[] = ['all', 'low', 'medium', 'high'];
const MORSE_QUALITY_LABELS: Record<MorseQuality, string> = {
  all: 'ALL', low: 'LOW+', medium: 'MED+', high: 'HIGH',
};

// Spots filters (skin lsv-dec-sf-mode / sf-band / sf-age)
/* ★ UberSDR's four (its digital spots feed); a VibeServer's come from its vibeserver.json (spotModes prop). */
const SF_MODES_UBERSDR = ['FT8', 'FT4', 'WSPR', 'JS8'];
const SF_BANDS = ['ALL', '160m', '80m', '60m', '40m', '30m', '20m', '17m', '15m', '12m', '10m'];
const SF_AGES: Array<{ label: string; minutes: number }> = [
  { label: 'AGE', minutes: 0 }, { label: '15m', minutes: 15 },
  { label: '30m', minutes: 30 }, { label: '1h', minutes: 60 },
];


// Expanded line 2 wants the exact instant — FT8 lives on 15-second slots, so minutes alone
// cannot tell two transmissions in the same minute apart.
function fmtSpotTimeSec(t: number): string {
  const d = new Date(t);
  return String(d.getUTCHours()).padStart(2, '0') + ':' +
         String(d.getUTCMinutes()).padStart(2, '0') + ':' +
         String(d.getUTCSeconds()).padStart(2, '0') + 'z';
}

// Memoized spot row — with FlatList virtualization only the ~12 visible rows
// render, and unchanged rows skip re-render entirely when new spots flush in.
const SpotRowView = React.memo(function SpotRowView({ s, isCW, font, callColor, onTuneHz, expanded, skimText, skimHz, skimColour, hl, compact = false, explain = false }: {
  s: SpotRow; isCW: boolean; font: string; callColor: string; expanded: boolean;
  onTuneHz?: (hz: number) => void;
  /** ★★★ beta92 the pad / keyboard / remote highlight (utils/spotsNav): the focus tint, as DAB's rows draw it. */
  hl?: string;
  /** ★★ beta92 a CW / RTTY spot in the BAND SKIMMER: its signal's message (expanded only) and its confidence colour. */
  skimText?: string; skimColour?: string;
  /** ★ the band skimmer signal's own frequency (Hz) — the expanded detail line ends with it in kHz, as the web's */
  skimHz?: number;
  /** ★ Half-open lower panel (~300 pt): tighter cells and no country column — it moves to the expanded line — so the
   *  CALLSIGN keeps its room (at full width it was left ~30 pt). Everywhere else false: the row as always. */
  compact?: boolean;
  /** ★★ beta98 EXPLAIN (the box's EXPLAIN ↔ RAW key, every amateur mode): the message in plain English with the message
   *  as decoded kept under it; RAW (false) draws exactly what it always did. */
  explain?: boolean;
}) {
  const dp = useDecoderStyles(makeDp);
  // ★★ beta98 the plain readings (utils/amateurExplain — the web's): the spot's message (or, with none, what a skimmer
  //    heard it doing), and a band skimmer signal's text once its settings are known (skimColour is set then)
  const rawMsg = spotMsgLine(s.msg, skimText);
  const xMsg = explain && expanded && !skimText ? explainSpot({ mode: s.mode, msg: rawMsg, how: s.how, call: s.call }, undefined, countryForCallsign) : '';
  const xSkim = explain && expanded && !!skimText && !!skimColour && skimText !== '\u2026' ? explainFreeText(skimText, { teleprinter: /^RTTY/i.test(s.mode || '') }) : '';
  // Line 1: Time · Call · Band · Mode · SNR · Country · Distance.
  //
  // Call moved from fifth to second (2026-07-22): it is the IDENTITY of the row, and reading it
  // after three metadata cells is backwards.
  //
  // Line 2 (expanded only) carries the MESSAGE. The original columns were chosen for DX hunting —
  // distance, country, grid — and the message was left out, but a user watching FT8 pointed out
  // that the message is what tells you whether you are seeing a CQ, a signal report, or a QSO in
  // progress. Distance answers "how far"; the message answers "what is happening".
  return (
    <TouchableOpacity style={[expanded ? dp.spotRowTall : dp.spotRow, hl ? { backgroundColor: hl } : null]}
      onPress={() => s.freqHz && onTuneHz?.(s.freqHz)} activeOpacity={0.6}>
      <View style={[dp.spotLine, compact && dp.spotLineCompact]}>
        <Text style={[dp.spotCell, dp.spotTime, compact && dp.spotTimeCompact, { fontFamily: font }]}>
          {/* ★ Compact (half-open lower panel): HH:MM, so the callsign keeps its room — the seconds (the slot) are on
              the EXPAND line, which carries the full HH:MM:SSz. */}
          {compact ? fmtSpotTime(s.time).slice(0, 5) : fmtSpotTime(s.time)}
        </Text>
        {/* ★ V12: the callsign opens its QRZ.COM page (CwView CallLink) — its own tap, not the row's tune. */}
        <CallLink call={s.call} style={[dp.spotCell, dp.spotCall, { color: callColor, fontFamily: font }]} />
        {/* ★★★ beta97 a spot via a satellite: the BIRD in the band column ("2m" would claim a terrestrial reception) */}
        <Text style={[dp.spotCell, dp.spotBand, compact && dp.spotBandCompact, { fontFamily: font }]} numberOfLines={1}>{spotBandCell(s.band, s.via)}</Text>
        {/* ★ V12: the mode in ITS colour — the same as its map marker (src/utils/digiModes.ts). */}
        <Text style={[dp.spotCell, dp.spotMode, compact && dp.spotModeCompact, { fontFamily: font }, !isCW && { color: digiModeStyle(s.mode).colour }]}>
          {isCW ? (s.wpm ? Math.round(s.wpm) + 'w' : 'CW') : s.mode}
        </Text>
        {/* ★ beta96 FT8/FT4/FT2/JS8/WSPR/JTTY: the shared chip, coloured by the margin over THAT mode's threshold;
             CW/PSK/RTTY keep the plain number (no threshold sourced on their scales yet) */}
        {spotSnrMode(s.mode) && s.snr !== undefined ? (
          <View style={dp.spotSnrBox}><SnrChip mode={spotSnrMode(s.mode)!} db={s.snr} small bare /></View>
        ) : (
        <Text style={[dp.spotCell, dp.spotSnr,
          (s.snr ?? -99) >= 0 ? dp.snrOk : dp.snrLow, { fontFamily: font }]}>
          {s.snr !== undefined ? s.snr : ''}
        </Text>
        )}
        {!compact && (
        <Text style={[dp.spotCell, dp.spotCountry, { fontFamily: font }]} numberOfLines={1}>
          {abbrCountry(s.country)}
        </Text>
        )}
        {/* Distance-to-receiver (FT8: from the TX grid). Its own cell so country +
            distance both show; blank when unknown.
            ★ ROUND IT. UberSDR sends distance_km as a raw float, so this printed
            "8231.437291841km" and blew the column apart. Sub-kilometre precision is
            meaningless anyway — a Maidenhead grid square is ~100 km across, so every
            digit after the point is invented. */}
        <Text style={[dp.spotCell, dp.spotDist, compact && dp.spotDistCompact, { fontFamily: font }]} numberOfLines={1}>
          {s.distKm != null ? `${Math.round(s.distKm)}km` : ''}
        </Text>
      </View>
      {expanded && (
        // Dimmer than line 1 on purpose: this is context to READ, not a scan target. Parts are
        // joined with · and any missing piece simply drops out — a report or a 73 carries no
        // locator, so the row must not leave a gap where the grid would have been.
        <Text style={[dp.spotDetail, { fontFamily: font }]} numberOfLines={1}>
          {spotDetailLine([
            spotViaText(s.via) || undefined,
            compact ? abbrCountry(s.country) : undefined,
            s.grid,
            s.bearing != null ? `${Math.round(s.bearing)}°` : undefined,
            fmtSpotTimeSec(s.time),
            skimHz != null && skimHz > 0 ? `${(skimHz / 1e3).toFixed(2)} kHz` : undefined,   // ★ the signal's own kHz (web sdetail)
          ])}
        </Text>
      )}
      {/* ★★ beta94 THE MESSAGE on its own line under the detail line (Stuart 11-25, UberSDR's "Message" column) — it led
          the one-line detail and was cut off there; now WRAPPED, dim, as the web draws it (main.ts spotMsgHtml). A
          VibeServer sends it for the slotted modes, UberSDR for its spots; none = no line, no gap. */}
      {expanded && !!xMsg && <Text style={dp.spotExplain}>{xMsg}</Text>}
      {expanded && !!rawMsg && (!xMsg || showRawUnder(rawMsg, xMsg)) && (
        <Text style={[dp.spotMsg, { fontFamily: font }, xMsg ? dp.spotRawUnder : null]}>{xMsg ? `as sent: ${rawMsg}` : rawMsg}</Text>
      )}
      {/* ★★ beta92 BAND SKIMMER (Stuart: "when expanded we should also be able to read the cw message like we do in the
          cw skimmer, same for rtty"): the message, WRAPPED, in its signal's confidence colour (the CW skimmer's). */}
      {expanded && !!skimText && (
        <Text style={[dp.skimText, { fontFamily: font }, skimColour ? { color: skimColour } : null]}>{xSkim || skimText}</Text>
      )}
      {expanded && !!xSkim && showRawUnder(skimText!, xSkim) && (
        <Text style={[dp.spotMsg, { fontFamily: font }, dp.spotRawUnder]}>{`as sent: ${skimText}`}</Text>
      )}
    </TouchableOpacity>
  );
});

/** ★★★ beta92 A BAND SKIMMER SIGNAL WITH NO CALLSIGN YET (Stuart, 2026-11-23: "a CW row shows its FREQUENCY and 'waiting
 *  for callsign' when no call has been detected yet"): its frequency where a spot has its time, its mode in its colour,
 *  SNR, "waiting for callsign", its speed (CW) or settings (RTTY); EXPANDED, what it is sending. A tap tunes it. */
const SkimWaitRow = React.memo(function SkimWaitRow({ sg, font, expanded, plain, onTuneHz, hl }: {
  sg: BandSkimSignal; font: string; expanded: boolean; plain: boolean; onTuneHz?: (hz: number) => void;
  /** ★★★ beta92 the pad / keyboard / remote highlight, as SpotRowView's. */
  hl?: string;
}) {
  const dp = useDecoderStyles(makeDp);
  const rate = sg.mode === 'CW' ? cwWpmText(sg) : (sg.set ? sg.settings.replace(/ baud \/ /, '/').replace(/ Hz/, '') : '');
  const t = bandSkimText(sg), wait = sg.mode === 'RTTY' && !sg.set;
  return (
    <TouchableOpacity style={[expanded ? dp.spotRowTall : dp.spotRow, hl ? { backgroundColor: hl } : null]} onPress={() => onTuneHz?.(sg.hz)} activeOpacity={0.6}
      accessibilityLabel={`${sg.mode} at ${(sg.hz / 1e3).toFixed(2)} kilohertz, ${BAND_SKIM_WAITING}`}>
      <View style={dp.spotLine}>
        <Text style={[dp.spotCell, dp.spotTime, { fontFamily: font }]}>{(sg.hz / 1e3).toFixed(2)}</Text>
        <Text style={[dp.spotCell, dp.skimWait, { fontFamily: font }]} numberOfLines={1}>{BAND_SKIM_WAITING}</Text>
        <Text style={[dp.spotCell, dp.spotMode, { fontFamily: font, color: digiModeStyle(sg.mode).colour }]}>{sg.mode}</Text>
        <Text style={[dp.spotCell, dp.spotSnr, sg.snr >= 0 ? dp.snrOk : dp.snrLow, { fontFamily: font }]}>{Math.round(sg.snr)}</Text>
        <Text style={[dp.spotCell, dp.spotDist, { fontFamily: font }]} numberOfLines={1}>{rate}</Text>
      </View>
      {expanded && (
        <Text style={[dp.skimText, { fontFamily: font }, wait ? dp.skimWaitText : { color: CW_Q_COLOURS[sg.q] }]}>
          {wait ? t : (plain ? explainFreeText(t, { teleprinter: sg.mode === 'RTTY' }) : t) || '\u2026'}
        </Text>
      )}
      {/* ★★ beta98 EXPLAIN keeps the text as sent visible under the plain reading */}
      {expanded && !wait && plain && showRawUnder(t, explainFreeText(t, { teleprinter: sg.mode === 'RTTY' })) && (
        <Text style={[dp.spotMsg, { fontFamily: font }, dp.spotRawUnder]}>{`as sent: ${t}`}</Text>
      )}
    </TouchableOpacity>
  );
});

/* ★★★ beta98 no satellite decoder (lrpt, fctlm, orbcomm, xpdr) ever opens this box — SATELLITES is the one-stop shop
 *  (services/satDecoders.ts), so they have no label here. */
const DECODER_LABELS: Partial<Record<NonNullable<DecoderType>, string>> = {
  rtty:    'RTTY',
  navtex:  'NAVTEX',
  wefax:   'WEFAX',
  sstv:    'SSTV',
  morse:   'CW/MORSE',
  whisper: 'SPEECH',
  ft8:     'FT8',
  // ★ Not "MSF" or "WWV" — the panel is the same control whichever station is being read, and the
  //   station itself appears in every line the decoder emits.
  time:    'TIME',
  // ★ V12: a VibeServer's own CW decoder (the title says CW SKIMMER while the skimmer runs).
  cw:      'CW',
  // ★ V12: PSK31/63, JTTY and DSC — a VibeServer's own decoders (PSK SKIMMER while the skimmer runs).
  psk:     'PSK',
  jtty:    'JTTY',
  ncdxf:   'BEACONS',   // ★ V12 NCDXF / IARU beacons
  balloon: 'BALLOONS',  // ★ V12 UKHAS / Horus / SSDV
  dsc:     'DSC',
  sitora:  'SITOR-A',
  // ★ V12: POCSAG paging with AUTO — only on the phone's own radio (services/paging.ts)
  paging:  'PAGING',
  // ★ V12: US Emergency Alert System headers (NOAA Weather Radio, EAS broadcasts)
  same:    'EAS / SAME',
  selcal:  'SELCAL',
  ale:     'ALE',   // ★ V12 2G HF ALE (services/aleDecoder.ts)
  tones:   'DTMF / 5-TONE',   // ★ V12 DTMF + 5-tone selective calling
  vor:     'VOR / ILS',       // ★ V12 VOR radial / ILS deviation
  sarsat:  '406 MHz BEACONS', // ★ V12 COSPAS-SARSAT
  // ★ V12: a VibeServer's HFDL on the listener's USB dial — one line per message; the aircraft go on the aviation map (the box's MAP)
  hfdl:    'HFDL',
  // ★ V12: the MFSK keyboard modes, one key a family (services/textModes.ts); the status line names the sub-mode
  mfsk:    'MFSK',
  // ★ V12: Feld Hell, drawn not read (services/feldHell.ts) — the picture box, a page at a time
  hell:    'FELD HELL',
  // ★ V12: a VibeServer's own APRS packet decoder (VHF 1200 / HF 300; the title says which).
  aprs:    'APRS',
  // ★ V12: ON-DEVICE speech-to-text (+ translation) of the audio we play — any backend. Not UberSDR's STT (`whisper`).
  transcribe: 'TRANSCRIBE',
  // ★★ V12: the scanner (Band · Bookmarks · Manual) — not a decoder, but it lives in the decoder box (Stuart).
  scanner: 'SCANNER',
};

/* ★★ THE PALETTE IS THE SHELL'S (DecoderShell, brief §10.1), and it is LIVE — `dp` below is built
 *  from the faceplate's tokens (useDecoderStyles), not read once at load. This panel used to keep
 *  its own, with a separate white-theme copy, and it had drifted: title 10 pt at .65, muted .38,
 *  and `theme.font` — which would carry Nixie One into decoder text.
 * ★ The tint is the user's (§10.2): this box was 0.95 ("mostly text, read rather than seen
 *  through") — which is now what Transparency OFF gives (at 1.0); ON is the same glass as every box. */
const FONT = DECODER_FONT;

// ── Component ──────────────────────────────────────────────────────────────────

/** ★★★ b104 PAGE's rows (paging.ts pageRowView): light — a View and two Texts per page, at most PAGING_ROWS_MAX. */
const PagingRows = React.memo(function PagingRows({ rows, out, dim }: { rows: PageRow[]; out: string; dim: string }) {
  return (
    <View>
      {rows.map((r, i) => {
        const v = pageRowView(r.line);
        const hd = pagingTimeUtc(r.t) + (v.head ? ' \u00b7 ' + v.head : '');
        return (
          <View key={r.t + ':' + i} style={[pgStyles.row, i % 2 === 1 && pgStyles.alt]}>
            {v.numeric
              ? <Text style={[pgStyles.body, { color: out, fontFamily: FONT }]} selectable>
                  <Text style={[pgStyles.head, { color: dim }]}>{hd}</Text>{'   ' + v.body}
                </Text>
              : <>
                  <Text style={[pgStyles.head, { color: dim, fontFamily: FONT }]} selectable>{hd}</Text>
                  {!!v.body && <Text style={[pgStyles.body, pgStyles.indent, { color: out, fontFamily: FONT }]} selectable>{v.body}</Text>}
                </>}
          </View>
        );
      })}
    </View>
  );
});
const pgStyles = StyleSheet.create({
  row: { paddingVertical: 4, paddingHorizontal: 4, borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: 'rgba(255,255,255,0.18)' },
  alt: { backgroundColor: 'rgba(255,255,255,0.05)' },
  head: { fontSize: 11, letterSpacing: 0.4, lineHeight: 16 },
  body: { fontSize: 12, letterSpacing: 0.8, lineHeight: 18 },
  indent: { paddingLeft: 14 },
});

export default function DecoderPanel({
  activeDecoder, decoderText, pageRows, aircraft, decoderStatus, cleanupText = '', cleanupActive = false, decoding, notice, toneLine, muteNote, onUnmute,
  bottomOffset, onClear, onClose, navtex, onNavtexMap, onHfdlMap = null, onSpotsMap = null,
  imageRef, onImageStatus,
  morseQuality = 'all', onMorseQuality,
  spotsKind = null, spots = [], onTuneHz,
  dabProgrammes = [], dabEnsemble = '', activeDabId, onSelectDab, dabSpeed = 1, onDabSpeed,
  onOpenFreq, onShownChange, topLimit, topSafe, tunedHz = 0, receiverPos = null, cw: cwProp = null, psk = null, rtty = null, jtty = null, ncdxf = null, nav = null, balloon = null, dsc = null, aprs = null, scanner = null,
  spotModes, spotsTitle, spotModeStates, bandSkim = null,
}: DecoderPanelProps) {
  const sfModes = React.useMemo(() => spotFilterModes(spotModes ?? SF_MODES_UBERSDR), [spotModes]);
  /* ★ V12: CW and PSK share one list view (the web's #cwList) — whichever is the decoder fills it. */
  const cw = activeDecoder === 'psk' ? psk : activeDecoder === 'rtty' ? rtty : cwProp;
  /** ★ V12 the RTTY skimmer's card: the signal whose whole text is open (null = none). */
  const [rttyCard, setRttyCard] = useState<number | null>(null);
  useEffect(() => { if (!rtty) setRttyCard(null); }, [rtty]);
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  // ★★★ BIG / SMALL — the decoder box could not be made bigger, for ANY decoder.
  //
  // The image height was a hardcoded 200 pt on every device while DecoderImageCanvas scales the
  // image to the panel's WIDTH, so THE WIDER THE SCREEN THE WORSE IT GOT: a 320x256 SSTV frame
  // draws ~288 pt on a phone and ~640 pt on an iPad, both into the same 200 pt window. The device
  // with the most room to spare showed the least of the picture — and an iPad is what an App Store
  // reviewer picks up (Stuart, 2026-07-30: "SSTV may bite us if a user cannot view the whole
  // thing").
  //
  // ★★ SMALL stays 200 pt ON PURPOSE. The box is capped so the waterfall and spectrum remain
  // visible; that is a deliberate choice, not an oversight. BIG is for when the decoded content IS
  // what the user came for.
  // ★ EVERY decoder benefits, not just SSTV: more rows of RTTY/NAVTEX/Morse text, more FT8 spots,
  // more aircraft, more DAB services.
  //
  // Sizing copied from AdvRdsPanel, which solved this first — including the hazard its own comment
  // records: "LEAVE THE STATUS BAR ALONE. In BIG mode the panel is anchored at the bottom and grew
  // straight up past the notch, covering the clock and battery." Inherited, not rediscovered.
  const [tallPick, setTall] = useState(false);
  const { height: winH } = useWindowDimensions();
  const insets = useSafeAreaInsets();
  // ★★★ THE HEADER IS PART OF THE PANEL AND WAS NOT COUNTED. AdvRdsPanel applies its computed
  // maximum to the INNER CONTAINER — the whole panel — whereas this value sizes the BODY ALONE. So
  // a body allowed to fill the available height put the header ON TOP of it and the panel grew
  // straight past the notch: exactly the hazard AdvRdsPanel's own comment records ("LEAVE THE
  // STATUS BAR ALONE"), reintroduced by applying the right number to the wrong box.
  // ★ Reserved rather than measured: onLayout would settle a frame late and make BIG visibly jump.
  const HEADER_H = 46;
  // ★ OFF on silver / black puts the body in a recessed window with an 8 pt margin under it: height
  //   the reservation above never counted, so it is counted here or BIG reaches the notch again.
  const tk = useDecoderTokens();
  const dp = useDecoderStyles(makeDp);
  // BIG's room: up to the status row. SMALL on a short window: up to the server-name row (topLimit).
  const availH = Math.max(160, winH - bottomOffset - (topSafe ?? insets.top + 16) - HEADER_H - decoderBodyInset(tk));
  const smallFit = topLimit != null ? Math.max(100, winH - bottomOffset - topLimit - HEADER_H - decoderBodyInset(tk)) : 200;
  // ★★★ ONE COMPUTED VALUE DRIVES ALL THREE PLACES THE 200 USED TO LIVE (the image canvas, the
  // ADS-B box and the text ScrollView). They MUST move together or BIG works in some modes and not
  // others.
  // ★★ 0.62, not AdvRdsPanel's 0.82. That panel is a phone-shaped stack of text rows; this one has
  // to look sane in a MAC WINDOW ~1300 pt tall, where 0.82 was a decoder box swallowing the entire
  // app (Stuart, 2026-07-31: "on the Mac the SSTV box is too big"). Images additionally shrink to
  // their own natural size — see DecoderImageCanvas — so this ceiling mostly governs the text and
  // list modes, which genuinely benefit from the rows.
  /* ★★ BIG ONLY WHERE IT IS BIGGER (Stuart, 2026-10-03, the SE in Display Zoom: "remove the option for Big
   *  since big and small take the full screen") — the DAB box's rule (DabPanel bigUseful): offered only when
   *  BIG gains at least 80 pt over SMALL's 200; otherwise SMALL, and no key. */
  /* ★★ BIG IS THE ROOM, ON A PHONE — RTTY / FT8 were held short by the cards, which tuck away now (Stuart, 2026-10-03:
   *  "we can have bigger decoder boxes for things like RTTY/FT8"). The 0.62 cap stays for a big window (a Mac
   *  ~1300 pt tall, where it was "a decoder box swallowing the entire app"). */
  const bigH = winH > 950 ? Math.min(availH, winH * 0.62) : availH;
  /* ★★★ HALF-OPEN (iPhone Duo): BIG is the two-panel box either side of the fold (DecoderShell, useDecoderSplit) —
   *  the header and a summary above, the log / list below; text with no natural split FLOWS from one into the other.
   *  Offered whenever the split is. */
  const splitAt = useDecoderSplit();
  /* ★★★ beta96 EVERY decoder has its two-panel layout now — the list decoders too (CW / PSK / RTTY and the skimmers, JT-TTY,
   *  DSC, NCDXF, balloons, APRS, the scanner; decoderShellLayout LIST_DECODER_SPLIT; Stuart 2026-11-26: "the duo needs the
   *  layout we just built with decoder list split across the crease"). In beta95 they stayed one box below the fold with
   *  BIG not offered. So BIG is offered wherever the split is; elsewhere exactly as before (bigOffered). */
  const split = splitAt;
  const bigUseful = bigOffered(!!splitAt, bigH, smallFit);
  const tall = tallPick && bigUseful;
  const bodyH = Math.round(tall ? bigH : Math.min(availH, smallFit));
  // ★★★ EVERY SCROLLING BODY MUST USE THIS. `dp.body` used to carry `maxHeight: 200` and FOUR
  // places relied on it — the text ScrollView, the DAB list, the spots list and (via its own prop)
  // the image canvas. Moving the number inline and updating only ONE of them left DAB and SPOTS
  // completely UNCAPPED, so an FT8 feed grew the panel straight off the top of the screen, header
  // and controls with it (Stuart, 2026-07-31). A shared constant became four call sites and three
  // were missed.
  // ★ Use `bodySize` everywhere. If a new scrolling body is added, it gets this too.
  const bodySize = tall ? { height: bodyH } : { maxHeight: bodyH };
  /** Half-open BIG: the upper panel's room under the header, and the lower panel's whole height (minus the metal window's
   *  margins, which it has at the top too — there is no header above it). */
  const splitInset = decoderBodyInset(tk);
  const upperBodyH = split ? Math.max(60, Math.floor(split.upperH - HEADER_H - splitInset)) : 0;
  const lowerBodyH = split ? Math.max(60, Math.floor(split.lowerH - 2 * splitInset)) : 0;
  const flow = useFlow();
  // ★★★ AND CAP THE WIDTH. `wrap` is left:8/right:8 — full bleed, which is correct on a phone and
  // absurd on an iPad or a Mac window, where a decoder box stretched the entire width of the screen
  // (Stuart, 2026-07-31: "it's also a bit wide on the iPad, Mac view too"). It was sized to the
  // CONTROLS, and the controls are full-width because THAT is right on a handset — a phone-shaped
  // decision inherited by every larger screen.
  // ★ 760 is about the width the content actually wants: an SSTV frame at its 2x ceiling is 640,
  // and the widest control row (RTTY shift/baud) fits comfortably. Beyond that the box is just
  // padding. Centred, so it sits under the middle of the screen rather than hugging an edge.
  const PANEL_MAX_W = 760;
  const isDabMode = dabProgrammes.length > 0;
  const isSpotsMode = !isDabMode && spotsKind !== null;
  const isImageMode = !isSpotsMode && !isDabMode && IMAGE_DECODERS.includes(activeDecoder);
  const isAircraftMode = !isSpotsMode && !isDabMode && !!aircraft?.length;

  // Spots filters — header cyclers (skin sf-mode/sf-band/sf-age)
  const [sfMode, setSfMode] = useState('ALL');
  const [sfBand, setSfBand] = useState('ALL');
  const [sfAge,  setSfAge]  = useState(0);
  // Collapsed is the DEFAULT and stays the one-line row it has always been: on an SE that is the
  // difference between a dozen spots on screen and five. Expanding opens every row to two lines at
  // once — a per-row disclosure would mean hunting for the arrow on the row you care about.
  const [spotsExpanded, setSpotsExpanded] = useState(false);
  const visibleSpots = React.useMemo(() => {
    if (!isSpotsMode) return [];
    const cutoff = sfAge > 0 ? Date.now() - sfAge * 60_000 : 0;
    return spots.filter(s =>
      (spotsKind === 'cw' || spotModeMatches(s.mode, sfMode, spotModes ?? SF_MODES_UBERSDR)) &&
      (sfBand === 'ALL' || s.band === sfBand) &&
      (cutoff === 0 || s.time >= cutoff));
  }, [isSpotsMode, spots, spotsKind, sfMode, sfBand, sfAge, spotModes]);
  // ★ the header's MAP (the web's syncSpotsMapKey): only while a listed spot has a grid the map can place
  const hasSpotsMap = !!onSpotsMap;
  const spotsMapKey = React.useMemo(() => isSpotsMode && spotsKind === 'digi' && hasSpotsMap
    && visibleSpots.some((s) => !!s.grid && gridToLatLon(s.grid) != null), [isSpotsMode, spotsKind, hasSpotsMap, visibleSpots]);
  // ★ a filter for a mode this server no longer lists falls back to ALL (never a filter that hides everything)
  useEffect(() => { if (!sfModes.includes(sfMode)) setSfMode('ALL'); }, [sfModes, sfMode]);

  /* ★★ beta92 EXPLAIN / RAW (the CW box's key, remembered on this device) reads the band skimmer's CW / RTTY text too. */
  const [cwPlain, setCwPlain] = useState(false);
  /* ★★ beta92 "waiting for callsign" rows — the band skimmer's signals with no call yet, at the top, the MODE filter applied. */
  const skimPending = React.useMemo(() => (isSpotsMode && spotsKind === 'digi' && bandSkim
    ? bandSkimPending(bandSkim, sfMode, spots.map((p) => ({ mode: p.mode, callsign: p.call, frequency: p.freqHz, timestamp: p.time }))) : []),
    [isSpotsMode, spotsKind, bandSkim, sfMode, spots]);
  /** Half-open BIG: the spots table is in the lower panel, ~300 pt wide (SpotRowView compact). */
  const spotsCompact = tall && !!split;
  // Canvas header state — fed by DecoderImageCanvas callbacks (skin parity)
  const [imageInfo,   setImageInfo]   = useState('');
  const [hasPrev,     setHasPrev]     = useState(false);
  const [viewingPrev, setViewingPrev] = useState(false);
  const onTogglePrev = () => {
    if (viewingPrev) imageRef?.current?.showLive();
    else             imageRef?.current?.showPrev();
  };
  const onSave = () => { imageRef?.current?.save(); };

  /* ★★★ NAVTEX — A MESSAGE AT A TIME (Stuart, 2026-10-05): "a hybrid of RTTY & WEFAX … message arrives and is
   *  displayed with the option to save it … next message arrives previous message gets moved in the background and
   *  user can alternate between live receive or previous message like WEFAX." The text is RTTY's stream; the blocks
   *  (ZCZC…NNNN, damaged ones too) are found by utils/navtex, shared with the web client. LIVE is the message
   *  arriving (or the last one finished); PREV the one before it — one only, as WEFAX keeps one picture.
   *  ★ Between messages it says STANDING BY, as WEFAX does between charts. */
  const isNavtex = activeDecoder === 'navtex' && !!navtex && !isSpotsMode && !isDabMode && !isImageMode && !isAircraftMode;
  /** ★ V12 CW: the list + spots view (CwView) in place of the plain text body. */
  const isCw = (activeDecoder === 'cw' || activeDecoder === 'psk' || activeDecoder === 'rtty') && !!cw && !isSpotsMode && !isDabMode && !isAircraftMode;
  /** ★ V12 JTTY / DSC: their own list views in place of the text body. */
  const isJtty = activeDecoder === 'jtty' && !!jtty && !isSpotsMode && !isDabMode && !isAircraftMode;
  const isDsc = activeDecoder === 'dsc' && !!dsc && !isSpotsMode && !isDabMode && !isAircraftMode;
  /** ★ V12 NCDXF beacons: the grid, with the heard log under it, in place of the text body. */
  const isNcdxf = activeDecoder === 'ncdxf' && !!ncdxf && !isSpotsMode && !isDabMode && !isAircraftMode;
  /** ★ V12 balloons: the payload rows and the pictures, with the report log under them, in place of the text body. */
  const isBalloon = activeDecoder === 'balloon' && !!balloon && !isSpotsMode && !isDabMode && !isAircraftMode;
  /** Any of the list decoders (their rows are the keyboard's list; the text body is not drawn). */
  /** ★ V12 APRS: the stations / messages / packets view (AprsView) in place of the plain text body. */
  const isAprs = activeDecoder === 'aprs' && !!aprs && !isSpotsMode && !isDabMode && !isAircraftMode;
  const isListDec = isCw || isJtty || isDsc || isAprs;
  /** ★★ V12 the scanner's body in place of the text. Its controls register themselves in `scanNav` as they draw. */
  const isScanner = activeDecoder === 'scanner' && !!scanner && !isSpotsMode && !isDabMode;
  const scanNav = useRef<ScannerNav>({ len: 0, press: () => {} });
  const cwRows = React.useMemo(() => (isCw ? cwItems(cw!.list, cw!.spots) : isJtty ? jttyItems(jtty!.list, jtty!.spots) : []),
                                [isCw, cw, isJtty, jtty]);
  /* ★★ V12 (2026-10-29) PLAIN ENGLISH — the CW box's header key: one press reads every row (and ONE SIGNAL's text) through
   *  utils/cwVocab plainEnglish, the next shows the CW as sent. Lit while on; remembered on this device (the web keeps
   *  the same choice in its own localStorage). CW only — PSK's text is typed, not abbreviated Morse. */
  /* ★★ V12 (2026-11-14) …and RTTY's (Stuart: "RTTY seems to use the same abbreviation codes as CW"): the same key, the
   *  same setting, the same dictionary — RTTY's one-signal text, and the RTTY skimmer's rows and card. */
  /* ★★ beta98 …and PSK's, and EVERY amateur spots list's messages (Stuart 2026-11-28: "explain/raw should apply to all amateur
   *  messaging modes including ft8 etc") — FT8, FT4, FT2, JS8, WSPR, FST4W, Q65, MSK144, PSK, JTTY, CW, RTTY: one key, one
   *  setting, one explainer (utils/amateurExplain, the web's too). */
  const isCwOnly = (isCw && (activeDecoder === 'cw' || activeDecoder === 'psk')) || activeDecoder === 'rtty';
  const what = activeDecoder === 'rtty' ? 'RTTY' : activeDecoder === 'psk' ? 'PSK' : 'CW';
  /** The spots list shows messages (EXPAND) — where EXPLAIN reads them. */
  const explainSpots = isSpotsMode && spotsKind === 'digi';
  useEffect(() => {
    AsyncStorage.getItem(CW_PLAIN_KEY).then((v: string | null) => { if (v === '1') setCwPlain(true); }).catch(() => {});
  }, []);
  const toggleCwPlain = () => {
    const next = !cwPlain;
    setCwPlain(next);
    // ★★ beta98 the explanations are on the EXPANDED rows — EXPLAIN on a collapsed list opens them (never a dead press)
    if (next && explainSpots && !spotsExpanded) setSpotsExpanded(true);
    AsyncStorage.setItem(CW_PLAIN_KEY, next ? '1' : '0').catch(() => {});
  };
  const [nvViewPrev, setNvViewPrev] = useState(false);
  const [, setNvTick] = useState(0);
  // ★ A lost NNNN ends the message after 75 s of silence (NAVTEX_END_LOST_MS) — nothing else would redraw the box
  //   then, so look every 5 s while NAVTEX is open. Nothing runs for any other decoder.
  useEffect(() => {
    if (!isNavtex) return;
    const id = setInterval(() => { if (navtex?.tick(Date.now())) setNvTick((n) => n + 1); }, 5000);
    return () => clearInterval(id);
  }, [isNavtex, navtex]);
  const nvPrevMsg = isNavtex ? navtex!.prev : null;
  const nvLiveMsg = isNavtex ? navtex!.live : null;
  const nvViewingPrev = nvViewPrev && !!nvPrevMsg;
  const nvShown: NavtexMessage | null = nvViewingPrev ? nvPrevMsg : nvLiveMsg;
  const nvReceiving = isNavtex && navtex!.receiving;
  // ★ Cleared (CLR, retune) or reopened: back to LIVE — standing by, the last finished message under PREV after a CLR.
  useEffect(() => { if (!decoderText) setNvViewPrev(false); }, [decoderText]);
  /* ★★ A RETUNE CLEARS NAVTEX (NickB, 2026-10-12: "changing from 518 to 490 when it's mid way through a message so it
   *  gets assigned to the previous message id from 518"; Stuart: "navtex needs to clear on retune"). The text after the
   *  move is another station's, with no ZCZC of its own yet — so a move of RETUNE_NEW_CHART_HZ or more does exactly what
   *  CLR does (SDRScreen's onClear → NavtexAssembler.clearLive): the message arriving is dropped, the finished ones stay
   *  under PREV, and LIVE stands by for the next ZCZC. The dial is the shared one, so another listener's retune counts. */
  const lastNavtexHz = useRef(tunedHz);
  /** ★ The dial the text came from (lastNavtexHz — a retune clears the box) and the receiver's position. */
  const nvPlace = { dialHz: lastNavtexHz.current || tunedHz, lat: receiverPos?.lat ?? NaN, lon: receiverPos?.lon ?? NaN };
  useEffect(() => {
    if (!isNavtex || !tunedHz) { lastNavtexHz.current = tunedHz; return; }
    // ★ Measured from where the message was being received, not from the last step — a drag across the band arrives
    //   as many small steps, none of them 3 kHz on its own.
    if (!lastNavtexHz.current) { lastNavtexHz.current = tunedHz; return; }
    if (Math.abs(tunedHz - lastNavtexHz.current) < RETUNE_NEW_CHART_HZ) return;
    onClear?.();
    lastNavtexHz.current = tunedHz;
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [isNavtex, tunedHz]);
  const onNavtexSave = async () => {
    const m = nvShown;
    if (!m) return;
    const name = navtexFileName(m);
    const body = navtexFileText(m, nvPlace);
    try {
      // ★ A REAL .txt FILE on iOS / Mac (Save to Files, AirDrop, Mail with an attachment) — the same reason
      //   DecoderImageCanvas.save writes a file rather than a data: URL. Android's share sheet ignores `url`, so
      //   there the message itself is shared as text (what SDRScreen's station share does for the same reason).
      if (Platform.OS === 'ios') {
        const f = new File(Paths.cache, name);
        try { f.create({ overwrite: true }); } catch {}
        f.write(body);
        await Share.share({ url: f.uri } as any, { subject: name } as any);
      } else {
        await Share.share({ title: name, message: body });
      }
    } catch {}
  };
  /* ★ Picture zoom over FIT — − / + in the header (Stuart, 2026-10-04). Back to fit when the decoder changes. */
  const IMG_ZOOMS = [1, 1.5, 2, 3, 4];
  const [imgZoomI, setImgZoomI] = useState(0);
  useEffect(() => { setImgZoomI(0); }, [activeDecoder]);
  /* ★★ WEFAX SHIFT / SLANT, per frequency (utils/wefaxAlign): the listener's own setting if saved, else the
   *  station preset (Northwood), else none. ADJ opens the strip; every change is saved at once. */
  const isWefax = activeDecoder === 'wefax';
  const alignKey = wefaxAlignKey(tunedHz);
  /* ★★ A RETUNE STARTS A NEW CHART (2026-10-07, Stuart live on a Japanese Kiwi: JMH 7795, JMH 3620.6 and Korea's HLL2
   *  stacked into one 1201-line picture, and the auto-align's looks spent on the first). The decoder only starts a chart
   *  on a start tone, and a retune joins mid-chart with none — so a move of RETUNE_NEW_CHART_HZ or more does what CLR
   *  does: the picture so far to PREV, a fresh chart with its own auto-align. Fine-tuning (3620.1 → 3620.6) does not. */
  const lastChartHz = useRef(tunedHz);
  useEffect(() => {
    if (!isWefax || !tunedHz) { lastChartHz.current = tunedHz; return; }
    if (lastChartHz.current && Math.abs(tunedHz - lastChartHz.current) >= RETUNE_NEW_CHART_HZ) imageRef?.current?.clear('new frequency — the last chart is under PREV');
    lastChartHz.current = tunedHz;
  }, [isWefax, tunedHz, imageRef]);
  const [align, setAlign] = useState<WefaxAlign>(() => wefaxPreset(tunedHz));
  const [alignSaved, setAlignSaved] = useState(false);
  const [adjOpen, setAdjOpen] = useState(false);
  const [autoAl, setAutoAl] = useState<WefaxAlign | null>(null);   // ★ this chart's own (margin / border + slant)
  const autoShift = autoAl ? autoAl.shift : null;
  /* ★★ SHIFT IS PER CHART, SLANT PER STATION (Stuart, 2026-10-04, from FLDigi: "slant correction dialled in … you
   *  could move it across so the black line was at the edge, but then next decode happened and the position had
   *  shifted again and needed setting every time"). So only the slant is saved; each chart's margin is found
   *  automatically, and ALIGN (drag + 1 / 5 px keys) moves THIS chart only — cleared when the next chart's margin is found. */
  const [manualShift, setManualShift] = useState<number | null>(null);
  /* ★★ The slant MEASURED on this chart (utils/wefaxAlign ChartAlignState.slant), undefined until one is; and whether
   *  the listener has set the slant by hand on THIS chart (2026-10-07). */
  const [measuredSlant, setMeasuredSlant] = useState<number | undefined>(undefined);
  const [slantTouched, setSlantTouched] = useState(false);
  const onChartAlign = useCallback((a: WefaxAlign | null, k?: number) => { setAutoAl(a); setMeasuredSlant(k); setManualShift(null); }, []);
  /* ★★ RAW (Stuart, 2026-10-06: "another button to remove all correction to just show the raw image as received.
   *  Reset defaults back to the auto settings we chose, and a No Correct or RAW button shows the image without any
   *  correction at all"). A toggle, PER CHART like the shift: the next chart comes in automatic. Nothing is
   *  discarded — auto-align, the manual shift and the saved slant all stay underneath and return when it goes off.
   *  Geometry only (utils/wefaxAlign drawnAlign); SAVE writes the picture shown, so RAW saves raw. */
  const [rawChart, setRawChart] = useState(false);
  /* ★★ …and the last chart's alignment and measured slant go with it (2026-10-07): they were drawn on the next chart
   *  until that chart's own first look, 300 lines in. */
  const onNewChart = useCallback(() => {
    setRawChart(false); setManualShift(null); setAutoAl(null); setMeasuredSlant(undefined); setSlantTouched(false);
  }, []);
  /* ★★★ The slant drawn (2026-10-07, Stuart, DDK on the Pi 500's HF+: "we also applied Northwood's slant correction to
   *  DDK, as it is leaning backwards"): THIS chart's MEASURED slant whenever something on it could measure one —
   *  margin or frame line — unless the listener has set the slant by hand on this chart; else the listener's saved
   *  slant for this frequency; else the station's. It was the saved slant whenever there was one: a slant is the
   *  transmitter's line rate PLUS the receiver's clock (MadPsy, 2026-10-05), so one saved at 7878 kHz on one radio
   *  bent every later chart on another, and auto-measurement was never even drawn. */
  const drawSlant = !slantTouched && measuredSlant !== undefined ? measuredSlant : align.slant;
  /** The slant in effect is the listener's (MANUAL): set by hand on this chart, or saved and nothing measured. */
  const slantManual = slantTouched || (alignSaved && measuredSlant === undefined);
  /** ★ A slant SAVED for this frequency (not set on this chart, not measured) is what is being drawn — see the ADJ key. */
  const savedSlantShown = !rawChart && !slantTouched && alignSaved && measuredSlant === undefined && Math.abs(drawSlant) >= 0.0005;
  useEffect(() => {
    if (!isWefax || !tunedHz) return;
    let dead = false;
    AsyncStorage.getItem(alignKey).then((v: string | null) => {
      if (dead) return;
      let a: WefaxAlign | null = null;
      try { a = v ? parseAlign(JSON.parse(v)) : null; } catch { a = null; }
      setAlign(a ?? wefaxPreset(tunedHz)); setAlignSaved(!!a);
    }).catch(() => { if (!dead) { setAlign(wefaxPreset(tunedHz)); setAlignSaved(false); } });
    return () => { dead = true; };
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [isWefax, alignKey]);
  const changeAlign = (a: WefaxAlign | null) => {
    if (!a) { AsyncStorage.removeItem(alignKey).catch(() => {}); setAlign(wefaxPreset(tunedHz)); setAlignSaved(false); return; }
    const r = { shift: 0, slant: Math.round(a.slant * 1000) / 1000 };   // ★ only the slant is the station's
    setAlign(r); setAlignSaved(true);
    AsyncStorage.setItem(alignKey, JSON.stringify(r)).catch(() => {});
  };
  /* ★★★ ALIGN + HELD KEYS (Stuart, 2026-10-06: "those buttons are really hard to press and are finicky and cannot be
   *  held requiring multiple taps which then meant hitting the buttons next to it … on the ALIGN button have an
   *  overlay pop up over the chart <-----------> drag for rough alignment then use buttons to fine tune. Slant keeps
   *  the buttons, but they need to be made bigger and also be able to be held for larger adjustments").
   * ★★★ …AND ONLY THE KEYS IN USE (Stuart, same day, on the first cut: "the align buttons also need to be bigger too,
   *  same size as the slant ones, show only the ones in use. So when opening the adjust it shows the auto margin and
   *  auto slant figures and then you press to adjust them and then the arrows show"). ADJ opens a SUMMARY — the two
   *  figures actually applied (this chart's shift, the slant drawn), each a key, then AUTO and RAW (a mode pair). MARGIN opens the drag
   *  cover over the chart (DecoderImageCanvas alignPreview) with ◀ ▶ DONE; SLANT opens − + DONE; DONE goes back.
   *  Every arrow is the same 44 pt key and repeats while held, speeding up (useHoldRepeat). The shift is still THIS
   *  chart's only; the slant is still saved per frequency; AUTO (was RESET) returns both to automatic.
   *  ★ A keyboard / pad / TV remote controls MARGIN or SLANT IN PLACE instead (ENTER, amber ring, left / right step,
   *    ENTER or BACK out onto the same key), and BACK in the ◀ ▶ / − + row returns here (see kbAdj). */
  /* ★ The shift as the listener reads it: px, signed, the short way round on this chart's width (from "1809x…"). */
  const chartW = parseInt(imageInfo, 10) || 1809;
  const signedPx = (s: number) => { const v = Math.round((((s % chartW) + chartW + chartW / 2) % chartW) - chartW / 2);
                                    return `${v > 0 ? '+' : v < 0 ? '−' : ''}${Math.abs(v)}`; };
  const signedSlant = (k: number) => `${k > 0 ? '+' : k < 0 ? '−' : ''}${Math.abs(k).toFixed(3)}`;
  const [adjMode, setAdjMode] = useState<'summary' | 'align' | 'slant'>('summary');
  const aligning = adjMode === 'align';
  const curShift = manualShift ?? autoShift ?? 0;
  const shiftRef = useRef(curShift);
  shiftRef.current = curShift;
  const slantRef = useRef(drawSlant);
  slantRef.current = drawSlant;
  // ★ From refs, written through at once: a held key repeats faster than this box re-renders.
  const nudgeShift = (d: number) => { const s = shiftRef.current + d; shiftRef.current = s; setManualShift(s); };
  const nudgeSlant = (d: number) => {
    const k = Math.round((slantRef.current + d) * 1000) / 1000;
    slantRef.current = k; setSlantTouched(true); changeAlign({ shift: 0, slant: k });
  };
  const onAlignDrag = useCallback((s: number, done: boolean) => { if (done) setManualShift(s); }, []);
  const hold = useHoldRepeat();
  useEffect(() => { if (!adjOpen || !isWefax) setAdjMode('summary'); }, [adjOpen, isWefax]);
  const [minimised, setMinimised] = useState(false);
  const [dabSpeedOpen, setDabSpeedOpen] = useState(false);   // DAB speed-fix popup
  // ★★ The spots filters were CYCLERS: each tap advanced by one and you read the label to find
  // out where you had landed. BAND has ELEVEN options, so choosing 10m meant ten taps and ten
  // list redraws — and on an iPhone SE, where the run already has to scroll, that is the worst
  // possible way to pick from a list. They now open a popup and you choose. (Stuart, 2026-08-01.)
  // ★ SPEED FIX had been a popup since it was written; this makes the header consistent with the
  // one control in it that already did the right thing, rather than inventing a new pattern.
  const [sfOpen, setSfOpen] = useState<null | 'mode' | 'band' | 'age'>(null);

  // ★ Expanding changes every row's height at once, so any preserved offset points somewhere
  // different afterwards. Going to the top is a DEFINED position rather than a guessed one —
  // and spots are newest-first, so the top is where you would want to be anyway.
  const didMountSpots = useRef(false);
  useEffect(() => {
    if (!didMountSpots.current) { didMountSpots.current = true; return; }
    bodyScrollY.current = 0;
    requestAnimationFrame(() => spotsRef.current?.scrollToOffset?.({ offset: 0, animated: false }));
  }, [spotsExpanded]);
  const opacity  = useRef(new Animated.Value(0)).current;
  const slideY   = useRef(new Animated.Value(20)).current;
  const outputRef = useRef<ScrollView>(null);
  const aircraftRef = useRef<ScrollView | null>(null);
  const spotsRef = useRef<any>(null);
  const bodyScrollY = useRef(0);
  /* ★★ beta96 half-open BIG, the list decoders: the UPPER panel's own scroll (the live view — signals, stations, the grid);
   *  the lower panel keeps outputRef (the pad's arrows scroll it where a body has no rows). */
  const upperListRef = useRef<ScrollView | null>(null);
  /** DSC's one list across the crease — both panels, one offset (LinkedList); unused by every other body. */
  const dscLinked = useLinkedList(upperBodyH, lowerBodyH, outputRef, (y) => { bodyScrollY.current = y; });
  /** The scanner's lower half, handed from its one instance to the lower panel (PanelSlot). */
  const scanSlot = usePanelSlot();
  const scanSplit = React.useMemo(() => ({ slot: scanSlot, lowerStyle: { height: lowerBodyH } }), [scanSlot, lowerBodyH]);
  // ★ Offset tracked in a REF, never state. The removed green bar kept it in state and set it
  // on every scroll frame — and onContentSizeChange fired when a spot row expanded, which is
  // the likely source of the list scrolling wildly on EXPAND. A ref costs nothing and cannot
  // feed back into a render.
  //
  // Reading the real offset also keeps arrow-scrolling honest: a counter of our own drifts the
  // moment the list is flicked by hand or clamps at its end, and then the arrows appear dead
  // until you press them back through the difference.
  /* ★★ FOLLOW THE NEW TEXT ONLY WHILE THE READER IS AT THE BOTTOM (B11, Stuart: "cannot scroll up to
   *  view history — as I attempt to scroll up the new content snaps my view back to the latest lines").
   *  Every new character used to scrollToEnd unconditionally. Now scrolling up stops the follow; coming
   *  back within ~24 pt of the end resumes it. CLR and opening the box start following again. */
  const followTail = useRef(true);
  const noteTail = (e: any) => {
    const n = e?.nativeEvent;
    if (!n?.contentSize || !n?.layoutMeasurement) return;
    const gap = n.contentSize.height - (n.contentOffset.y + n.layoutMeasurement.height);
    followTail.current = gap < 24;
  };
  const bodyScroll = {
    scrollEventThrottle: 32,
    onScroll: (e: any) => { bodyScrollY.current = e?.nativeEvent?.contentOffset?.y ?? 0; noteTail(e); },
    // ★ Resync from reality when the list settles or the user drags it. Without this, a target
    // that ran past the end leaves the arrows pressing against a wall — you would have to key
    // back through the overshoot before anything moved.
    onMomentumScrollEnd: (e: any) => { bodyScrollY.current = e?.nativeEvent?.contentOffset?.y ?? 0; noteTail(e); },
    onScrollEndDrag:     (e: any) => { bodyScrollY.current = e?.nativeEvent?.contentOffset?.y ?? 0; noteTail(e); },
    // ★ The finger going down is the reader's intent: stop following at once, before the next line lands.
    onScrollBeginDrag:   () => { followTail.current = false; },
  };

  // ★ One palette for every box (DecoderShell). The white-theme branch that lived here is gone:
  //   the boxes follow the faceplate — text in the TEXT colour, keys and chips in the CONTROLS colour,
  //   meanings fixed, on every chassis (Stuart, 2026-10-12; decoderTokens.ts).
  const dc = {
    hdrBdr:  tk.hdrBdr ?? tk.divider,
    status:  tk.muted,
    btnBdr:  tk.chipBorder,
    btnBdrA: tk.chipBorderAct,
    btnAct:  tk.chipBgAct,
    btnTxt:  tk.keyText,
    btnActT: tk.keyTextAct,
    output:  tk.value,
  };


  // Appear / disappear
  const panelOn = !!activeDecoder || isSpotsMode || isDabMode;
  // ★ Tells the screen whether the box is OPEN (and not minimised) — on a short portrait window the station
  //   strip gives the box its room (SDRScreen boxHidesVts).
  useEffect(() => { onShownChange?.(panelOn && !minimised); }, [panelOn, minimised, onShownChange]);
  useEffect(() => {
    if (panelOn) {
      setMinimised(false);
      // The panel is never unmounted when it closes, so without this it reopens still expanded
      // from a previous session.
      setSpotsExpanded(false);
      Animated.parallel([
        Animated.timing(opacity, { toValue: 1, duration: 200, useNativeDriver: true }),
        Animated.spring(slideY, { toValue: 0, damping: 22, stiffness: 200, useNativeDriver: true }),
      ]).start();
    } else {
      Animated.timing(opacity, { toValue: 0, duration: 150, useNativeDriver: true }).start();
    }
  }, [panelOn, opacity, slideY]);

  // CW spots have no message or grid to reveal, so an expanded state carried across the switch
  // would just be tall empty rows.
  useEffect(() => { setSpotsExpanded(false); }, [spotsKind]);

  // Scroll to bottom when text grows.
  //
  // ★★★ GUARDED, AND THE TIMER IS CANCELLED ON UNMOUNT. Under the New Architecture an imperative
  // command dispatched to a view that has since DETACHED throws — and `outputRef.current?.` does
  // NOT protect against it, because the ref still holds a detached instance rather than null. A
  // throw from a timer or frame callback propagates out through JSI as a C++ exception, which
  // means it NEVER REACHES crashGuard's ErrorUtils handler and takes the whole process down with
  // a bare "abort() called" and no JS message.
  // ★★ Suspected cause of the crash Stuart hit on 2026-07-31: RTTY, tap BIG, tap CLR — clearing
  // the text re-runs this effect, and the 40 ms timer can land after the panel has gone.
  // ★ Cheap either way: cancelling the timer on unmount is correct regardless, and the try/catch
  // costs nothing on the happy path. A failed scroll is not worth a crash.
  // ★ Cleared or reopened: back to following the newest line.
  useEffect(() => { if (!decoderText || !minimised) followTail.current = true; }, [!decoderText, minimised]);
  useEffect(() => {
    // ★ NAVTEX's PREV is a finished message being READ — new text belongs to LIVE and must not move it.
    // ★ CW's text sits ABOVE its list: the view stays where the listener put it (CwView's pin), never the end.
    if (minimised || !followTail.current || nvViewingPrev || isListDec) return;
    const t = setTimeout(() => {
      try { outputRef.current?.scrollToEnd({ animated: false }); } catch {}
    }, 40);
    return () => clearTimeout(t);
  }, [decoderText, minimised, nvViewingPrev, isListDec]);

  // ── Keyboard: the decoder box takes the keyboard on ENTER (the screen's highlight on it) ──
  //
  // ★ This box floats above a LIVE screen, so it cannot simply listen: while it holds the
  // keyboard the main screen must stop moving its highlight, or the arrows would act
  // underneath the list you are reading. Enter on the box hands it over; Back hands it back.
  //
  // ★★ TWO AXES, NO SUB-MODES. Left/right move along the header controls, up/down move
  // through the list, and whichever you last used is what ENTER activates. That avoids a
  // nested "now you are in the header" state, which would be one more invisible mode.
  //
  // ★★ ENTER ONLY (2026-10-18, one scheme). Space was once the key here and then a silent second door (iOS Full
  // Keyboard Access takes Space); with every key now meaning the same thing everywhere, Enter selects and Space is not
  // ours at all — Full Keyboard Access and VoiceOver keep it.
  const [kbZone, setKbZone] = useState<null | 'header' | 'list' | 'popup'>(null);
  // ★★★ MARGIN / SLANT ARE PRESSED INTO (Stuart, 2026-11-15: "BACK should step back one level on all systems" — the
  //     R36S's picAdjRow, the web's padAdjuster). From a keyboard, a pad or a TV remote, MARGIN and SLANT in ADJ's
  //     summary are keys like AUTO and RAW (left / right move on); ENTER controls one IN PLACE — the amber NAV_ADJUST
  //     ring, left / right step it (◀ moves the chart left, as the ◀ key does) — and ENTER or BACK comes out onto the
  //     same key. BACK in MARGIN's / SLANT's key row (opened by a tap) returns to the summary, on that key, instead of
  //     leaving the box; BACK again is the next level out. Touch is unchanged.
  const [kbAdj, setKbAdj] = useState<null | 'margin' | 'slant'>(null);
  const kbAdjRef = useRef(kbAdj); kbAdjRef.current = kbAdj;
  const hdrAdj = useRef(new Map<number, { id: 'margin' | 'slant'; begin(): void; step(d: 1 | -1): void }>());
  const hdrIds = useRef(new Map<string, number>());   // a key's navId → its place in the header bank (as last drawn)
  const hdrFocusNext = useRef<string | null>(null);
  const [speedIdx, setSpeedIdx] = useState(0);
  const [hdrIdx, setHdrIdx] = useState(0);
  const [listIdx, setListIdx] = useState(0);
  // ★★★ STAGE vs COMMITTED (V12 489 — src/utils/renderBank.ts): HBtn claims from a CHILD render, so a bailed-out render of
  //   the box (a same-value setState — and RTTY / FT8 text arrives many times a second) emptied a plain-ref bank of
  //   every key. Claim into `hdrSlots` (the stage); the key handler reads `hdrDone`.
  const [, setHdrCount] = useState(0);   // re-renders the box when the number of header keys changes
  const hdrBank = useRenderBank<() => void>((b) => { setHdrCount((n) => (n === b.length ? n : b.length)); });
  const hdrSlots = hdrBank.stage, hdrDone = hdrBank.committed;

  // ★★ THE HEADER RUN SCROLLS. On an iPhone SE — and worse, an SE in Display Zoom, which is the
  // narrowest layout the app ever draws — the header controls ran off the right edge. AGE was
  // half-cut and BIG, − and × were off-screen ENTIRELY: the box could not be resized, minimised
  // or CLOSED. A clipped decoration is untidy; a clipped × is a trap, and it is the reason this
  // is a blocker rather than a polish item. (Stuart, 2026-08-01, on the SE.)
  //
  // So: the variable-length run of controls scrolls horizontally, and MINIMISE and CLOSE are
  // PINNED OUTSIDE it. Whatever else happens, the two controls that get you out of the box are
  // always on screen. The chevrons only appear when there is genuinely something more to reach —
  // an arrow that cannot move is the same lie as a control that does nothing.
  const hdrScroll = useRef<ScrollView | null>(null);
  const [runW, setRunW] = useState(0);          // the visible width of the run
  const [runContentW, setRunContentW] = useState(0);
  const [runX, setRunX] = useState(0);          // current horizontal offset
  const runOverflow = runContentW > runW + 1;
  const canScrollL = runOverflow && runX > 1;
  const canScrollR = runOverflow && runX < runContentW - runW - 1;
  const nudge = (dir: 1 | -1) => {
    const step = Math.max(80, runW * 0.7);
    const to = Math.max(0, Math.min(runContentW - runW, runX + dir * step));
    hdrScroll.current?.scrollTo({ x: to, animated: true });
  };

  // Keyboard focus must drag the run with it, or the focus ring lands on a button that is
  // scrolled out of sight and the layer looks broken. This is not SE-only — a narrow Mac window
  // overflows too, and the keyboard layer is a Mac feature. Layouts are recorded only for
  // buttons INSIDE the run; the pinned ones live in another coordinate space.
  const hdrBtnX = useRef<Record<number, { x: number; width: number }>>({});
  const runIdx = useRef<Set<number>>(new Set());
  useEffect(() => {
    if (kbZone !== 'header') return;
    const l = hdrBtnX.current[hdrIdx];
    if (!l || !runIdx.current.has(hdrIdx) || runW <= 0) return;
    if (l.x < runX) hdrScroll.current?.scrollTo({ x: Math.max(0, l.x - 12), animated: true });
    else if (l.x + l.width > runX + runW)
      hdrScroll.current?.scrollTo({ x: l.x + l.width - runW + 12, animated: true });
  }, [kbZone, hdrIdx, runW, runX]);

  // The list this box is showing, if any. ADS-B has nothing to select (spots did not either, until beta92) — Stuart:
  // "same kinda thing with ADSB except nothing to select just scroll" — so they navigate but
  // Enter does nothing rather than pretending to.
  // ★ CW's rows (signals, then spots) are selectable too: Enter tunes to the one highlighted.
  // ★ DSC: the box's channel keys (and a TUNE offer) come first, then the calls
  // ★★★ beta92 THE SPOTS LIST IS A LIST (utils/spotsNav — Stuart, 2026-11-23): the band skimmer's "waiting for callsign"
  //   rows first (drawn above the spots), then the spots, each by its KEY — the highlight follows its spot when a burst
  //   prepends rows, so it is held by key (spotKeyRef) and its index re-found (spotsNavFollow).
  const spotKeys = React.useMemo(() => (isSpotsMode
    ? [...skimPending.map(skimWaitKey), ...visibleSpots.map(spotRowKey)] : []), [isSpotsMode, skimPending, visibleSpots]);
  const listLen = isDabMode ? dabProgrammes.length : isSpotsMode ? spotKeys.length
                : (isCw || isJtty) ? cwRows.length : isDsc ? (dsc!.keys?.length ?? 0) + dsc!.calls.length
                : isAprs ? aprs!.rows.length
                : isScanner ? Math.max(1, scanNav.current.len) : 0;
  /** The highlighted spot's key while the list has the highlight, else null (what the rows draw). */
  const spotHlKey = isSpotsMode && kbZone === 'list' ? (spotKeys[listIdx] ?? null) : null;
  const spotHlTint = focusC.tint(0.16);   // a string: renderSpot keeps its identity across the box's text updates
  const renderSpot = useCallback(({ item }: { item: SpotRow }) => {
    // ★★ beta92 a CW / RTTY spot in the band skimmer: EXPANDED, the message its signal is sending
    const sg = spotsExpanded && bandSkim ? bandSkimSignalFor(bandSkim, { mode: item.mode, callsign: item.call, frequency: item.freqHz }) : null;
    const t = sg ? bandSkimText(sg) : '';
    return (
      <SpotRowView s={item} isCW={spotsKind === 'cw'} font={FONT}
                   callColor={tk.accent}
                   onTuneHz={onTuneHz} expanded={spotsExpanded}
                   skimText={sg ? (t || '\u2026') : undefined} skimHz={sg ? sg.hz : undefined}
                   skimColour={sg && sg.set ? CW_Q_COLOURS[sg.q] : undefined} explain={cwPlain}
                   hl={spotHlKey !== null && spotRowKey(item) === spotHlKey ? spotHlTint : undefined} compact={spotsCompact} />
    );
  }, [spotsKind, onTuneHz, spotsExpanded, tk.accent, bandSkim, cwPlain, spotHlKey, spotHlTint, spotsCompact]);

  // ★ The flash. Entering the box is otherwise invisible, and invisible focus has looked like a broken
  // keyboard three times over in this work. It announces itself once and then gets out of the
  // way, which is what a real control does when it lights up. (Stuart's idea.)
  const { value: flash, flash: announce, flashThen } = useAnnounce();

  const leave = useCallback(() => { setKbZone(null); setKbAdj(null); captureRegion(null); screenNavFocus('decoderBox'); }, []);   // ★ 12-23 the highlight back on the box
  // ★ On a TIMEOUT, flash once more and let it be seen before closing — an announcement of
  // departure, so the box handing the keyboard back is deliberate rather than mysterious.
  const leaveAnnounced = useCallback(() => { flashThen(leave); }, [flashThen, leave]);
  const leaveAnnouncedRef = useRef(leaveAnnounced); leaveAnnouncedRef.current = leaveAnnounced;

  useEffect(() => () => { captureRegion(null); }, []);   // never leave it captured on unmount

  // ★★ DAB TAKES THE KEYBOARD WITHOUT BEING ASKED. On DAB the VFO is LOCKED to the multiplex, so
  // there is nothing to tune and the box IS the interface — the programme list is the only
  // thing on screen worth moving through. Making the user go in first would be asking
  // them to hand over a keyboard the main screen has no use for. (Stuart, 2026-07-26.)
  //
  // ★ Once per appearance, so Back still releases it and it does not immediately snatch it back:
  // a user who wants the waterfall's zoom on a DAB ensemble can still have it.
  // ★ The list SCROLLS, so focus has to drag it — the same fault the profile list had. Uses
  // the y each row reports on layout rather than a measurement API: it is the position within
  // the scroll content, which is exactly what scrollTo wants, and it cannot silently no-op the
  // way measureLayout did three times over.
  const dabScroll = useRef<ScrollView | null>(null);
  const dabY = useRef<Record<number, number>>({});
  useEffect(() => {
    if (kbZone !== 'list') return;
    const p = dabProgrammes[listIdx];
    const y = p ? dabY.current[p.id] : undefined;
    if (y != null) dabScroll.current?.scrollTo({ y: Math.max(0, y - 60), animated: true });
  }, [listIdx, kbZone, dabProgrammes]);

  // ★★ A TOUCH HANDS THE KEYBOARD BACK. The box was staying in keyboard mode when Stuart went
  // back to fingers — capture is a mode, and a mode you cannot leave by doing the obvious
  // thing is a trap. Any touch drops it; the next key press takes it again, so switching
  // between hand and keyboard needs no thought and no gesture of its own.
  const kbActive = useKeyboardMode();
  // ★★ WHO OWNS THE ARROWS BY DEFAULT. On DAB and ADS-B the box IS the screen — a locked
  // multiplex or an aircraft table — so it takes the arrows outright. On the HF decoders the
  // waterfall is in ACTIVE USE and tune/zoom are the primary controls, so the box only
  // borrows them when you deliberately go in (Enter on the box). Stuart's framing, and it is the right split:
  // secondary functions should take the controls only while you are actually looking at them.
  const autoOwn = isDabMode || isAircraftMode;
  const autoTaken = useRef(false);
  useEffect(() => {
    if (kbActive) return;
    autoTaken.current = false;    // let DAB re-take it on the next key press
    if (kbZoneRef.current) leave();
  }, [kbActive, leave]);
  useEffect(() => {
    const want = autoOwn && panelOn && !minimised;
    if (!want) { autoTaken.current = false; return; }
    if (autoTaken.current) return;
    autoTaken.current = true;
    captureRegion('decoder');
    setKbZone('list');
    setListIdx(0);
    announce();
  }, [autoOwn, panelOn, minimised, announce]);

  useEffect(() => { if (!panelOn) leave(); }, [panelOn, leave]);

  // ★★★ ONE SCHEME (Stuart, 2026-10-18): the box is a place the screen's highlight can land (ScreenNav); Enter there
  //   hands it the keyboard. Inside, the arrows move through the list (left/right reach the header controls), Enter
  //   selects, Back steps out — the speed popup first, then out of the box altogether. Tab, Space and T are gone.
  useRepeatingKeys(panelOn, (k: string) => {
    // Any key the box acts on counts as activity — see armIdle.
    if (kbZoneRef.current) armIdleRef.current();
    if (!kbZoneRef.current) return;               // not ours until Enter on the box says so
    if (kbAdjRef.current) {
      // controlling MARGIN / SLANT: left / right step it; ENTER or BACK come out onto the same key; up / down move on
      if (k === 'ArrowLeft' || k === 'ArrowRight') { hdrAdj.current.get(hdrIdxRef.current)?.step(k === 'ArrowRight' ? 1 : -1); return true; }
      setKbAdj(null);
      if (k === 'Back' || k === 'Enter') return true;
    }
    if (k === 'Back' && kbZoneRef.current !== 'popup' && adjModeRef.current !== 'summary') {
      // ★ one level: MARGIN's / SLANT's key row → the summary, the highlight on the key that opened it
      hdrFocusNext.current = adjModeRef.current === 'slant' ? 'slant' : 'margin';
      setAdjMode('summary');
      return true;
    }
    // ★★★ beta92 THE SPOTS LIST (utils/spotsNav): ↑ on the first row and BACK from ANY row go to the header keys in one
    //   press, BACK from the header lets go of the box, ↓ from the header lands on the TOP row, ENTER tunes the row.
    //   Only while there are rows; an empty list keeps the old "↑↓ scroll the body" below.
    if (isSpotsModeRef.current && spotKeysRef.current.length > 0 && kbZoneRef.current !== 'popup'
        && (k === 'Back' || k === 'ArrowUp' || k === 'ArrowDown' || (k === 'Enter' && kbZoneRef.current === 'list'))) {
      const from = kbZoneRef.current as SpotsZone;
      const st = spotsNavKey({ zone: from, idx: listIdxRef.current, key: spotKeyRef.current }, k, spotKeysRef.current);
      if (!st.nav) { leave(); return true; }
      if (st.nav.zone === 'header' && from === 'list') setHdrIdx(0);   // the header's first key, as on the web
      spotKeyRef.current = st.nav.key;
      setKbZone(st.nav.zone);
      setListIdx(st.nav.idx);
      if (st.tune !== undefined) tuneSpotRef.current(st.tune);
      return true;
    }
    if (k === 'Back') {
      // Deepest first: close the speed popup before anything else, without changing it.
      if (kbZoneRef.current === 'popup') { popCloseRef.current(); return true; }
      // ★ Then out of the box, even where it owns the arrows outright (DAB, ADS-B): Back must always lead somewhere,
      //   or the menu and the frequency box behind a DAB list would be unreachable from the keyboard.
      leave();
      return true;
    }
    // The popup is a dropdown: it owns every arrow while open, Enter picks, Back leaves.
    if (kbZoneRef.current === 'popup') {
      if (k === 'ArrowLeft' || k === 'ArrowUp') { setSpeedIdx(i => Math.max(0, i - 1)); return true; }
      if (k === 'ArrowRight' || k === 'ArrowDown') { setSpeedIdx(i => Math.min(popLenRef.current - 1, i + 1)); return true; }
      if (k === 'Enter') { popApplyRef.current(speedIdxRef.current); return true; }
      return;
    }
    if (k === 'ArrowLeft' || k === 'ArrowRight') {
      setKbZone('header');
      setHdrIdx(i => Math.max(0, Math.min(hdrDone.current.length - 1, i + (k === 'ArrowRight' ? 1 : -1))));
      return true;
    }
    if (k === 'ArrowUp' || k === 'ArrowDown') {
      // ★ No selectable list (ADS-B, spots, a text decoder) — Stuart: "nothing to select,
      // just scroll". So the arrows move the body itself rather than doing nothing.
      if (listLenRef.current <= 0) {
        const sv: any = aircraftRef.current ?? spotsRef.current ?? outputRef.current;
        if (!sv) return true;
        setKbZone('list');
        // ★★ NOT ANIMATED, deliberately. An animated scroll emits onScroll frames while it
        // runs, and this ref is updated from those — so with key repeat each step computed
        // its next target from a MID-FLIGHT position and the list oscillated.
        bodyScrollY.current = Math.max(0, bodyScrollY.current + (k === 'ArrowDown' ? 90 : -90));
        if (sv.scrollToOffset) sv.scrollToOffset({ offset: bodyScrollY.current, animated: false });
        else sv.scrollTo?.({ y: bodyScrollY.current, animated: false });
        return true;
      }
      setKbZone('list');
      // ★ The scanner's item count changes as its sections open — read it now, not from the last render.
      const len = isScannerRef.current ? scanNav.current.len : listLenRef.current;
      setListIdx(i => Math.max(0, Math.min(len - 1, i + (k === 'ArrowDown' ? 1 : -1))));
      return true;
    }
    if (k === 'Enter') {
      const pa = kbZoneRef.current === 'header' ? hdrAdj.current.get(hdrIdxRef.current) : undefined;
      if (pa) { pa.begin(); setKbAdj(pa.id); return true; }
      if (kbZoneRef.current === 'header') hdrDone.current[hdrIdxRef.current]?.();
      else if (isScannerRef.current) scanNav.current.press(listIdxRef.current);
      else if (listLenRef.current > 0 && cwSelectRef.current) cwSelectRef.current(listIdxRef.current);
      else if (listLenRef.current > 0) onSelectDabRef.current?.(listIdxRef.current);
      return true;
    }
  }, NAV_REPEAT_KEYS);

  /** Enter on the box (the screen's highlight, ScreenNav): it takes the keyboard. */
  const enterBox = useCallback(() => {
    captureRegion('decoder');
    setKbZone('list');
    setListIdx(0);
    spotKeyRef.current = spotKeysRef.current[0] ?? null;   // ★ beta92 spots: the TOP row, the newest
    announce();
  }, [announce]);

  // Refs so the listener above, installed once, never reads a stale value.
  const kbZoneRef = useRef(kbZone);   kbZoneRef.current = kbZone;
  const hdrIdxRef = useRef(hdrIdx);   hdrIdxRef.current = hdrIdx;
  const adjModeRef = useRef(adjMode); adjModeRef.current = adjMode;
  // ★ back from MARGIN's / SLANT's key row: once the summary is drawn again, the highlight onto the key that opened it
  useEffect(() => {
    const want = hdrFocusNext.current;
    if (!want || adjMode !== 'summary') return;
    hdrFocusNext.current = null;
    const i = hdrIds.current.get(want);
    if (i !== undefined) { setKbZone('header'); setHdrIdx(i); }
  }, [adjMode]);
  useEffect(() => { if (!adjOpen || adjMode !== 'summary') setKbAdj(null); }, [adjOpen, adjMode]);
  const listIdxRef = useRef(listIdx); listIdxRef.current = listIdx;
  const cwSelectRef = useRef<((i: number) => void) | null>(null);
  cwSelectRef.current = isCw ? (i: number) => {
      const r = cwRows[i];
      const rid = (r as { id?: number } | undefined)?.id;
      if (activeDecoder === 'rtty' && rid !== undefined) { setRttyCard(rid); return; }   // ★ a signal row opens its card
      if (r && r.hz > 0) cw!.onTune(r.hz);
    }
    : isJtty ? (i: number) => { const r = cwRows[i]; if (r && r.hz > 0) jtty!.onTune(r.hz); }
    // ★ DSC: Enter on a call with a position is its MAP (rows are otherwise read, not pressed)
    : isDsc ? (i: number) => {
        const nk = dsc!.keys?.length ?? 0;
        if (i < nk) { dsc!.keys![i].press(); return; }   // a channel key / the TUNE offer
        const c = dsc!.calls[i - nk]; if (c && dscHasPos(c)) dsc!.onMap?.(c);
      }
    // ★ V12 APRS: Enter on a station = the map, on it (the row's press)
    : isAprs ? (i: number) => { const r = aprs!.rows[i]; if (r && aprs!.onMap) aprs!.onMap(r.key); }
    : null;
  const listLenRef = useRef(listLen); listLenRef.current = listLen;
  // ★★★ beta92 the spots list (utils/spotsNav): its keys, the highlighted row's key, and ENTER = the row's own tap.
  const isSpotsModeRef = useRef(isSpotsMode); isSpotsModeRef.current = isSpotsMode;
  const spotKeysRef = useRef(spotKeys); spotKeysRef.current = spotKeys;
  const spotKeyRef = useRef<string | null>(null);
  const tuneSpotRef = useRef((i: number) => {});
  tuneSpotRef.current = (i: number) => {
    const np = skimPending.length;
    if (i < np) { onTuneHz?.(skimPending[i].hz); return; }
    const sp = visibleSpots[i - np];
    if (sp && sp.freqHz) onTuneHz?.(sp.freqHz);
  };
  // ★ NEW SPOTS NEVER MOVE THE HIGHLIGHT OFF ITS SPOT: on every new list its index is found again by key (a burst
  //   prepends, so the index changes and the spot does not); a spot that has left the list pins it to the same place.
  //   A layout effect, so the row drawn lit is never one frame of the wrong spot.
  useLayoutEffect(() => {
    if (!isSpotsMode || kbZone !== 'list' || !spotKeys.length) return;
    const nav = spotsNavFollow({ zone: 'list', idx: listIdxRef.current, key: spotKeyRef.current }, spotKeys);
    spotKeyRef.current = nav.key;
    if (nav.idx !== listIdxRef.current) setListIdx(nav.idx);
  }, [spotKeys]);   // eslint-disable-line react-hooks/exhaustive-deps
  // ★ THE HIGHLIGHTED ROW IS ON SCREEN: a skimmer row by the y it reported, a spot by scrollToIndex — only when it is
  //   not already fully in view, so walking rows that are on screen never jolts the list.
  const skimY = useRef<number[]>([]);
  const spotsInView = useRef<Set<number>>(new Set());
  const onSpotsViewable = useRef(({ viewableItems }: { viewableItems: Array<{ index: number | null }> }) => {
    spotsInView.current = new Set(viewableItems.map((v) => v.index ?? -1));
  }).current;
  const spotsViewConfig = useRef({ itemVisiblePercentThreshold: 90 }).current;
  useEffect(() => {
    if (spotHlKey === null) return;
    const np = skimPending.length;
    const sv = spotsRef.current;
    if (!sv) return;
    if (listIdx < np) { sv.scrollToOffset?.({ offset: Math.max(0, (skimY.current[listIdx] ?? 0) - 24), animated: false }); return; }
    const i = listIdx - np;
    if (spotsInView.current.has(i)) return;
    try { sv.scrollToIndex?.({ index: i, viewPosition: 0.3, animated: false }); } catch { /* not laid out yet: onScrollToIndexFailed */ }
  }, [spotHlKey]);   // eslint-disable-line react-hooks/exhaustive-deps
  const onSpotsScrollFail = useCallback((info: { index: number; averageItemLength: number }) => {
    // ★ No getItemLayout (rows change height with EXPAND): go near it by the average, then once more when drawn.
    spotsRef.current?.scrollToOffset?.({ offset: Math.max(0, info.averageItemLength * info.index), animated: false });
    setTimeout(() => { try { spotsRef.current?.scrollToIndex?.({ index: info.index, viewPosition: 0.3, animated: false }); } catch { /* gone */ } }, 60);
  }, []);
  const isScannerRef = useRef(isScanner); isScannerRef.current = isScanner;
  const isDabModeRef = useRef(isDabMode); isDabModeRef.current = isDabMode;
  const autoOwnRef = useRef(autoOwn); autoOwnRef.current = autoOwn;
  const onOpenFreqRef = useRef(onOpenFreq); onOpenFreqRef.current = onOpenFreq;
  const speedIdxRef = useRef(speedIdx); speedIdxRef.current = speedIdx;
  // ★ The DAB-speed-specific refs that used to live here are gone: popApplyRef/popCloseRef do the
  // same job for whichever popup is open, so there is one path to keep working rather than four.
  const onSelectDabRef = useRef((i: number) => {
    const p = dabProgrammes[i];
    if (p) onSelectDab?.(p.id);
  });
  onSelectDabRef.current = (i: number) => {
    const p = dabProgrammes[i];
    if (p) onSelectDab?.(p.id);
  };

  // Idle timeout, matching the menus: a stray Enter must not leave the box holding the keyboard
  // while the user has walked away from it. Resets on every key it handles.
  const idleRef = useRef<ReturnType<typeof setTimeout> | null>(null);

  // ★★ RESET ON EVERY KEY THE BOX HANDLES, not on a changed index. The timer used to restart
  // when the focused INDEX moved — fine on a selectable list, useless on ADS-B, spots or a
  // text decoder, where the arrows scroll the BODY and no index exists to change. So the one
  // case where you scroll continuously was the one case where scrolling did not count as
  // activity, and the box released the keyboard mid-scroll.
  const armIdle = useCallback(() => {
    if (idleRef.current) clearTimeout(idleRef.current);
    idleRef.current = null;
    if (autoOwnRef.current || !kbZoneRef.current) return;
    idleRef.current = setTimeout(() => leaveAnnouncedRef.current(), PANEL_IDLE_MS);
  }, []);
  const armIdleRef = useRef(armIdle); armIdleRef.current = armIdle;
  // ★ The SPEED FIX popup takes the arrows the moment it opens. The button EXPANDS the header
  // to show the presets, but nothing could move the selector into them — Stuart: "the button
  // expands the header for them but I cannot move the selector down to get to them." A
  // control that opens a list has to hand the list the keys, or it has only half worked.
  useEffect(() => {
    if (!dabSpeedOpen) { setKbZone(z => (z === 'popup' ? 'header' : z)); return; }
    const cur = DAB_SPEEDS.findIndex(o => Math.abs((dabSpeed ?? 1) - o.v) < 0.001);
    setSpeedIdx(cur >= 0 ? cur : 0);
    setKbZone('popup');
    announce();
  }, [dabSpeedOpen]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── The header popup ──────────────────────────────────────────────────────────
  // ★ ONE popup, described by whichever control opened it, so SPEED FIX and the three spots
  // filters share a single renderer and a single keyboard path. The alternative — four popups
  // that each grew their own arrow handling — is how the DAB one ended up reachable by mouse
  // but not by keyboard in the first place.
  // `wrap` is the one real difference: four speed presets sit happily in one row, eleven bands
  // do not.
  const popup: null | {
    title: string; wrap: boolean;
    opts: Array<{ key: string; label: string; on: boolean; apply: () => void }>;
    close: () => void;
  } =
    isDabMode && dabSpeedOpen ? {
      title: 'SPEED FIX · remembered per station', wrap: false,
      opts: DAB_SPEEDS.map(o => ({
        key: o.l, label: o.l, on: Math.abs((dabSpeed ?? 1) - o.v) < 0.001,
        apply: () => onDabSpeed?.(o.v),
      })),
      close: () => setDabSpeedOpen(false),
    }
    : sfOpen === 'mode' ? {
      title: 'MODE', wrap: true,
      opts: sfModes.map(m => ({ key: m, label: m, on: sfMode === m, apply: () => setSfMode(m) })),
      close: () => setSfOpen(null),
    }
    : sfOpen === 'band' ? {
      title: 'BAND', wrap: true,
      opts: SF_BANDS.map(b => ({ key: b, label: b, on: sfBand === b, apply: () => setSfBand(b) })),
      close: () => setSfOpen(null),
    }
    : sfOpen === 'age' ? {
      title: 'AGE · hide spots older than', wrap: true,
      opts: SF_AGES.map(a => ({
        key: a.label, label: a.minutes === 0 ? 'ANY' : a.label,
        on: sfAge === a.minutes, apply: () => setSfAge(a.minutes),
      })),
      close: () => setSfOpen(null),
    }
    : null;

  // Same hand-the-keys rule as SPEED FIX above, for the filters.
  useEffect(() => {
    if (!sfOpen) { setKbZone(z => (z === 'popup' ? 'header' : z)); return; }
    setSpeedIdx(Math.max(0, popup?.opts.findIndex(o => o.on) ?? 0));
    setKbZone('popup');
    announce();
  }, [sfOpen]);   // eslint-disable-line react-hooks/exhaustive-deps

  // Only one popup at a time, and none of them survive a decoder change — a BAND list left open
  // over a WEFAX image would be filtering a list that is no longer on screen.
  useEffect(() => { setSfOpen(null); setDabSpeedOpen(false); }, [activeDecoder, spotsKind, isDabMode]);

  const popCloseRef = useRef(() => {});
  popCloseRef.current = () => { popup?.close(); };
  const popLenRef = useRef(0);
  popLenRef.current = popup?.opts.length ?? 0;
  const popApplyRef = useRef((i: number) => {});
  popApplyRef.current = (i: number) => {
    const o = popup?.opts[i];
    if (!o) return;
    o.apply();
    popup?.close();
  };

  // Minimising hands the keyboard back — the list is not on screen to be walked.
  useEffect(() => { if (minimised && kbZone) leave(); }, [minimised]);   // eslint-disable-line react-hooks/exhaustive-deps

  useEffect(() => {
    if (kbZone === null) { if (idleRef.current) clearTimeout(idleRef.current); return; }
    if (idleRef.current) clearTimeout(idleRef.current);
    // ★ Where the box OWNS the arrows they were never borrowed, so timing out would strand
    // the user with arrows that tune a locked VFO and a list they can no longer reach. Where
    // it BORROWED them, the timeout is the point: on an HF waterfall you want tune and zoom
    // back as soon as you stop reading the decoder.
    if (autoOwn) return;
    idleRef.current = setTimeout(() => leaveAnnounced(), PANEL_IDLE_MS);
    return () => { if (idleRef.current) clearTimeout(idleRef.current); };
  }, [kbZone, hdrIdx, listIdx, autoOwn, leaveAnnounced]);

  /** A header control that takes part in the left/right order. */
  // ★ `run` marks a button as living INSIDE the scrolling run, so its layout is recorded in the
  // run's coordinate space and keyboard focus can scroll to it. It must be an explicit prop, not
  // a ref read during render: children render AFTER the parent's JSX is built, so a ref toggled
  // around the run would always read back false by the time these bodies actually run.
  // ★★ useCallback, so HBtn keeps its identity across the text updates that re-render this box
  //   (RTTY / FT8 arrive many times a second). A component defined inline is a NEW type every
  //   render, so React remounted every header key each time — which a dome key cannot survive:
  //   its snap and its 45 ms press click (useDomeKey) were torn down mid-press. Only the keyboard
  //   focus it draws can change what it renders.
  const HBtn = useCallback(({ onPress, style, children, run, padAdjust, navId, ...rest }: any) => {
    const i = hdrSlots.current.length;
    hdrSlots.current.push(onPress ?? (() => {}));
    if (padAdjust) hdrAdj.current.set(i, padAdjust); else hdrAdj.current.delete(i);
    if (navId) hdrIds.current.set(navId, i);
    const on = kbZone === 'header' && hdrIdx === i;
    const ring = on && padAdjust && kbAdj === padAdjust.id ? NAV_ADJUST : focusC.ring;   // ★ amber while controlled
    const mine = !!run;
    if (mine) runIdx.current.add(i); else runIdx.current.delete(i);
    return (
      <DecoderKey onPress={onPress}
        onLayout={mine ? (e: any) => {
          const { x, width } = e.nativeEvent.layout;
          hdrBtnX.current[i] = { x, width };
        } : undefined}
        style={[style, on && { borderColor: ring, borderWidth: 2 }]} {...rest}>
        {children}
      </DecoderKey>
    );
  }, [kbZone, hdrIdx, kbAdj]);

  if (!panelOn) return null;

  const title = isDabMode
    ? 'DAB'
    : isSpotsMode
    ? (spotsKind === 'cw' ? 'CW SPOTS' : (spotsTitle || 'DIGITAL SPOTS'))
    : isCw && cw!.skim ? (activeDecoder === 'psk' ? 'PSK SKIMMER' : activeDecoder === 'rtty' ? 'RTTY SKIMMER' : 'CW SKIMMER')
    : isAprs && aprs!.baud === 300 ? 'APRS · HF 300'
    : isAprs && aprs!.is9600 ? 'APRS · 9600'
    : (DECODER_LABELS[activeDecoder!] ?? String(activeDecoder).toUpperCase());

  /* ★ WEFAX's adjust row and the picture as pieces too (the split puts the row above the fold, the picture below). */
  const adjRow = () => (
          /* ★ One row at a time (see 'ONLY THE KEYS IN USE'): the summary, or MARGIN's keys, or SLANT's. Every key the
             same 44 pt, 12 pt apart. ★ MARGIN has ◀ ▶ only, no 5 px pair: on the narrowest phone (SE, Display Zoom:
             ~284 pt for the row) four arrows + DONE at this size do not fit on one line, and a held 1 px key goes
             ×5 after eight repeats anyway — and the drag is the coarse move. */
          <View style={dp.adjRow}>
            {adjMode === 'align' && !viewingPrev ? (<>
              <HBtn run hitSlop={4} style={dp.arrowKey} accessibilityLabel="Move the chart left (hold to repeat)"
                {...hold((m) => nudgeShift(m))}><DecoderKeyLabel style={dp.bigKeyTxt}>◀</DecoderKeyLabel></HBtn>
              <HBtn run hitSlop={4} style={dp.arrowKey} accessibilityLabel="Move the chart right (hold to repeat)"
                {...hold((m) => nudgeShift(-m))}><DecoderKeyLabel style={dp.bigKeyTxt}>▶</DecoderKeyLabel></HBtn>
              <Text style={[dp.status, dp.adjLabel]} numberOfLines={1}>{`${signedPx(curShift)} px`}</Text>
              <HBtn run hitSlop={4} style={dp.bigKey} accessibilityLabel="Finish aligning"
                onPress={() => setAdjMode('summary')}><DecoderKeyLabel active style={dp.bigKeyTxt}>DONE</DecoderKeyLabel></HBtn>
            </>) : adjMode === 'slant' ? (<>
              <HBtn run hitSlop={4} style={dp.arrowKey} accessibilityLabel="Slant less (hold to repeat)"
                {...hold((m) => nudgeSlant(-SLANT_STEP * m))}><DecoderKeyLabel style={dp.bigKeyTxt}>−</DecoderKeyLabel></HBtn>
              <HBtn run hitSlop={4} style={dp.arrowKey} accessibilityLabel="Slant more (hold to repeat)"
                {...hold((m) => nudgeSlant(SLANT_STEP * m))}><DecoderKeyLabel style={dp.bigKeyTxt}>+</DecoderKeyLabel></HBtn>
              <Text style={[dp.status, dp.adjLabel]} numberOfLines={1}>{signedSlant(drawSlant)}</Text>
              <HBtn run hitSlop={4} style={dp.bigKey} accessibilityLabel="Finish setting the slant"
                onPress={() => setAdjMode('summary')}><DecoderKeyLabel active style={dp.bigKeyTxt}>DONE</DecoderKeyLabel></HBtn>
            </>) : (<>
              {/* ★ The figures APPLIED: this chart's shift (auto-align's, or the listener's) and the slant drawn. */}
              {!viewingPrev && (
                <HBtn run hitSlop={4} style={dp.bigKey} accessibilityLabel="Adjust the margin: drag the chart sideways"
                  navId="margin" padAdjust={{ id: 'margin', begin: () => setRawChart(false), step: (d: 1 | -1) => nudgeShift(-d) }}
                  onPress={() => { setRawChart(false); setAdjMode('align'); }}>
                  <DecoderKeyLabel active={!rawChart && manualShift != null} style={dp.bigKeyTxt}>
                    {rawChart ? 'MARGIN RAW' : `MARGIN ${manualShift != null ? 'MANUAL' : 'AUTO'} ${signedPx(curShift)} px`}
                  </DecoderKeyLabel>
                </HBtn>
              )}
              <HBtn run hitSlop={4} style={dp.bigKey} accessibilityLabel="Adjust the slant"
                navId="slant" padAdjust={{ id: 'slant', begin: () => setRawChart(false), step: (d: 1 | -1) => nudgeSlant(SLANT_STEP * d) }}
                onPress={() => { setRawChart(false); setAdjMode('slant'); }}>
                <DecoderKeyLabel active={!rawChart && slantManual} style={dp.bigKeyTxt}>
                  {rawChart ? 'SLANT RAW' : `SLANT ${slantManual ? 'MANUAL' : 'AUTO'} ${signedSlant(drawSlant)}`}
                </DecoderKeyLabel>
              </HBtn>
              {/* ★ AUTO and RAW are a MODE PAIR (Stuart, 2026-10-06 — AUTO replaces RESET): AUTO is lit while nothing
                  manual and no RAW is in effect, and pressing it goes back to automatic from either. */}
              <HBtn run hitSlop={4} style={dp.bigKey} accessibilityLabel="Automatic margin and slant"
                accessibilityState={{ selected: !rawChart && !slantManual && manualShift == null }}
                onPress={() => { changeAlign(null); setSlantTouched(false); setManualShift(null); setRawChart(false); }}>
                <DecoderKeyLabel active={!rawChart && !slantManual && manualShift == null} style={dp.bigKeyTxt}>AUTO</DecoderKeyLabel>
              </HBtn>
              <HBtn run hitSlop={4} style={dp.bigKey} accessibilityLabel="Show the chart exactly as received, no correction"
                accessibilityState={{ selected: rawChart }}
                onPress={() => setRawChart((r) => !r)}><DecoderKeyLabel active={rawChart} style={dp.bigKeyTxt}>RAW</DecoderKeyLabel></HBtn>
            </>)}
          </View>
  );
  const imageCanvas = (maxH: number) => (<>
            <DecoderImageCanvas
              align={isWefax ? { shift: manualShift ?? 0, slant: drawSlant } : undefined}
              autoMargin={isWefax && manualShift == null}
              onAutoAlign={onChartAlign}
              autoSlant={!slantTouched}
              stationSlant={wefaxPreset(tunedHz).slant}
              stationFormat={wefaxFormat(tunedHz)}
              raw={isWefax && rawChart}
              onNewChart={onNewChart}
              alignPreview={isWefax && adjOpen && aligning && !viewingPrev ? curShift : undefined}
              onAlignDrag={onAlignDrag}
              ref={imageRef}
              maxHeight={maxH}
              decoderName={activeDecoder ?? 'image'}
              zoom={IMG_ZOOMS[imgZoomI]}
              onInfo={setImageInfo}
              onStatus={(s: string) => onImageStatus?.(s)}
              onPrevState={(hp: boolean, vp: boolean) => { setHasPrev(hp); setViewingPrev(vp); }}
            />
            {/* ★★★ b101 the clean-up strip, right under the picture as it draws (the live picture only) */}
            {isWefax && !!cleanupText && !viewingPrev && (
              <Text numberOfLines={1} style={{ fontSize: 10, letterSpacing: 0.5, paddingHorizontal: 6, paddingVertical: 2, fontFamily: FONT,
                                               color: cleanupActive ? dc.btnActT : dc.status, backgroundColor: 'rgba(0,0,0,0.35)' }}>
                {cleanupText}
              </Text>
            )}
  </>);

  /* ★ The header popup, the DAB list and the spots table as pieces, so the half-open split can place them in its two
   *  panels; everywhere else they render where they always did, at the same size. */
  const popupStrip = popup ? (
          <View style={[dp.dabSpeedPop, { borderBottomColor: dc.hdrBdr }]}>
            <Text style={[dp.dabSpeedTitle, { color: dc.status, fontFamily: FONT }]}>{popup.title}</Text>
            <View style={popup.wrap ? dp.popWrapRow : dp.dabSpeedRow}>
              {popup.opts.map((o, oi) => (
                <TouchableOpacity key={o.key}
                  style={[popup.wrap ? dp.popChip : dp.dabSpeedBtn,
                          { borderColor: o.on ? dc.btnBdrA : dc.btnBdr }, o.on && { backgroundColor: dc.btnAct },
                          kbZone === 'popup' && speedIdx === oi && { borderColor: focusC.ring, borderWidth: 2 }]}
                  onPress={() => { o.apply(); popup.close(); }} activeOpacity={0.7}>
                  <Text style={[dp.dabSpeedBtnTxt, { color: o.on ? dc.btnActT : dc.btnTxt, fontFamily: FONT }]}>
                    {o.label}
                  </Text>
                </TouchableOpacity>
              ))}
            </View>
          </View>
  ) : null;
  const dabList = (size: object) => (
          <ScrollView ref={dabScroll} style={[dp.body, size]} showsVerticalScrollIndicator {...bodyScroll}
            /* ★ scroll lane: full-width rows, each inset 12 pt by dabRow's own padding */>
            {dabProgrammes.map((p, pi) => {
              const active = p.id === activeDabId;
              const navOn = kbZone === 'list' && listIdx === pi;
              return (
                <TouchableOpacity key={p.id}
                  onLayout={(e) => { dabY.current[p.id] = e.nativeEvent.layout.y; }}
                  style={[dp.dabRow, { borderBottomColor: dc.hdrBdr },
                          navOn && { backgroundColor: focusC.tint(0.16) }]}
                  onPress={() => onSelectDab?.(p.id)} activeOpacity={0.7}>
                  <StationLogo name={p.name} />
                  <Text style={[dp.dabName, { color: active ? tk.selected : dc.output, fontFamily: FONT }]}
                        numberOfLines={1}>
                    {active ? '✓ ' : ''}{p.name}
                  </Text>
                </TouchableOpacity>
              );
            })}
          </ScrollView>
  );
  const spotsList = (size: object) => (
          <FlatList
            ref={spotsRef}
            style={[dp.body, size]}
            // ★ The indicator's lane: a spot row's columns run to its right edge (10 pt inset only).
            contentContainerStyle={scrollLane}
            {...bodyScroll}
            data={visibleSpots}
            // ★★ NO INDEX IN THE KEY. Spots are newest-first, so a burst PREPENDS rows and
            // every index shifts — with the index in the key, every existing row got a new
            // identity, the whole list was treated as new, and the scroll position went with
            // it. On UberSDR a burst is every band at once, which is why it looked violent.
            keyExtractor={spotRowKey}
            // ★ And this is the property built for exactly this: content added ABOVE must not
            // move what you are looking at. Within 40px of the top it still follows the live
            // feed, so sitting at the top behaves as before — it is only reading further down
            // that is now left alone. (Stuart's diagnosis: "all the bursts of new contacts try
            // and pull that list rapidly to the top again".)
            maintainVisibleContentPosition={{ minIndexForVisible: 0, autoscrollToTopThreshold: 40 }}
            renderItem={renderSpot}
            initialNumToRender={12}
            maxToRenderPerBatch={12}
            windowSize={5}
            // ★★ removeClippedSubviews is OFF, deliberately. Spot rows change height when
            // EXPAND is toggled, and with clipping on, iOS mis-estimates the content size,
            // corrects it, the correction moves the offset, and the list oscillates — Stuart:
            // "scrolling rapidly and getting stuck bouncing up and down". It is a documented
            // problem with dynamic row heights, and the memory it saves on a list this short is
            // not worth a list that cannot be read.
            removeClippedSubviews={false}
            // A stable key per spot rather than one including the index, so a row keeps its
            // identity across the re-render that expanding causes.
            extraData={[spotsExpanded, bandSkim, cwPlain, spotHlKey]}
            // ★★★ beta92 the pad / keyboard highlight is kept on screen (see onSpotsViewable)
            onViewableItemsChanged={onSpotsViewable}
            viewabilityConfig={spotsViewConfig}
            onScrollToIndexFailed={onSpotsScrollFail}
            ListHeaderComponent={skimPending.length ? (
              <View>
                {skimPending.map((sg, si) => (
                  <View key={skimWaitKey(sg)} onLayout={(e) => { skimY.current[si] = e.nativeEvent.layout.y; }}>
                    <SkimWaitRow sg={sg} font={FONT} expanded={spotsExpanded} plain={cwPlain} onTuneHz={onTuneHz}
                                 hl={spotHlKey !== null && skimWaitKey(sg) === spotHlKey ? spotHlTint : undefined} />
                  </View>
                ))}
              </View>
            ) : null}
            ListEmptyComponent={skimPending.length ? null :
              <Text style={[dp.output, dp.spotEmpty, { color: dc.status, fontFamily: FONT }]}>
                waiting for spots…
              </Text>
            }
          />
  );

  /* ★★★ HALF-OPEN BIG — the two panels (iPhone Duo; Stuart: "treat the decoder box as 2 halves"). Per decoder:
   *   · spots (FT8 / FT4 / WSPR / JS8, CW) — upper: the header, its popup and a summary (count, bands, modes, newest);
   *     lower: the table.
   *   · DAB (OpenWebRX) — upper: the header and what is playing; lower: the programme list.
   *   · NAVTEX — upper: the message's title line (station · subject · serial, receiving / lost); lower: its text.
   *   · ADS-B — upper: a count; lower: the aircraft table.
   *   · WEFAX / SSTV — upper: the header and WEFAX's adjust row; lower: the picture.
   *   · RTTY, Morse, Whisper, time — no natural split: the text FLOWS from the upper panel into the lower (useFlow).
   *  Minimised: the header alone, no lower panel. */
  const splitOn = tall && !!split && !minimised;
  const lowerSize = { height: lowerBodyH };
  const upperSize = { height: upperBodyH };
  const spotSummary = (() => {
    if (!isSpotsMode || !splitOn) return '';
    const count = (key: (r: SpotRow) => string) => {
      const m = new Map<string, number>();
      for (const r of visibleSpots) { const k = key(r); if (k) m.set(k, (m.get(k) ?? 0) + 1); }
      return [...m.entries()].sort((x, y) => y[1] - x[1]).slice(0, 6).map(([k, n]) => `${k} ${n}`).join(' · ');
    };
    const newest = visibleSpots.reduce((m, r) => Math.max(m, r.time), 0);
    return [`${visibleSpots.length} spot${visibleSpots.length === 1 ? '' : 's'}${visibleSpots.length !== spots.length ? ` of ${spots.length}` : ''}`
              + (newest ? ` · newest ${fmtSpotTimeSec(newest)}` : ''),
            count((r) => r.band), spotsKind === 'cw' ? '' : count((r) => r.mode)].filter(Boolean).join('\n');
  })();
  const activeDab = isDabMode ? dabProgrammes.find((x) => x.id === activeDabId) : undefined;
  // ★ V12: drawn as the plain text body draws it (TRANSCRIBE's callsign links, RTTY's EXPLAIN).
  /* ★★ b101 SAME's EMPTY WINDOW EXPLAINS ITSELF (the web's #decText data-idle — Stuart 12-01: "a rare decoder to see
   *  working"): SAME only sounds before an alert or a test, so an empty window must not read as a broken decoder. */
  /* ★★★ b104 PAGE: one row per page — header (time UTC · protocol · address · function) over the indented body, rows
   *  divided and alternately shaded; a short numeric page on the header's line (the web's pagingRowAdd). */
  const pagingRowsOn = activeDecoder === 'paging' && !!pageRows && pageRows.length > 0;
  const pagingRowsEl = pagingRowsOn ? <PagingRows rows={pageRows!} out={dc.output} dim={dc.status} /> : null;
  const flowText = pagingRowsEl ? pagingRowsEl : activeDecoder === 'same' && !decoderText ? (
    <Text style={[dp.output, { color: dc.status, fontFamily: FONT }]}>{SAME_IDLE}</Text>
  ) : (
    <Text style={[dp.output, { color: dc.output, fontFamily: FONT }]}>
      {activeDecoder === 'transcribe'
        ? <TranscriptText text={decoderText} textColour={dc.output} linkStyle={{ color: tk.accent, fontWeight: '700' }} />
        : activeDecoder === 'rtty' && cwPlain ? plainEnglish(decoderText, { teleprinter: true })
        : decoderText}
    </Text>
  );
  const isTextFlow = !isNavtex && !isListDec && !isNcdxf && !isBalloon && !isScanner && !isImageMode && !isSpotsMode && !isAircraftMode && !isDabMode;
  // ★★ b101 RTTY's tone line, pinned above the text (see the prop): small, dim, wrapping; read out when it changes
  const toneRow = activeDecoder === 'rtty' && !!toneLine ? (
    <Text style={[dp.toneLine, { color: dc.status, fontFamily: FONT }]} accessibilityLiveRegion="polite">{toneLine}</Text>
  ) : null;
  /* ★★ V12 VOR / ILS: the web's #navCard — the compass card with the radial FROM the station, or the ILS needle on its
   *  five-dot scale (navaids.ts navCardSvg, theme colours for the web's CSS variables), then the FIX line where this radial
   *  crosses another station's. 406 MHz: SARSAT_NOTE in the box, not only in the options hint (the web's renderNavCard). */
  const navXml = activeDecoder === 'vor' && nav ? navCardXml(nav.vor, { text: dc.output, dim: tk.muted, accent: tk.accent }) : '';
  const navRow = activeDecoder === 'sarsat' ? (
    <Text style={[dp.navNote, { color: tk.muted, fontFamily: FONT }]}>{SARSAT_NOTE}</Text>
  ) : activeDecoder === 'vor' && nav ? (
    <View style={dp.navCard}>
      {!!navXml && <View accessible accessibilityRole="image" accessibilityLabel={nav.vor ? vorStateText(1, nav.vor) : ''}>
        <SvgXml xml={navXml} width="100%" height={128} />
      </View>}
      {!!nav.fix && <Text style={[dp.navNote, { color: tk.muted, fontFamily: FONT }]} selectable>{nav.fix}</Text>}
      {!navXml && !!nav.vor && <Text style={[dp.navNote, { color: tk.muted, fontFamily: FONT }]}>{NAV_SEARCHING}</Text>}
    </View>
  ) : null;
  /* ★★ V12 BAND GOVERNOR: which modes are live — a chip per mode in its map colour and letter (digiModes), its state
   *  in words for VoiceOver (spotsBand spotChipText). Only in Band (the server sends no status in Single). A piece, so the
   *  half-open split can draw it in the upper panel. */
  const spotChips = isSpotsMode && spotsKind === 'digi' && !!spotModeStates?.length ? (
          <View style={dp.chipRow} accessibilityRole="summary">
            {spotModeStates.map((m) => {
              const st = digiModeStyle(m.mode);
              const live = m.state === 'active' || m.state === 'light';
              /* ★★ TAP A CHIP TO SHOW ONLY THAT MODE, TAP AGAIN FOR ALL (Stuart, 2026-10-27) — the same sfMode the MODE
               *  key sets, so the two never disagree; the web's chips do the same. Others dim while one is chosen. */
              const fam = sfModes.find((f) => f !== 'ALL' && spotModeMatches(m.mode, f, spotModes ?? SF_MODES_UBERSDR));
              const sel = !!fam && sfMode === fam;
              const dimmed = sfMode !== 'ALL' && !sel;
              // nav-skip: a touch shortcut for the MODE key (sfMode), which the pad reaches — ALL included.
              return (
                <Pressable key={m.mode} accessibilityRole="button"
                      accessibilityLabel={spotChipText(m) + (fam ? (sel ? ', showing only this mode — tap for every mode' : ', tap to show only this mode') : '')}
                      accessibilityState={{ selected: sel }}
                      disabled={!fam} hitSlop={4}
                      onPress={() => { if (fam) setSfMode(sel ? 'ALL' : fam); }}
                      style={[dp.chip, { borderColor: sel ? tk.accent : m.state === 'shed' ? '#E8A23A' : tk.divider },
                              (m.state === 'idle' || m.state === 'off' || m.state === 'out') && { opacity: m.state === 'idle' ? 0.55 : 0.45 },
                              dimmed && { opacity: 0.4 },
                              m.state === 'out' && { borderStyle: 'dashed' }]}>
                  <Text style={[dp.chipDot, { backgroundColor: st.colour, color: st.ink, fontFamily: FONT }]}>{st.letter}</Text>
                  <Text style={[dp.chipTxt, { color: tk.value, fontFamily: FONT },
                                m.state === 'off' && { textDecorationLine: 'line-through' }]}>{m.mode}</Text>
                  <Text style={[dp.chipState, { fontFamily: FONT, color: live ? '#5BE36B' : m.state === 'shed' ? '#E8A23A' : tk.muted }]}>
                    {m.state.toUpperCase()}
                  </Text>
                </Pressable>
              );
            })}
          </View>
  ) : null;
  const upperBody = !splitOn ? null : (
    <DecoderBody>
      {popupStrip}
      {isSpotsMode && (
        <Text style={[dp.status, dp.splitSummary]} numberOfLines={3}>{spotSummary || 'waiting for spots…'}</Text>
      )}
      {spotChips}
      {isDabMode && (
        <View style={dp.splitNow}>
          {!!activeDab && <StationLogo name={activeDab.name} />}
          <Text style={[dp.dabName, { color: activeDab ? tk.selected : dc.status, fontFamily: FONT }]} numberOfLines={2}>
            {activeDab ? activeDab.name : 'pick a programme below'}
          </Text>
        </View>
      )}
      {isAircraftMode && (
        <Text style={[dp.status, dp.splitSummary]} numberOfLines={1}>
          {`${aircraft!.length} aircraft · ${aircraft!.filter((x) => x.lat != null).length} with a position`}
        </Text>
      )}
      {isNavtex && (nvShown ? (
        <View style={[dp.nvHead, dp.splitPad, { borderBottomColor: 'transparent' }]}>
          <Text style={[dp.nvTitle, { color: tk.accent, fontFamily: FONT }]} numberOfLines={3}>{navtexTitle(nvShown, nvPlace)}</Text>
          <Text style={[dp.nvMeta, { color: tk.muted, fontFamily: FONT }]} numberOfLines={1}>
            {[nvViewingPrev ? 'PREVIOUS' : !nvShown.done ? 'RECEIVING' : 'STANDING BY',
              navtexLostPct(nvShown) != null ? `${navtexLostPct(nvShown)}% lost` : ''].filter(Boolean).join(' · ')}
          </Text>
          {/* ★★ beta96 the live status: the SNR timeline, growing while the message arrives (no text to sit beside here) */}
          {!!nvShown.snr && <View style={{ flexBasis: '100%', marginTop: 4, maxWidth: 260 }}><SnrTimeline snr={nvShown.snr} /></View>}
        </View>
      ) : (
        <Text style={[dp.output, dp.spotEmpty, { color: dc.status, fontFamily: FONT }]}>
          standing by — each message appears here as it arrives
        </Text>
      ))}
      {isImageMode && isWefax && adjOpen && adjRow()}
      {isTextFlow && !!notice && (
        <View style={dp.adjRow}>
          <Text style={[dp.output, { flex: 1, minWidth: 160, color: dc.output, fontFamily: FONT }]}>{notice.text}</Text>
          {!!notice.action && !!notice.onAction && (
            <HBtn run hitSlop={4} style={dp.bigKey} accessibilityLabel={notice.action} onPress={notice.onAction}>
              <DecoderKeyLabel active style={dp.bigKeyTxt}>{notice.action}</DecoderKeyLabel>
            </HBtn>
          )}
        </View>
      )}
      {isTextFlow && toneRow}
      {isTextFlow && navRow}
      {isTextFlow && (
        <FlowUpper flow={flow} height={upperBodyH} style={[dp.bodyContent, scrollLane]}>{flowText}</FlowUpper>
      )}
      {/* ★★ beta96 the list decoders (LIST_DECODER_SPLIT): the live view above the fold, each panel its own scroll —
          except DSC, one list continuing across the fold, both panels scrolling together (LinkedList). */}
      {isCw && (
        <CwView part="upper" skim={cw!.skim} psk={activeDecoder === 'psk'} plain={cwPlain} list={cw!.list} spots={cw!.spots} text={decoderText}
                bodySize={upperSize} rttyHistory={activeDecoder === 'rtty' ? rtty?.history : undefined} cardId={rttyCard} onCard={setRttyCard}
                focusIdx={kbZone === 'list' ? listIdx : -1} onTune={cw!.onTune} scrollRef={upperListRef} />
      )}
      {isJtty && (
        <JttyView part="upper" list={jtty!.list} spots={jtty!.spots} bodySize={upperSize}
                  focusIdx={kbZone === 'list' ? listIdx : -1} onTune={jtty!.onTune} scrollRef={upperListRef} />
      )}
      {/* ★ NCDXF: the grid takes the pad's arrows (outputRef) — it is the view; the log under it is the history */}
      {isNcdxf && <NcdxfView part="upper" report={ncdxf!.report} log={decoderText} bodySize={upperSize} scrollRef={outputRef} />}
      {isBalloon && <BalloonView part="upper" report={balloon!.report} pictures={balloon!.pictures} log={decoderText} bodySize={upperSize} scrollRef={upperListRef} />}
      {isDsc && (
        <DscView calls={dsc!.calls} keys={dsc!.keys} bodySize={upperSize} focusIdx={kbZone === 'list' ? listIdx : -1} onMap={dsc!.onMap}
                 linked={{ part: 'upper', list: dscLinked }} />
      )}
      {isAprs && (
        <AprsView part="upper" rows={aprs!.rows} messages={aprs!.messages} log={aprs!.log} baud={aprs!.baud} frames={aprs!.frames} idle={aprs!.idle}
                  bodySize={upperSize} focusIdx={kbZone === 'list' ? listIdx : -1} onMap={aprs!.onMap ? (k: string) => aprs!.onMap?.(k) : null}
                  scrollRef={upperListRef} />
      )}
      {isScanner && (
        <ScannerPanel {...scanner!} focusIdx={kbZone === 'list' ? listIdx : -1} navRef={scanNav} bodyStyle={upperSize} split={scanSplit} />
      )}
    </DecoderBody>
  );
  const lowerBody = !splitOn ? undefined : (
    <DecoderBody style={{ marginTop: splitInset }}>
      {isSpotsMode && spotsList(lowerSize)}
      {isDabMode && dabList(lowerSize)}
      {isAircraftMode && (
        <View style={[dp.bodyContent, lowerSize]}>
          <AircraftPanel aircraft={aircraft!} scrollRef={aircraftRef} />
        </View>
      )}
      {isNavtex && !!nvShown && (
        <ScrollView ref={outputRef} style={[dp.body, lowerSize]} contentContainerStyle={[dp.bodyContent, scrollLane]}
          {...bodyScroll} showsVerticalScrollIndicator>
          {/* ★ the single box's quality row and the SNR strip down the text's left, in the split too */}
          <NavtexQualityRow split={nvShown.split} snr={nvShown.snr} color={tk.muted} fontFamily={FONT} />
          {(() => { const body = navtexBody(nvShown);
            return <SnrStripText text={body} selectable style={[dp.output, { color: dc.output, fontFamily: FONT }]}
                                 ranges={nvShown.snr ? snrRanges(nvShown.snr, bodyTextBase(body), body.length) : null} />; })()}
        </ScrollView>
      )}
      {isImageMode && imageRef && (
        <View style={dp.bodyContent}>{imageCanvas(lowerBodyH)}</View>
      )}
      {isTextFlow && (
        <FlowLower ref={outputRef} flow={flow} upperH={upperBodyH} height={lowerBodyH} style={dp.body}
          contentStyle={[dp.bodyContent, scrollLane]} {...bodyScroll} showsVerticalScrollIndicator>
          {flowText}
        </FlowLower>
      )}
      {isCw && (
        <CwView part="lower" skim={cw!.skim} psk={activeDecoder === 'psk'} plain={cwPlain} list={cw!.list} spots={cw!.spots} text={decoderText}
                bodySize={lowerSize} focusIdx={kbZone === 'list' ? listIdx : -1} onTune={cw!.onTune}
                scrollRef={outputRef} onScrollY={(y) => { bodyScrollY.current = y; }} />
      )}
      {isJtty && (
        <JttyView part="lower" list={jtty!.list} spots={jtty!.spots} bodySize={lowerSize}
                  focusIdx={kbZone === 'list' ? listIdx : -1} onTune={jtty!.onTune}
                  scrollRef={outputRef} onScrollY={(y) => { bodyScrollY.current = y; }} />
      )}
      {isNcdxf && <NcdxfView part="lower" report={ncdxf!.report} log={decoderText} bodySize={lowerSize} scrollRef={upperListRef} />}
      {isBalloon && <BalloonView part="lower" report={balloon!.report} pictures={balloon!.pictures} log={decoderText} bodySize={lowerSize} scrollRef={outputRef} />}
      {isDsc && (
        <DscView calls={dsc!.calls} keys={dsc!.keys} bodySize={lowerSize} focusIdx={kbZone === 'list' ? listIdx : -1} onMap={dsc!.onMap}
                 linked={{ part: 'lower', list: dscLinked }} />
      )}
      {isAprs && (
        <AprsView part="lower" rows={aprs!.rows} messages={aprs!.messages} log={aprs!.log} baud={aprs!.baud} frames={aprs!.frames} idle={aprs!.idle}
                  bodySize={lowerSize} focusIdx={-1} onMap={null}
                  scrollRef={outputRef} onScrollY={(y) => { bodyScrollY.current = y; }} />
      )}
      {isScanner && <PanelSlotOutlet slot={scanSlot} />}
    </DecoderBody>
  );

  return (
    <DecoderShell bottom={bottomOffset} maxWidth={PANEL_MAX_W} tall={tall} lower={lowerBody} shown={panelOn}
                  borderColor={kbZone ? focusC.ring : undefined}
                  wrapStyle={{ opacity, transform: [{ translateY: slideY }] }}
                  onTouchStart={noteTouchInteraction}>

        {/* ★ Arrival / departure flash. A border that brightens once and fades, so taking the
            keyboard and handing it back are both announced. pointerEvents none — it is a
            signal, never a target. */}
        <Animated.View pointerEvents="none" ref={screenNavRef('decoderBox', enterBox)}
          style={[dp.flash, { opacity: flash }]} />

        {/* Header */}
        <DecoderHeader onPress={() => setMinimised((p: boolean) => !p)}>
          {/* Status dot */}
          <View style={[dp.dot, decoding && dp.dotOn]} />

          {/* Title */}
          <DecoderTitle minimised={minimised}>{title}</DecoderTitle>

          {/* Status text — directly after title (skin layout).
              ★ DAB has no "listening…" state to report: it is not hunting for a signal,
              the multiplex either decodes or it does not. So that slot carries the
              MULTIPLEX NAME instead, matching the watch's DabView, which is the one
              thing you actually want to read there. */}
          <Text style={[dp.status, dp.statusGrow, dp.hdrStatus]}
                numberOfLines={1}>
            {kbZone
              // ★ Shown for EVERY decoder, not just DAB. On RTTY the box took the keyboard
              // and said nothing about it — the CLR button responded to space, so it worked,
              // but nothing told you it would. A box that has the keyboard should say so
              // whatever it is showing. (Stuart, 2026-07-25.)
              // ★ Always says what the keys do HERE (one scheme, 2026-10-18): arrows move, Enter presses,
              // backspace (or escape) leaves — the popup first, then the box.
              ? (kbZone === 'popup' ? 'enter to set · backspace to cancel'
                 // ★★★ beta92 spots: BACK from a row is the header, BACK from the header is out (utils/spotsNav)
                 : isSpotsMode && listLen > 0 ? (kbZone === 'header' ? 'enter to press · ↓ for the list · backspace to leave'
                                                 : 'enter to tune · ↑ at the top or backspace for the controls')
                 : kbZone === 'header' ? 'enter to press · ↑↓ for the list · backspace to leave'
                 : listLen > 0        ? 'enter to select · ←→ for controls · backspace to leave'
                 : 'scroll with ↑↓ · ←→ for controls · backspace to leave')
              : isDabMode ? (dabEnsemble || 'reading multiplex…')
              // ★ NAVTEX says where it is in the broadcast; a refusal or an error still speaks for itself.
              : isNavtex && !/^(error|not started)/.test(decoderStatus) ? (nvReceiving ? 'receiving' : 'standing by')
              : decoderStatus}
            {!!muteNote && (
              <Text style={dp.muteTap} onPress={onUnmute} accessibilityRole="button" accessibilityLabel="Audio muted. Tap to unmute">
                {` · ${muteNote} · tap to unmute`}</Text>)}
          </Text>

          {/* ── The scrolling control run ─────────────────────────────────────────────────
              Everything variable-length lives in here. MINIMISE and CLOSE do NOT — see the
              note by `hdrScroll`. ‹ and › appear only when there is more to reach. */}
          {canScrollL && (
            <TouchableOpacity hitSlop={8} style={dp.runArrow}
              onPress={(e: any) => { e?.stopPropagation(); nudge(-1); }}>
              <Text style={dp.runArrowTxt}>‹</Text>
            </TouchableOpacity>
          )}
          <ScrollView
            ref={hdrScroll}
            horizontal
            showsHorizontalScrollIndicator={false}
            keyboardShouldPersistTaps="always"
            style={dp.btnScroll}
            contentContainerStyle={dp.btnScrollContent}
            onLayout={(e: any) => setRunW(e.nativeEvent.layout.width)}
            onContentSizeChange={(w: number) => setRunContentW(w)}
            onScroll={(e: any) => setRunX(e.nativeEvent.contentOffset.x)}
            scrollEventThrottle={16}
          >
          {/* EXPAND LEADS, and stays outside the filter run. It changes how each row is DRAWN;
              MODE/BAND/AGE change WHICH rows are listed. Sitting it between two cyclers read as
              a fourth filter. */}
          {isSpotsMode && spotsKind === 'digi' && (
            <HBtn active={spotsExpanded} run hitSlop={6}
              onPress={(e: any) => { e?.stopPropagation(); setSpotsExpanded(v => !v); }}>
              <DecoderKeyLabel active={spotsExpanded}>
                {spotsExpanded ? 'COLLAPSE' : 'EXPAND'}
              </DecoderKeyLabel>
            </HBtn>
          )}
          {/* Spots filter cyclers (skin sf-mode / sf-band / sf-age dropdowns) */}
          {isSpotsMode && spotsKind === 'digi' && (
            <HBtn active={sfMode !== 'ALL'} run hitSlop={6}
              onPress={(e: any) => {
                e?.stopPropagation();
                setSfOpen(o => (o === 'mode' ? null : 'mode'));
              }}>
              <DecoderKeyLabel active={sfMode !== 'ALL'}>
                {sfMode === 'ALL' ? 'MODE' : sfMode}
              </DecoderKeyLabel>
            </HBtn>
          )}
          {isSpotsMode && (
            <HBtn active={sfBand !== 'ALL'} run hitSlop={6}
              onPress={(e: any) => {
                e?.stopPropagation();
                setSfOpen(o => (o === 'band' ? null : 'band'));
              }}>
              <DecoderKeyLabel active={sfBand !== 'ALL'}>
                {sfBand === 'ALL' ? 'BAND' : sfBand}
              </DecoderKeyLabel>
            </HBtn>
          )}
          {isSpotsMode && (
            <HBtn active={sfAge > 0} run hitSlop={6}
              onPress={(e: any) => {
                e?.stopPropagation();
                setSfOpen(o => (o === 'age' ? null : 'age'));
              }}>
              <DecoderKeyLabel active={sfAge > 0}>
                {SF_AGES.find(a => a.minutes === sfAge)?.label ?? 'AGE'}
              </DecoderKeyLabel>
            </HBtn>
          )}

          {/* ★★ V12 MAP, IN THE HEADER (Stuart, 2026-10-27: "the header needs a map button too") — the listed stations on
              the spots map (the web's #sfMap, the menu's opener). Only while a listed spot has a grid that places it. */}
          {spotsMapKey && (
            <HBtn run hitSlop={6} accessibilityLabel="The decoded stations on the map"
              onPress={(e: any) => { e?.stopPropagation(); onSpotsMap?.(); }}>
              <DecoderKeyLabel>MAP</DecoderKeyLabel>
            </HBtn>
          )}

          {/* ★ V12 NAVTEX: MAP — the stations received (the web box's MAP key). Only where the server keeps NAVTEX. */}
          {isNavtex && !!onNavtexMap && (
            <HBtn run hitSlop={6} accessibilityLabel="NAVTEX stations received, on the map"
              onPress={(e: any) => { e?.stopPropagation(); onNavtexMap?.(); }}>
              <DecoderKeyLabel>MAP</DecoderKeyLabel>
            </HBtn>
          )}
          {/* ★ V12 HFDL: MAP — the AVIATION MAP, HFDL first (the web box's #hfdlMapBtn — the menu's key is the decoder, HFDL, as the web's) */}
          {activeDecoder === 'hfdl' && !isSpotsMode && !!onHfdlMap && (
            <HBtn run hitSlop={6} accessibilityLabel="Aviation map — the aircraft heard on HFDL"
              onPress={(e: any) => { e?.stopPropagation(); onHfdlMap?.(); }}>
              <DecoderKeyLabel>MAP</DecoderKeyLabel>
            </HBtn>
          )}
          {/* ★ V12 APRS: MAP — the stations on the map (the web box's MAP key). Not where there is no map. */}
          {isAprs && !!aprs!.onMap && (
            <HBtn run hitSlop={6} accessibilityLabel="Show the stations on the map"
              onPress={(e: any) => { e?.stopPropagation(); aprs!.onMap?.(); }}>
              <DecoderKeyLabel>MAP</DecoderKeyLabel>
            </HBtn>
          )}
          {/* ★★ V12 THE SCANNER'S SOURCE KEYS — they swap the candidate section only; the settings are shared. */}
          {isScanner && (['band', 'bookmarks', 'list'] as ScanSource[]).map((src) => (
            <HBtn key={src} active={scanner!.ctl.source === src} run hitSlop={6}
              accessibilityLabel={src === 'band' ? 'Band scan' : src === 'bookmarks' ? 'Bookmark scan' : 'Manual scan, the QSO hopper'}
              accessibilityState={{ selected: scanner!.ctl.source === src }}
              onPress={(e: any) => { e?.stopPropagation(); scanner!.onSource(src); }}>
              <DecoderKeyLabel active={scanner!.ctl.source === src}>
                {src === 'band' ? 'BAND' : src === 'bookmarks' ? 'BOOKMARKS' : 'MANUAL'}
              </DecoderKeyLabel>
            </HBtn>
          ))}

          {/* CLR — text decoders (skin _clearB) */}
          {!isImageMode && !isSpotsMode && !isDabMode && !isScanner && (
            <HBtn run hitSlop={6}
              onPress={(e: any) => { e?.stopPropagation(); onClear?.(); }}>
              <DecoderKeyLabel>CLR</DecoderKeyLabel>
            </HBtn>
          )}

          {/* ★★ V12 EXPLAIN ↔ RAW — CW in plain English (see cwPlain). Beside CLR. The legend names what a press DOES
           *  (Stuart, 2026-10-30: it "changes to RAW to switch back to RAW cw"); not TRANSLATE (reads as another
           *  language) nor DECODE (reads as a decoder like RTTY). Never lit — the legend carries the state. */}
          {(isCwOnly || explainSpots) && (   /* ★★ beta92 + the band skimmer's CW / RTTY text — ★★ beta98 every spots list */
            <HBtn run hitSlop={6}
              accessibilityLabel={cwPlain ? `Show the ${isCwOnly ? what : 'messages'} as sent` : `Explain the ${isCwOnly ? what : 'messages'} in plain English`}
              accessibilityState={{ selected: cwPlain }}
              onPress={(e: any) => { e?.stopPropagation(); toggleCwPlain(); }}>
              <DecoderKeyLabel>{cwPlain ? 'RAW' : 'EXPLAIN'}</DecoderKeyLabel>
            </HBtn>
          )}

          {/* DAB speed correction (§4.5) — opens the SPEED FIX popup (separate preset
              buttons), a popup like the spots filters. Highlighted when not Off. */}
          {isDabMode && onDabSpeed && (
            <HBtn active={Math.abs((dabSpeed ?? 1) - 1) > 0.001} run hitSlop={6}
              onPress={(e: any) => { e?.stopPropagation(); setDabSpeedOpen(o => !o); }}>
              <DecoderKeyLabel active={Math.abs((dabSpeed ?? 1) - 1) > 0.001}>
                SPEED FIX
              </DecoderKeyLabel>
            </HBtn>
          )}

          {/* Morse quality filter (skin lsv-dec-sf-quality) */}
          {activeDecoder === 'morse' && (
            <HBtn run hitSlop={6}
              onPress={(e: any) => {
                e?.stopPropagation();
                const i = MORSE_QUALITIES.indexOf(morseQuality);
                onMorseQuality?.(MORSE_QUALITIES[(i + 1) % MORSE_QUALITIES.length]);
              }}>
              <DecoderKeyLabel tone="accent">
                {MORSE_QUALITY_LABELS[morseQuality]}
              </DecoderKeyLabel>
            </HBtn>
          )}

          {/* ★ NAVTEX PREV/LIVE + SAVE — WEFAX's pair, for a message. PREV only once there is one; SAVE only
              with a message on screen (never a dead key). */}
          {isNavtex && !!nvPrevMsg && (
            <HBtn run hitSlop={6} accessibilityLabel={nvViewingPrev ? 'Show the live message' : 'Show the previous message'}
              onPress={(e: any) => {
                e?.stopPropagation();
                const toPrev = !nvViewingPrev;
                setNvViewPrev(toPrev);
                // PREV opens at its top (it is read from the start); LIVE goes back to following the newest text.
                followTail.current = !toPrev;
                requestAnimationFrame(() => {
                  try {
                    if (toPrev) outputRef.current?.scrollTo({ y: 0, animated: false });
                    else outputRef.current?.scrollToEnd({ animated: false });
                  } catch {}
                });
              }}>
              <DecoderKeyLabel>{nvViewingPrev ? 'LIVE' : 'PREV'}</DecoderKeyLabel>
            </HBtn>
          )}
          {isNavtex && !!nvShown && (
            <HBtn run hitSlop={6} accessibilityLabel="Save this message as a text file"
              onPress={(e: any) => { e?.stopPropagation(); onNavtexSave(); }}>
              <DecoderKeyLabel tone="accent">SAVE</DecoderKeyLabel>
            </HBtn>
          )}

          {/* PREV/LIVE + SAVE — image decoders (skin _prevB/_saveB) */}
          {isImageMode && hasPrev && (
            <HBtn run hitSlop={6}
              onPress={(e: any) => { e?.stopPropagation(); onTogglePrev?.(); }}>
              <DecoderKeyLabel>
                {viewingPrev ? 'LIVE' : 'PREV'}
              </DecoderKeyLabel>
            </HBtn>
          )}
          {isImageMode && (
            <HBtn run hitSlop={6}
              onPress={(e: any) => { e?.stopPropagation(); onSave?.(); }}>
              <DecoderKeyLabel tone="accent">SAVE</DecoderKeyLabel>
            </HBtn>
          )}
          {/* ★★ CLR — image decoders too (2026-10-07, Stuart: "we need a clear button like we used to have and like we do
              for RTTY"). The picture so far goes to PREV, never away, and the next line starts a fresh chart with its own
              auto-align — after a retune, where no start tone tells the decoder a new chart began. Hidden on PREV,
              where it would clear the live picture you are not looking at. */}
          {isImageMode && !viewingPrev && (
            <HBtn run hitSlop={6} accessibilityLabel="Clear — start a new picture (this one goes to PREV)"
              onPress={(e: any) => { e?.stopPropagation(); imageRef?.current?.clear(); }}>
              <DecoderKeyLabel>CLR</DecoderKeyLabel>
            </HBtn>
          )}
          {/* ★ Zoom out / in over the fitted picture. − only once zoomed (never a dead key); + stops at 4×. */}
          {isImageMode && imgZoomI > 0 && (
            <HBtn run hitSlop={6} accessibilityLabel="Zoom out"
              onPress={(e: any) => { e?.stopPropagation(); setImgZoomI((i) => Math.max(0, i - 1)); }}>
              <DecoderKeyLabel>−</DecoderKeyLabel>
            </HBtn>
          )}
          {isImageMode && isWefax && (
            <HBtn run hitSlop={6} accessibilityLabel="Align the chart and set its slant"
              onPress={(e: any) => { e?.stopPropagation(); setAdjOpen((o) => !o); }}>
              {/* ★★ A SAVED SLANT SAYS SO WHERE YOU CAN SEE IT (2026-10-08, Stuart: "I didn't realise it had saved a slant").
                  A slant set with SLANT's keys is kept for the frequency, and wherever the chart measures none it is drawn on
                  every chart — DDK's leaned +0.114 for days while the server's own decode was straight (+0.008), and it
                  read as the decoder going wrong. Only ADJ's own panel ever said MANUAL. Now the key does, highlighted. */}
              <DecoderKeyLabel active={adjOpen || savedSlantShown}>
                {savedSlantShown ? `ADJ · SLANT ${signedSlant(drawSlant)} SAVED` : 'ADJ'}
              </DecoderKeyLabel>
            </HBtn>
          )}
          {isImageMode && imgZoomI < IMG_ZOOMS.length - 1 && (
            <HBtn run hitSlop={6} accessibilityLabel="Zoom in"
              onPress={(e: any) => { e?.stopPropagation(); setImgZoomI((i) => Math.min(IMG_ZOOMS.length - 1, i + 1)); }}>
              <DecoderKeyLabel active={imgZoomI > 0}>{imgZoomI > 0 ? `+ ${IMG_ZOOMS[imgZoomI]}×` : '+'}</DecoderKeyLabel>
            </HBtn>
          )}
          {/* ★★ BIG / SMALL — offered for EVERY decoder, not just images. See the block at the top
              of this component for why the 200 pt cap was wrong on large screens. */}
          {bigUseful && (
          <HBtn active={tall} run hitSlop={6}
            onPress={(e: any) => { e?.stopPropagation(); setTall(!tall); }}>
            <DecoderKeyLabel active={tall}>
              {tall ? 'SMALL' : 'BIG'}
            </DecoderKeyLabel>
          </HBtn>
          )}
          {isImageMode && !!imageInfo && (
            <Text style={[dp.status, dp.hdrStatus]} numberOfLines={1}>
              {imageInfo}
            </Text>
          )}
          </ScrollView>
          {canScrollR && (
            <TouchableOpacity hitSlop={8} style={dp.runArrow}
              onPress={(e: any) => { e?.stopPropagation(); nudge(1); }}>
              <Text style={dp.runArrowTxt}>›</Text>
            </TouchableOpacity>
          )}

          {/* ★ PINNED — outside the run, so the way out of the box is never scrolled away. */}
          {/* Minimise / restore (skin _minB: − / □) */}
          <HBtn
            hitSlop={8}
            onPress={(e: any) => { e?.stopPropagation(); setMinimised((p: boolean) => !p); }}
          >
            <DecoderKeyLabel>
              {minimised ? '□' : '−'}
            </DecoderKeyLabel>
          </HBtn>

          {/* Close — stops the decoder and dismisses the panel (see dismissDecoderPanel).
              ★ NOT shown for DAB or ADS-B: there the whole profile IS the decoder, so closing the
              box would leave the receiver in a mode with nothing to show and no obvious way back.
              Every other decoder is something layered ON a mode you can happily return to, on
              every server type — hence no backend condition here. */}
          {!isDabMode && !isAircraftMode && (
            <HBtn
              hitSlop={8}
              onPress={(e: any) => { e?.stopPropagation(); onClose(); }}
            >
              <DecoderKeyLabel tone="close">×</DecoderKeyLabel>
            </HBtn>
          )}
        </DecoderHeader>

        {/* ★ With Transparency OFF on silver / black the body sits in the recessed dark window (§10.2); on glass
            DecoderBody is nothing at all. Not drawn when minimised — an empty window is not "hidden". */}
        {splitOn ? upperBody : !minimised && (<DecoderBody>
        {/* Body — hidden when minimised; image canvas for WEFAX/SSTV */}
        {!minimised && isImageMode && isWefax && adjOpen && adjRow()}
        {!minimised && isImageMode && imageRef && (
          <View style={dp.bodyContent}>
            {imageCanvas(bodyH)}
          </View>
        )}
        {/* ADS-B gets a real table rather than the text blob.
            HEIGHT, not maxHeight: dp.body only caps the height, and AircraftPanel is
            flex-based — so with nothing to flex INSIDE it collapsed to zero and the
            box rendered empty. The text body doesn't hit this because a ScrollView
            sizes to its content. */}
        {!minimised && isAircraftMode && (
          <View style={[dp.bodyContent, { height: bodyH }]}>
            <AircraftPanel aircraft={aircraft!} scrollRef={aircraftRef} />
          </View>
        )}
        {/* ★ NAVTEX: one message at a time — its title line (station · subject · serial, and how much was lost),
            then the text. Standing by until the first one arrives. */}
        {!minimised && isNavtex && (
          <ScrollView
            ref={outputRef}
            style={[dp.body, bodySize]}
            contentContainerStyle={[dp.bodyContent, scrollLane]}
            {...bodyScroll}
            showsVerticalScrollIndicator
          >
            {nvShown ? (
              <>
                <View style={[dp.nvHead, { borderBottomColor: tk.divider }]}>
                  <Text style={[dp.nvTitle, { color: tk.accent, fontFamily: FONT }]} numberOfLines={2}>
                    {navtexTitle(nvShown, nvPlace)}
                  </Text>
                  <Text style={[dp.nvMeta, { color: tk.muted, fontFamily: FONT }]} numberOfLines={1}>
                    {/* ★ Where it is, under the title too — on an SE the header's status is the first thing squeezed out. */}
                    {[nvViewingPrev ? 'PREVIOUS' : !nvShown.done ? 'RECEIVING' : 'STANDING BY',
                      navtexLostPct(nvShown) != null ? `${navtexLostPct(nvShown)}% lost` : '']
                      .filter(Boolean).join(' · ')}
                  </Text>
                </View>
                {/* ★★ beta96 (Stuart 11-26): the decode quality and SNR, and the strip down the left of the text — each
                    rendered line coloured by the SNR it was decoded at (worst slice per line; follows re-wrapping) */}
                <NavtexQualityRow split={nvShown.split} snr={nvShown.snr} color={tk.muted} fontFamily={FONT} />
                {(() => { const body = navtexBody(nvShown);
                  return <SnrStripText text={body} selectable style={[dp.output, { color: dc.output, fontFamily: FONT }]}
                                       ranges={nvShown.snr ? snrRanges(nvShown.snr, bodyTextBase(body), body.length) : null} />; })()}
              </>
            ) : (
              <Text style={[dp.output, dp.spotEmpty, { color: dc.status, fontFamily: FONT }]}>
                standing by — each message appears here as it arrives
              </Text>
            )}
          </ScrollView>
        )}
        {!minimised && isCw && (
          <CwView skim={cw!.skim} psk={activeDecoder === 'psk'} plain={cwPlain} list={cw!.list} spots={cw!.spots} text={decoderText} bodySize={bodySize}
                  rttyHistory={activeDecoder === 'rtty' ? rtty?.history : undefined} cardId={rttyCard} onCard={setRttyCard}
                  focusIdx={kbZone === 'list' ? listIdx : -1} onTune={cw!.onTune}
                  scrollRef={outputRef} onScrollY={(y) => { bodyScrollY.current = y; }} />
        )}
        {!minimised && isJtty && (
          <JttyView list={jtty!.list} spots={jtty!.spots} bodySize={bodySize}
                    focusIdx={kbZone === 'list' ? listIdx : -1} onTune={jtty!.onTune}
                    scrollRef={outputRef} onScrollY={(y) => { bodyScrollY.current = y; }} />
        )}
        {!minimised && isNcdxf && (
          <NcdxfView report={ncdxf!.report} log={decoderText} bodySize={bodySize} scrollRef={outputRef} />
        )}
        {!minimised && isBalloon && (
          <BalloonView report={balloon!.report} pictures={balloon!.pictures} log={decoderText} bodySize={bodySize} scrollRef={outputRef} />
        )}
        {!minimised && isDsc && (
          <DscView calls={dsc!.calls} keys={dsc!.keys} bodySize={bodySize} focusIdx={kbZone === 'list' ? listIdx : -1} onMap={dsc!.onMap}
                   scrollRef={outputRef} onScrollY={(y) => { bodyScrollY.current = y; }} />
        )}
        {!minimised && isAprs && (
          <AprsView rows={aprs!.rows} messages={aprs!.messages} log={aprs!.log} baud={aprs!.baud} frames={aprs!.frames} idle={aprs!.idle} bodySize={bodySize}
                    focusIdx={kbZone === 'list' ? listIdx : -1} onMap={aprs!.onMap ? (k: string) => aprs!.onMap?.(k) : null}
                    scrollRef={outputRef} onScrollY={(y) => { bodyScrollY.current = y; }} />
        )}
        {!minimised && isScanner && (
          <ScannerPanel {...scanner!} focusIdx={kbZone === 'list' ? listIdx : -1} navRef={scanNav} bodyStyle={bodySize} />
        )}
        {!minimised && !isNavtex && !isListDec && !isNcdxf && !isBalloon && !isScanner && !isImageMode && !isSpotsMode && !isAircraftMode && !isDabMode && !!notice && (
          <View style={dp.adjRow}>
            <Text style={[dp.output, { flex: 1, minWidth: 160, color: dc.output, fontFamily: FONT }]}>{notice.text}</Text>
            {!!notice.action && !!notice.onAction && (
              <HBtn run hitSlop={4} style={dp.bigKey} accessibilityLabel={notice.action} onPress={notice.onAction}>
                <DecoderKeyLabel active style={dp.bigKeyTxt}>{notice.action}</DecoderKeyLabel>
              </HBtn>
            )}
          </View>
        )}
        {!minimised && isTextFlow && toneRow}
        {!minimised && isTextFlow && navRow}
        {!minimised && !isNavtex && !isListDec && !isNcdxf && !isBalloon && !isScanner && !isImageMode && !isSpotsMode && !isAircraftMode && !isDabMode && (
          <ScrollView
            ref={outputRef}
            // ★★★ minHeight AS WELL AS maxHeight. As a cap alone, BIG did NOTHING on a text
            // decoder until the output already overflowed 200 pt — so on RTTY with a few lines
            // Stuart pressed it repeatedly and nothing moved, which is indistinguishable from a
            // broken button. In BIG the box takes the room whether or not there is text to fill
            // it; in SMALL it goes back to sizing itself.
            style={[dp.body, bodySize]}
            contentContainerStyle={[dp.bodyContent, scrollLane]}
            {...bodyScroll}
            showsVerticalScrollIndicator
          >
            {pagingRowsEl ?? <Text style={[dp.output, { color: dc.output, fontFamily: FONT }]} selectable>
              {/* ★ V12 TRANSCRIBE: every callsign heard is a QRZ.com link (TranscriptText — spelled-out calls replaced
                  by the call, the spoken words kept as its label). Every other text decoder draws its text as is. */}
              {activeDecoder === 'transcribe'
                ? <TranscriptText text={decoderText} textColour={dc.output} linkStyle={{ color: tk.accent, fontWeight: '700' }} />
                : activeDecoder === 'rtty' && cwPlain ? plainEnglish(decoderText, { teleprinter: true })   // ★ EXPLAIN: RTTY's codes in plain English
                : decoderText}
            </Text>}
          </ScrollView>
        )}

        {/* DAB service list (§5.2) — logos resolve cleanly because DAB programme names are
            EXACT ensemble strings (no RDS guessing like FM). Tap a row to switch service. */}
        {/* The header popup — SPEED FIX (§4.5, the dablin/OWRX chipmunk misread, remembered per
            station) or one of the spots filters. Drawn as a strip under the header rather than
            as a floating overlay: the box already sits above the control bar and an overlay
            would need measuring to avoid going off the top of an SE. */}
        {!minimised && popup && popupStrip}
        {!minimised && isDabMode && dabList(bodySize)}

        {/* ★★ V12 BAND GOVERNOR: which modes are live — a chip per mode in its map colour and letter (digiModes), its state
            in words for VoiceOver (spotsBand spotChipText). Only in Band (the server sends no status in Single). */}
        {!minimised && spotChips}
        {/* Spots table — virtualized; newest first; tap frequency to tune */}
        {!minimised && isSpotsMode && spotsList(bodySize)}
        </DecoderBody>)}

    </DecoderShell>
  );
}

/**
 * ★★ A KEY THAT REPEATS WHILE HELD (Stuart, 2026-10-06: the WEFAX adjust keys "cannot be held requiring multiple
 * taps"). `hold(fn)` gives a key's press handlers: fn(1) on touch-down, then after HOLD_DELAY_MS again every
 * HOLD_EVERY_MS, and from the HOLD_FAST_AFTER-th repeat with a step of HOLD_FAST (so a long hold covers ground and
 * a tap is still the finest step). A keyboard / screen-reader press (onPress with no touch-down) steps once.
 */
const HOLD_DELAY_MS = 380, HOLD_EVERY_MS = 90, HOLD_FAST_AFTER = 8, HOLD_FAST = 5;
function useHoldRepeat() {
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const touched = useRef(false);
  const stop = useCallback(() => { if (timer.current) clearTimeout(timer.current); timer.current = null; }, []);
  useEffect(() => stop, [stop]);
  return useCallback((fn: (mult: number) => void) => ({
    onPressIn: () => {
      stop(); touched.current = true; fn(1);
      let n = 0;
      const tick = () => { n++; fn(n >= HOLD_FAST_AFTER ? HOLD_FAST : 1); timer.current = setTimeout(tick, HOLD_EVERY_MS); };
      timer.current = setTimeout(tick, HOLD_DELAY_MS);
    },
    onPressOut: stop,
    onPress: () => { if (touched.current) { touched.current = false; return; } fn(1); },
  }), [stop]);
}

// ── Styles ────────────────────────────────────────────────────────────────────

/** ★ Built once per setting (useDecoderStyles) — never per render, never at load. */
const makeDp = (T: DecoderTokens) => StyleSheet.create({
  /* ★ V12 Band governor chips — wrap on a narrow box (an SE in Display Zoom), never clip. */
  chipRow:  { flexDirection: 'row', flexWrap: 'wrap', gap: 4, paddingHorizontal: 8, paddingTop: 4, paddingBottom: 2 },
  chip:     { flexDirection: 'row', alignItems: 'center', gap: 3, borderWidth: 1, borderRadius: 9, paddingLeft: 2, paddingRight: 6,
              paddingVertical: 1 },
  chipDot:  { width: 14, height: 14, borderRadius: 7, overflow: 'hidden', textAlign: 'center', fontSize: 9, fontWeight: '700',
              lineHeight: 14 },
  chipTxt:  { fontSize: 10, letterSpacing: 0.3 },
  chipState:{ fontSize: 8.5, fontWeight: '700', letterSpacing: 0.4 },
  // ★ Half-open upper panel: the summary under the header (spots, ADS-B), what is playing (DAB), the NAVTEX title line.
  splitSummary: { paddingHorizontal: 12, paddingVertical: 8, fontSize: 12, lineHeight: 17 },
  splitNow:     { flexDirection: 'row', alignItems: 'center', gap: 10, paddingHorizontal: 12, paddingVertical: 8 },
  splitPad:     { paddingHorizontal: 12, paddingTop: 8 },
  /* ★ The WEFAX SHIFT / SLANT strip under the header (ADJ). Wraps on a narrow box rather than clipping. */
  adjRow: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 12, paddingHorizontal: 8, paddingVertical: 6 },
  adjLabel: { minWidth: 70, flexShrink: 1 },
  /* ★ The adjust keys (2026-10-06): a 44 pt touch target each (Apple's minimum), 12 pt apart (adjRow gap) — the
   *  header keys' size was what made "hitting the buttons next to it" so easy. Same DecoderKey, same chassis look. */
  bigKey: { minWidth: 48, minHeight: 44, paddingHorizontal: 10, alignItems: 'center', justifyContent: 'center' },
  bigKeyTxt: { fontSize: 14 },
  /* ★ An arrow key: the same 44 pt key, wider, so a thumb on ◀ cannot reach ▶. */
  arrowKey: { minWidth: 64, minHeight: 44, paddingHorizontal: 10, alignItems: 'center', justifyContent: 'center' },
  // Sits over the whole box; only ever an opacity animation, so it stays on the native driver.
  flash: {
    position: 'absolute', left: 0, right: 0, top: 0, bottom: 0,
    borderWidth: 2, borderColor: T.focus, borderRadius: 8,
  },
  /* ★ Wrap, frame, header, title and the header keys' boxes are DecoderShell's. */
  dot:       { width: 6, height: 6, borderRadius: 3, backgroundColor: T.dotIdle, flexShrink: 0 },
  dotOn:     { backgroundColor: T.dotOn, shadowColor: T.dotOn, shadowOpacity: 0.60, shadowRadius: 4, shadowOffset: { width:0, height:0 } },
  // flexShrink with an auto basis is what makes the priority come out right: the status text is
  // flex:1 (basis 0) so it only ever takes SPARE room, while the run keeps its natural width and
  // gives ground only when there is none. On a wide panel the status fills the gap; on the SE it
  // collapses and the controls get the space, which is the correct order of importance.
  btnScroll: { flexShrink: 1, flexGrow: 0 },
  btnScrollContent: { flexDirection: 'row', gap: 5, alignItems: 'center' },
  // The chevrons are affordances, not buttons in the visual sense — no border, so they read as
  // "there is more that way" rather than as two more controls to understand.
  runArrow:    { paddingHorizontal: 2, paddingVertical: 3, flexShrink: 0 },
  // On the header, so the header's colour (engraved on metal); a chevron is not a key.
  runArrowTxt: { fontFamily: FONT, fontSize: 15, lineHeight: 17,
                 color: T.keyLook === 'outline' ? T.keyText : T.title, ...engraveStyle(T) },
  hbtnTxt:       { fontFamily: FONT, fontSize: 11, color: T.keyText },
  status:     { fontSize: 9, letterSpacing: 1, color: T.muted, flexShrink: 1, overflow: 'hidden' },
  // The status in the HEADER sits on the metal under OFF on silver / black: engraved (§10.2).
  hdrStatus:  { color: T.hdrMuted, fontFamily: FONT, ...engraveStyle(T) },
  statusGrow: { flex: 1 },
  muteTap:    { textDecorationLine: 'underline' },   // ★ beta98-2 "audio muted · tap to unmute", inline after the status
  // Spots table
  // The cells now live in the inner `spotLine`, so the row box itself must NOT be a row — a nested
  // row would shrink to its content and the right-hand cells would lose their alignment.
  spotRow: {
    paddingHorizontal: 10, paddingVertical: 4,
    borderBottomWidth: StyleSheet.hairlineWidth,
    borderBottomColor: T.divider,
  },
  // Expanded rows keep the same horizontal padding and divider; only the vertical box grows.
  spotRowTall: {
    paddingHorizontal: 10, paddingVertical: 4,
    borderBottomWidth: StyleSheet.hairlineWidth,
    borderBottomColor: T.divider,
  },
  spotLine:    { flexDirection: 'row', alignItems: 'center', gap: 6 },
  // Indented to the width of the time cell so it reads as belonging to the row above rather than
  // as a row of its own, and dimmer so a collapsed-style scan still skims past it.
  // Line 2 is prose to READ, not a column to scan, so it gets a readable size rather than a
  // decorative one. Still stepped back from line 1, but by opacity alone now.
  spotDetail:  { fontSize: 11, letterSpacing: 0.2, color: T.muted,
                 marginLeft: 44, marginTop: 3 },
  spotEmpty:   { padding: 12, textAlign: 'center' },
  // ★★ beta92 the band skimmer: "waiting for callsign" (dim, italic — not a call) and an expanded row's message (wrapped)
  skimWait:    { flex: 1, minWidth: 0, color: T.muted, fontStyle: 'italic', fontSize: 11 },
  skimText:    { fontSize: 12, lineHeight: 16, marginLeft: 44, marginTop: 3, color: T.value },
  skimWaitText: { color: T.muted, fontStyle: 'italic' },
  // ★★ beta94 an expanded spot's decoded message: the skim line's size and wrap, the detail line's dim colour
  spotMsg:     { fontSize: 12, lineHeight: 16, marginLeft: 44, marginTop: 3, color: T.muted },
  // ★★ beta98 EXPLAIN: the plain reading in the box's body type (prose, to be read), the message as sent dimmer under it
  spotExplain: { fontSize: 12.5, lineHeight: 17, marginLeft: 44, marginTop: 3, color: T.value },
  spotRawUnder: { fontSize: 11, lineHeight: 14, opacity: 0.75, fontStyle: 'italic' },
  /* ★ NAVTEX's title line: what the message is on the left, how it arrived on the right; wraps rather than
   *  clipping on the SE. A hairline under it, as the list rows have. */
  nvHead:      { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'baseline', columnGap: 10, rowGap: 2,
                 paddingBottom: 6, marginBottom: 6, borderBottomWidth: StyleSheet.hairlineWidth },
  nvTitle:     { flexShrink: 1, fontSize: 12, fontWeight: '700', letterSpacing: 0.6 },
  nvMeta:      { marginLeft: 'auto', fontSize: 10, letterSpacing: 1 },
  // 7-column layout (Time·Call·Band·Mode·SNR·Country·Distance) — fixed widths sized
  // for the SE's ~340pt panel; call + country flex the remainder
  // ★ Data WHITE, callsign AMBER — the reverse of the original. Dim amber on black at 10pt was
  // unreadable on a 17 Pro Max even at arm's length: the colour was doing the work of a hierarchy
  // that weight and size should do. Now the data reads plainly and the amber marks the one field
  // you scan for. (2026-10-12: both are the TEXT colour now; weight and size carry the callsign.)
  // ★ tabular-nums: time, SNR and distance are columns and must line up down the table (§10.2).
  // ★★ 2026-10-12: the data is the TEXT colour now (was white .88) — Stuart: "white text set in the controls would
  //   show white text in the decoder". The callsign stays the one to scan for by weight and size (13 pt bold).
  spotCell:    { fontSize: 11, letterSpacing: 0.3, color: T.value, fontVariant: ['tabular-nums'] },
  // SNR is a MEANING (fixed on every colour): green at or above 0 dB, dim amber below — weak but decoded.
  snrOk:       { color: T.dotOn },
  snrLow:      { color: T.snrLow },
  // Widened with the font step from 10pt to 11pt — the old widths were cut for 10pt and clip
  // "20:14"/"FT8" at the larger size. Check on the SE in Display Zoom before trimming these.
  spotTime:    { width: 56 },   // ★ HH:MM:SS (was HH:MM, 42)
  // ★ Half-open lower panel (SpotRowView compact): see the prop.
  spotLineCompact: { gap: 4 },
  spotTimeCompact: { width: 36 },   // ★ HH:MM in compact (V12's full width is HH:MM:SS, 56)
  spotBandCompact: { width: 34 },
  spotModeCompact: { width: 35 },
  spotDistCompact: { width: 48 },
  spotBand:    { width: 38 },
  spotMode:    { width: 40 },
  spotSnr:     { width: 30, textAlign: 'right' },
  spotSnrBox:  { width: 30, alignItems: 'flex-end', justifyContent: 'center' },   // ★ beta96 the FT8-family chip
  spotCall:    { flex: 1.2, fontSize: 13, fontWeight: '700', marginLeft: 6 },
  spotCountry: { flex: 0.9, textAlign: 'right' },
  spotDist:    { width: 56, textAlign: 'right', marginLeft: 4 },
  settingsRow: {
    flexDirection: 'row', alignItems: 'center', flexWrap: 'wrap', gap: 5,
    paddingHorizontal: 12, paddingVertical: 6,
    borderTopWidth: StyleSheet.hairlineWidth,
  },
  settingsGap: { width: 6 },
  closeBtn: { color: T.close, fontSize: 16, paddingHorizontal: 2, flexShrink: 0 },
  // ★ maxHeight is applied INLINE from bodyH (see the BIG/SMALL block); this keeps the rest of
  // the style and no longer hardcodes the cap.
  body:        {},
  bodyContent: { padding: 12 },
  // ★★ b101 RTTY's tone line: the text's own left edge (bodyContent's 12), smaller and dimmer than the text, wrapping
  navCard:     { paddingHorizontal: 8, paddingTop: 6 },
  navNote:     { fontSize: 11, lineHeight: 15, paddingHorizontal: 12, paddingTop: 6 },
  toneLine:    { fontSize: 10, letterSpacing: 0.5, lineHeight: 14, paddingHorizontal: 12, paddingTop: 8, marginBottom: -6 },
  dabRow:      { flexDirection: 'row', alignItems: 'center', gap: 10, paddingVertical: 9, paddingHorizontal: 12, borderBottomWidth: StyleSheet.hairlineWidth },
  dabName:     { flex: 1, fontSize: 14 },
  dabSpeedPop: { paddingVertical: 8, paddingHorizontal: 12, borderBottomWidth: StyleSheet.hairlineWidth },
  dabSpeedTitle: { fontSize: 10, letterSpacing: 0.5, marginBottom: 6 },
  dabSpeedRow: { flexDirection: 'row', gap: 6 },
  dabSpeedBtn: { flex: 1, borderWidth: 1, borderRadius: 4, paddingVertical: 8, alignItems: 'center' },
  // Eleven bands will not sit in one row on an SE, so the filter popups wrap. Chips size to
  // their own text rather than sharing the width equally — '160m' and 'ALL' in equal columns
  // wastes the room the SE has least of.
  popWrapRow: { flexDirection: 'row', flexWrap: 'wrap', gap: 6 },
  popChip:    { borderWidth: 1, borderRadius: 4, paddingVertical: 7, paddingHorizontal: 12, alignItems: 'center' },
  dabSpeedBtnTxt: { fontSize: 11, fontWeight: '600' },
  output: {
    fontSize: 12, letterSpacing: 0.8, lineHeight: 20,
    color: T.value, fontFamily: FONT,
    textShadowColor: T.outputGlow,
    textShadowOffset: { width: 0, height: 0 },
    textShadowRadius: 4,
  },
});
