/**
 * ★★★ THE SATELLITE MODE's box on a VibeServer (V12, docs/v12/SATELLITE-MODE.md, Stuart 2026-11-20) — ONE whole-radio mode
 * for every satellite; it replaced the SAT picker and the METEOR LRPT decoder key. The decoder boxes' place and look
 * (DecoderShell — every faceplate, transparency on/off), the words and the half-globe's geometry of src/services/satellites.ts
 * (the web's satellites.ts says and draws the same).
 *
 *   header:  ● SATELLITE · AUTO DOPPLER (default ON) · EXIT
 *   the pick (once the server says "picked"):
 *     voice / packet → COMPACT: name · downlink, the corrected frequency, "In range for 9:55" (or the next pass), the
 *                      decoder's line, the APRS lines (packet), and a half-globe (react-native-svg — no tiles, no data):
 *                      the bird above its sub-point, its beam cone to the ground, the receiver on the dome
 *     image          → BIG: the picture as it arrives (DecoderImageCanvas on the screen's decoderImageRef — the decoder box
 *                      stays shut while SATELLITE owns the decoder), the finished picture at pass end
 *     ISS 145.800 (sstv) opens compact and grows when an SSTV picture starts (the canvas is mounted, hidden, from the pick)
 *   "Orbits synced 16:08 · 2 h ago" / "Fetching orbit data…" / "No orbit data — why"
 *   the timetable: name · frequency · "UP · 6:12 left" / "AOS 16:42 (in 0:38)" — up now SHORTEST remaining first, then the
 *     next passes; what this radio cannot hear GREYED with why (the list is a timetable, so greying is the rule here)
 *
 * ★★ THE SERVER DOES THE WORK (THE CONTRACT): a row asks {"op":"pick"}; the server tunes, locks and attaches the decoder.
 *    ★ No flashing: COAST dims the readout.
 */
import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { plainEnglish } from '../utils/cwVocab';
import { AccessibilityInfo, Pressable, ScrollView, StyleSheet, Text, TextInput, View, useWindowDimensions } from 'react-native';
import Reanimated, { Easing as REasing, cancelAnimation, useAnimatedStyle, useSharedValue, withRepeat, withTiming, type SharedValue } from 'react-native-reanimated';
import { SAT_PLACE_TITLE, SAT_PLACE_TEXT, SAT_PLACE_PRIVATE, SAT_PLACE_ENTRY_HINT, SAT_PLACE_SERVER_TEXT, SAT_PLACE_SERVER_PRIVATE } from '../services/satPlace';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import Svg, { Circle, Path, Text as SvgText } from 'react-native-svg';
import { DecoderShell, DecoderHeader, DecoderTitle, DecoderKey, DecoderBody, DECODER_FONT, decoderBodyInset,
         useDecoderTokens, useDecoderStyles, engraveStyle, type DecoderTokens } from './DecoderShell';
import { decoderTextBacking } from '../constants/decoderTokens';
import DecoderImageCanvas, { type DecoderImageHandle } from './DecoderImageCanvas';
import { useLrptOutline, nextLrptPickNow } from '../services/lrptOutlineLive';   // ★ V12 METEOR LRPT's MAP OUTLINE switch (+ beta96 the channel key)
import { outlineKeyLabel, outlineKeyA11y } from '../utils/lrptOutline';
import TlmCharts from './TlmCharts';
import { LIVE_ROW_H, lineKeys } from '../utils/liveList';   // ★★★ beta98 the live lists' fixed boxes
import ConstellationCard from './ConstellationCard';   // ★★ beta98
import { constellationFor } from '../services/constellation';
import { tlmLivePass, tlmLoadPasses, type TlmPass } from '../utils/tlmCharts';
import { scrollLane } from '../constants/popupTokens';
import SkyPlotView from './SkyPlotView';   // ★★ 2026-11-24 the sky plot (ORBCOMM; ★★★ b100 METEOR + FUNcube picks too)
import SatPassPreview, { PassPlayGlyph } from './SatPassPreview';   // ★★★ beta97 PASS PREVIEW
import { passHistoryBand, passHistoryFrom, passHistoryQuery, passLiveNow, passPreviewPress, passPreviewRow, passKey, passTrackFrom, passVerdict, previewId,
         PASS_GRADE_CSS, PASS_LIVE_NOW, PASS_PREVIEW_HINT, PASS_PREVIEW_STOP, PASS_START_DELAY_MS, PASS_VERDICT_ROWS, type PassPreviewRow, type PassTrack, type SkyHistory } from '../services/satPreview';
import { addKeyListener } from '../utils/hardwareKeys';
import { SnrChip } from './SnrChip';   // ★ beta96 the colour-coded SNR per packet
import { ORB_CARRIER_CHOICES, ORB_CAVEAT, orbCarriersLabel, orbCountsText, orbFollowText, orbHeadText, orbNoteText, orbPktHex, orbPktKey, orbPktLine, orbSatLines, orbShownSats,
         type OrbFollow, type OrbView } from '../services/orbcomm';
import { ORB_NO_TUNE, ORB_GUESS_COLOUR, orbRowGuess, type OrbLabelPlan } from '../utils/orbcommView';
// ★★★ beta94 THE TRANSPONDER FINDER — one set of words and rules with the web page (services/xpdr.ts)
import { xpdrAgo, xpdrFaded, xpdrFollowText, xpdrFreqText, xpdrHeardText, xpdrHint, xpdrListenable, xpdrListenLabel, xpdrRowsSorted, xpdrSkimLine, xpdrWhat, XPDR_SKIM_TITLE, type XpdrRow, type XpdrStatus } from '../services/xpdr';
import { parseSkyPlotJson, skyCellsAddDots, skyDotIn, skyPlotMerge, skyPlotQuery, skySelKind, skySelValid, skySourcesLine, skySummaryFor, SKY_PLOT_WHAT, SKY_SEL_ALL,
         skyAnswerFits, skyPickKind, skyPickSel, skyPickTitle, skyRereadDue,   // ★★★ b100 the SKY PLOT key on a Meteor / FUNcube pick too
         type SkyCells, type SkyDot, type SkyMode, type SkyScope, type SkySel, type SkySource } from '../utils/skyPlot';
import { SAT_SCHED_CANCEL_WHAT, SAT_SCHED_PRIO_WHAT, SAT_SCHED_SHARED_NOTE, satPassKey, satSchedKeyText, satSchedPrioText, satSchedRowText,
         type SatSchedEntry, type SatSchedSlot, type SatSessionKind } from '../services/satSchedule';
import { SAT_SINGLE_ONLY, SAT_SINGLE_WHY, satHybridText, satSingleHead, satSingleLastText, satSinglePlanRows, satSingleSub,
         type SatHybridInfo, type SatSingle } from '../services/satSingle';   // ★★★ beta96 single mode: satellites
import { GLOBE_ARROW_PX, GLOBE_GLYPH, GLOBE_KEY_TEXT, GLOBE_RX_DOT, globeGlyph, globeLayers, globeLandInk, globeArrowPath, globeLabels, satReadoutLayout, satRemindEnds, satRemindKeyText, SAT_REMIND_FORGET_WHAT, satRemindText, satTelemetryAbsentText, satTelemetryHead,
         satTelemetryLine, satTelemetryHex, satTxDetail, satTxModeLabel, SAT_REMIND_LEADS, type GeoPt, type SatReminder, type SatTelemetry,
         globeScene, satAltKm, satBoxSize, satPassQuality, satPassText, satCorrectedHz, satCountdownText, satCreditText, satUplinkText, satHzText, satModeRows, satStateWord,
         satSyncedText, satTxCreditText, satRowName, satWhenText, txText, txUse,
         satCwTail, satDecView, satDecWord, satViewShown, satViewSwitch, satVfoBLine, satVfoBOffers, SAT_VFOB_KEY,
         satBeaconText, SAT_BEACON_EMPTY, type SatBeaconList, satPickTlm,
         type SatInfo, type SatList, type SatPicked, type SatReadout, type SatTrack, type SatVfoB,
         // ★★ beta94 SHOW — which satellites' passes the list shows (one set of rules with the web page)
         SAT_SHOW_GROUPS, SAT_SHOW_QS, satShowChoices, satShowCur, satShowEmptyText, satShowGroup, satShowGroupsOffered, satShowHiddenRemindText,
         satShowQ, satShowRows, satShowText, satShowToggle, satShowWithQ, type SatShow } from '../services/satellites';

const SAT_MAX_W = 760;
/** ★ The half-globe's drawing size (viewBox); on screen it is the box's width, capped at GLOBE_MAX_W (Stuart 11-20). */
const GLOBE_W = 640, GLOBE_H = 300, GLOBE_MAX_W = 420;
/** ★ SMALL: the globe beside the words (Stuart 11-21: the box took too much room) */
const GLOBE_SMALL_W = 120;

export interface SatellitePanelProps {
  list: SatList | null;
  readout: SatReadout | null;
  /** hwinfo's doppler / dopplerWhy: ok false = greyed, `why` shown. */
  cap: { ok: boolean; why: string };
  autoDoppler: boolean;
  picked: SatPicked | null;
  pending: { norad: number; tx: number } | null;
  /** a refused pick's reason (the server's OFF + why), or a greyed row's why after a press */
  why: string;
  /** a picture has started on the pick's image decoder (the ISS SSTV box grows) / finished (pass end) */
  picture: boolean;
  pictureDone: boolean;
  /** the decoder's own line (LRPT's carrier / lines, SSTV's mode, APRS listening) */
  decLine: string;
  /** ★ beta98-2 the app's own mute while this decoder runs ("audio muted") — said on the state line, never a banner */
  muteNote?: string;
  /** ★ beta98-2 the note is the in-app unmute key (the old banner's action: the listener's unmute ends the hold) */
  onUnmute?: () => void;
  /** APRS lines heard on a packet downlink, newest first */
  packets: string[];
  /** the receiver (server) position — null = no globe */
  rxPos: { lat: number; lon: number } | null;
  imageRef: React.MutableRefObject<DecoderImageHandle | null>;
  onPick: (norad: number, tx: number) => void;
  onGreyed: (why: string) => void;
  onDoppler: () => void;
  onExit: () => void;
  bottomOffset: number;
  topLimit?: number;
  /** BIG's ceiling: the status row (DecoderPanel's topSafe) */
  topSafe?: number;
  /** ★ 1.7 the pick's pass path (the track reply's geo) — the dotted orbit; null = none (an older server) */
  orbit?: GeoPt[] | null;
  /** the orbit's highest point (the server's tca) as a geo index */
  tcaIdx?: number;
  /** ★ 1.8 the receiver dot's label: the server's name ('' = RECEIVER) */
  rxName?: string;
  /** ★ 1.3 the pick's telemetry (fctlm) */
  telemetry?: SatTelemetry | null;
  /** ★★ beta91 TELEMETRY CHARTS: the server's gallery, read (a path → its text, null = not there) — the LAST PASSES
   *  charts; absent = no gallery to read (the CHARTS key still draws this pass) */
  galleryGet?: ((path: string) => Promise<string | null>) | null;
  /** ★★ 1.6 REMIND — held in this app session only; `held` = the reminder on that downlink, if any */
  remindHeld?: (norad: number, tx: number) => boolean;
  /** ★★ beta94 every reminder held for this server — SHOW's note counts those on a pass the list hides (they still fire) */
  remindsAll?: () => ReadonlyArray<{ norad: number; aos: number }>;
  remindLead?: number;
  onRemind?: (norad: number, tx: number) => void;
  onRemindLead?: (min: number) => void;
  /** ★★★ beta96 SCHEDULE / REMIND (services/satSchedule.ts): the session's kind (absent = none: no key), its line, and the
   *  schedule — find a pass's entry, the plan's slot for it, the lines under the list, the key presses. */
  passKind?: SatSessionKind;
  /** ★★★ beta96 a shared receiver: SCHEDULE tunes only if alone at AOS, else reminds (Stuart 11-26) */
  passShared?: boolean;
  sessionLine?: string;
  sched?: {
    find: (norad: number, tx: number, aos: number) => SatSchedEntry | undefined;
    slot: (key: string) => SatSchedSlot | undefined;
    all: SatSchedEntry[];
    lines: string[];
    degraded: boolean;
    onToggle: (norad: number, tx: number, aos: number) => void;
    onPrio: (key: string) => void;
  };
  /** ★★★ beta96 SINGLE MODE: SATELLITES (services/satSingle.ts) — this listener WATCHES: no EXIT (the note in its place), no
   *  picks, AUTO DOPPLER only during a transponder pass (their own VFO); the header, the line under it, the last pass, the
   *  radio's timetable and GALLERY above the box. null / absent = an ordinary SATELLITE. */
  watch?: { single: SatSingle | null; hybrid: SatHybridInfo | null; onGallery?: () => void } | null;
  /** ★ 1.9 the MAP key (a packet downlink, once a station with a position is heard) → the DIGI MODES map's APRS layer */
  mapOffered?: boolean;
  onMap?: () => void;
  /** ★ beta92 a CW beacon picked on A: its decoded characters (the pick's own CW decoder) */
  cwText?: string;
  /** ★★ beta92 a SKIMMED CW beacon ('cwskim'): the skimmer's list on A and on B — shown nearest the prediction first, each
   *  with its offset from it (satBeaconText) */
  beacon?: SatBeaconList | null;
  bBeacon?: SatBeaconList | null;
  /** ★★★ beta92 OPEN IN VFO B (docs/v12/SAT-VFOB.md): the server's word on B (on), what B's decoder has said (its text,
   *  packet lines, own status, a picture started), the canvas B's picture draws on, and the key's press. */
  vfob?: SatVfoB | null;
  bText?: string;
  bPackets?: string[];
  bStatus?: string;
  bPicture?: boolean;
  bImageRef?: React.MutableRefObject<DecoderImageHandle | null>;
  onVfoB?: (norad: number, tx: number) => void;
  /** ★★ 2026-11-24 ORBCOMM (services/orbcomm.ts): the decoder's state and recent packets for this pick; the manual fallback
   *  under AUTO — carriers at most (0 = AUTO) — and its press (the app re-attaches with "max_carriers"); the server's sky
   *  plot read through `skyGet` (the gallery's reader) for THIS radio (`skyRadio`, '' = the server's only one). */
  orbcomm?: OrbView | null;
  /** ★★ b97 confirmed vs guessed carrier names (utils/orbcommView.ts orbLabelPlan — the waterfall's labels read the same):
   *  an unnamed row whose carrier sits on a predicted channel reads "probably FM116?" in amber, as the label does. */
  orbPlan?: OrbLabelPlan | null;
  /** ★★★ beta94 THE BOX FOLLOWS THE DECODER (services/orbcomm.ts orbFollowChoice): the bird the box shows for an ORBCOMM pick
   *  — the pick, or once its pass is over the bird the decoder hears now (else the next to rise). null = the pick. */
  follow?: OrbFollow | null;
  /** ★★★ beta94 the transponder finder's rows for this pick (services/xpdr.ts) and LISTEN on a voice row (the app tunes
   *  VFO A there in USB and asks the finder to follow it). */
  xpdr?: XpdrStatus | null;
  onXpdrListen?: (row: XpdrRow) => void;
  /** ★★★ beta97 SKIM FT8/FT4: the finder's digital-mode skimmer on / off (services/xpdr.ts xpdrSkimMsg) */
  onXpdrSkim?: (on: boolean) => void;
  /** ★★ beta98 THE CONSTELLATION CARD (ConstellationCard.tsx): its frames on / off ({"type":"constellation"}). Absent = no card. */
  onConstellation?: (on: boolean) => void;
  orbMax?: number;
  onOrbMax?: (k: number) => void;
  /** ★★ beta94 SHOW (Stuart 11-25): which satellites' passes the list shows (null = All) and its change — the screen keeps it
   *  (AsyncStorage, by NORAD number; its reminders follow it). Absent onShow = no SHOW drop-down. */
  show?: SatShow;
  onShow?: (f: SatShow) => void;
  skyGet?: ((path: string) => Promise<string | null>) | null;
  skyRadio?: string;
  /** ★★★ beta97 PASS PREVIEW: every pass track the server has sent (passKey → its reply; `tracksV` bumps when one arrives)
   *  and the ask for one ({"type":"sat_list","op":"track"} — free, it changes nothing) */
  tracks?: ReadonlyMap<string, SatTrack>;
  tracksV?: number;
  onTrack?: (norad: number, aos: number, los: number) => void;
  /** ★★ beta94 LOCAL HARDWARE's POSITION (this app's own engine only — absent on a server): `need` = the engine has none, the
   *  box shows the prompt instead of the timetable; `line` = which position is in use ("" = none); `entered` = typed by the
   *  user (CLEAR offered). Kept on this phone, never published (services/localPlace.ts). */
  place?: SatPlaceProps;
}
/* ★★★ beta98 A LIVE LIST NEVER MOVES THE PANEL (Stuart 11-28, ORBCOMM on the XCover, Mac app: scrolling down to the pass
 *  list, RECENT PACKETS grew a few rows a second above it and the panel "bounced about" under his finger). Every list that
 *  updates while the panel is open sits in a box of FIXED height with its own scroll — its growth never changes the panel's
 *  height — and keeps the reader's place (maintainVisibleContentPosition: scrolled down, the row being read stays put as rows
 *  arrive above it; within a few px of the top, new rows show). Rows carry STABLE keys (the packet, not its index). */
export function LiveBox({ rows, children, testID }: { rows: number; children: React.ReactNode; testID?: string }) {
  return (
    <ScrollView style={{ height: rows * LIVE_ROW_H + 4, flexGrow: 0 }} nestedScrollEnabled testID={testID}
                maintainVisibleContentPosition={{ minIndexForVisible: 0, autoscrollToTopThreshold: 6 }}
                contentContainerStyle={scrollLane} showsVerticalScrollIndicator>
      {children}
    </ScrollView>
  );
}

export interface SatPlaceProps {
  need: boolean;
  line: string;
  entered: boolean;
  busy: boolean;
  onEnable: () => void;
  /** a town or locator; true = found and in use */
  onEnter: (text: string) => Promise<boolean>;
  onClear: () => void;
  /** ★★ b101 the position goes to the server (a VibeServer Simple), not this phone's own engine — the words say so */
  server?: boolean;
}

/** ★★ beta94 the position prompt (Stuart 11-25): why satellites need it, ENABLE LOCATION, or a town / locator. */
function SatPlacePrompt({ place, s, change, onDone }: { place: SatPlaceProps; s: ReturnType<typeof makeStyles>; change?: boolean; onDone?: () => void }) {
  const tk = useDecoderTokens();
  const [text, setText] = useState('');
  const go = async () => { if (!text.trim() || place.busy) return; if (await place.onEnter(text)) { setText(''); onDone?.(); } };
  return (
    <View style={s.box} accessibilityLabel={change ? 'Change the position satellites are worked out from' : `${SAT_PLACE_TITLE}. ${place.server ? SAT_PLACE_SERVER_TEXT : SAT_PLACE_TEXT}`}>
      {!change && <Text style={s.sum}>{SAT_PLACE_TITLE}</Text>}
      {!change && <Text style={s.txt}>{place.server ? SAT_PLACE_SERVER_TEXT : SAT_PLACE_TEXT}</Text>}
      <View style={s.keys}>
        <DecoderKey label={place.busy ? 'ASKING…' : 'ENABLE LOCATION'} disabled={place.busy} onPress={() => { place.onEnable(); onDone?.(); }}
                    accessibilityLabel="Use this phone's location (approximate; snapped to its grid square)" />
      </View>
      <Text style={s.detailNp}>or the nearest town, or your locator:</Text>
      <View style={s.placeRow}>
        <TextInput value={text} onChangeText={setText} placeholder={SAT_PLACE_ENTRY_HINT} placeholderTextColor={tk.muted}
                   style={[s.placeIn, { color: tk.value, borderColor: tk.muted }]} autoCorrect={false} autoCapitalize="words"
                   returnKeyType="done" onSubmitEditing={go} editable={!place.busy}
                   accessibilityLabel="Nearest town or Maidenhead locator" />
        <DecoderKey label="USE" disabled={place.busy || !text.trim()} onPress={go} accessibilityLabel="Use this town or locator" />
      </View>
      <Text style={s.detailNp}>{place.server ? SAT_PLACE_SERVER_PRIVATE : SAT_PLACE_PRIVATE}</Text>
    </View>
  );
}

/** ★ The half-globe (spec item 4): the scene's paths in react-native-svg — the dotted orbit (1.7), the drawn bird, the green
 *  receiver dot and the labels (1.8); sizes on SCREEN (scene units per point from the laid-out width), so they read at
 *  SMALL and BIG alike. */
function HalfGlobeView({ rx, sat, ink, beam, ground, small = false, orbit, tcaIdx, rxName }: {
  rx: { lat: number; lon: number }; sat: SatInfo | undefined; ink: string; beam: string; ground: string; small?: boolean;
  orbit?: GeoPt[] | null; tcaIdx?: number; rxName?: string;
}) {
  const g = useMemo(() => globeScene(GLOBE_W, GLOBE_H, rx,
    sat && sat.lat != null && sat.lon != null ? { lat: sat.lat, lon: sat.lon, altKm: satAltKm(sat.rangeKm, sat.el) } : null, orbit ?? null, tcaIdx),
  [rx.lat, rx.lon, sat?.lat, sat?.lon, sat?.rangeKm, sat?.el, orbit, tcaIdx]);   // eslint-disable-line react-hooks/exhaustive-deps
  const [wPx, setWPx] = useState(small ? GLOBE_SMALL_W : GLOBE_MAX_W);
  const sc = GLOBE_W / Math.max(60, wPx);
  const font = 10 * sc;
  // ★★ beta96 (Stuart 11-26) SMALL: orbit, footprint, receiver dot and the satellite glyph only — no words (globeLayers)
  const ly = globeLayers(small);
  const L = ly.labels ? globeLabels(g, rxName, sat?.name, font) : { rx: null, sat: null };
  const arrowD = ly.arrows && g.arrows.length ? globeArrowPath(g.arrows, GLOBE_ARROW_PX * sc) : '';
  const birdInk = globeLandInk(ground);
  const glyph = ly.glyph && g.bird && g.sat ? globeGlyph(g.sat, g.bird.u, sc) : null;
  const dome = `M${(g.cx - g.r).toFixed(1)} ${g.cy.toFixed(1)}A${g.r.toFixed(1)} ${g.r.toFixed(1)} 0 0 1 ${(g.cx + g.r).toFixed(1)} ${g.cy.toFixed(1)}Z`;
  return (
    <View style={small ? { width: GLOBE_SMALL_W, aspectRatio: GLOBE_W / GLOBE_H } : { width: '100%', maxWidth: GLOBE_MAX_W, aspectRatio: GLOBE_W / GLOBE_H, alignSelf: 'center' }}
          onLayout={(e) => { const w = e.nativeEvent.layout.width; if (w > 0 && Math.abs(w - wPx) > 1) setWPx(w); }}>
    <Svg width="100%" height="100%" viewBox={`0 0 ${GLOBE_W} ${GLOBE_H}`}
         accessibilityLabel="Where the satellite is: above the globe, its beam to the ground, the pass's orbit dotted with arrows for its direction">
      <Path d={dome} fill={ink} fillOpacity={0.12} stroke={ink} strokeOpacity={0.55} strokeWidth={2} />
      {!!g.grid && <Path d={g.grid} fill="none" stroke={ink} strokeOpacity={0.12} strokeWidth={1} />}
      {!!g.coast && <Path d={g.coast} fill="none" stroke={globeLandInk(ground)} strokeOpacity={0.7} strokeWidth={1} />}
      {!!g.foot && <Path d={g.foot} fill={beam} fillOpacity={0.28} />}
      {ly.beam && !!g.beam && <Path d={g.beam} fill={beam} fillOpacity={0.35} />}
      {!!g.orbit && <Path d={g.orbit} fill="none" stroke={beam} strokeOpacity={0.85} strokeWidth={1.5 * sc} strokeLinecap="round"
                          strokeDasharray={`${(1.5 * sc).toFixed(1)} ${(4 * sc).toFixed(1)}`} />}
      {ly.tick && !!g.tcaTick && <Path d={g.tcaTick} fill="none" stroke={beam} strokeOpacity={0.85} strokeWidth={1.5 * sc} strokeLinecap="round" />}
      {/* ★ beta91 which way it travels: open chevrons along increasing time, haloed in the ground so they read over the land */}
      {!!arrowD && <>
        <Path d={arrowD} fill="none" stroke={ground} strokeOpacity={0.8} strokeWidth={3.6 * sc} strokeLinecap="round" strokeLinejoin="round" />
        <Path d={arrowD} fill="none" stroke={beam} strokeWidth={1.6 * sc} strokeLinecap="round" strokeLinejoin="round" />
      </>}
      {!!g.rx && <Circle cx={g.rx.x} cy={g.rx.y} r={GLOBE_RX_DOT.r * sc} fill={GLOBE_RX_DOT.fill} stroke={GLOBE_RX_DOT.ring} strokeWidth={GLOBE_RX_DOT.ringW * sc} />}
      {/* ★ beta91 the bird is neutral like the land, so it stands off the beam (Stuart 11-22) */}
      {/* ★★ beta96 SMALL: the glyph — a square body, a line either side, on the BIG bird's heading; whole pixels */}
      {!!glyph && <>
        <Path d={glyph.panels} fill="none" stroke={birdInk} strokeWidth={GLOBE_GLYPH.line * sc} strokeLinecap="butt" />
        <Path d={glyph.body} fill={birdInk} />
      </>}
      {ly.bird && !!g.bird && <>
        <Path d={g.bird.panels} fill={birdInk} fillOpacity={0.45} stroke={birdInk} strokeWidth={1.2 * sc} strokeLinejoin="round" />
        <Path d={g.bird.cells} fill="none" stroke={birdInk} strokeOpacity={0.9} strokeWidth={0.8 * sc} />
        <Path d={g.bird.boom} fill="none" stroke={birdInk} strokeWidth={1.6 * sc} strokeLinecap="round" />
        <Path d={g.bird.body} fill={birdInk} stroke={ground} strokeWidth={1 * sc} strokeLinejoin="round" />
        <Path d={g.bird.dish} fill={birdInk} />
      </>}
      {[L.rx, L.sat].map((lb, i) => lb && (
        <React.Fragment key={i}>
          {/* a halo in the window's ground, then the word — legible over the coastlines and the beam */}
          <SvgText x={lb.x} y={lb.y} fontSize={font} fill={ground} stroke={ground} strokeWidth={3 * sc} strokeOpacity={0.9}
                   textAnchor={lb.anchor} fontFamily={DECODER_FONT}>{lb.text}</SvgText>
          <SvgText x={lb.x} y={lb.y} fontSize={font} fill={ink} textAnchor={lb.anchor} fontFamily={DECODER_FONT}>{lb.text}</SvgText>
        </React.Fragment>
      ))}
    </Svg>
    </View>
  );
}
/** ★★ beta91 (Stuart 11-22: stutters with the satellite box open) the panel re-renders every second for its countdowns;
 *  the half-globe — a long coastline path handed to the native SVG each time — is redrawn only when it would look
 *  different: the bird moved ~0.1° (every second or two in a pass), a new orbit, a new size or colour. */
const r1 = (v: number | undefined) => (v == null ? '' : v.toFixed(1));
const HalfGlobe = React.memo(HalfGlobeView, (a, b) =>
  a.rx.lat === b.rx.lat && a.rx.lon === b.rx.lon && a.ink === b.ink && a.beam === b.beam && a.ground === b.ground
  && a.small === b.small && a.orbit === b.orbit && a.tcaIdx === b.tcaIdx && a.rxName === b.rxName
  && a.sat?.norad === b.sat?.norad && a.sat?.name === b.sat?.name && r1(a.sat?.lat) === r1(b.sat?.lat) && r1(a.sat?.lon) === r1(b.sat?.lon)
  && Math.round((a.sat?.rangeKm ?? 0) / 20) === Math.round((b.sat?.rangeKm ?? 0) / 20) && r1(a.sat?.el) === r1(b.sat?.el));


/* ★★★ SATELLITE-BEST 1.6 — THE REMIND BANNER (Stuart 11-21: in-app banner only, no OS notification module). Each fired
 *  reminder its own banner, newest on top, three at most ("+2 more"); LISTEN enters SATELLITE and picks through the
 *  ordinary pick (ask-before-tuning); a pass that can no longer be picked says why and offers no LISTEN. */
export interface SatRemindToast { r: SatReminder; why: string; /** ★★★ beta96 a scheduled pass firing as a reminder says so */ note?: string }
export function SatRemindBanner({ toasts, nowSec, picked, pickedName, top, onListen, onDismiss }: {
  toasts: SatRemindToast[]; nowSec: number; picked: { norad: number; tx: number } | null; pickedName?: string; top: number;
  onListen: (key: string) => void; onDismiss: (key: string) => void;
}) {
  const s = useDecoderStyles(makeStyles);
  if (!toasts.length) return null;
  return (
    <View pointerEvents="box-none" style={[s.remWrap, { top }]}>
      {toasts.slice(0, 3).map((t) => {
        const ends = t.why ? '' : satRemindEnds(picked, pickedName, t.r);
        const line = t.why ? satRemindText(t.r, nowSec).replace(/ — LISTEN\?$/, '') : satRemindText(t.r, nowSec);
        return (
          <View key={t.r.key} style={s.remToast} accessibilityRole="alert" accessibilityLiveRegion="polite">
            <Text style={s.txt}>{line}</Text>
            {!!(t.why || ends) && <Text style={s.remWhy}>{t.why || ends}</Text>}
            {!!t.note && <Text style={s.remWhy}>{t.note}</Text>}
            <View style={s.remKeys}>
              {!t.why && <DecoderKey label="LISTEN" active onPress={() => onListen(t.r.key)} accessibilityLabel={`Listen: ${line}`} />}
              <DecoderKey label="DISMISS" onPress={() => onDismiss(t.r.key)} accessibilityLabel="Dismiss this reminder" />
            </View>
          </View>
        );
      })}
      {toasts.length > 3 && <Text style={[s.remWhy, s.remMore]}>{`+${toasts.length - 3} more`}</Text>}
    </View>
  );
}

/* ★★ b101 A PASS ROW's LINE 1 — name + "AOS 12:30 (in 7:38)" over the WHOLE row, above the keys (Mac Ha 12-03, Galaxy A30,
 *  large text: "ORBCOMM FM108 · ORB…  AOS 12:30 (in …" — the AOS cut while the space above the ▶ / SCHEDULE keys sat
 *  empty). The web's .sat-l1 (web/client/src/satellites.ts), one design:
 *   · fits → still: the name left, the AOS + countdown right;
 *   · too long for the row (Stuart 12-03: "and scroll if needed") → ONE line that scrolls, the DAB live text's way
 *     (DabPanel Marquee: a horizontal ScrollView measures the text unconstrained, a transform moves it): hold at the start,
 *     slide to show the end of the countdown, hold, back — on ONE clock for every row (`phase`, the panel's, run only while
 *     the list is showing and a line needs it: no frames otherwise; the web's keyframes, satL1);
 *   · reduced motion → never scrolls: the NAME gives way (ellipsis), and when even the AOS + countdown do not fit beside
 *     it they drop to their own line — the AOS is never cut. */
const L1_GAP = 10;
function l1Sweep(p: number): number {
  'worklet';
  return p < 0.15 ? 0 : p < 0.45 ? (p - 0.15) / 0.3 : p < 0.62 ? 1 : p < 0.92 ? 1 - (p - 0.62) / 0.3 : 0;
}
const SatLine1 = React.memo(function SatLine1({ id, name, when, up, still, phase, onOver }: {
  id: string; name: string; when: string; up: boolean; still: boolean; phase: SharedValue<number>;
  onOver: (id: string, on: boolean) => void;
}) {
  const s = useDecoderStyles(makeStyles);
  const { fontScale } = useWindowDimensions();
  const [boxW, setBoxW] = useState(0);
  const [textW, setTextW] = useState(0);
  const over = still || !boxW || !textW ? 0 : Math.max(0, Math.ceil(textW - boxW));
  const scroll = over > 2;
  useEffect(() => { onOver(id, scroll); }, [id, scroll, onOver]);
  useEffect(() => () => onOver(id, false), [id, onOver]);
  const anim = useAnimatedStyle(() => ({ transform: [{ translateX: -over * l1Sweep(phase.value) }] }), [over]);
  const nameT = <Text style={s.txt} numberOfLines={1}>{name}</Text>;
  const whenT = <Text style={[s.txt, s.l1When, up && s.up]} numberOfLines={1}>{when}</Text>;
  return (
    <View onLayout={(e) => { const w = e.nativeEvent.layout.width; if (w > 0 && Math.abs(w - boxW) > 1) setBoxW(w); }}
          style={s.l1Box}>
      {/* the measure (and, too long, the scrolling line itself): unconstrained, so its width is the line's own */}
      {!still && (
        <ScrollView horizontal scrollEnabled={false} showsHorizontalScrollIndicator={false} showsVerticalScrollIndicator={false}
                    pointerEvents="none" style={scroll ? s.l1Scroll : s.l1Measure} contentContainerStyle={{ flexGrow: 0 }}
                    onContentSizeChange={(w) => { if (w > 0 && Math.abs(w - textW) > 1) setTextW(w); }}>
          <Reanimated.View style={[s.l1Line, { gap: L1_GAP }, scroll && anim]}>{nameT}{whenT}</Reanimated.View>
        </ScrollView>
      )}
      {!scroll && (
        <View style={[s.l1Wrap, { columnGap: L1_GAP }]}>
          <Text style={[s.txt, s.l1Name, { flexBasis: Math.round(84 * fontScale) }]} numberOfLines={1}>{name}</Text>
          <Text style={[s.txt, s.l1WhenWrap, up && s.up]}>{when}</Text>
        </View>
      )}
    </View>
  );
});

export default function SatellitePanel(p: SatellitePanelProps) {
  const s = useDecoderStyles(makeStyles);
  const lrptOl = useLrptOutline();   // ★ V12 the live METEOR picture's map outline + the viewer's switch
  const tk = useDecoderTokens();
  const { height: winH } = useWindowDimensions();
  const insets = useSafeAreaInsets();
  /* ★★★ THE DECODER BOX's SIZES (Stuart 2026-11-21: "the satellite decoder box needs to be the same as a standard decoder
   *  box with the minimise and small/big buttons as right now on the phone you cant see the waterfall behind") —
   *  DecoderPanel's arithmetic: SMALL up to the server-name row (topLimit), BIG up to the status row; BIG offered only where
   *  it is bigger; − folds it to the header. A picture grows it once; a size chosen by hand carries over to the next pick. */
  const HEADER_H = 46;
  const availH = Math.max(160, winH - p.bottomOffset - (p.topSafe ?? insets.top + 16) - HEADER_H - decoderBodyInset(tk));
  const smallFit = p.topLimit != null ? Math.max(100, winH - p.bottomOffset - p.topLimit - HEADER_H - decoderBodyInset(tk)) : 200;
  const bigH = winH > 950 ? Math.min(availH, winH * 0.62) : availH;
  const bigUseful = bigH >= smallFit + 40;
  const [bigPick, setBigPick] = useState(false);
  /* ★★ beta96 (Stuart 11-26: "we need the raw/explain here for the cw"): the transponder finder's CW rows read through
   *  EXPLAIN ↔ RAW — the CW box's key, the SAME stored setting (DecoderPanel's 'vibe_cw_plain') and dictionary (cwVocab). */
  const [cwPlain, setCwPlain] = useState(false);
  useEffect(() => { AsyncStorage.getItem('vibe_cw_plain').then((v: string | null) => setCwPlain(v === '1')).catch(() => {}); }, []);
  const toggleCwPlain = () => { const next = !cwPlain; setCwPlain(next); AsyncStorage.setItem('vibe_cw_plain', next ? '1' : '0').catch(() => {}); };
  const [listOpen, setListOpen] = useState(true);   // ★ beta92 declared before bodyH: SMALL grows while the list is open
  const [minimised, setMinimised] = useState(false);
  /* ★★ b101 the pass rows' line 1 (SatLine1): ONE scroll clock for every row that needs it, running only while the list is
   *  showing and at least one line is too long; none under reduced motion (the setting, followed live) */
  const [reduceMotion, setReduceMotion] = useState(false);
  useEffect(() => {
    let live = true;
    AccessibilityInfo.isReduceMotionEnabled().then((v) => { if (live) setReduceMotion(v); }).catch(() => {});
    const sub = AccessibilityInfo.addEventListener('reduceMotionChanged', (v) => setReduceMotion(v));
    return () => { live = false; sub.remove(); };
  }, []);
  const l1Phase = useSharedValue(0);
  const l1Over = useRef(new Set<string>());
  const [l1N, setL1N] = useState(0);
  const onL1Over = useCallback((id: string, on: boolean) => {
    const set = l1Over.current;
    if (on === set.has(id)) return;
    if (on) set.add(id); else set.delete(id);
    setL1N(set.size);
  }, []);
  const l1Run = listOpen && !minimised && !reduceMotion && l1N > 0;
  useEffect(() => {
    cancelAnimation(l1Phase);
    l1Phase.value = 0;
    if (l1Run) l1Phase.value = withRepeat(withTiming(1, { duration: 12000, easing: REasing.linear }), -1, false);   // the web's 12 s
    return () => { cancelAnimation(l1Phase); };
  }, [l1Run, l1Phase]);
  /* ★★ b101 very large text in a narrow row: beside the keys the frequency line would be a word a line — the keys go
   *  under it (the web's @container 18em: the row's width against the text size, never the device) */
  const { fontScale } = useWindowDimensions();
  const [rowsW, setRowsW] = useState(0);
  const keysUnder = rowsW > 0 && rowsW < 18 * 13 * fontScale;
  /** ★★ beta96 the readout's width — the small globe goes beside the words only where they keep their column (satReadoutLayout) */
  const [roW, setRoW] = useState(0);
  const handBig = useRef(false);
  const sized = useRef(false);
  const big = bigPick && bigUseful;
  /* ★ beta92 (Stuart 11-23: "in small mode when opening the satellite list the box needs to expand a little so you can see
   *  the list"): SMALL grows by about five rows while ALL SATELLITES is open under a pick — never past the space there is. */
  const LIST_EXTRA_H = 180;
  const [pvRow, setPvRow] = useState<PassPreviewRow | null>(null);   // ★★★ beta97 the pass being previewed (null = the live view)
  const bodyH = Math.round(big ? bigH : Math.min(availH, smallFit + ((listOpen && p.picked) || pvRow ? LIST_EXTRA_H : 0)));
  const setBigByHand = (on: boolean) => { handBig.current = on; sized.current = true; setBigPick(on); if (on) setMinimised(false); };
  // a new pick opens at the size last chosen by hand
  useEffect(() => { sized.current = false; setBigPick(handBig.current); }, [p.picked?.norad, p.picked?.tx]);   // eslint-disable-line react-hooks/exhaustive-deps
  // a picture starts: grow once, unless SMALL was chosen for this pick
  useEffect(() => { if (p.picture && !sized.current) { setBigPick(true); setMinimised(false); } }, [p.picture]);
  // ★ the countdowns tick on between lists
  const [, setTick] = useState(0);
  useEffect(() => { const t = setInterval(() => setTick((n) => n + 1), 1000); return () => clearInterval(t); }, []);
  const [tlmRaw, setTlmRaw] = useState(false);
  // ★★ beta91 TELEMETRY CHARTS — this pass from the live frames, the last passes from the gallery (read when CHARTS opens)
  const [tlmCharts, setTlmCharts] = useState(false);
  const [tlmAcross, setTlmAcross] = useState<TlmPass[] | null>(null);
  const [tlmAcrossNote, setTlmAcrossNote] = useState('');
  useEffect(() => { if (p.picked) setListOpen(false); }, [p.picked?.norad, p.picked?.tx]);   // eslint-disable-line react-hooks/exhaustive-deps
  const now = Date.now() / 1000;
  // ★★★ beta96 the watch view's words, from the panel's own 1 s tick (the countdowns run here, not in the screen)
  const wv = p.watch ? (() => {
    const s1 = p.watch.single ? { ...p.watch.single, ...(p.watch.hybrid ? { hybrid: p.watch.hybrid } : {}) } : null;
    return { head: satSingleHead(s1, now), sub: p.watch.hybrid ? satHybridText(p.watch.hybrid, now) : satSingleSub(s1, now),
             last: satSingleLastText(s1), plan: satSinglePlanRows(s1, now) };
  })() : null;
  const greyed = !p.cap.ok;
  const placeNeed = !!p.place?.need;          // ★★ beta94 no position on this phone's engine: the prompt, not the timetable
  const [placeEdit, setPlaceEdit] = useState(false);
  const allRows = satModeRows(p.list, now);
  // ★★ beta94 SHOW: only the ticked satellites' passes — the one picked (or being picked) always stays
  const show = p.show ?? null;
  const rows = satShowRows(allRows, show, (p.picked ?? p.pending)?.norad ?? null);
  const showChoices = p.onShow ? satShowChoices(show, p.list) : [];
  const [showOpen, setShowOpen] = useState(false);
  const sync = satSyncedText(p.list, now);
  const credit = satCreditText(p.list, now), txc = satTxCreditText(p.list);

  const sel = p.picked ?? p.pending;
  /* ★★★ beta94 an ORBCOMM pick whose pass is over shows the bird its decoder hears now (else the next to rise): its name,
   *  pass, half-globe and arrows, with no new pick — the state line says so */
  const following = !!p.picked && !!p.follow && p.follow.why !== 'pick' && p.follow.norad !== p.picked.norad;
  const folSat = following ? p.list?.sats.find((x) => x.norad === p.follow!.norad) : undefined;
  const sat = folSat ?? (sel ? p.list?.sats.find((x) => x.norad === sel.norad) : undefined);
  const tx = folSat ? folSat.tx.find((x) => x.decoder === 'orbcomm' || x.mode === 'orbcomm') ?? folSat.tx[0] : sel ? sat?.tx[sel.tx] : undefined;
  const confirmed = !!p.picked && !!tx;
  const mine = p.readout && p.readout.state !== 'OFF' && p.readout.norad === sat?.norad ? p.readout : null;
  // ★ the picture area only once a picture has started (or finished), and only BIG — never an empty black frame
  const showPic = big && confirmed && satBoxSize(tx, true) === 'big' && (p.picture || p.pictureDone);
  const use = tx ? txUse(tx) : 'voice';
  const imageDec = p.picked?.decoder === 'lrpt' || p.picked?.decoder === 'sstv';
  const lockWord = !p.autoDoppler ? 'DOPPLER OFF' : mine ? satStateWord(mine) : '';
  const tlmDec = satPickTlm(p.picked) || !!p.telemetry?.values.length;   // ★★★ beta94 + a finder that decodes the telemetry too
  const tlmHex = satTelemetryHex(p.telemetry ?? null);
  const tlmSat = p.telemetry?.sat || '';
  const tlmLive = useMemo(() => tlmLivePass(p.telemetry?.hist, tlmSat), [p.telemetry?.hist, tlmSat]);
  const galleryGet = p.galleryGet;
  useEffect(() => {
    if (!tlmCharts) return;
    if (!galleryGet) { setTlmAcross(null); setTlmAcrossNote('LAST PASSES · this server has no gallery to read'); return; }
    let live = true;
    setTlmAcross(null); setTlmAcrossNote('');
    tlmLoadPasses(galleryGet, tlmSat).then((x) => { if (live) setTlmAcross(x); })
      .catch(() => { if (live) setTlmAcrossNote('LAST PASSES · the gallery could not be read'); });
    return () => { live = false; };
  }, [tlmCharts, galleryGet, tlmSat, p.picked?.norad]);   // eslint-disable-line react-hooks/exhaustive-deps
  // ★★ 2026-11-24 ORBCOMM — the sky plot: this radio's stored dots, read on the pick, then the live ones as they come
  const orbDec = p.picked?.decoder === 'orbcomm';
  /* ★★★ b100 every bird that feeds the sky plot gets its SKY PLOT (Stuart 11-29: "shouldnt the heatmap apply to all
   *  satellites we can get a reading off such as meteor etc?"): ORBCOMM, a METEOR (LRPT) pick, a FUNcube telemetry pick —
   *  only where the server can answer skyplot.json (no reader = no key). ORBCOMM opens on ALL as before, the others on their
   *  own kind with ALL one key away; the choice is the pick's (ORBCOMM bird to ORBCOMM bird keeps it). */
  const skyGet = p.skyGet;
  const skyKind = skyGet ? skyPickKind(p.picked?.decoder, satPickTlm(p.picked)) : null;
  const skyPick = skyKind === 'orbcomm' ? 'orbcomm' : `${skyKind}|${p.picked?.norad}|${p.picked?.tx}`;
  const [skyOn, setSkyOn] = useState(true);
  const [skyDots, setSkyDots] = useState<SkyDot[]>([]);
  const [skyNote, setSkyNote] = useState('');
  // ★★★ beta94 the sky by position + the view (AUTO: the heatmap once there is enough, the live pass as a track on top)
  const [skyCells, setSkyCells] = useState<SkyCells | null>(null);
  const [skyMode, setSkyMode] = useState<SkyMode>('auto');
  const [skyScope, setSkyScope] = useState<SkyScope>('all');   // ★★ 12-16 CURRENT / ALL (Mac Ha) — never saved
  // ★★★ b100 every bird's history: what the store holds, and the plot's choice (ALL by default — Meteor beside ORBCOMM)
  const [skySources, setSkySources] = useState<SkySource[]>([]);
  const [skySelSt, setSkySelSt] = useState<{ pick: string; sel: SkySel }>({ pick: '', sel: SKY_SEL_ALL });
  const skySel = skySelSt.pick === skyPick ? skySelSt.sel : skyPickSel(skyKind);
  const setSkySel = useCallback((v: SkySel) => setSkySelSt({ pick: skyPick, sel: v }), [skyPick]);
  // ★★★ b100 a Meteor / FUNcube pass has no live dots: its plot is read again while the pass is on (skyRereadDue, floored)
  const skyReadAt = useRef(0);
  const skyReread = useRef(false);
  const [skyRe, setSkyRe] = useState(0);
  useEffect(() => {
    const again = skyReread.current; skyReread.current = false;
    if (!again) { setSkyDots([]); setSkyNote(''); setSkyCells(null); }
    if (!skyKind || !skyGet) return;
    let live = true;
    skyReadAt.current = Date.now();
    skyGet(skyPlotQuery(skySelKind(skySel), p.skyRadio ?? '', 0, 0, false, 'auto', false, { band: skySel.band })).then((txt) => {
      if (!live) return;
      let d = null; try { d = txt ? parseSkyPlotJson(JSON.parse(txt)) : null; } catch { d = null; }
      if (d && !skyAnswerFits(d, skySel)) { d.dots = []; d.cells = null; }   // ★★★ b100 an older server answers ORBCOMM's only
      if (d) {
        const fresh = d.dots;
        setSkyDots((prev) => skyPlotMerge(fresh, prev.filter((x) => x.kind == null && skyDotIn(x, skySel)))); setSkyCells(d.cells); setSkySources(d.sources); setSkyNote('');
        const v = skySelValid(skySel, d.sources, skyKind);   // ★★★ b100 the picked bird's kind stays chosen with nothing stored
        if (d.sources.length && (v.kind !== skySel.kind || v.band !== skySel.band)) setSkySel(v);   // ★ a chip that went away → ALL
      } else setSkyNote('The stored sky plot could not be read — live dots only');
    }).catch(() => { if (live) setSkyNote('The stored sky plot could not be read — live dots only'); });
    return () => { live = false; };
  }, [skyKind, p.picked?.norad, p.picked?.tx, skyGet, p.skyRadio, skySel.kind, skySel.band, skyRe]);   // eslint-disable-line react-hooks/exhaustive-deps
  const orbStatus = p.orbcomm?.status ?? null;
  useEffect(() => {
    if (!orbDec || !orbStatus?.dots.length) return;
    const live = orbStatus.dots.filter((d) => skyDotIn(d, skySel));   // ★★★ b100 live ORBCOMM dots only on a plot that shows ORBCOMM
    if (!live.length) return;
    setSkyDots((prev) => skyPlotMerge(prev, live));
    setSkyCells((c) => skyCellsAddDots(c, live));   // ★★★ beta94 the live pass joins the heatmap as it is heard
  }, [orbStatus]);   // eslint-disable-line react-hooks/exhaustive-deps
  const skyNow = Math.floor(now / 10) * 10;   // ★ the live pass judged to 10 s (the heatmap is not re-laid every second)
  const ground = tk.window?.bg ?? tk.solidBg ?? '#070605';
  /* ── ★★★ beta97 PASS PREVIEW (services/satPreview.ts — one set of rules with the web page) ─────────────────────────
   *  ▶ on a future pass row: the box scrolls the preview into view, then (PASS_START_DELAY_MS later) it plays; one at a
   *  time; the row's ▶ again, ✕ or back returns to the live view; a pass really happening on the pick takes priority. */
  const [pvNote, setPvNote] = useState('');
  const [pvStartAt, setPvStartAt] = useState(0);
  const scrollRef = useRef<ScrollView | null>(null);
  const pvY = useRef(0);
  const pvLive = passLiveNow(p.picked, p.readout, p.list, now);
  useEffect(() => {   // ★★★ b100 (cheap: a comparison a render; the read itself at most every SKY_PICK_REREAD_MS)
    if (skyOn && skyRereadDue(skyKind, pvLive, skyReadAt.current, Date.now())) { skyReadAt.current = Date.now(); skyReread.current = true; setSkyRe((n) => n + 1); }
  });
  const pvId = pvRow ? previewId(pvRow) : null;
  const pvPress = (r: PassPreviewRow) => {
    const res = passPreviewPress(pvId, previewId(r), pvLive);
    setPvRow(res.id ? r : null);
    if (res.note) setPvNote(res.note);
    if (res.id) {
      setPvNote('');
      setPvStartAt(Date.now() + PASS_START_DELAY_MS);
      if (!p.tracks?.has(passKey(r.norad, r.aos))) p.onTrack?.(r.norad, r.aos, r.los);
      // ★★ Stuart: the list may be far below the globe — bring the preview into view before it plays
      requestAnimationFrame(() => scrollRef.current?.scrollTo({ y: Math.max(0, pvY.current - 4), animated: false }));
    }
  };
  useEffect(() => { if (pvRow && pvLive) { setPvRow(null); setPvNote(PASS_LIVE_NOW); } }, [pvRow, pvLive]);
  useEffect(() => { if (!pvNote) return; const t = setTimeout(() => setPvNote(''), 8000); return () => clearTimeout(t); }, [pvNote]);
  // back (a pad's back, Escape) stops the preview first — above the box's own keys
  useEffect(() => {
    if (!pvRow) return;
    const sub = addKeyListener('down', (e) => { if (e.key === 'Back' && !e.typing) { setPvRow(null); return true; } return false; }, { priority: 1 });
    return () => sub.remove();
  }, [pvRow]);
  // the station's history: the sky plot's cells, read once per kind (again after 10 min) — ?dots=0, the cells only
  const histRef = useRef(new Map<string, { h: SkyHistory | null; at: number; busy: boolean }>());
  const [histV, setHistV] = useState(0);
  // ★★★ b100 every source's cells in the pass's BAND (VHF: ORBCOMM + Meteor + FUNcube …; UHF its own) — one read a band
  const histFor = (hz: number): { band: string; h: SkyHistory | null; ready: boolean } => {
    const band = passHistoryBand(hz);
    const e = histRef.current.get(band);
    if (!e || (!e.busy && Date.now() - e.at > 600_000)) {
      if (!skyGet) histRef.current.set(band, { h: null, at: Date.now(), busy: false });
      else {
        histRef.current.set(band, { h: e?.h ?? null, at: Date.now(), busy: true });
        skyGet(passHistoryQuery(band, p.skyRadio ?? '')).then((txt) => {
          let h: SkyHistory | null = null;
          try { h = txt ? passHistoryFrom(parseSkyPlotJson(JSON.parse(txt)), band) : null; } catch { h = null; }
          histRef.current.set(band, { h, at: Date.now(), busy: false });
        }, () => histRef.current.set(band, { h: null, at: Date.now(), busy: false })).then(() => setHistV((n) => n + 1));
      }
    }
    const x = histRef.current.get(band);
    return { band, h: x?.h ?? null, ready: !!x && !x.busy };
  };
  void histV;
  const ptCache = useRef(new Map<string, { t: SatTrack; pt: PassTrack | null }>());
  const ptFor = (r: PassPreviewRow): PassTrack | null | undefined => {
    const k = passKey(r.norad, r.aos), t = p.tracks?.get(k);
    if (!t || !p.rxPos) return undefined;
    const c = ptCache.current.get(k);
    if (c && c.t === t) return c.pt;
    const pt = passTrackFrom(t, p.rxPos, { aos: r.aos, los: r.los });
    ptCache.current.set(k, { t, pt });
    if (ptCache.current.size > 40) ptCache.current.delete(ptCache.current.keys().next().value as string);
    return pt;
  };
  // the first few hearable future passes' tracks, ONE a second (the panel's tick), for the rows' verdicts
  const pvAsked = useRef(new Set<string>());
  const pvRowsAll = rows.map((r) => passPreviewRow(r, !!p.rxPos)).filter((x): x is PassPreviewRow => !!x);
  useEffect(() => {
    if (!p.onTrack) return;
    for (const r of pvRowsAll.slice(0, PASS_VERDICT_ROWS)) {
      const k = passKey(r.norad, r.aos);
      if (p.tracks?.has(k) || pvAsked.current.has(k)) continue;
      pvAsked.current.add(k); histFor(r.hz); p.onTrack(r.norad, r.aos, r.los);
      return;
    }
  });
  // ★★★ beta92 OPEN IN VFO B — B's line and the line switch; with no B this is exactly the one-downlink box
  const vb = p.vfob && p.vfob.on && confirmed && p.vfob.norad === p.picked?.norad ? p.vfob : null;
  const [view, setView] = useState<'A' | 'B'>('A');
  // ★ the line just opened is the one shown (a tap on A's line goes back); B gone = A
  useEffect(() => { setView(vb && satDecView(vb.decoder) ? 'B' : 'A'); }, [vb?.norad, vb?.tx]);   // eslint-disable-line react-hooks/exhaustive-deps
  const sw = satViewSwitch(p.picked?.decoder, vb);
  const shown = satViewShown(p.picked?.decoder, vb, view);
  const showA = shown === 'A';
  const bView = vb && !showA ? satDecView(vb.decoder) : '';
  const offers = p.onVfoB && confirmed ? satVfoBOffers(p.picked, sat, vb) : [];
  const txB = vb ? sat?.tx[vb.tx] : undefined;
  const bLine = vb ? [satVfoBLine(vb, txB?.label, mine), p.bStatus || (vb.decoderWhy ? `decoder: ${vb.decoderWhy}` : satDecWord(vb.decoder, vb.use ?? (txB ? txUse(txB) : 'voice'), txB?.sstv, big))].filter(Boolean).join(' · ') : '';
  const showBPic = bView === 'image' && big && !!p.bPicture;
  // B's picture grows the box once, as A's does (unless SMALL was chosen for this pick)
  useEffect(() => { if (p.bPicture && !showA && !sized.current) { setBigPick(true); setMinimised(false); } }, [p.bPicture]);   // eslint-disable-line react-hooks/exhaustive-deps
  const decWord = !confirmed ? 'Tuning…'
    : tlmDec && p.picked?.decoder !== 'xpdr' && !p.decLine ? 'listening for telemetry'
    // ★★ 2026-11-24 ORBCOMM says what it is decoding (its status), never the socket's "listening…"
    : orbDec ? (orbStatus?.sats.length ? `decoding ${orbStatus.sats.length} ORBCOMM bird${orbStatus.sats.length === 1 ? '' : 's'}` : satDecWord('orbcomm', use, false, big))
    // ★★ beta91: LRPT's own line is the live state (it says a filed pass itself) — never a stale "picture complete"
    : p.pictureDone && imageDec && !(p.picked?.decoder === 'lrpt' && p.decLine) ? 'picture complete — saved to the gallery'
    // ★ beta92: a CW beacon says its CW decoder is listening for the beacon (it said "listening for packets") — satDecWord
    : p.decLine || satDecWord(p.picked?.decoder, use, tx?.sstv, big);
  // the folded header still says the pick: "ISS · UP · 6:12 left"
  const selRow = sat ? rows.find((r) => r.sat.norad === sat.norad) : undefined;
  const headLine = minimised && sat ? (selRow ? `${sat.name} · ${satWhenText(selRow, now)}` : sat.name) : '';
  const stateLine0 = [folSat ? orbFollowText(p.follow, folSat.name) : confirmed ? lockWord : '', decWord].filter(Boolean).join(' · ');
  /* ★ beta98-2 the app's own mute, INLINE on the state line and tappable to unmute (the old banner's key, in context) */
  const muteTail = p.muteNote ? (
    <Text style={s.muteTap} onPress={p.onUnmute} accessibilityRole="button" accessibilityLabel="Audio muted. Tap to unmute">
      {`${stateLine0 ? ' · ' : ''}${p.muteNote} · tap to unmute`}</Text>) : null;
  const stateLine = sw ? `VFO A · ${stateLine0 || tx?.label || ''}` : stateLine0;
  // ★ beta91 "In range for 4:12 · heading south" — from the pick's track (time order), only where certain
  const countdown = satCountdownText(sat, now, confirmed ? p.orbit : null);
  /* ★★★ b100 THE SKY PLOT's key and dome — ORBCOMM's panel, a FUNcube pick's telemetry head, a Meteor pick's own row: one
   *  of each, so every bird's plot is the same (the summary says "No dots yet" while the store holds none for the choice) */
  const skyKey = !!skyKind && (
    <DecoderKey label="SKY PLOT" active={skyOn} onPress={() => setSkyOn((v) => !v)} accessibilityLabel={skyPickTitle(skyKind)} />
  );
  const skyDome = !!skyKind && skyOn && (
    <View style={s.orbSky}>
      <SkyPlotView dots={skyDots} ink={tk.value} muted={tk.muted} font={F} maxW={big ? 360 : 260} maxDraw={1500}
                   cells={skyCells} mode={skyMode} onMode={setSkyMode} nowSec={skyNow} norad={p.picked?.norad ?? 0} scope={skyScope} onScope={setSkyScope}
                   sources={skySources} sel={skySel} onSel={setSkySel} keep={skyKind}
                   label="Sky plot: where this aerial hears the satellites" />
      <Text style={[s.detailNp, s.center]}>{[skySummaryFor(skyMode, skyCells, skyDots, skyNow, false, p.picked?.norad ?? 0, skyScope) || 'No dots yet — they appear as the birds are heard', skySourcesLine(skyDots), skyNote].filter(Boolean).join(' · ')}</Text>
      {big && <Text style={[s.detailNp, s.center]}>{SKY_PLOT_WHAT}</Text>}
    </View>
  );

  return (
    <DecoderShell bottom={p.bottomOffset} maxWidth={SAT_MAX_W}>
      <DecoderHeader onPress={() => setMinimised((v) => !v)}>
        <View style={[s.dot, !!mine && mine.state === 'TRACK' && s.dotOn]} />
        <DecoderTitle minimised={minimised}>SATELLITE</DecoderTitle>
        {minimised ? <Text style={s.headLine} numberOfLines={1}>{headLine}</Text> : <View style={{ flex: 1 }} />}
        {/* ★★ 1.9 MAP — a packet downlink's stations on the DIGI MODES map (APRS layer), once one with a position is heard */}
        {!minimised && !!p.mapOffered && !!p.onMap && (
          <DecoderKey label="MAP" onPress={p.onMap} accessibilityLabel="The stations heard through this satellite, on the DIGI MODES map" />
        )}
        {(!p.watch || !!p.watch.hybrid) && (
        <DecoderKey label="AUTO DOPPLER" active={p.autoDoppler} disabled={greyed} onPress={p.onDoppler}
                    accessibilityLabel={greyed ? `Auto Doppler unavailable: ${p.cap.why}` : `Auto Doppler ${p.autoDoppler ? 'on' : 'off'}: keep the satellite centred for the whole pass`} />
        )}
        {bigUseful && !minimised && (
          <DecoderKey label={big ? 'SMALL' : 'BIG'} active={big} onPress={() => setBigByHand(!big)}
                      accessibilityLabel={big ? 'Smaller box' : 'Bigger box'} />
        )}
        {p.watch ? <Text style={s.detail} accessibilityLabel={SAT_SINGLE_WHY}>{SAT_SINGLE_ONLY}</Text>
          : <DecoderKey label="EXIT" onPress={p.onExit} accessibilityLabel="Leave SATELLITE (the Doppler lock and the decoder stop)" />}
        <DecoderKey label={minimised ? '□' : '−'} onPress={() => setMinimised((v) => !v)}
                    accessibilityLabel={minimised ? 'Restore' : 'Minimise'} />
      </DecoderHeader>
      {!minimised && ((greyed && !placeNeed) || !!p.why) && <Text style={s.note}>{greyed && !placeNeed ? p.cap.why : p.why}</Text>}
      {!minimised && placeNeed && !!p.place && <DecoderBody>
        <ScrollView style={{ maxHeight: bodyH }} contentContainerStyle={scrollLane} showsVerticalScrollIndicator>
          <SatPlacePrompt place={p.place} s={s} />
        </ScrollView>
      </DecoderBody>}
      {!minimised && !placeNeed && <DecoderBody>
        {/* ★ beta91 (Stuart 11-22, a screenshot: BIG with the list folded and nothing decoded yet, half the box empty) the box
             holds its full BIG height only while a picture is on show; otherwise it fits what is in it, up to that height */}
        {/* ★★ beta96 the body is OPAQUE behind its text (decoderTextBacking): the waterfall's labels no longer read through it */}
        <ScrollView ref={scrollRef} style={[big && showPic ? { height: bodyH } : { maxHeight: bodyH }, { backgroundColor: decoderTextBacking(tk), borderRadius: 6 }]}
                    contentContainerStyle={scrollLane} showsVerticalScrollIndicator>
          {/* ★★★ beta96 THE WATCH VIEW (single mode: satellites): the pass now / next with its countdown, what the radio does,
               the last pass + GALLERY, and this receiver's timetable — never a dead screen between passes */}
          {!!wv && !!p.watch && (
            <View style={s.box}>
              <Text style={s.txt}>{wv.head}</Text>
              {!!wv.sub && <Text style={s.detail}>{wv.sub}</Text>}
              {!!wv.last && <Text style={s.detail}>{wv.last}</Text>}
              {!!p.watch.onGallery && (
                <View style={s.vbKey}>
                  <DecoderKey label="GALLERY" onPress={p.watch.onGallery} accessibilityLabel="The pictures, packets and telemetry this receiver has kept" />
                </View>
              )}
              {wv.plan.length > 0 && <Text style={s.detail}>THIS RECEIVER'S PASSES</Text>}
              {wv.plan.map((r) => <Text key={r.key} style={[s.detail, r.live && s.up]} numberOfLines={1}>{r.text}</Text>)}
            </View>
          )}
          {/* ★★★ beta97 PASS PREVIEW: in the live box's place (the live box hides while it plays) */}
          {!!pvNote && <Text style={[s.note, { color: tk.accent }]}>{pvNote}</Text>}
          {!!pvRow && !!p.rxPos && (
            <View onLayout={(e) => { pvY.current = e.nativeEvent.layout.y; }}>
              <SatPassPreview row={pvRow} pt={ptFor(pvRow)} hist={histFor(pvRow.hz)} rx={p.rxPos} rxName={p.rxName}
                              ink={tk.value} beam={tk.accent} ground={ground} startAt={pvStartAt} onStop={() => setPvRow(null)} />
            </View>
          )}
          {!pvRow && !!sel && !!sat && !!tx && (
            <View style={s.box}>
              <View style={[satReadoutLayout(roW, big, GLOBE_SMALL_W) === 'beside' ? s.roSmall : s.ro, mine?.state === 'COAST' && s.coast]}
                    onLayout={(e) => { const w = Math.round(e.nativeEvent.layout.width); if (w > 0 && Math.abs(w - roW) > 2) setRoW(w); }}
                    accessibilityLabel={`${sat.name} ${tx.label}, ${satHzText(satCorrectedHz(tx, mine))}, ${countdown}`}>
                <View style={s.txtCol}>
                  <Text style={s.txt} numberOfLines={1}>{`${sat.name} · ${tx.label}${satTxModeLabel(tx) ? ' · ' + satTxModeLabel(tx) : ''}`}</Text>
                  <Text style={s.big}>{satHzText(satCorrectedHz(tx, mine))}</Text>
                  {/* ★ beta91 which frequency is which: the big one is the downlink; the uplink (where to call) under it */}
                  {!!satUplinkText(tx) && <Text style={s.detail}>{`${satUplinkText(tx)} · the frequency above is the downlink`}</Text>}
                  <Text style={s.txt}>{countdown}</Text>
                  {(!!stateLine || !!muteTail) && (sw
                    ? <Pressable onPress={() => setView('A')} accessibilityRole="button" accessibilityState={{ selected: shown === 'A' }}
                                 accessibilityLabel={`${stateLine}. Show VFO A's decoder in the box`} style={[s.ln, shown === 'A' && s.lnOn]}>
                        <Text style={[s.detail, s.lnTxt, shown === 'A' && s.lnTxtOn, s.state2]} numberOfLines={2}>{stateLine}{muteTail}</Text></Pressable>
                    : <Text style={[s.detail, s.state2]} numberOfLines={2}>{stateLine}{muteTail}</Text>)}
                  {/* ★★★ beta92 B's line (tappable only while the switch exists) and the OPEN IN VFO B key(s) */}
                  {!!vb && (sw
                    ? <Pressable onPress={() => setView('B')} accessibilityRole="button" accessibilityState={{ selected: shown === 'B' }}
                                 accessibilityLabel={`${bLine}. Show VFO B's decoder in the box`} style={[s.ln, shown === 'B' && s.lnOn]}>
                        <Text style={[s.detail, s.lnTxt, shown === 'B' && s.lnTxtOn]}>{bLine}</Text></Pressable>
                    : <Text style={s.detail}>{bLine}</Text>)}
                  {offers.map((o) => (
                    <View key={o.i} style={s.vbKey}>
                      <DecoderKey label={`${SAT_VFOB_KEY} · ${o.tx.label}`} onPress={() => p.onVfoB!(sat!.norad, o.i)}
                                  accessibilityLabel={`Open ${o.tx.label} in VFO B, with its decoder and the same Doppler correction — close it with VFO A/B on the frequency card`} />
                    </View>
                  ))}
                </View>
                {!!p.rxPos && (
                  <View style={!big ? (satReadoutLayout(roW, big, GLOBE_SMALL_W) === 'beside' ? s.globeSide : s.globeUnder) : { alignSelf: 'stretch' }}>
                    <HalfGlobe rx={p.rxPos} sat={sat} ink={tk.value} beam={tk.accent} ground={ground} small={!big}
                               orbit={confirmed ? p.orbit : null} tcaIdx={p.tcaIdx} rxName={p.rxName} />
                    {/* ★ BIG: the one-line key (the dotted half only when there is an orbit to see) */}
                    {big && <Text style={[s.detail, s.key]}>{confirmed && p.orbit ? GLOBE_KEY_TEXT : GLOBE_KEY_TEXT.replace(/^.*· /, '')}</Text>}
                  </View>
                )}
              </View>
              {/* ★ the picture: mounted from the pick while the decoder draws one (so an ISS SSTV frame's first lines are
                   not lost before the box grows), shown only BIG */}
              {confirmed && imageDec && (
                <View style={showPic && showA ? s.img : s.hidden}>
                  {/* ★ V12 METEOR LRPT: MAP OUTLINE: OFF / ON over the live picture — once the server has sent one */}
                  {/* ★★★ beta96 …and the picture's CHANNEL (AUTO = composite by day, infrared at night; src/utils/lrptChannels.ts)
                       — once the server sends channels and the pass has a choice; this device's own pick */}
                  {p.picked!.decoder === 'lrpt' && (!!lrptOl.outline || lrptOl.chan.show) && (
                    <View style={s.olRow}>
                      {lrptOl.chan.show && (
                        <DecoderKey label={lrptOl.chan.label} active={lrptOl.chan.picked} onPress={nextLrptPickNow}
                                    accessibilityLabel={`Picture channel: ${lrptOl.chan.label}. ${lrptOl.chan.hint}`} />
                      )}
                      {!!lrptOl.outline && (
                        <DecoderKey label={outlineKeyLabel(lrptOl.on)} active={lrptOl.on} onPress={lrptOl.toggle}
                                    accessibilityLabel={outlineKeyA11y(lrptOl.on)} />
                      )}
                    </View>
                  )}
                  <DecoderImageCanvas ref={p.imageRef} maxHeight={Math.max(160, Math.min(440, bodyH - 150))} fullWidth
                    decoderName={p.picked!.decoder === 'lrpt' ? 'meteor' : 'sstv'}
                    outline={p.picked!.decoder === 'lrpt' && lrptOl.on ? lrptOl.outline : null}
                    gaps={p.picked!.decoder === 'lrpt' ? lrptOl.gaps : undefined} rot180={p.picked!.decoder === 'lrpt' && lrptOl.rot === 180}
                    onInfo={() => {}} onStatus={() => {}} onPrevState={() => {}} />
                </View>
              )}
              {/* ★★★ b100 a METEOR pick's sky plot, under its picture: the key on a row of its own, the dome */}
              {confirmed && showA && skyKind === 'meteor' && (
                <View style={s.pk} testID="satSkyMeteor">
                  <View style={s.nameRow}>
                    <Text style={[s.detailNp, { flexShrink: 1 }]} numberOfLines={1}>METEOR · where this aerial hears it</Text>
                    <View style={s.keys}>{skyKey}</View>
                  </View>
                  {skyDome}
                </View>
              )}
              {/* ★★ 1.3 the telemetry, as values with units (a channel with no published calibration says "raw") */}
              {/* ★ beta92 a CW beacon on A: its decoded text, as CW shows it elsewhere */}
              {confirmed && showA && p.picked?.decoder === 'cw' && (
                <View style={s.pk}><LiveBox rows={4}><Text style={s.mono} selectable>{satCwTail(p.cwText ?? '') || 'no characters yet'}</Text></LiveBox></View>
              )}
              {/* ★★ beta92 a skimmed beacon: the signals in its 24 kHz, nearest the prediction first, each with its offset */}
              {confirmed && showA && p.picked?.decoder === 'cwskim' && (
                <View style={s.pk}><LiveBox rows={6}><Text style={s.mono} selectable>{satBeaconText(p.beacon) || SAT_BEACON_EMPTY}</Text></LiveBox></View>
              )}
              {confirmed && showA && tlmDec && (
                <View style={s.pk}>
                  <View style={s.nameRow}>
                    <Text style={[s.mono, { flexShrink: 1 }]} numberOfLines={1}>{satTelemetryHead(p.telemetry ?? null)}</Text>
                    <View style={s.keys}>
                      {/* ★★ beta91 CHARTS: this pass and the last passes, a small chart a channel (TlmCharts) */}
                      <DecoderKey label="CHARTS" active={tlmCharts} onPress={() => { setTlmCharts((v) => !v); setTlmRaw(false); }}
                                  accessibilityLabel="Telemetry charts: this pass, and the last passes saved in the gallery" />
                      {!!tlmHex && <DecoderKey label="RAW" active={tlmRaw} onPress={() => { setTlmRaw((v) => !v); setTlmCharts(false); }} accessibilityLabel="The frame's bytes as received" />}
                      {skyKind === 'funcube' && skyKey}
                    </View>
                  </View>
                  {tlmCharts ? <TlmCharts pass={tlmLive} live across={tlmAcross} acrossNote={tlmAcrossNote}
                                          ink={{ text: tk.value, muted: tk.muted, line: tk.accent, grid: tk.border, font: F }} />
                  : tlmRaw && !!tlmHex ? <Text style={s.mono} selectable>{tlmHex}</Text>
                  : <>
                    {/* ★★ beta94 a board whose data-valid flag is off: said, not shown as zeros */}
                    {!!satTelemetryAbsentText(p.telemetry ?? null) && <Text style={s.detailNp}>{satTelemetryAbsentText(p.telemetry ?? null)}</Text>}
                    {!!p.telemetry?.values.length && <LiveBox rows={7}><View style={s.tlmGrid}>
                      {p.telemetry.values.map((v, i) => <Text key={v.name || i} style={[s.mono, s.tlmCell]} numberOfLines={1}
                        accessibilityLabel={v.note ? `${satTelemetryLine(v)}: ${v.note}` : undefined}>{satTelemetryLine(v)}</Text>)}
                    </View></LiveBox>}
                  </>}
                </View>
              )}
              {/* ★★★ b100 a FUNcube pick's sky plot, under its telemetry (its key is in the telemetry's head) */}
              {confirmed && showA && tlmDec && skyKind === 'funcube' && skyDome}
              {/* ★★ beta98 THE CONSTELLATION CARD — a PSK satellite decoder's points and lights; frames only while it is shown */}
              {confirmed && !!p.onConstellation && constellationFor(p.picked?.decoder) && (
                <ConstellationCard visible={showA && !minimised} onWant={p.onConstellation} big={big} />
              )}
              {/* ★★★ beta94 THE TRANSPONDER FINDER (Stuart 11-24): every signal found — voices first while on air, each with
                   LISTEN (VFO A snaps there and follows the person), every CW row with what it decoded (the beacon one of
                   them); a row unheard for a minute fades; the follow's state in words */}
              {confirmed && showA && p.picked?.decoder === 'xpdr' && (
                <View style={s.pk}>
                  <Text style={[s.detailNp, s.caveat]}>{xpdrHint(p.xpdr)}</Text>
                  {!!xpdrFollowText(p.xpdr?.follow ?? null) && <Text style={[s.detailNp, s.orbName]}>{xpdrFollowText(p.xpdr?.follow ?? null)}</Text>}
                  {/* ★★★ beta97 THE DIGITAL-MODE SKIMMER: SKIM (the benchmark set its default; the listener always may), its
                       state in one line, what it heard (newest first; "caught up" = decoded from the queue after its slot) */}
                  {!!p.xpdr?.skim && (
                    <View>
                      <View style={s.nameRow}>
                        {!!p.onXpdrSkim && (
                          <View style={s.keys}>
                            <DecoderKey label="SKIM FT8/FT4" active={p.xpdr.skim.on} onPress={() => p.onXpdrSkim!(!p.xpdr!.skim!.on)}
                                        accessibilityLabel={XPDR_SKIM_TITLE} />
                          </View>
                        )}
                        <Text style={[s.detailNp, { flexShrink: 1 }]} numberOfLines={1}>{xpdrSkimLine(p.xpdr.skim)}</Text>
                      </View>
                      <LiveBox rows={6} testID="satXpdrHeard">
                        {p.xpdr.skim.heard.slice(0, 8).map((hd) => (
                          <Text key={`${hd.t}-${hd.call}-${xpdrHeardText(hd)}`} style={[s.mono, hd.late && s.orbHeld]} numberOfLines={1}>{xpdrHeardText(hd)}</Text>
                        ))}
                      </LiveBox>
                    </View>
                  )}
                  {(p.xpdr?.rows ?? []).some((r) => r.kind === 'cw' && !!r.text) && (
                    <View style={s.keys}>
                      {/* ★ EXPLAIN ↔ RAW: the legend names what a press does, as in the CW box */}
                      <DecoderKey label={cwPlain ? 'RAW' : 'EXPLAIN'} onPress={toggleCwPlain}
                                  accessibilityLabel={cwPlain ? 'Show the CW as sent' : 'Explain the CW in plain English (press again for the CW as sent)'} />
                    </View>
                  )}
                  <LiveBox rows={11} testID="satXpdrRows">
                  {xpdrRowsSorted(p.xpdr?.rows ?? []).slice(0, 16).map((r) => {
                    const following = p.xpdr?.follow?.id === r.id;
                    return (
                      <View key={r.id} style={[s.orbBird, xpdrFaded(r) && s.orbHeld]}>
                        <View style={s.nameRow}>
                          <Text style={[s.mono, { flexShrink: 1 }, following && s.orbName]} numberOfLines={1}>
                            {`${xpdrFreqText(r)}  ${xpdrWhat(r)}  ${Math.round(r.snr)} dB · ${xpdrAgo(r)}`}
                          </Text>
                          {xpdrListenable(r) && !!p.onXpdrListen && (
                            <View style={s.keys}>
                              <DecoderKey label={following ? 'LISTENING' : 'LISTEN'} active={following} onPress={() => p.onXpdrListen!(r)}
                                          accessibilityLabel={xpdrListenLabel(r)} />
                            </View>
                          )}
                        </View>
                        {r.kind === 'cw' && !!r.text && <Text style={[s.mono, s.hex]} numberOfLines={cwPlain ? 3 : 1}>{cwPlain ? plainEnglish(r.text) : r.text}</Text>}
                      </View>
                    );
                  })}
                  {!(p.xpdr?.rows.length) && <Text style={s.detailNp}>no signals found yet</Text>}
                  </LiveBox>
                </View>
              )}
              {/* ★★ 2026-11-24 ORBCOMM: the birds, their housekeeping, the carriers' manual fallback, the sky plot and the
                   packets — subscriber messages as raw bytes only, said so */}
              {confirmed && showA && orbDec && (
                <View style={s.pk}>
                  <View style={s.nameRow}>
                    <Text style={[s.mono, { flexShrink: 1 }]}>{orbHeadText(orbStatus)}</Text>
                    <View style={s.keys}>
                      {skyKey}
                    </View>
                  </View>
                  <Text style={[s.detailNp, s.caveat]}>{ORB_NO_TUNE}</Text>
                  <Text style={[s.detailNp, s.caveat]}>{ORB_CAVEAT}</Text>
                  {/* ★★★ beta98 always one line each (never appear / go, never wrap) */}
                  <Text style={s.detailNp} numberOfLines={1}>{orbNoteText(orbStatus) || ' '}</Text>
                  <Text style={s.detailNp} numberOfLines={1}>{orbCountsText(orbStatus?.counts) ? `Packets: ${orbCountsText(orbStatus?.counts)}` : ' '}</Text>
                  <LiveBox rows={9} testID="satOrbBirds">
                  {/* ★★ the birds listed now, then the held ones dimmed with their age (a carrier drop no longer blanks one) */}
                  {orbShownSats(p.orbcomm).map(({ sat: b, heldSecs }) => {
                    const guess = !b.norad && heldSecs == null ? orbRowGuess(p.orbPlan, b.carrier) : '';   // ★★ b97 amber, as the label
                    return (
                    <View key={`${b.norad}.${b.carrier}${heldSecs != null ? 'h' : ''}`} style={[s.orbBird, heldSecs != null && s.orbHeld]}>
                      {orbSatLines(b, p.orbcomm?.clockOff[b.norad], heldSecs, guess).map((l, i) => (
                        <Text key={i} style={[s.mono, i === 0 && s.orbName, i === 0 && !!guess && s.orbGuess]} selectable>{l}</Text>
                      ))}
                    </View>
                    );
                  })}
                  </LiveBox>
                  {/* ★ the manual fallback under AUTO: how many carriers the decoder follows at most (AUTO = the server's 4) */}
                  {!!p.onOrbMax && (
                    <View style={s.leadRowNp}>
                      <Text style={s.detailNp}>CARRIERS</Text>
                      {ORB_CARRIER_CHOICES.map((k) => (
                        <DecoderKey key={k} label={orbCarriersLabel(k)} active={(p.orbMax ?? 0) === k} onPress={() => p.onOrbMax!(k)}
                                    accessibilityLabel={k ? `Follow at most ${k} ORBCOMM carrier${k === 1 ? '' : 's'}` : 'Carriers AUTO: the decoder follows up to four'} />
                      ))}
                    </View>
                  )}
                  {skyDome}
                  <Text style={[s.detailNp, s.orbHead]}>RECENT PACKETS</Text>
                  <LiveBox rows={8} testID="satOrbPackets">
                  {p.orbcomm?.pkts.length ? p.orbcomm.pkts.map((k) => (
                    <View key={orbPktKey(k)}>
                      {/* ★ beta96 the packet's SNR (Es/N0), colour-coded by its margin over ORBCOMM's threshold */}
                      <View style={s.orbPktRow}>
                        <Text style={[s.mono, s.orbPktTxt]} numberOfLines={2}>{orbPktLine(k)}</Text>
                        <SnrChip mode="orbcomm" db={k.snr} />
                      </View>
                      {k.raw && !!orbPktHex(k) && <Text style={[s.mono, s.hex]} selectable>{orbPktHex(k)}</Text>}
                    </View>
                  )) : <Text style={s.detailNp}>no packets yet</Text>}
                  </LiveBox>
                </View>
              )}
              {confirmed && showA && use === 'packet' && !tlmDec && !orbDec && satDecView(p.picked?.decoder) !== 'text' && (
                <View style={s.pk}>
                  <LiveBox rows={8} testID="satPackets">
                  {p.packets.length ? ((ls) => { const ks = lineKeys(ls); return ls.map((l, i) => <Text key={ks[i]} style={s.mono} numberOfLines={2}>{l}</Text>); })(p.packets.slice(0, 12))
                    : <Text style={s.detail}>no packets yet</Text>}
                  </LiveBox>
                </View>
              )}
              {/* ★★★ beta92 B's decoder area — only while B's line is the one shown. B's picture canvas is mounted from the
                   open (so a picture's first lines are not lost), shown only BIG. */}
              {!!vb && satDecView(vb.decoder) === 'image' && !!p.bImageRef && (
                <View style={showBPic ? s.img : s.hidden}>
                  <DecoderImageCanvas ref={p.bImageRef} maxHeight={Math.max(160, Math.min(440, bodyH - 150))} fullWidth
                    decoderName={vb.decoder === 'lrpt' ? 'meteor' : 'sstv'}
                    onInfo={() => {}} onStatus={() => {}} onPrevState={() => {}} />
                </View>
              )}
              {(bView === 'text' || bView === 'telemetry' || bView === 'orbcomm') && (
                <View style={s.pk}><LiveBox rows={6}><Text style={s.mono} selectable>{vb?.decoder === 'cwskim' ? satBeaconText(p.bBeacon) || SAT_BEACON_EMPTY
                  : satCwTail(p.bText ?? '', bView === 'telemetry' ? 6 : 4) || (bView === 'text' ? 'no characters yet' : 'no frames yet')}</Text></LiveBox></View>
              )}
              {bView === 'packet' && (
                <View style={s.pk}>
                  <LiveBox rows={8}>
                  {p.bPackets?.length ? ((ls) => { const ks = lineKeys(ls); return ls.map((l, i) => <Text key={ks[i]} style={s.mono} numberOfLines={2}>{l}</Text>); })(p.bPackets.slice(0, 12))
                    : <Text style={s.detail}>no packets yet</Text>}
                  </LiveBox>
                </View>
              )}
            </View>
          )}
          {!!sync && <Text style={s.detail}>{sync}</Text>}
          {!p.watch && <>
          <Pressable onPress={() => setListOpen((v) => !v)} accessibilityRole="button" accessibilityState={{ expanded: listOpen }}
                     style={s.sumRow}>
            <Text style={s.sum}>{`${listOpen ? '▾' : '▸'} ${p.picked ? 'ALL SATELLITES' : 'SATELLITES'}`}</Text>
          </Pressable>
          {/* ★★ beta94 SHOW — the drop-down above the rows: group shortcuts, then a tick box per satellite. Not drawn while the
               list has no satellites. */}
          {listOpen && showChoices.length > 0 && !!p.onShow && (() => {
            const txt = satShowText(show, p.list);
            const cur = satShowCur(show), curQ = satShowQ(show);
            const set = (f: SatShow) => p.onShow!(f);
            // ★★ beta94 a reminder on a pass SHOW hides still fires — said here so it is not forgotten (Stuart 11-25)
            const hidRem = p.remindsAll ? satShowHiddenRemindText(show, p.list, p.remindsAll(), (p.picked ?? p.pending)?.norad ?? null) : '';
            return (
              <View style={s.show}>
                <Pressable onPress={() => setShowOpen((v) => !v)} accessibilityRole="button" accessibilityState={{ expanded: showOpen }}
                           accessibilityLabel={`Show: ${txt}. Which satellites' passes the list shows`} style={s.showSum}>
                  <Text style={[s.txt, !!show && txt !== 'All' && s.up]} numberOfLines={1}>{`SHOW: ${txt}`}</Text>
                  <Text style={s.detailNp}>{showOpen ? '▴' : '▾'}</Text>
                </Pressable>
                {!!hidRem && <Text style={[s.detail, s.showNote]}>{hidRem}</Text>}
                {showOpen && (
                  <View style={s.showBody}>
                    <View style={s.leadRowNp}>
                      <DecoderKey label="All" active={cur === 'all'} onPress={() => set(satShowGroup('all', show))} accessibilityLabel="Show every satellite's passes" />
                      {satShowGroupsOffered(p.list).map((g) => { const d = SAT_SHOW_GROUPS.find((x) => x.id === g)!;
                        return <DecoderKey key={g} label={d.label} active={cur === g} onPress={() => set(satShowGroup(g, show))} accessibilityLabel={`Show only: ${d.what}`} />; })}
                    </View>
                    {/* ★★ beta94 QUALITY — the pass's rating (its highest elevation), ANDed with the choice above (Stuart 11-25) */}
                    <View style={s.leadRowNp} accessibilityRole="radiogroup" accessibilityLabel="Pass quality">
                      <DecoderKey label="All passes" active={!curQ} onPress={() => set(satShowWithQ(show, null))} accessibilityLabel="Show passes of any quality" />
                      {SAT_SHOW_QS.map((q) => (
                        <DecoderKey key={q.id} label={q.label} active={curQ === q.id} onPress={() => set(satShowWithQ(show, q.id))} accessibilityLabel={q.what} />))}
                    </View>
                    <View style={s.ticks}>
                      {showChoices.map((c) => (
                        <Pressable key={c.norad} onPress={() => set(satShowToggle(show, p.list, c.norad))} style={s.tickRow}
                                   accessibilityRole="checkbox" accessibilityState={{ checked: c.on }} accessibilityLabel={c.name}>
                          <View style={[s.tick, c.on && s.tickOn]}>{c.on && <Text style={s.tickMark}>✓</Text>}</View>
                          <Text style={s.txt} numberOfLines={1}>{c.name}</Text>
                        </Pressable>
                      ))}
                    </View>
                  </View>
                )}
              </View>
            );
          })()}
          {/* ★★★ beta97 the help line: what a row's ▶ does */}
          {listOpen && pvRowsAll.length > 0 && <Text style={[s.detail, s.schedLine]}>{PASS_PREVIEW_HINT}</Text>}
          {listOpen && (!p.list ? <Text style={s.note}>Asking the server…</Text>
            : !allRows.length ? <Text style={s.note}>{p.list.why || (p.list.source?.fetching ? 'The satellites appear once the orbit data has arrived' : 'No satellites are listed on this server')}</Text>
            : !rows.length ? <Text style={s.note}>{satShowEmptyText(show, allRows, (p.picked ?? p.pending)?.norad ?? null)}</Text>
            : rows.slice(0, 160).map((r) => {
                const on = !r.later && !!sel && sel.norad === r.sat.norad && sel.tx === r.i;   // ★ 2026-11-24 a later pass: no highlight
                const name = satRowName(r.sat, r.tx);   // ★ b101 no "ORBCOMM FM108 · ORBCOMM"
                // ★★★ beta96 REMIND on a shared dial, SCHEDULE where nobody else is moved (satPassKey); hidden otherwise
                const pk = greyed ? null : satPassKey(p.list, r, p.passKind ?? 'none');
                const se = r.next && p.sched ? p.sched.find(r.sat.norad, r.i, r.next.aos) : undefined;
                const slot = se ? p.sched!.slot(se.key) : undefined;
                const offer = pk === 'remind' && !!p.onRemind;
                const held = offer && (!!p.remindHeld?.(r.sat.norad, r.i) || !!se);   // ★ a degraded schedule reads as a reminder
                // ★★★ beta97 PASS PREVIEW: ▶ on a future pass this radio hears, and its verdict once the track is here
                const pr = greyed ? null : passPreviewRow(r, !!p.rxPos);
                const pvOn = !!pr && pvId === previewId(pr);
                const ptR = pr ? ptFor(pr) : undefined;
                const hR = pr && ptR ? histFor(pr.hz) : null;
                const vd = ptR && hR?.ready ? passVerdict(ptR, hR.h) : null;
                const rowId = `${r.sat.norad}.${r.i}.${r.pass?.aos ?? 0}`;
                const dim = r.grey || greyed;
                const hasKeys = !!pr || (pk === 'schedule' && !!p.sched && !!r.next) || offer;
                /* ★★ b101 LINE 1 over the whole row, the keys BESIDE THE LINES UNDER IT (Mac Ha 12-03 — the web's .sat-rw). The
                 *  row's tap is one Pressable laid UNDER the text (absoluteFill), so the keys can sit inside the row's own
                 *  layout and stay their own buttons (a key nested in the row's Pressable would be swallowed by it for
                 *  VoiceOver); the text above it is drawn only (pointerEvents none, hidden from the screen reader — the
                 *  Pressable's label says it all). Very large text in a narrow row: the keys go under the lines (keysUnder). */
                return (
                  <View key={rowId} style={s.rw}
                        onLayout={(e) => { const w = e.nativeEvent.layout.width; if (w > 0 && Math.abs(w - rowsW) > 2) setRowsW(w); }}>
                  <Pressable
                    onPress={() => (dim ? p.onGreyed(r.grey ? r.why : p.cap.why) : p.onPick(r.sat.norad, r.i))}
                    accessibilityRole="button" accessibilityState={{ disabled: dim, selected: on }}
                    accessibilityLabel={`${name}, ${txText(r.tx)}, ${satWhenText(r, now)}${r.grey ? `, unavailable: ${r.why}` : r.pass ? `, pass ${satPassText(r.pass)}` : ''}`}
                    style={[StyleSheet.absoluteFill, on && s.rowOn]} />
                  <View pointerEvents="box-none" style={s.row}>
                    <View pointerEvents="none" style={dim && s.grey} importantForAccessibility="no-hide-descendants" accessibilityElementsHidden>
                      <SatLine1 id={rowId} name={name} when={satWhenText(r, now)} up={r.up} still={reduceMotion} phase={l1Phase} onOver={onL1Over} />
                    </View>
                    <View pointerEvents="box-none" style={keysUnder ? s.bodyCol : s.bodyRow}>
                    <View pointerEvents="none" style={[s.bodyTxt, dim && s.grey]} importantForAccessibility="no-hide-descendants" accessibilityElementsHidden>
                      <Text style={s.detail}>{`${satTxDetail(r.tx)}${r.tx.status === 'inactive' ? ' · INACTIVE' : ''}${r.grey ? ` — ${r.why}` : ''}`}
                        {/* ★★ the pass's rating (satPassQuality — its highest elevation), shaded like n2yo's legend (Stuart 11-21) */}
                        {!r.grey && !!r.pass && <Text>{' · '}<Text style={[s.q, s[`q_${satPassQuality(r.pass.maxEl)}`]]}>{` ${satPassText(r.pass)} `}</Text></Text>}
                      </Text>
                      {/* ★★★ beta96 a scheduled pass: when it tunes, and what an overlap did to it */}
                      {!!se && <Text style={[s.detail, slot?.state === 'skipped' ? undefined : s.up]}>
                        {p.sched!.degraded ? 'SCHEDULED · reminds you (another listener is on this dial)' : satSchedRowText(se, slot, p.sched!.all)}</Text>}
                      {!!vd && (
                        <View style={s.vdRow}>
                          <View style={[s.vdDot, vd.grade !== 'none' && { backgroundColor: PASS_GRADE_CSS[vd.grade] }]} />
                          <Text style={[s.detail, s.vdTxt]}>{vd.text}</Text>
                        </View>
                      )}
                    </View>
                    {hasKeys && <View style={s.rowKeys}>
                      {!!pr && (
                        <View style={s.remKey}>
                          <DecoderKey active={pvOn} onPress={() => pvPress(pr)} testID={`satPassPlay-${previewId(pr)}`}
                                      accessibilityLabel={pvOn ? `${name}: ${PASS_PREVIEW_STOP}` : `Preview the ${name} pass: play it out on the globe and the sky plot`}>
                            <View style={s.pvGlyph}><PassPlayGlyph color={pvOn ? tk.accent : tk.value} /></View>
                          </DecoderKey>
                        </View>
                      )}
                      {pk === 'schedule' && !!p.sched && !!r.next && (
                        <View style={[s.remKey, s.schedKeys]}>
                          <DecoderKey label={satSchedKeyText(!!se)} active={!!se} onPress={() => p.sched!.onToggle(r.sat.norad, r.i, r.next!.aos)}
                                      accessibilityLabel={se ? `${name}: ${SAT_SCHED_CANCEL_WHAT}` : p.passShared ? `Schedule ${name}: ${SAT_SCHED_SHARED_NOTE}` : `Schedule ${name}: tune at AOS, back after LOS — while the app is open and connected`} />
                          {!!se && !!slot?.over.length && (
                            <DecoderKey label={satSchedPrioText(!!se.prio)} active={!!se.prio} onPress={() => p.sched!.onPrio(se.key)}
                                        accessibilityLabel={`${name}: ${SAT_SCHED_PRIO_WHAT}`} />
                          )}
                        </View>
                      )}
                      {offer && (
                        <View style={s.remKey}>
                          <DecoderKey label={satRemindKeyText(held)} active={held} onPress={() => p.onRemind!(r.sat.norad, r.i)}
                                      accessibilityLabel={held ? `${name}: ${SAT_REMIND_FORGET_WHAT}` : `Remind me shortly before ${name} rises — while still connected to this server`} />
                        </View>
                      )}
                    </View>}
                    </View>
                  </View>
                  </View>
                );
              }))}
          {/* ★★★ beta96 why it is SCHEDULE / REMIND here, the overlap rule, the degraded note and the schedule's state */}
          {listOpen && !greyed && !!p.sessionLine && rows.some((r) => satPassKey(p.list, r, p.passKind ?? 'none')) && (
            <Text style={[s.detailNp, s.schedLine]}>{p.sessionLine}</Text>
          )}
          {listOpen && (p.sched?.lines ?? []).map((ln, i) => <Text key={`sl${i}`} style={[s.detail, s.schedLine]}>{ln}</Text>)}
          {listOpen && !!p.onRemind && !greyed && rows.some((r) => { const k = satPassKey(p.list, r, p.passKind ?? 'none'); return k === 'remind' || (k === 'schedule' && !!p.passShared); }) && (
            <View style={s.leadRow}>
              <Text style={s.detailNp}>REMIND</Text>
              {SAT_REMIND_LEADS.map((v) => (
                <DecoderKey key={v} label={String(v)} active={(p.remindLead ?? 2) === v} onPress={() => p.onRemindLead?.(v)}
                            accessibilityLabel={`Remind ${v} minute${v === 1 ? '' : 's'} before a pass rises`} />
              ))}
              <Text style={s.detailNp}>min before it rises · this app session only</Text>
            </View>
          )}
          </>}
          {/* ★★ beta94 Local Hardware: which position is in use, CHANGE / CLEAR (an entered one) */}
          {!!p.place && !!p.place.line && (
            <View style={s.leadRow}>
              <Text style={s.detailNp}>{p.place.line}</Text>
              <DecoderKey label={placeEdit ? 'CANCEL' : 'CHANGE'} onPress={() => setPlaceEdit((v) => !v)}
                          accessibilityLabel={placeEdit ? 'Keep this position' : 'Change the position satellites are worked out from'} />
              {p.place.entered && <DecoderKey label="CLEAR" onPress={() => { setPlaceEdit(false); p.place!.onClear(); }}
                                              accessibilityLabel="Forget the entered position (the phone's location is used where it is allowed)" />}
            </View>
          )}
          {!!p.place && placeEdit && <SatPlacePrompt place={p.place} s={s} change onDone={() => setPlaceEdit(false)} />}
          {p.list?.time === 'system' && <Text style={s.detail}>TIME: SYSTEM — this server's clock has not been checked against a time server</Text>}
          {!!credit && <Text style={s.detail}>{credit}{txc ? ` · ${txc}` : ''}</Text>}
        </ScrollView>
      </DecoderBody>}
    </DecoderShell>
  );
}

const F = DECODER_FONT;
const makeStyles = (T: DecoderTokens) => StyleSheet.create({
  dot:     { width: 8, height: 8, borderRadius: 4, backgroundColor: T.muted, opacity: 0.6 },
  dotOn:   { backgroundColor: T.good, opacity: 1 },
  box:     { margin: 8, padding: 8, borderRadius: 8, borderWidth: StyleSheet.hairlineWidth, borderColor: T.muted, gap: 6 },
  ro:      { flexDirection: 'column', gap: 6, alignItems: 'stretch' },   // ★ BIG: the globe on its own row, full width
  roSmall: { flexDirection: 'row', gap: 8, alignItems: 'center' },      // ★ SMALL: the globe beside the words
  headLine:{ flex: 1, minWidth: 0, fontFamily: F, fontSize: 11, color: T.muted },
  q:       { color: T.value, borderRadius: 3, overflow: 'hidden' },
  q_EXCELLENT: { backgroundColor: 'rgba(255,176,0,0.42)' },
  q_GOOD:      { backgroundColor: 'rgba(255,176,0,0.24)' },
  q_MARGINAL:  { backgroundColor: 'rgba(255,176,0,0.10)' },
  q_POOR:      { color: T.muted },
  coast:   { opacity: 0.6 },
  big:     { fontFamily: F, fontSize: 18, color: T.value, fontVariant: ['tabular-nums'], ...engraveStyle(T) },
  img:     { marginTop: 4 },
  olRow:   { flexDirection: 'row', justifyContent: 'flex-end', marginBottom: 4 },
  hidden:  { display: 'none' },
  pk:      { gap: 2, marginTop: 2 },
  // ★★★ beta92 the line switch: a line is a key only while both have a decoder view; the one shown is lit
  ln:      { borderRadius: 6, borderWidth: StyleSheet.hairlineWidth, borderColor: 'transparent', paddingVertical: 3, minHeight: 30, justifyContent: 'center' },
  lnOn:    { borderColor: T.accent, backgroundColor: T.rowActive },
  lnTxt:   { paddingHorizontal: 8 },
  lnTxtOn: { color: T.value },
  vbKey:   { alignSelf: 'flex-start', paddingLeft: 8, paddingTop: 2, maxWidth: '100%', flexShrink: 1 },   // ★★ beta96 never wider than the words' column
  globeSide: { flexShrink: 0 },                         // ★★ beta96 beside the words: its own width, never over them
  globeUnder:{ alignSelf: 'center' },                   // ★★ beta96 too narrow for both: under the words
  mono:    { fontFamily: F, fontSize: 11, lineHeight: 15, color: T.value },
  muteTap: { textDecorationLine: 'underline' },   // ★ beta98-2 the "audio muted · tap to unmute" key, inline
  state2:  { minHeight: 2 * 15 },   // ★★★ beta98 the decoder's line: always two lines high, never more (numberOfLines 2)
  sumRow:  { paddingHorizontal: 10, paddingVertical: 8, minHeight: 36, justifyContent: 'center' },
  // ★★ beta94 SHOW — the drop-down above the rows
  show:    { marginHorizontal: 8, marginBottom: 4, borderRadius: 6, borderWidth: StyleSheet.hairlineWidth, borderColor: T.muted },
  showSum: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', gap: 8, paddingHorizontal: 8, paddingVertical: 6, minHeight: 36 },
  showNote:{ paddingHorizontal: 8, paddingBottom: 4 },
  showBody:{ borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: T.divider, paddingHorizontal: 8, paddingBottom: 6, gap: 4 },
  ticks:   { flexDirection: 'row', flexWrap: 'wrap' },
  tickRow: { flexDirection: 'row', alignItems: 'center', gap: 8, minHeight: 36, paddingVertical: 4, paddingRight: 10, minWidth: 150, flexBasis: '48%', flexGrow: 1 },
  tick:    { width: 16, height: 16, borderRadius: 3, borderWidth: 1, borderColor: T.muted, alignItems: 'center', justifyContent: 'center' },
  tickOn:  { borderColor: T.accent, backgroundColor: T.rowActive },
  tickMark:{ fontSize: 11, lineHeight: 13, color: T.accent, fontWeight: '700' },
  sum:     { fontFamily: F, fontSize: 12, letterSpacing: 1, color: T.value },
  rw:      { flexDirection: 'row', alignItems: 'center' },
  // ★★★ beta97 PASS PREVIEW: the row's ▶ and its verdict line
  pvGlyph: { paddingHorizontal: 4, paddingVertical: 4, alignItems: 'center', justifyContent: 'center' },
  vdRow:   { flexDirection: 'row', alignItems: 'center', gap: 5, marginTop: 1 },
  vdDot:   { width: 8, height: 8, borderRadius: 4, backgroundColor: T.muted },
  vdTxt:   { flex: 1 },
  remKey:  {},
  // ★★ b101 the pass row: line 1 over the whole row (SatLine1), the body + keys under it
  l1Box:   { minWidth: 0, overflow: 'hidden' },
  l1Measure: { position: 'absolute', left: 0, right: 0, top: 0, opacity: 0 },
  l1Scroll:{ flexGrow: 0 },
  l1Line:  { flexDirection: 'row', alignItems: 'baseline' },
  l1When:  { flexShrink: 0 },
  l1Wrap:  { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'baseline' },
  l1Name:  { flexGrow: 1, flexShrink: 1, minWidth: 0 },
  l1WhenWrap: { flexShrink: 1, marginLeft: 'auto' },
  bodyRow: { flexDirection: 'row', alignItems: 'center', gap: 6 },
  bodyCol: { gap: 4 },
  bodyTxt: { flex: 1, minWidth: 0, gap: 2 },
  rowKeys: { flexDirection: 'row', alignItems: 'center', gap: 6, alignSelf: 'flex-end' },
  schedKeys: { gap: 4 },                                  // ★★★ beta96 SCHEDULE over PRIORITISE
  schedLine: { paddingHorizontal: 10, paddingTop: 4 },
  leadRow: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 6, paddingHorizontal: 10, paddingVertical: 6 },
  detailNp:{ fontFamily: F, fontSize: 11, lineHeight: 15, color: T.muted },
  // ★★ 2026-11-24 ORBCOMM
  caveat:  { color: T.value },
  orbBird: { borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: T.divider, paddingTop: 4, marginTop: 2 },
  orbName: { color: T.accent },
  orbGuess: { color: ORB_GUESS_COLOUR },   // ★★ b97 a guessed name — the waterfall's amber
  orbHeld: { opacity: 0.5 },
  orbSky:  { marginVertical: 4, gap: 2 },
  orbHead: { letterSpacing: 1, marginTop: 4 },
  orbPktRow: { flexDirection: 'row', alignItems: 'flex-start' },
  orbPktTxt: { flex: 1, minWidth: 0 },
  hex:     { color: T.muted, paddingLeft: 10 },
  center:  { textAlign: 'center' },
  leadRowNp:{ flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 6, paddingVertical: 4 },
  key:     { textAlign: 'center', marginTop: 2 },
  tlmGrid: { flexDirection: 'row', flexWrap: 'wrap', columnGap: 12 },
  keys:    { flexDirection: 'row', gap: 6 },
  tlmCell: { minWidth: 140 },
  remWrap: { position: 'absolute', left: 0, right: 0, alignItems: 'center', gap: 6, zIndex: 60 },
  remToast:{ width: '94%', maxWidth: 460, padding: 10, borderRadius: 10, borderWidth: StyleSheet.hairlineWidth, borderColor: T.border,
             backgroundColor: T.solidBg ?? T.window?.bg ?? 'rgba(8,6,2,0.96)', gap: 4,
             shadowColor: '#000', shadowOpacity: 0.5, shadowRadius: 16, shadowOffset: { width: 0, height: 8 }, elevation: 12 },
  remWhy:  { fontFamily: F, fontSize: 11, lineHeight: 15, color: T.muted },
  remKeys: { flexDirection: 'row', justifyContent: 'flex-end', gap: 8, marginTop: 2 },
  remMore: { textAlign: 'center' },
  row:     { flex: 1, paddingHorizontal: 10, paddingVertical: 7, gap: 2, minHeight: 44, justifyContent: 'center' },   // ★ b101 the row's layout; its tap is the Pressable under it
  rowOn:   { backgroundColor: T.rowActive },
  grey:    { opacity: 0.45 },
  up:      { color: T.accent },
  nameRow: { flexDirection: 'row', justifyContent: 'space-between', gap: 8 },
  txt:     { fontFamily: F, fontSize: 12, lineHeight: 17, color: T.value, flexShrink: 1 },
  txtCol:  { flex: 1, minWidth: 0, gap: 1 },
  detail:  { fontFamily: F, fontSize: 11, lineHeight: 15, color: T.muted, flexShrink: 1, paddingHorizontal: 10 },
  note:    { fontFamily: F, fontSize: 13, color: T.muted, padding: 12, lineHeight: 18 },
  // ★★ beta94 the position prompt's entry row
  placeRow:{ flexDirection: 'row', alignItems: 'center', gap: 6 },
  placeIn: { flex: 1, minWidth: 0, minHeight: 36, fontFamily: F, fontSize: 13, paddingHorizontal: 8, paddingVertical: 6,
             borderRadius: 6, borderWidth: StyleSheet.hairlineWidth },
});
