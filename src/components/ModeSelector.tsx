import { BAND_SKIM_KEY } from '../services/bandSkim';   // ★★ beta92 the band skimmer's key
import React, { useEffect, useMemo, useRef, useState } from 'react';
import { skimBandAtDial, skimOffLabel, skimPointLabel, type SkimBand, type SkimKind, type SkimPoint } from '../utils/skimBands';
import { sortModes } from '../utils/modeOrder';
import { scrollLane } from '../constants/popupTokens';
import {
  Modal, Platform, Pressable, ScrollView, StyleSheet, Text, TouchableOpacity, useWindowDimensions, View,
  type TextStyle, Animated,
} from 'react-native';
import { RotateSheet, SheetRise } from './RotateFade';
import { openWebPage } from '../utils/openWebPage';
import { QRZ_HOME, QRZ_SIGN_IN_NOTE } from '../utils/cwFormat';
import CwTermsGuide from './CwTermsGuide';
import { SIGID_HOME } from '../services/dialChat';
import Slider from '@react-native-community/slider';
import { Mode, MODES } from '../services/sdrTypes';
import { AUTO_BW_HELP, dragKeepsAuto, shownEdges, type BwAutoState } from '../services/bwAuto';
import { linkOnArrival, rememberLink, symmetricPassband, type LinkMemory } from '../services/bwLink';   // ★★ b101 SYNC follows the mode
/** ★★ b101 the listener's own SYNC choice for the symmetric modes, kept across the sheet closing and reopening (bwLink.ts). */
let bwLinkMem: LinkMemory = null;   // ★★ V12 the AUTO key
import { useTheme } from '../contexts/ThemeContext';
import { NavCtx, NavRow, usePanelNav, useNavButton, useNavRange, noteTouchInteraction, useNavFocus, NAV_ADJUST } from './PanelNav';
import {
  usePopupSurface, usePopupTheme, usePopupFrame, engraveText, windowStyle,
  PopupScrim, PopupPlate, PopupHandle, useSheetDrag, PopupKey, PopupFader, sheetCap, POPUP_FONT, SHEET_MAX_W,
} from './PopupShell';
import { decoderKeyGrid, gridRows, tabCorners, type KeyGrid as KeyGridSize, type KeyLegend } from '../utils/decoderKeyGrid';

/** Today's dim and sheet glass — Transparency OFF drops the first and makes the second opaque.
 *  ★★ Silver / black (§10.3, build 356 — "still the old gold / glass style"): the sheet takes the chassis
 *  like every other popup — the brushed plate, opaque, no scrim colour with Transparency OFF; engraved
 *  labels; every button a SILENT dome key (only the front panel clicks) with an LED pip on every key in a
 *  pick-one or on/off group (the demodulators, the decoders, SYNC); the bandwidth sliders become slide
 *  faders; the decoder list sits in a recessed window. ★ 2026-10-12: the default chassis follows the user's
 *  colours too (keys = controls colour, text = text colour, a running decoder = the selected-item meaning). */
const SHEET_BG = 'rgba(8,6,1,0.97)';
import { RTTY_PRESETS, type RttySettings } from '../services/DecoderClient';
import { RTTY_BAUD_ROWS, RTTY_PARITIES, RTTY_SHIFTS, rttyStops, RTTY_ENCODING_LABELS } from '../utils/rttySpec';
import { sameLanguage, translateTargetLabel } from '../services/transcriber';
import { CW_WIDTHS, CW_DEFAULT_WIDTH, cwHintText, PSK_WIDTHS, PSK_DEFAULT_WIDTH, pskHintText, rttySkimHintText } from '../services/cwList';
import { NCDXF_HINT, NCDXF_FOLLOW_HINT } from '../services/ncdxf';   // ★ V12 NCDXF beacons
import { BALLOON_BAUDS, BALLOON_BITS, BALLOON_HINT, BALLOON_POLARITY, BALLOON_SHIFTS, BALLOON_SPACINGS, balloonPinLabel, type BalloonSettings } from '../services/balloons';   // ★ V12 balloons
import { JTTY_HINT } from '../services/jtty';
import ModeIcon, { ModeLabel, modeKeyIcon } from './ModeIcon';   // ★ V12 mode icons (Stuart 2026-10-28)
import { DECODER_PLACES, RADIO_BANDS, WHOLE_RADIO_IDS, WHOLE_RADIO_LABEL, WHOLE_RADIO_HINT, decoderGroupIcon, decoderGroupLabel, decoderDim, openingBand,
         type RadioBand } from '../utils/decoderBands';   // ★ V12 band tabs + groups + dimming (Stuart 2026-10-28)
import { modeIconFor } from '../utils/modeIcons';
import { DSC_HINT, dscChannelOn } from '../services/dsc';
import { PAGING_HINT, type PagingMode } from '../services/paging';   // ★ V12 PAGING
import { SAME_HINT, SELCAL_HINT } from '../services/alertDecoders';
import { ALE_HINT } from '../services/aleDecoder';   // ★ V12 2G HF ALE
import { FIVE_TONE_STANDARDS, TONES_HINT, type TonesOptions } from '../services/tones';   // ★ V12 DTMF + 5-tone
import { timeHintText } from '../utils/timeStations';   // ★ the TIME station's tuning hint (the web's #timeHint)
import { VOR_HINT, SARSAT_HINT } from '../services/navaids';   // ★ V12 VOR / ILS, 406 MHz beacons
import { HELL_HINT } from '../services/feldHell';   // ★ V12 FELD HELL
import { TEXT_FAMILY_HINT, TEXT_FAMILY_KEY, type TextFamily, type TextMode } from '../services/textModes';   // ★ V12 MFSK (with OLIVIA, CONTESTIA, THOR)
import { firstOfGroup, groupOfMode, modeGroups, modesInGroup, showSecondRow, type GroupedMode } from '../services/autoModes';   // ★★★ AUTO's fallback rows
import { aprsHintText, aprsTuneFor, type AprsBaud } from '../services/tracks';   // ★ V12 APRS
import { packetChoices, packetFecShown, packetHint, packetTune, type PacketCaps, type PacketMode } from '../services/packet';   // ★ V12 9600 / FX.25 / IL2P
import { FREEDV_HINT, FREEDV_SIDEBANDS, freedvSidebandLabel, type FreeDvChoice, type FreeDvSideband, type FreeDvSub } from '../services/freedv';   // ★ V12 FreeDV digital voice

type DecId = 'rtty' | 'navtex' | 'wefax' | 'sstv' | 'morse' | 'whisper' | 'time' | 'transcribe' | 'cw' | 'psk' | 'jtty' | 'ncdxf' | 'balloon' | 'tones' | 'vor' | 'sarsat' | 'dsc' | 'sitora' | 'same' | 'selcal' | 'ale' | 'mfsk' | 'hell' | 'paging' | 'aprs';

const BW_GOLD  = '#ffe566';
const BW_MUTED = 'rgba(255,255,255,0.92)';
// ── Keyboard / D-pad navigation (shared machinery — PanelNav) ────────────────
// NavItem is a render prop rather than a wrapper component because every button in
// this panel has bespoke inline styling; this way focus is threaded in without any
// of that being rewritten.
/**
 * A row inside the digital/decoders dropdown.
 *
 * ★ The generic NavItem reveals against the SHEET's ScrollView, but these rows live in their
 * own nested list — so focusing one scrolled the sheet while the list it was in stayed put,
 * and the caret walked off the bottom of the dropdown. This scrolls the list it is actually
 * in, using the y each row already records on layout.
 */
/**
 * A bandwidth slider that takes part in the focus order.
 *
 * ★ Each takes its OWN row rather than sharing one with SYNC between them: a focused range
 * consumes left/right to change its value, so if all three shared a row you could never move
 * between them. Up and down step slider → SYNC → slider, which still reads left to right.
 */
function NavSlider({ mirror = false, ...props }: React.ComponentProps<typeof Slider> & {
  /** The LOWER edge's slider: its passband runs from the cap to the RIGHT (toward the carrier). */
  mirror?: boolean;
}) {
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  const { minimumValue = 0, maximumValue = 1, step, value = 0, onValueChange } = props;
  const nudge = step && step > 0 ? step : (maximumValue - minimumValue) / 20;
  const { focused, adjusting, viewRef } = useNavRange((dir) => {
    const next = Math.max(minimumValue, Math.min(maximumValue, value + dir * nudge));
    if (next !== value) onValueChange?.(next);
  });
  const pt = usePopupTheme();
  if (pt.metal) {
    // ★ §10.3: a slide fader, lit in the controls colour on the passband side of its cap (the gold
    //   track today) — so the two faders' fills meet at the carrier, as the two sliders' gold does.
    return (
      <PopupFader innerRef={viewRef as any} value={value} minimumValue={minimumValue} maximumValue={maximumValue}
        step={step} onValueChange={onValueChange} onSlidingComplete={props.onSlidingComplete}
        fillFrom={mirror ? 'right' : 'left'} focused={focused} adjusting={adjusting}
        style={[StyleSheet.flatten(props.style) as any, { height: 24 }]} />
    );
  }
  return (
    <Slider ref={viewRef as any} {...props}
      minimumTrackTintColor={focused ? (adjusting ? NAV_ADJUST : focusC.ring) : props.minimumTrackTintColor}
      thumbTintColor={focused ? (adjusting ? NAV_ADJUST : focusC.ring) : props.thumbTintColor} />
  );
}

function MoreItem({ onPress, onReveal, children }: {
  onPress?: () => void;
  onReveal: () => void;
  children: (focused: boolean, ref: React.MutableRefObject<View | null>) => React.ReactNode;
}) {
  const { focused, viewRef } = useNavButton(onPress);
  const rev = useRef(onReveal); rev.current = onReveal;
  useEffect(() => { if (focused) rev.current(); }, [focused]);
  return <>{children(focused, viewRef)}</>;
}

/**
 * ★★ Silver / black (§10.3): one of the sheet's keys as a SILENT dome key. `pip` for a key in a pick-one
 * or on/off group (lit = selected; the legend lights in the controls colour too) — never on a plain
 * action (MAP, FILES, the server maps, CLOSE). Default chassis: never drawn — every site keeps today's key.
 */
function MetalKey({ navRef, focused, label, active = false, pip = false, onPress, fontSize = 12, style, iconId, stack, legendStyle, a11y }: {
  navRef: React.MutableRefObject<View | null>; focused: boolean; label: string; active?: boolean; pip?: boolean;
  /** ★ V12 the spoken name where the legend is an abbreviation (SAM-U → "Synchronous AM, upper sideband"). */
  a11y?: string;
  onPress?: () => void; fontSize?: number; style?: object; legendStyle?: TextStyle;
  /** ★ V12: the mode's category glyph before the legend (utils/modeIcons) — above it when `stack` (narrowest phones). */
  iconId?: string; stack?: boolean;
}) {
  return (
    <PopupKey ref={navRef as any} label={label} active={active} pip={pip} onPress={onPress} focused={focused} accessibilityLabel={a11y}
      icon={iconId ? modeKeyIcon(iconId, stack ? 12 : 13) : undefined} iconStack={stack} iconGap={stack ? undefined : 5}
      height={36} fontSize={fontSize} legendStyle={legendStyle} style={[{ flex: 1, minWidth: '22%' }, style]} />
  );
}

function NavItem({ onPress, children }: {
  onPress?: () => void;
  children: (focused: boolean, ref: React.MutableRefObject<View | null>) => React.ReactNode;
}) {
  const { focused, viewRef } = useNavButton(onPress);
  return <>{children(focused, viewRef)}</>;
}

/** ★ A small key at the right of a LANGUAGE row (GET, the ★ preference) — its OWN nav stop in the row's NavRow, so
 *  left/right reaches it from the keyboard or a gamepad (the row itself picks the language). */
function TxKey({ label, onPress, color, a11y, style }: {
  label: string; onPress: () => void; color: string; a11y: string; style?: object;
}) {
  const focusC = useNavFocus();
  const { focused, viewRef } = useNavButton(onPress);
  return (
    <TouchableOpacity ref={viewRef as any} hitSlop={8} onPress={onPress} accessibilityLabel={a11y}
      style={[st.txGet, { borderColor: color }, style, focused && { borderColor: focusC.ring, borderWidth: 2 }]}>
      <Text style={[st.txSide, { color }]}>{label}</Text>
    </TouchableOpacity>
  );
}

function fmtHz(hz: number) {
  return hz >= 1000 ? (hz / 1000).toFixed(1) + ' kHz' : hz + ' Hz';
}

// Common analog/voice demodulators shown as buttons; everything else the server
// offers (digital, decoders, sondes…) goes into the in-popup dropdown.
// ★ V12 'drm' is a demodulator beside AM (a VibeServer's DRM receiver; OpenWebRX's own DRM too) — a main key, not a decoder
// ★ V12 the synchronous AM family (sau … amst) — VibeServer's own, offered only where its server lists them (amSync.ts)
const COMMON_IDS = ['nfm', 'fm', 'wfm', 'am', 'drm', 'sam', 'sau', 'sal', 'ecssu', 'ecssl', 'amst', 'dsb', 'lsb', 'usb', 'cw', 'cwu', 'cwl', 'data'];
/* ★ V12 FreeDV is a main key only where SDRScreen marks it so (`demod: true` — a VibeServer that lists it, withFreeDv).
 *  An OpenWebRX names its own FreeDV mode "freedv" too, and that one stays in the dropdown where it has always been. */
const isCommon = (m: { id: string; demod?: boolean }) => COMMON_IDS.includes(m.id.toLowerCase()) || m.demod === true;
const DEC_COL = '#52dc64';   // active-decoder accent (matches VTS live-data green)

// ── Decoder-settings helpers (moved with the decoders from MenuSheet §4.3) ──────
function SubLabel({ label, small }: { label: string; small?: boolean }) {
  const pt = usePopupTheme();
  return <Text style={[dst.subLabel, !pt.metal && { color: pt.ink.textDim }, small && { fontSize: 9, opacity: 0.7 },
                       pt.metal && { ...engraveText(pt), fontWeight: '700' }]}>{label}</Text>;
}
function OptRow({ children }: { children: React.ReactNode }) {
  return <NavRow><View style={dst.optRow}>{children}</View></NavRow>;
}
/**
 * ★★★ ONE GRID OF UNIFORM KEYS (Stuart, 2026-10-29: "make the buttons for the decoders one uniform size … left justify
 * them under their category title") — utils/decoderKeyGrid sizes them; this draws them: rows of `grid.cols` keys, each
 * `grid.keyW` wide, left-justified (a short row ends early), every row its own NavRow so up / down step row by row.
 * ★★ A KEY'S OPTIONS POP OUT OF IT ("the options look like they have popped out of the decoder button itself onto the row
 *   below"): the open key sits on a shaded TAB that runs down into a shaded panel on the row directly beneath its own row —
 *   one shape, in the key's colour — and the keys after it keep their places below. The panel's own rows are NavRows, so
 *   the D-pad reaches them between the key's row and the next.
 */
const KEY_GAP = 7;
/* ★★ THE SPOTS LEGENDS (Stuart, 2026-10-29: "dont want super big buttons if we can help it" — "a huge button for DSC
 *  would look weird"). Every key is the widest legend's size, and DIGITAL SPOTS (104 pt) held phones to two a row:
 *  DIGI SPOTS (80) — and Band, which was then the widest at SPOTS: BAND (88), says DIGI BAND (73) beside it. */
const SPOTS_LEGEND = 'DIGI SPOTS';
/* ★★ beta92 BAND SKIM (Stuart, 2026-11-23: "digi band should be called Band Skimmer as it covers cw which is analogue") —
 *  the compact key, DIGI BAND's width (services/bandSkim.ts BAND_SKIM_KEY; the box's title says BAND SKIMMER in full). */
const BAND_LEGEND = BAND_SKIM_KEY;
/** An UberSDR's own maps, as VIEWS keys: the map's kind (onServerMap), its legend and its glyph (utils/modeIcons). */
const SERVER_MAPS: ReadonlyArray<{ kind: 'hfdl' | 'digi' | 'cw'; label: string; icon: string; a11y: string }> = [
  { kind: 'hfdl', label: 'HFDL MAP', icon: 'hfdl', a11y: 'HFDL map — aircraft heard over HF data link' },
  { kind: 'digi', label: 'DIGI MAP', icon: 'digi', a11y: 'The server\'s map of digital spots' },
  { kind: 'cw',   label: 'CW MAP',   icon: 'cw',   a11y: 'The server\'s map of CW spots' },
];
/** TRANSCRIBE's key: the full word where it fits the key, the short one where it does not (txFit). */
const TX_FULL = 'TRANSCRIBE', TX_SHORT = "T'SCRIBE";
const TAB_PAD = 4;
const TAB_R = 8;
/** ★★★ ON SILVER / BLACK THE TAB AND PANEL ARE A WELL PRESSED INTO THE PLATE (Stuart, 2026-10-30: "make it look like the
 *  metal of the backing plate is pushed in and these sub controls live inside it, the blue to show that they are linked
 *  doesnt work on the metallic skins"). The plate shows through a darker fill; the walls are dark, shading in from the
 *  top as a recessed window's do (PopupWindow), and the floor's far edge catches the light (the window's lip). The
 *  panel's top wall stops either side of the tab, so key and options read as one hollow. */
export interface Recess { fill: string; wall: string; shade: string; lip: string }
function recessOf(pt: { silver?: boolean; window: { lip: string } }): Recess {
  return pt.silver
    ? { fill: 'rgba(0,0,0,0.10)', wall: 'rgba(0,0,0,0.42)', shade: 'rgba(0,0,0,0.16)', lip: pt.window.lip }
    : { fill: 'rgba(0,0,0,0.38)', wall: 'rgba(0,0,0,0.85)', shade: 'rgba(0,0,0,0.40)', lip: pt.window.lip };
}
/** The shading under a top wall: three hairlines fading down (no gradient view on this path). */
function WallShade({ r, left = 0, right = 0, width }: { r: Recess; left?: number; right?: number; width?: number }) {
  return (
    <>
      {[0, 1, 2].map((i) => (
        <View key={i} pointerEvents="none" style={{ position: 'absolute', top: i, height: 1, left, ...(width != null ? { width } : { right }),
                                                     backgroundColor: r.shade, opacity: 1 - i * 0.33 }} />
      ))}
    </>
  );
}
function KeyGrid({ items, grid, openId, options, shade, recess, style }: {
  items: { id: string; node: React.ReactNode }[]; grid: KeyGridSize;
  openId?: string | null; options?: React.ReactNode; shade: string; recess?: Recess; style?: object;
}) {
  if (!items.length) return null;
  const rows = gridRows(items, grid.cols);
  const openAt = openId && options ? items.findIndex((it) => it.id === openId) : -1;
  const corners = tabCorners(openAt, grid.cols);
  return (
    <View style={[{ gap: KEY_GAP }, style]}>
      {rows.map((row, r) => {
        const openHere = openAt >= 0 && Math.floor(openAt / grid.cols) === r;
        return (
          <React.Fragment key={row[0].id}>
            <NavRow><View style={{ flexDirection: 'row', gap: KEY_GAP }}>
              {row.map((it, c) => (
                <View key={it.id} style={openHere && c === corners.col
                  ? [kg.tab, { width: grid.keyW + 2 * TAB_PAD, backgroundColor: recess ? recess.fill : shade },
                     recess && [kg.tabWell, { borderColor: recess.wall }]]
                  : [kg.cell, { width: grid.keyW }]}>
                  {openHere && c === corners.col && recess && <WallShade r={recess} />}
                  {it.node}
                </View>
              ))}
            </View></NavRow>
            {openHere && (
              <View style={[kg.panel, { backgroundColor: recess ? recess.fill : shade },
                            recess && [kg.panelWell, { borderColor: recess.wall, borderBottomColor: recess.lip }],
                            corners.left && { borderTopLeftRadius: 0 }, corners.right && { borderTopRightRadius: 0 }]}>
                {recess && (() => {
                  // The tab's opening, from the panel's inner left edge: its column's x (the panel and the tab both
                  // reach TAB_PAD out), less the wall the panel's border already takes.
                  const x = corners.col * (grid.keyW + KEY_GAP), w = grid.keyW + 2 * TAB_PAD;
                  return (
                    <>
                      {x > 1 && <View pointerEvents="none" style={[kg.wallTop, { left: 0, width: x - 1, backgroundColor: recess.wall }]} />}
                      <View pointerEvents="none" style={[kg.wallTop, { left: x + w - 1, right: 0, backgroundColor: recess.wall }]} />
                      {x > 1 && <WallShade r={recess} left={0} width={x - 1} />}
                      <WallShade r={recess} left={x + w - 1} />
                    </>
                  );
                })()}
                {options}
              </View>
            )}
          </React.Fragment>
        );
      })}
    </View>
  );
}
const kg = StyleSheet.create({
  cell:  { flexDirection: 'row' },
  // ★ The tab: the key's own cell grown by TAB_PAD round its top and sides and by the row gap below, so it meets the
  //   panel; the negative margins keep every key where it was (nothing in the row moves when a key opens).
  tab:   { flexDirection: 'row', marginHorizontal: -TAB_PAD, marginTop: -TAB_PAD, marginBottom: -KEY_GAP,
           paddingTop: TAB_PAD, paddingHorizontal: TAB_PAD, paddingBottom: KEY_GAP,
           borderTopLeftRadius: TAB_R, borderTopRightRadius: TAB_R },
  panel: { marginHorizontal: -TAB_PAD, borderRadius: TAB_R, paddingHorizontal: 10, paddingTop: 6, paddingBottom: 10 },
  // The well: walls on the tab's top and sides (its foot is open into the panel); the panel's sides and floor, its top
  // wall drawn either side of the tab (wallTop). A border's width is taken out of the padding, so nothing moves.
  tabWell:   { borderTopWidth: 1, borderLeftWidth: 1, borderRightWidth: 1, paddingTop: TAB_PAD - 1, paddingHorizontal: TAB_PAD - 1,
               overflow: 'hidden' },
  panelWell: { borderLeftWidth: 1, borderRightWidth: 1, borderBottomWidth: 1, paddingHorizontal: 9, paddingBottom: 9,
               overflow: 'hidden' },
  wallTop:   { position: 'absolute', top: 0, height: 1 },
});

/** rgba() of a colour at another alpha — the shade of a key's colour (rgb(), rgba() or #rrggbb). */
function shadeOf(c: string, a: number): string {
  const m = c.match(/rgba?\(\s*([\d.]+)\s*,\s*([\d.]+)\s*,\s*([\d.]+)/);
  if (m) return `rgba(${m[1]},${m[2]},${m[3]},${a})`;
  const h = c.match(/^#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})/i);
  if (h) return `rgba(${parseInt(h[1], 16)},${parseInt(h[2], 16)},${parseInt(h[3], 16)},${a})`;
  return `rgba(255,255,255,${a})`;
}

function SegBtn({ label, active, onPress }: { label: string; active: boolean; onPress: () => void }) {
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  const { focused, viewRef } = useNavButton(onPress);
  const pt = usePopupTheme();
  if (pt.metal) {
    return <PopupKey ref={viewRef as any} label={label} active={active} pip onPress={onPress} focused={focused}
                     height={30} fontSize={10} style={{ flexGrow: 1, minWidth: '18%' }} />;
  }
  return (
    <TouchableOpacity ref={viewRef as any}
      // ★ A selector: the CONTROLS colour on the default chassis (Stuart, 2026-10-12) — it was the decoder green.
      style={[dst.seg, { borderColor: pt.ink.keyBorder },
              active && { borderColor: pt.gold.selBorder, backgroundColor: pt.ink.keyBgAct },
              focused && { borderColor: focusC.ring, borderWidth: 2 }]}
      onPress={onPress} activeOpacity={0.7}>
      <Text style={[dst.segText, { color: active ? pt.gold.sel : pt.ink.key }]}>{label}</Text>
    </TouchableOpacity>
  );
}
function RttySettingsRows({ s, onChange }: { s: RttySettings; onChange: (s: RttySettings) => void }) {
  const presetKey = Object.entries(RTTY_PRESETS).find(([, p]) =>
    p.shift === s.shift && p.baud === s.baud && p.encoding === s.encoding && p.inverted === s.inverted && !!p.auto === !!s.auto
    && (p.stop ?? 1.5) === (s.stop ?? 1.5) && !p.usos === !s.usos)?.[0] ?? '';
  // ★ The full manual spec (utils/rttySpec.ts). A hand-picked value turns AUTO off; under AUTO nothing manual is lit.
  const set = (patch: Partial<RttySettings>) => onChange({ ...s, ...patch, auto: false });
  const man = !s.auto;
  const ascii = s.encoding === 'ASCII', sitor = s.encoding === 'CCIR476';
  return (
    <>
      <SubLabel label="Preset" />
      <OptRow>{([['auto', 'AUTO'], ['ham', 'HAM'], ['weather', 'WX'], ['sitor-b', 'SITOR-B']] as const).map(([k, l]) => (
        <SegBtn key={k} label={l} active={presetKey === k} onPress={() => onChange({ ...RTTY_PRESETS[k] })} />
      ))}</OptRow>
      <SubLabel label="Shift (Hz)" />
      <OptRow>{RTTY_SHIFTS.map(v => (
        <SegBtn key={v} label={String(v)} active={man && s.shift === v} onPress={() => set({ shift: v })} />
      ))}</OptRow>
      <SubLabel label="Baud" />
      {RTTY_BAUD_ROWS.map((row, i) => (
        <OptRow key={i}>{row.map(v => (
          <SegBtn key={v} label={String(v)} active={man && s.baud === v} onPress={() => set({ baud: v })} />
        ))}</OptRow>
      ))}
      <SubLabel label="Encoding" />
      <OptRow>{(['ITA2', 'ASCII', 'CCIR476'] as const).map(v => (
        <SegBtn key={v} label={RTTY_ENCODING_LABELS[v]} active={man && s.encoding === v}
                onPress={() => set({ encoding: v, ...(v === 'ASCII' && (s.stop ?? 1.5) === 1.5 ? { stop: 1 } : {}) })} />
      ))}</OptRow>
      {ascii && (<>
        <SubLabel label="Data bits" />
        <OptRow>{([7, 8] as const).map(v => (
          <SegBtn key={v} label={String(v)} active={man && (s.dataBits ?? 7) === v} onPress={() => set({ dataBits: v })} />
        ))}</OptRow>
        <SubLabel label="Parity" />
        <OptRow>{RTTY_PARITIES.map(([v, l]) => (
          <SegBtn key={v} label={l} active={man && (s.parity ?? 'N') === v} onPress={() => set({ parity: v })} />
        ))}</OptRow>
      </>)}
      {!sitor && (<>
        <SubLabel label="Stop bits" />
        <OptRow>{rttyStops(s.encoding).map(v => (
          <SegBtn key={v} label={String(v)} active={man && (s.stop ?? (ascii ? 1 : 1.5)) === v} onPress={() => set({ stop: v })} />
        ))}</OptRow>
      </>)}
      <OptRow>
        <SegBtn label={s.inverted ? 'INVERT: ON' : 'INVERT: OFF'} active={s.inverted}
                onPress={() => set({ inverted: !s.inverted })} />
      </OptRow>
      {s.encoding === 'ITA2' && (
        <OptRow>
          <SegBtn label={s.usos ? 'UNSHIFT ON SPACE: ON' : 'UNSHIFT ON SPACE: OFF'} active={!!s.usos}
                  onPress={() => set({ usos: !s.usos })} />
        </OptRow>
      )}
    </>
  );
}

/** ★★★ An AUTO decoder's fallback rows (autoModes.ts — RTTY's pattern): AUTO + the server's groups, then the chosen
 *  group's own entries when it has a choice to make. Under AUTO nothing in the second row is drawn or lit. */
function GroupedModeRows({ list, value, first, second, onChange }:
  { list: readonly GroupedMode[]; value: string; first: string; second: string; onChange: (id: string) => void }) {
  if (!list.length) return null;
  const g = groupOfMode(list, value);
  return (
    <>
      <SubLabel label={first} />
      <OptRow>
        <SegBtn label="AUTO" active={!g} onPress={() => onChange('auto')} />
        {modeGroups(list).map((x) => (
          <SegBtn key={x} label={x} active={g === x} onPress={() => onChange(firstOfGroup(list, x))} />
        ))}
      </OptRow>
      {showSecondRow(list, value) && (<>
        <SubLabel label={second} />
        <OptRow>{modesInGroup(list, g).map((m) => (
          <SegBtn key={m.id} label={m.label} active={value === m.id} onPress={() => onChange(m.id)} />
        ))}</OptRow>
      </>)}
    </>
  );
}

/** ★★ V12 beta25 — the DC spike, explained for listeners (the web's mode menu carries the same words). */
export const DC_SPIKE_EXPLAINED =
  'Your radio converts the frequency it is tuned to down to zero hertz (DC). Small imperfections in the radio \u2014 its ' +
  'own oscillator leaking through and tiny offsets in its electronics \u2014 leave a steady level there, which shows as a ' +
  'spike at that exact frequency whatever is on air. It is not a real signal. VibeServer tunes the radio 15 kHz away from ' +
  'what you are listening to, and in free tuning it moves the radio\u2019s centre out of the way if you tune onto the spike.';

interface ModeSelectorProps {
  visible:  boolean;
  current:  Mode;
  /** Gated demodulator list (OWRX reports its own, incl. WFM/digital). When
   *  absent, the default UberSDR MODES are shown. */
  modes?:   { id: string; label: string; a11y?: string; demod?: boolean }[];
  /** ★ V12 FreeDV (VibeServer): while the mode is FreeDV, the manual fallback under AUTO — AUTO and the sub-modes THIS
   *  server runs, `sub` lit as the server reports it. Absent = no row (no dead controls). */
  freedv?: { subs: readonly FreeDvSub[]; sub: FreeDvChoice; onSub: (s: FreeDvChoice) => void;
             sb?: FreeDvSideband; onSb?: (s: FreeDvSideband) => void } | null;
  /** OWRX secondary decoder running on top of the carrier (e.g. 'sstv'/'fax').
   *  Highlighted separately so the carrier demod (`current`) stays lit too. */
  activeDecoder?: string;
  onSelect: (mode: Mode) => void;
  onClose:  () => void;
  /** ★★ V12 beta25: FREE tuning with the red "DC Spike" label on screen (SDRScreen dcSpikeOnScreen) — draws a "WHAT IS THE
   *  DC SPIKE?" key under the Signal ID Wiki key, with a short explanation for listeners. Hidden otherwise (no dead key). */
  dcSpikeOnScreen?: boolean;
  /** ★★ V12 EXPORT FOR ANALYSIS (Stuart 12-11): the key beside SIGNAL ID WIKI — a minute of this signal, a picture of the
   *  view and the settings in a .zip for an AI assistant (SDRScreen startAnalysisExport). Absent = not drawn (no radio that
   *  could give one: not connected, DAB, a whole-radio map mode). */
  onExportAnalysis?: () => void;
  /** ★ V12: the frequency the user SEES (after any converter offset) — opens the decoder panel on its band (HF / VHF / UHF)
   *  and dims the decoders whose usual frequencies are nowhere near it (utils/decoderBands). Dimmed keys stay tappable. */
  dialHz?: number;
  /** ★★★ THE QUICK-ACCESS GAIN SLIDER WAS REMOVED (2026-07-30). It only ever spoke ONE radio's
   *  gain model — the RTL's list of discrete tuner gains — and three are supported: the Airspy HF+
   *  has no variable gain at all (fixed front end, +6 dB preamp, 0-48 dB attenuator in 6 dB steps)
   *  and the SDRplay RSP uses IF gain reduction with an LNA state table. So on two of the three it
   *  was a live-looking control that did nothing, or worse, described the hardware wrongly.
   *  ★★ LocalHardwarePanel already branches on radio.driver and draws the RIGHT control for each —
   *  that is where gain belongs. Stuart: "I would rather a control be removed if it only works in
   *  one scenario than keep it there dead."
   *  If it comes back, it must be per-radio like the panel, not a second copy of the RTL slider. */
  /** Bandwidth (passband) — a demodulator control, so it lives here under the
   *  mode grid. Mirrored sliders around the carrier; SYNC mirrors both edges. */
  filterLow?:    number;
  filterHigh?:   number;
  bwEdgeMax?:    number;   // per-edge half-width cap (Hz) for the active mode
  bwEdgeMin?:    number;   // per-edge half-width floor (Hz) — VibeServer WFM has one
  onFilterBoth?: (low: number, high: number) => void;
  /** ★★ V12 AUTO (bandwidth) — drawn ABOVE SYNC, between the sliders, only when given: SDRScreen gives it only where
   *  the server lists the current mode (hwinfo autoBwModes, bwAuto.ts). Absent = the row exactly as it always was.
   *  While on and cutting, the sliders SHOW AUTO's edges (`state`, display only); a drag is a manual override, so
   *  it turns AUTO off first (docs/v12/AM-SYNC.md §11). */
  autoBw?: { on: boolean; onToggle: (on: boolean) => void; state: BwAutoState | null;
    /** ★★ b101 the drag's "off for this session" — not a press, so not remembered (absent = onToggle(false)). */
    onDragOff?: () => void;
    /** ★★★ b101 (Stuart 12-04) SSB's voice-top edge dragged with AUTO on: AUTO stays on, the new width is its ceiling
     *  (bwAuto.ts dragKeepsAuto) — the screen drops AUTO's old cut from the drawing (ceilingMoved). */
    onCeiling?: () => void };
  // SERVER MAPS (relocated from MenuSheet §4.4). SDRScreen computes the guard
  // (UberSDR feeds only — hidden for OWRX/Kiwi/local); we just render the buttons.
  showServerMaps?: boolean;
  onServerMap?:    (kind: 'hfdl' | 'digi' | 'cw') => void;
  /** ★ V12 server maps this receiver cannot fill (a VibeServer without "hfdl": true has no HFDL to map) — not drawn. */
  serverMapHide?:  ReadonlyArray<'hfdl' | 'digi' | 'cw'>;

  // CLIENT DECODERS (relocated from MenuSheet §4.3). null = don't show (OWRX, or
  // landscape on a non-tablet where the settings callout has no room). SDRScreen bundles
  // the state so the interface stays small.
  decoderControls?: {
    decMode: string | null; decOn: boolean; isLocal: boolean;
    onDecToggle: (m: DecId) => void;
    /** ★ ADVANCED RDS is NOT a DecoderClient decoder — it is a server-side analyser switched
     *  by one control message, so it deliberately does not join the DecId union. It sits in
     *  this row because that is where a user looks for "show me more about this signal",
     *  and it appears only on a VibeServer in WFM, where it is the only place it means
     *  anything. Offering a dead button elsewhere reads as broken support, not as
     *  "unavailable here". */
    advRdsAvail?: boolean; advRdsOn?: boolean; onAdvRds?: () => void;
    /** ★★★ DAB, and it belongs beside the decoders rather than in the mode grid. It is not a
     *  demodulator you point at a frequency: the SERVER retunes to a block, sets its own sample
     *  rate and refuses tune and zoom for as long as it runs. Offered only when the server says it
     *  can — a receiver locked to FM, or held below 2.048 MS/s, never draws it (AGENTS.md: a
     *  control that is visible and refused reads as a broken feature, not a blocked one).
     *  ★ PRESSING IT WHILE IT IS ON LEAVES DAB. Stuart, 2026-09-08: pressing DAB again "deactivates
     *  DAB fully rather than restore the box" — which is correct for THIS button; it is the
     *  decoder box's own X that was conflating the window with the mode. */
    dabAvail?: boolean; dabOn?: boolean; onDab?: () => void;
    /** ★★ V12 ADS-B, beside DAB and for the same reasons (a whole-radio mode, not a demodulator). Unlike DAB a
     *  refusal is DRAWN: `adsbWhy` set = the key is dimmed, the reason is printed under the row, and a press
     *  explains (SDRScreen) — a hidden or silently-greyed key reads as a missing feature. adsbAvail false = an
     *  older server with no word on ADS-B: no key. */
    adsbAvail?: boolean; adsbWhy?: string; adsbOn?: boolean; onAdsb?: () => void;
    /** ★★ V12 THE GALLERY — what a VibeServer's decoders heard (GalleryOverlay). Only on a VibeServer. */
    galleryAvail?: boolean; onGallery?: () => void;
    /** ★★★ V12 the server's DX LOG (its idle DX scanner), drawn beside GALLERY — only where hwinfo offers it. */
    dxLogAvail?: boolean; onDxLog?: () => void;
    /** ★★★ V12 beta90 VIEWS' map keys (Stuart, 2026-11-21): AVIATION (every aircraft source on the ADS-B map) and SHIPPING
     *  (AIS, DSC, NAVTEX) — each only where this server has something for it (no dead keys). */
    avMapAvail?: boolean; onAvMap?: () => void;
    /** ★★★ beta96 MENU CONSOLIDATION (Stuart 11-26): ONE AIR & SEA LIVE key for every air / sea whole-radio mode (ADS-B, the
     *  DATALINK, AIS, MARITIME, NDB, VOR MAP, SONDES — the map's TUNE chip switches between them), and VIEWS' AIR & SEA beside
     *  GALLERY (the map as a viewer). Given = the separate keys are not passed (SDRScreen). */
    airSeaAvail?: boolean; airSeaOn?: boolean; onAirSea?: () => void;
    airSeaViewAvail?: boolean; onAirSeaView?: () => void;
    shipMapAvail?: boolean; onShipMap?: () => void;
    /** ★★ V12 CW — a VibeServer's own decoder: ONE SIGNAL (the passband) or SKIMMER (a 24/48/96 kHz segment centred on
     *  the dial). Only where the server's vibeserver.json says `"cw": true`; its settings drop in under the row. */
    /** ★★ V12 ISM — the same kind of key as ADS-B (a whole-radio mode) and the same three states: absent (`ismAvail`
     *  false — an HF+ reaches no band), dimmed with the server's reason under the row (`ismWhy`), live. */
    ismAvail?: boolean; ismWhy?: string; ismOn?: boolean; onIsm?: () => void;
    /** ★★ V12 NDB — the same kind of key again (a whole-radio mode whose screen is a map): absent where the radio reaches
     *  no LF (an RTL without direct sampling, a HackRF, an R2, an Icom), dimmed with the server's reason, live. */
    ndbAvail?: boolean; ndbWhy?: string; ndbOn?: boolean; onNdb?: () => void;
    /** ★★ V12 AIS — ISM's kind of key, beside it, and the same three states: absent (`aisAvail` false — the radio cannot
     *  reach 162 MHz, an Icom; or Apple TV, which has no map — the HF+ is offered it since 2026-11-24), dimmed with the server's reason (`aisWhy`), live. */
    aisAvail?: boolean; aisWhy?: string; aisOn?: boolean; onAis?: () => void;
    /** ★★★ beta96 MARITIME — AIS + DSC channel 70 from one wide capture: drawn only where the server offers it (`marAvail`). */
    marAvail?: boolean; marOn?: boolean; onMar?: () => void;
    /** ★★ V12 AIRCRAFT DATALINK (ACARS / VDL2) — AIS's three states: absent (no band reachable), dimmed with the reason, live. */
    avdataAvail?: boolean; avdataWhy?: string; avdataOn?: boolean; onAvdata?: () => void;
    /** ★★ V12 RADIOSONDES (RS41) — the same three states: absent (no 400 MHz reach), dimmed with the reason, live. */
    sondesAvail?: boolean; sondesWhy?: string; sondesOn?: boolean; onSondes?: () => void;
    /** ★ V12 the VOR / ILS map (docs/v12/VOR-MAP.md) — NDB's key beside it: absent where the radio cannot tune 108–118 MHz. */
    vormapAvail?: boolean; vormapWhy?: string; vormapOn?: boolean; onVormap?: () => void;
    /** ★★ V12 SATELLITES — opens the satellites box (not a whole-radio mode): absent (no listed downlink in reach), dimmed
     *  with the reason (no orbit data / location / time yet), lit while a Doppler lock runs. */
    satAvail?: boolean; satWhy?: string; satOn?: boolean; onSat?: () => void;
    /** ★★ V12 APRS — a VibeServer's own packet decoder, only where vibeserver.json says `"aprs": true`. Its settings:
     *  PACKET VHF 1200 / HF 300, a TUNE key (the region's channel `aprsHz` in NFM, or 10.1476 USB) and the hint. */
    aprsAvail?: boolean; aprsBaud?: AprsBaud; aprsHz?: number;
    onAprsBaud?: (b: AprsBaud) => void; onAprsTune?: () => void;
    /** ★ V12 the packet decoder's choices (packet.ts): drawn from the server's capability; a greyed one says why. */
    packetCaps?: PacketCaps; packetMode?: PacketMode; pktFx25?: boolean; pktIl2p?: boolean;
    onPacketMode?: (m: PacketMode) => void; onPacketFec?: (fx25: boolean, il2p: boolean) => void;
    /** ★★ V12 THE SCANNER — a decoder-box item (docs/v12/SCANNER.md). Absent (not greyed) where scanPolicy says no: FM-DX,
     *  a VibeServer with one shared dial. `onlyScanner`: a backend with no client decoders of ours (OpenWebRX — its own
     *  decoders are demodulators in this sheet) draws the row with the scanner alone. */
    scanAvail?: boolean; scanOn?: boolean; onScan?: () => void; onlyScanner?: boolean;
    /** ★★ V12 false = no SKIMMER view (an Icom: one demodulated audio channel) — the CW / PSK VIEW rows are not drawn. */
    skimAvail?: boolean;
    cwAvail?: boolean; cwSkim?: boolean; cwWidth?: number;
    onCwView?: (skim: boolean) => void; onCwWidth?: (w: number) => void;
    /** ★★ V12 PSK31/63 — CW's two views (ONE SIGNAL / SKIMMER over 6/12/24 kHz), only where `"psk": true`. */
    pskAvail?: boolean; pskSkim?: boolean; pskWidth?: number;
    onPskView?: (skim: boolean) => void; onPskWidth?: (w: number) => void;
    /** ★★ V12 the RTTY skimmer — RTTY's VIEW (ONE SIGNAL / SKIMMER over 24/48/96 kHz), only where `"rttyskim": true`. */
    rttySkimAvail?: boolean; rttySkim?: boolean; rttyWidth?: number;
    onRttyView?: (skim: boolean) => void; onRttyWidth?: (w: number) => void;
    /** ★★ V12 beta90 the skimmers' BAND row (CW / PSK / RTTY, SKIMMER view): the bands whose window this radio can tune at
     *  this width (utils/skimBands — the server's segments), and the tune a pick makes (segment bottom + width / 2). */
    skimBandsFor?: (kind: SkimKind, width: number) => { band: SkimBand; points: SkimPoint[] }[];
    onSkimBand?: (hz: number) => void;
    /** ★★ V12 JTTY — only where `"jtty": true`; its settings are the announced calling frequencies THIS radio reaches. */
    jttyAvail?: boolean; jttyDials?: Array<{ hz: number; label: string }>; onJttyDial?: (hz: number) => void;
    /** ★★ V12 NCDXF beacons — only where `"ncdxf"` is offered; its settings are the beacon frequencies THIS radio reaches. */
    ncdxfAvail?: boolean; ncdxfBands?: Array<{ hz: number; label: string }>; onNcdxfBand?: (hz: number) => void;
    /** ★★ V12 NCDXF FOLLOW — the listener's OWN dial hops with one beacon up the bands. Null on a shared dial (never there:
     *  the shared-dial contract) or where the radio reaches none of the five. */
    ncdxfFollow?: { on: boolean; call: string; onToggle: () => void; onStep: (d: 1 | -1) => void } | null;
    /** ★★ V12 balloons — only where `"balloon"` is offered; its settings are AUTO and the manual pins under it. */
    balloonAvail?: boolean; balloonSettings?: BalloonSettings; onBalloonSettings?: (s: BalloonSettings) => void;
    /** ★★ V12 DTMF + 5-tone — only where `"tones"` is offered; DTMF / 5-TONE each on or off, and the 5-tone STANDARD (AUTO,
     *  with one table pinned under it). What is SHOWN is the server's rule (digits on the amateur bands only). */
    tonesAvail?: boolean; tonesSettings?: TonesOptions; onTonesSettings?: (s: TonesOptions) => void;
    /** ★★ V12 VOR / ILS and 406 MHz beacons — only where `"vor"` / `"sarsat"` is offered (greyed with why off their
     *  frequencies). No settings: AUTO (the channel says VOR, localiser or glideslope); the hint under the key. */
    vorAvail?: boolean; sarsatAvail?: boolean;
    /** ★★ V12 DSC — only where `"dsc": true`; its settings are the DSC channels THIS radio reaches: `dscChans` the distress
     *  set, `dscRoutine` the routine channels (ITU-R M.541) of the band the dial is on, named `dscBandLabel`. */
    dscAvail?: boolean; dscChans?: Array<{ hz: number; label: string; vhf: boolean }>;
    dscRoutine?: Array<{ hz: number; label: string; vhf: boolean }>; dscBandLabel?: string;
    onDscChan?: (ch: { hz: number; label: string; vhf: boolean }) => void;
    /** ★★ V12 SITOR-A — only where `"sitora": true` (the maritime ARQ teleprinter, both stations of a link). */
    sitoraAvail?: boolean;
    /** ★★ V12 EAS / SAME — only where `"same": true` (US alert headers: NOAA Weather Radio and EAS broadcasts). */
    sameAvail?: boolean;
    /** ★★ V12 SELCAL — only where `"selcal": true` (the aeronautical selective call, ICAO's 32 tones). */
    selcalAvail?: boolean;
    /** ★★ V12 2G HF ALE — only where `"ale": true` (or greyed with `aleWhy` off HF). */
    aleAvail?: boolean;
    /** ★★★ V12 DECODER REACH (2026-11-03, vibe_decoder_reach.h): a fixed-frequency decoder this radio CANNOT TUNE (a locked
     *  range, the driver's coverage) — the server's `<id>Why`. Its key is drawn GREYED, never hidden and never live: a press
     *  (touch, pad, keyboard) says why through `onDecWhy` instead of starting it. */
    decWhy?: Partial<Record<string, string>>;
    onDecWhy?: (label: string, why: string) => void;
    /** ★★ V12 FELD HELL — only where `"hell": true` (drawn by the server, read by eye: the picture box). */
    hellAvail?: boolean;
    /** ★★ V12 MFSK / OLIVIA / THOR — a family is offered where the server lists it (`<family>Modes`, AUTO first: its keys). */
    tmModes?: Partial<Record<TextFamily, TextMode[]>>; tmMode?: Record<TextFamily, string>; onTextMode?: (f: TextFamily, id: string) => void;
    /** ★★★ V12 PAGING — ANDROID LOCAL HARDWARE ONLY (the phone's own radio, in this app; the server offers it nowhere else).
     *  Its settings: one key per `pagingModes` entry — the server's data, AUTO first — so FLEX later needs no change here. */
    pagingAvail?: boolean; pagingModes?: PagingMode[]; pagingMode?: string; onPagingMode?: (id: string) => void;
    /** The dial now — lights the JTTY band / DSC channel key the radio is on. */
    tunedHz?: number;
    /** ★★★ THE SLUGS THIS RECEIVER PUBLISHES (`/api/extensions`), or null for "never asked".
     *  A decoder the server does not run is a DEAD CONTROL — it presses, and nothing happens. So
     *  the row is filtered to what is actually there. null offers everything, because a failed
     *  fetch is not evidence of absence. */
    serverExtensions?: string[] | null;
    rttySettings?: RttySettings; onRttySettings?: (s: RttySettings) => void;
    /** '' / 'auto' = choose from the tuned frequency. Anything else forces that station. */
    timeStation?: string; onTimeStation?: (s: string) => void;
    /** ★ V12 2026-11-16 this server's TIME decoder reads TDF (ALS162) — its station is offered only then. */
    timeTdf?: boolean;
    wefaxLpm?: number; onWefaxLpm?: (v: number) => void;
  } | null;
  // OWRX MAP + FILES pages (relocated from MenuSheet OPENWEBRX section) — same
  // "what's on this signal" family. null = not OWRX.
  owrxPages?: { onMap: () => void; onFiles: () => void } | null;
  // SERVER EXTENSIONS / DECODED SPOTS (relocated from MenuSheet §4.3). null = don't show.
  /** ★★★ WHAT THE OWNER SWITCHED OFF (the server's `blocked` list, lower-case ids). Applies to
   *  the decoders and the spots exactly as SDRScreen already applies it to the demodulators: a
   *  blocked decoder is not drawn, not drawn-and-refused. 'spots' covers digital spots AND the
   *  map — the map is nothing without the spots. And when the CLIENT DECODERS section would hold
   *  nothing but DAB, DAB moves up into the demodulator grid instead of sitting alone under its
   *  own heading (Stuart, 2026-09-17: "when only one button is left simply move it to the
   *  demodulators tab"). */
  blocked?: Set<string>;
  /** ★★★ TRANSCRIBE (V12) — ON-DEVICE speech-to-text + translation of the audio we play. Client-side, so it is
   *  offered on EVERY backend (OWRX too, where decoderControls is null); null = this device cannot run it, and then
   *  no key is drawn. It sits with the decoders and opens the standard decoder box. Not UberSDR's STT. */
  transcribeControls?: {
    active: boolean; selected: boolean; onToggle: () => void;
    /** 'auto' or a locale id; the offered rows are AUTO + the common languages the device actually has. */
    language: string; languages: { code: string; id: string; name: string; installed?: boolean }[]; onLanguage: (id: string) => void;
    /** DOWNLOAD… — fetch a language for AUTO without listening (Stuart, 10-15). The id being fetched, and the last word.
     *  The caller confirms first (size + where it is saved). */
    onDownload?: (id: string) => void; downloading?: string; downloadNote?: string;
    /** ★ AUTO's PREFERRED languages, in order (codes) — the numbered ★. Absent = no ★ drawn. At most `preferredMax`. */
    preferred?: string[]; onPreferred?: (code: string) => void; preferredMax?: number;
    /** iOS: a ★ on a language that is not on the device GETs it (after the same confirm) and keeps it there. Without
     *  this (Android) the ★ is only drawn on languages already ON PHONE. */
    starGets?: boolean;
    /** ⚠ The SDR's local language is not on this device: its code and the line to show (Stuart, 2026-10-17). */
    missing?: { code: string; text: string } | null;
    /** Android 13: AUTO is ONE likely language, not a detection — its name and why ("Portuguese (the SDR's local
     *  language)"); the key reads LIKELY · … instead of claiming to detect. */
    likely?: string;
    /** TRANSLATE TO's list, ONE ROW PER LANGUAGE (translateTargets.ts; the phone's row first) — `ids` are the variants
     *  folded into the row. Absent: the phone's language and English. */
    translateLanguages?: { id: string; name: string; installed?: boolean; ids?: string[] }[];
    /** The language being heard right now ('' when not running) — shown on the AUTO key as AUTO · MANDARIN. */
    heard?: string;
    /** iOS: AUTO only compares languages already on the phone — say so, or a new language looks unsupported. */
    autoNote?: string;
    /** Android 12: no AUTO row — nothing can detect the language there (TranscribeCaps.chooseOnly). */
    chooseOnly?: boolean;
    /** Translation target ('' = off) and the phone's language, the one target offered beside OFF / EN. */
    translateTo: string; deviceLanguage: string; onTranslateTo: (code: string) => void;
  } | null;
  /** ★★★ Held back by ask-before-tuning (or an owner's scan): the keys that change the room are drawn dimmed (Stuart,
   *  2026-11-27: "we want to prevent decoder/demodulator changing but still need access to the maps/gallery"). */
  askLocked?: boolean;
  spotsControls?: {
    label: string; spotsKind: string | null;
    onSpotsToggle: (k: 'digi' | 'cw') => void; onSpotsMap?: () => void;
    /** ★★ V12 BAND (docs/v12/DIGITAL-SPOTS.md): absent = no key (no band reachable, or an older server); `ok` false =
     *  drawn dimmed with the server's reason under the row (a press explains). `singleOn`: DIGITAL SPOTS is Single now. */
    band?: { ok: boolean; on: boolean; hint: string; onPress: () => void };
    singleOn?: boolean;
    showCwStt: boolean; showMap: boolean;
    /** ★★ V12 beta90 the MAP key's legend — 'DIGI MODES' on a VibeServer (its station store + APRS), 'MAP' elsewhere. */
    mapLabel?: string;
    sttActive: boolean; sttSelected: boolean; onSttToggle: () => void;
  } | null;
}

export default function ModeSelector({ visible, current, modes, activeDecoder, onSelect, onClose, freedv,
  filterLow: ownLow = 0, filterHigh: ownHigh = 0, bwEdgeMax = 6000, bwEdgeMin = 0, onFilterBoth, autoBw,
  showServerMaps = false, onServerMap, serverMapHide, owrxPages,
  decoderControls, spotsControls, transcribeControls, blocked, dcSpikeOnScreen = false, dialHz, askLocked = false, onExportAnalysis }: ModeSelectorProps) {
  /* ★★★ HELD BACK BY ASK-BEFORE-TUNING (or an owner's scan): what changes the room — the demodulators, the width, the
   *  whole-radio keys, every decoder and its options, the spots — is DIMMED, locked and never missing; SDRScreen's gate
   *  (askLockCtl) makes a press nudge. The VIEWS (GALLERY, the maps, the DX LOG), the band tabs and the links stay lit. */
  const lockDim = askLocked ? st.askDim : null;
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  const [dcInfoOpen, setDcInfoOpen] = useState(false);   // ★ V12 beta25 — the DC spike's explanation, opened by its key
  const [cwGuideOpen, setCwGuideOpen] = useState(false);   // ★ V12 — the CW terms guide (CwTermsGuide), over this sheet
  useEffect(() => { if (!visible) setCwGuideOpen(false); }, [visible]);   // ★ a sheet opened again opens without it
  const isBlocked = (id: string) => !!blocked && blocked.has(id);
  /* The client decoders this receiver both runs and allows — the same filter the row applies. */
  const clientDecs = (['rtty', 'navtex', 'wefax', 'sstv', 'time'] as DecId[]).filter(k => {
    if (isBlocked(k) || decoderControls?.onlyScanner) return false;
    const ext = decoderControls?.serverExtensions;
    if (!ext || !ext.length) return true;
    const slug = k === 'rtty' ? 'fsk' : k === 'time' ? 'clock' : k;
    return ext.includes(slug);
  });
  const advRdsShown = !!decoderControls?.advRdsAvail && !isBlocked('rds');
  const cwShown = !!decoderControls?.cwAvail && !isBlocked('cw');
  // ★ V12 the server's own PSK / JTTY / DSC — each only where this radio's vibeserver.json names it, and not blocked
  const pskShown = !!decoderControls?.pskAvail && !isBlocked('psk');
  const jttyShown = !!decoderControls?.jttyAvail && !isBlocked('jtty');
  const ncdxfShown = !!decoderControls?.ncdxfAvail && !isBlocked('ncdxf');   // ★ V12 NCDXF beacons
  const balloonShown = !!decoderControls?.balloonAvail && !isBlocked('balloon');   // ★ V12 balloons
  const tonesShown = !!decoderControls?.tonesAvail && !isBlocked('tones');   // ★ V12 DTMF + 5-tone
  /* ★★★ beta98 no satellite decoder has a key here (METEOR LRPT, FUNcube, ORBCOMM, the transponder finder — services/satDecoders.ts):
   *  SATELLITES is the one-stop shop (Stuart 11-28). */
  const vorShown = !!decoderControls?.vorAvail && !isBlocked('vor');         // ★ V12 VOR / ILS
  const sarsatShown = !!decoderControls?.sarsatAvail && !isBlocked('sarsat'); // ★ V12 406 MHz beacons
  const dscShown = !!decoderControls?.dscAvail && !isBlocked('dsc');
  const sitoraShown = !!decoderControls?.sitoraAvail && !isBlocked('sitora');   // ★ V12 SITOR-A
  const sameShown = !!decoderControls?.sameAvail && !isBlocked('same');   // ★ V12 EAS / SAME
  const selcalShown = !!decoderControls?.selcalAvail && !isBlocked('selcal');   // ★ V12 SELCAL
  const aleShown = !!decoderControls?.aleAvail && !isBlocked('ale');   // ★ V12 2G HF ALE
  const hellShown = !!decoderControls?.hellAvail && !isBlocked('hell');   // ★ V12 FELD HELL
  const pagingShown = !!decoderControls?.pagingAvail;   // ★ V12 PAGING — the caller's gate is the whole rule (the server's per-socket offer; no offer = no key, no trace)
  const aprsShown = !!decoderControls?.aprsAvail && !isBlocked('aprs');   // ★ V12 APRS
  const tmShown = (f: TextFamily) => !!decoderControls?.tmModes?.[f] && !isBlocked(f);   // ★ V12 MFSK (with OLIVIA, CONTESTIA, THOR)
  const srvDecShown = cwShown || pskShown || jttyShown || ncdxfShown || balloonShown || tonesShown || vorShown || sarsatShown || dscShown || sitoraShown || sameShown || selcalShown || aleShown || hellShown || pagingShown || aprsShown
    || tmShown('mfsk');
  const spotsShown = !!spotsControls && !isBlocked('spots');
  /* ★ DAB is the lone survivor: nothing else to decode, no spots section either — so the
   *  decoders section is dropped and DAB is drawn with the demodulators. */
  /* ★ ADS-B is the same kind of key as DAB, so it goes wherever DAB goes — together in the grid, or together in
   *  the decoders row. */
  /* ★ (2026-10-27) SDRScreen no longer passes a REFUSED whole-radio key as available (Stuart: "those dead buttons can be
   *  hidden"), so the dimmed-with-reason drawing below is reached only by a caller that still asks for it. */
  const adsbShown = !!decoderControls?.adsbAvail;
  const ismShown = !!decoderControls?.ismAvail && !isBlocked('ism');
  const ndbShown = !!decoderControls?.ndbAvail && !isBlocked('ndb');   // ★ V12 NDB
  const aisShown = !!decoderControls?.aisAvail && !isBlocked('ais');   // ★ V12 AIS
  const marShown = aisShown && !!decoderControls?.marAvail && !isBlocked('dsc');   // ★★★ beta96 MARITIME (AIS + DSC)
  const avShown = !!decoderControls?.avdataAvail && !isBlocked('avdata');   // ★ V12 Aircraft datalink
  const sdShown = !!decoderControls?.sondesAvail && !isBlocked('sondes');   // ★ V12 radiosondes
  const vmShown = !!decoderControls?.vormapAvail && !isBlocked('vormap');   // ★ V12 the VOR / ILS map
  const scanShown = !!decoderControls?.scanAvail && !isBlocked('scanner');
  const airSeaShown = !!decoderControls?.airSeaAvail && !!decoderControls.onAirSea;   // ★★★ beta96 AIR & SEA LIVE
  const wholeAvail = !!decoderControls?.dabAvail || airSeaShown || adsbShown || ismShown || ndbShown || aisShown || avShown || sdShown;
  const dabInGrid = wholeAvail && clientDecs.length === 0 && !advRdsShown && !spotsShown && !srvDecShown && !scanShown;
  const decSectionShown = !!decoderControls && !dabInGrid
    && (clientDecs.length > 0 || advRdsShown || wholeAvail || srvDecShown || scanShown || spotsShown);
  /* ★★ V12 DIGITAL SPOTS and the HFDL map join the band groups (Amateur / Aviation) wherever the decoder section is drawn;
   *  the spots section keeps its other keys (BAND, CW SPOTS, STT, MAP), the server maps their DIGITAL and CW. */
  const spotsInBands = decSectionShown && spotsShown;
  const bandInWhole = spotsInBands && !!spotsControls?.band;   // ★ SPOTS: BAND in TUNES THE RADIO ITSELF
  const hfdlInBands = decSectionShown && showServerMaps && !!onServerMap && !serverMapHide?.includes('hfdl');
  const { theme: theme0 } = useTheme();
  const surf = usePopupSurface();
  const pt = usePopupTheme();
  const sheetDrag = useSheetDrag(onClose);   // ★ the grab handle drags the sheet closed (PopupShell)
  /* ★★ THE DEFAULT SKIN FOLLOWS THE USER'S COLOURS (Stuart, 2026-10-12: "yes colours apply everywhere including
   *  directory if possible"): the legacy theme's button / section colours are swapped for the popup tokens —
   *  keys and selectors in the CONTROLS colour, section heads in the TEXT colour. Silver / black keep `theme0`
   *  exactly (they draw MetalKey / engraved text and already follow the rule).
   *  ★ A RUNNING decoder (and DAB / ADV RDS / spots / STT on) keeps its own colour: it is the "live" meaning
   *  the VTS green stands for — `dec` = the selected-item meaning, green, or white on green / teal text. */
  const t = useMemo(() => pt.metal ? theme0 : {
    ...theme0,
    barBorder: pt.ink.border, btnBorder: pt.ink.keyBorder, btnActiveBg: pt.ink.keyBgAct,
    btnActiveBdr: pt.gold.selBorder, btnActiveText: pt.gold.sel, btnText: pt.ink.key, sectionColor: pt.ink.section,
  }, [theme0, pt]);
  const dec   = pt.metal ? DEC_COL : pt.ink.selected;
  const decBg = pt.metal ? 'rgba(80,220,100,0.14)' : pt.ink.selectedBg;
  const bwFill = pt.metal ? BW_GOLD : pt.gold.fill;
  const bwRest = pt.metal ? BW_MUTED : pt.ink.keyBorder;
  const metalFrame = usePopupFrame(16, true);
  /** Section headers: engraved into the plate on silver / black (§10.3). */
  const secLbl = pt.metal ? { ...engraveText(pt), fontWeight: '700' as const } : { color: t.sectionColor, fontFamily: t.font };
  const rule = { borderTopColor: pt.metal ? pt.rule : pt.ink.divider };
  const { height: winH, width: winW } = useWindowDimensions();
  /* ★★ "ADV RDS" (as the web's key has always said). It was ADVANCED RDS where the button spanned a whole row (Stuart,
   *  2026-07-28); since every key is ONE size (utils/decoderKeyGrid), the full legend was the widest on the panel and held
   *  every phone to two keys a row (2026-10-29: "DIGI SPOTS" so phones fit three — ADVANCED RDS was as wide as DIGITAL SPOTS). */
  const advRdsLabel = 'ADV RDS';
  const txShown = !!transcribeControls && !isBlocked('transcribe');
  /* ★★ THE SERVER'S OWN MAPS (an UberSDR's HFDL / digital spots / CW spots) are VIEWS like any other (Stuart,
   *  2026-10-29) — HFDL only where it is not already in HF Aviation. */
  const serverMapKeys = showServerMaps && onServerMap
    ? SERVER_MAPS.filter((m) => !(m.kind === 'hfdl' && hfdlInBands) && !serverMapHide?.includes(m.kind)) : [];
  /* ★★★ ONE KEY SIZE FOR THE WHOLE PANEL (Stuart, 2026-10-29 — utils/decoderKeyGrid). Every key the DECODERS, VIEWS and
   *  spots sections can draw (every band tab's too, so switching tabs never resizes them) is listed with its legend; the
   *  legends are MEASURED in the keys' own font (the hidden row below) and the panel's own width is measured where it is
   *  drawn — never the device. Until both are in, an estimate from the window keeps the first frame close. */
  const legendSpecs: Array<{ label: string; icon: string | null }> = [];
  const addLegend = (label: string, icon: string | null = null) => {
    if (!legendSpecs.some((l) => l.label === label)) legendSpecs.push({ label, icon: icon && modeIconFor(icon) ? icon : null });
  };
  if (decSectionShown && decoderControls) {
    if (airSeaShown) addLegend('AIR & SEA LIVE', 'adsb');
    if (adsbShown) addLegend('ADS-B', 'adsb');
    if (aisShown) addLegend('AIS', 'ais');
    if (avShown) addLegend('DATALINK', 'acars');
    if (sdShown) addLegend('SONDES', 'sondes');
    if (vmShown) addLegend('VOR MAP', 'vormap');
    if (decoderControls.satAvail) addLegend('SATELLITE', 'sat');   // ★★★ V12 SATELLITE (a whole-radio mode)
    if (decoderControls.dabAvail) addLegend('DAB', 'dab');
    if (ismShown) addLegend('ISM', 'ism');
    if (ndbShown) addLegend('NDB', 'ndb');
    if (bandInWhole) addLegend(BAND_LEGEND, 'spotsband');
    for (const k of clientDecs) addLegend(k.toUpperCase(), k);
    if (cwShown) addLegend('CW', 'cw');
    if (pskShown) addLegend('PSK', 'psk');
    if (jttyShown) addLegend('JTTY', 'jtty');
    if (ncdxfShown) addLegend('BEACONS', 'ncdxf');
    if (balloonShown) addLegend('BALLOONS', 'balloon');
    if (tonesShown) addLegend('DTMF / 5-TONE', 'tones');
    if (vorShown) addLegend('VOR / ILS', 'vor');
    if (sarsatShown) addLegend('406 BEACONS', 'sarsat');
    if (dscShown) addLegend('DSC', 'dsc');
    if (aprsShown) addLegend('APRS', 'aprs');
    if (advRdsShown) addLegend(advRdsLabel, 'rds');
    if (spotsInBands) addLegend(SPOTS_LEGEND, 'spots');
    if (hfdlInBands) addLegend('HFDL MAP', 'hfdl');
    if (scanShown) addLegend('SCANNER');
  }
  if (spotsShown && spotsControls?.showMap) addLegend(spotsControls.mapLabel || 'MAP', 'map');
  if (decoderControls?.airSeaViewAvail) addLegend('AIR & SEA', 'adsb');   // ★★★ beta96 VIEWS' AIR & SEA (the viewer)
  if (decoderControls?.avMapAvail) addLegend('AVIATION', 'acars');   // ★ beta90 VIEWS' three map keys
  if (decoderControls?.shipMapAvail) addLegend('SHIPPING', 'ais');
  if (owrxPages) { addLegend('MAP', 'map'); addLegend('FILES', 'files'); }
  for (const m of serverMapKeys) addLegend(m.label, m.icon);
  if (decoderControls?.galleryAvail) addLegend('GALLERY');
  if (decoderControls?.dxLogAvail) addLegend('DX LOG');
  if (txShown) addLegend(TX_SHORT);   // ★ the grid is sized by the SHORT legend — TRANSCRIBE fits itself in (txFit)
  if (spotsShown && spotsControls) {
    if (!spotsInBands) addLegend(spotsControls.band ? 'SPOTS: SINGLE' : SPOTS_LEGEND, 'spots');
    if (spotsControls.band && !bandInWhole) addLegend(BAND_LEGEND, 'spotsband');
    if (spotsControls.showCwStt) { addLegend('CW SPOTS', 'cw'); addLegend('STT'); }
  }
  const keyFont = pt.metal
    ? { fontFamily: POPUP_FONT, fontSize: 12, fontWeight: '700' as const, letterSpacing: 1 }
    : { fontFamily: t.font, fontSize: 13 };
  const fontSig = `${keyFont.fontFamily}/${keyFont.fontSize}/${pt.metal ? 1 : 0}`;
  const [legendW, setLegendW] = useState<Record<string, number>>({});
  const [panelW, setPanelW] = useState(0);
  const onPanelLayout = (e: { nativeEvent: { layout: { width: number } } }) => {
    const w = Math.round(e.nativeEvent.layout.width);
    if (w > 0) setPanelW((p) => (p === w ? p : w));
  };
  const legends: KeyLegend[] = legendSpecs.map((l) => ({
    w: legendW[`${fontSig}|${l.label}`] ?? l.label.length * keyFont.fontSize * 0.72 + l.label.length * (pt.metal ? 1 : 0),
    icon: !!l.icon,
  }));
  const keyGrid = decoderKeyGrid(legends, panelW || Math.min(winW, SHEET_MAX_W) - 32, {
    gap: KEY_GAP, padX: pt.metal ? 9 : 5, iconW: 13, iconGap: pt.metal ? 5 : 4, slack: 6, maxCols: 5,
  });
  /* ★★ TRANSCRIBE IN FULL WHERE THE KEY HAS ROOM (Stuart, 2026-10-30: "looks like it has the room to say transcribe if we
   *  lowered the font a little and allowed the word to be a little wider in the button"). The keys stay the size the
   *  other legends set (T'SCRIBE is what sizes them); the full word is drawn a little smaller with tighter letter-spacing
   *  when that fits the key's inside, down to 3/4 of the keys' font — below that (the narrowest phones) T'SCRIBE. */
  const txFit = (() => {
    const fs = keyFont.fontSize, ls = pt.metal ? 1 : 0, tight = pt.metal ? 0.5 : 0;
    const full = legendW[`${fontSig}|${TX_FULL}`];
    const room = keyGrid.keyW - 2 * (pt.metal ? 9 : 5) - 4;
    if (!txShown || !full || !(room > 0)) return { label: TX_SHORT, fontSize: fs, letterSpacing: undefined as number | undefined };
    const glyphs = full - TX_FULL.length * ls;                       // the measured width less its letter-spacing
    const scale = Math.min(1, (room - TX_FULL.length * tight) / glyphs);
    return scale >= 0.75
      ? { label: TX_FULL, fontSize: Math.floor(fs * scale * 2) / 2, letterSpacing: scale < 1 ? tight : undefined }
      : { label: TX_SHORT, fontSize: fs, letterSpacing: undefined };
  })();
  /** The hidden row the legends are measured in — the keys' own font, never drawn. */
  const legendMeasurer = (
    <View pointerEvents="none" style={st.measure} accessibilityElementsHidden importantForAccessibility="no-hide-descendants">
      {[...legendSpecs, ...(txShown ? [{ label: TX_FULL, icon: null }] : [])].map((l) => {
        const k = `${fontSig}|${l.label}`;
        return (
          <Text key={k} numberOfLines={1} style={keyFont}
                onLayout={(e) => { const w = Math.ceil(e.nativeEvent.layout.width); setLegendW((p) => (p[k] === w ? p : { ...p, [k]: w })); }}>
            {l.label}
          </Text>
        );
      })}
    </View>
  );
  /** ★ V12 mode icons: on the narrowest panels the glyph goes ABOVE the label (the key grid decides — beside it, the
   *  widest legend would leave fewer than two keys a row). */
  const stackIco = keyGrid.stack;
  const icoPad = stackIco ? 4 : 10;
  /** ★ The shade an open key's tab and options share — the key's own colour: the selected-item meaning on the default
   *  chassis (a running decoder's colour), the controls colour (its pip and legend) on silver / black. */
  const optShade = pt.metal ? shadeOf(pt.pipOn, pt.silver ? 0.22 : 0.16) : `rgba(${pt.ink.m.selectedRgb},0.13)`;
  const optRecess = pt.metal ? recessOf(pt) : undefined;   // ★ silver / black: a well in the plate, not a colour
  /* ★★ V12 DIMMED, NEVER DISABLED (Stuart): a key whose usual frequencies are nowhere near the dial is drawn at 40 % — and
   *  stays fully tappable (an unset upconverter puts HF at 130 MHz). A lit / running key is never dimmed. */
  const DIM = { opacity: 0.4 };
  /* ★★★ V12 OUT OF REACH (vibe_decoder_reach.h) — the ADS-B / AIS refused-key look: dimmed, dashed on the flat chassis, and
   *  still pressable so the press explains (memory: disabled_control_reads_as_absent). */
  const UNREACH = { opacity: 0.45 };
  const UNREACH_FLAT = { opacity: 0.45, borderStyle: 'dashed' as const };
  // ★ And every key of a tab that is not the dial's band (an HF dial looking at VHF: none of it applies where you are).
  //   Called only while rendering the groups, after decTab (below) is set.
  const dimOf = (id: string, lit: boolean) => !lit && decoderDim(id, dialHz ?? NaN, decTab);
  const [bandTab, setBandTab] = useState<RadioBand | null>(null);
  useEffect(() => { if (visible) setBandTab(null); }, [visible]);   // every opening starts on the dial's band
  const tc = transcribeControls;
  const txLit = !!tc && (tc.active || tc.selected);
  const transcribeKey = tc ? (
    <NavItem key="transcribe" onPress={tc.onToggle}>{(navFocused, navRef) => pt.metal ? (
      <MetalKey navRef={navRef} focused={navFocused} label={txFit.label} active={txLit} pip onPress={tc.onToggle}
                fontSize={txFit.fontSize} legendStyle={txFit.letterSpacing != null ? { letterSpacing: txFit.letterSpacing } : undefined} />
    ) : (
    <TouchableOpacity ref={navRef as any}
      style={[st.btn, { borderColor: txLit ? dec : t.btnBorder, paddingVertical: 10 },
              tc.active && { backgroundColor: decBg },
              navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
      onPress={tc.onToggle} activeOpacity={0.8} accessibilityRole="button" accessibilityLabel="Transcribe">
      {/* ★ TRANSCRIBE where it fits, else T'SCRIBE (txFit — it was T'SCRIBE always: the widest key held an SE to two a row). */}
      <Text numberOfLines={1} style={[st.btnText, { fontFamily: t.font, fontSize: txFit.fontSize, color: txLit ? dec : t.btnText }]}>
        {txFit.label}
      </Text>
    </TouchableOpacity>
    )}</NavItem>
  ) : null;
  /* ★★ V12 THE ADS-B KEY — one definition for both places it can sit (in the grid beside DAB, or in the decoders row).
   *  REFUSED ≠ ABSENT (memory: disabled_control_reads_as_absent): a refused key is dimmed AND its reason is printed
   *  under the row (adsbWhyLine), and it stays pressable so a press explains — never a greyed key that silently does
   *  nothing, which a listener reports as "ADS-B is missing". */
  /** ★ A server decoder's key (CW, PSK, JTTY, DSC): lit while it is the decoder, filled while it runs. */
  const srvKey = (id: 'cw' | 'psk' | 'jtty' | 'ncdxf' | 'balloon' | 'tones' | 'vor' | 'sarsat' | 'dsc' | 'sitora' | 'same' | 'selcal' | 'ale' | 'mfsk' | 'hell' | 'paging' | 'aprs', label: string, a11y: string) => {
    const dc = decoderControls!;
    // ★★ V12 out of this radio's reach: greyed, and a press says why (never starts it)
    const why = dc.decWhy?.[id];
    const active = !why && dc.decMode === id && dc.decOn;
    const lit = !why && dc.decMode === id;
    const press = why ? () => dc.onDecWhy?.(label, why) : () => dc.onDecToggle(id);
    return (
      <NavItem key={id} onPress={press}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label={label} active={lit} pip onPress={press} iconId={id} stack={stackIco}
          style={why ? UNREACH : dimOf(id, lit) ? DIM : undefined} />
      ) : (
      <TouchableOpacity ref={navRef as any} accessibilityLabel={why ? `${label}, unavailable: ${why}` : a11y} accessibilityState={{ selected: lit, disabled: !!why }}
        style={[st.btn, { borderColor: lit ? dec : t.btnBorder, paddingVertical: icoPad },
                active && { backgroundColor: decBg }, dimOf(id, lit) && DIM, why && UNREACH_FLAT,
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={press} activeOpacity={0.8}>
        <ModeLabel id={id} stack={stackIco} color={lit ? dec : t.btnText}
                   style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: lit ? dec : t.btnText }]}>{label}</ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  const adsbOff = !!decoderControls?.adsbWhy;
  const adsbLit = !!decoderControls?.adsbOn;
  const adsbKey = (inGrid: boolean) => {
    const dc = decoderControls!;
    return (
      <NavItem key="adsb" onPress={() => dc.onAdsb?.()}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label="ADS-B" active={adsbLit} pip iconId="adsb" stack={stackIco}
          onPress={() => dc.onAdsb?.()} fontSize={inGrid ? 13 : 12}
          style={adsbOff ? { opacity: 0.45 } : undefined} />
      ) : (
      <TouchableOpacity ref={navRef as any}
        accessibilityLabel={adsbOff ? `ADS-B, unavailable: ${dc.adsbWhy}` : 'ADS-B'}
        style={[st.btn, { borderColor: adsbLit ? dec : t.btnBorder, paddingVertical: stackIco ? 4 : inGrid && isWhite ? 12 : 10 },
                adsbLit && { backgroundColor: decBg },
                adsbOff && { opacity: 0.45, borderStyle: 'dashed' as const },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => dc.onAdsb?.()} activeOpacity={0.8}>
        <ModeLabel id="adsb" stack={stackIco} numberOfLines={1} color={adsbLit ? dec : t.btnText}
              style={[st.btnText, { fontFamily: t.font, fontSize: inGrid && isWhite ? 15 : 13, color: adsbLit ? dec : t.btnText }]}>
          ADS-B
        </ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  /* ★★ V12 THE ISM KEY — ADS-B's key, for ISM (one definition for the grid and the decoders row). */
  const ismOff = !!decoderControls?.ismWhy;
  const ismLit = !!decoderControls?.ismOn;
  const ismKey = (inGrid: boolean) => {
    const dc = decoderControls!;
    return (
      <NavItem key="ism" onPress={() => dc.onIsm?.()}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label="ISM" active={ismLit} pip iconId="ism" stack={stackIco}
          onPress={() => dc.onIsm?.()} fontSize={inGrid ? 13 : 12}
          style={ismOff ? { opacity: 0.45 } : undefined} />
      ) : (
      <TouchableOpacity ref={navRef as any}
        accessibilityLabel={ismOff ? `ISM, unavailable: ${dc.ismWhy}` : 'ISM sensors'}
        style={[st.btn, { borderColor: ismLit ? dec : t.btnBorder, paddingVertical: stackIco ? 4 : inGrid && isWhite ? 12 : 10 },
                ismLit && { backgroundColor: decBg },
                ismOff && { opacity: 0.45, borderStyle: 'dashed' as const },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => dc.onIsm?.()} activeOpacity={0.8}>
        <ModeLabel id="ism" stack={stackIco} numberOfLines={1} color={ismLit ? dec : t.btnText}
              style={[st.btnText, { fontFamily: t.font, fontSize: inGrid && isWhite ? 15 : 13, color: ismLit ? dec : t.btnText }]}>
          ISM
        </ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  /* ★★ V12 THE NDB KEY — ISM's key, for NDB (one definition for the grid and the decoders row). */
  const ndbOff = !!decoderControls?.ndbWhy;
  const ndbLit = !!decoderControls?.ndbOn;
  const ndbKey = (inGrid: boolean) => {
    const dc = decoderControls!;
    return (
      <NavItem key="ndb" onPress={() => dc.onNdb?.()}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label="NDB" active={ndbLit} pip iconId="ndb" stack={stackIco}
          onPress={() => dc.onNdb?.()} fontSize={inGrid ? 13 : 12}
          style={ndbOff ? { opacity: 0.45 } : undefined} />
      ) : (
      <TouchableOpacity ref={navRef as any}
        accessibilityLabel={ndbOff ? `NDB, unavailable: ${dc.ndbWhy}` : 'NDB beacons — every aeronautical beacon on the LF band, with a map'}
        style={[st.btn, { borderColor: ndbLit ? dec : t.btnBorder, paddingVertical: stackIco ? 4 : inGrid && isWhite ? 12 : 10 },
                ndbLit && { backgroundColor: decBg },
                ndbOff && { opacity: 0.45, borderStyle: 'dashed' as const },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => dc.onNdb?.()} activeOpacity={0.8}>
        <ModeLabel id="ndb" stack={stackIco} numberOfLines={1} color={ndbLit ? dec : t.btnText}
              style={[st.btnText, { fontFamily: t.font, fontSize: inGrid && isWhite ? 15 : 13, color: ndbLit ? dec : t.btnText }]}>
          NDB
        </ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  /* ★★ V12 THE AIS KEY — ISM's key, for AIS (one definition for the grid and the decoders row). */
  const aisOff = !!decoderControls?.aisWhy;
  const aisLit = !!decoderControls?.aisOn;
  const aisKey = (inGrid: boolean) => {
    const dc = decoderControls!;
    return (
      <NavItem key="ais" onPress={() => dc.onAis?.()}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label="AIS" active={aisLit} pip iconId="ais" stack={stackIco}
          onPress={() => dc.onAis?.()} fontSize={inGrid ? 13 : 12}
          style={aisOff ? { opacity: 0.45 } : undefined} />
      ) : (
      <TouchableOpacity ref={navRef as any}
        accessibilityLabel={aisOff ? `AIS, unavailable: ${dc.aisWhy}` : 'AIS ships'}
        style={[st.btn, { borderColor: aisLit ? dec : t.btnBorder, paddingVertical: stackIco ? 4 : inGrid && isWhite ? 12 : 10 },
                aisLit && { backgroundColor: decBg },
                aisOff && { opacity: 0.45, borderStyle: 'dashed' as const },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => dc.onAis?.()} activeOpacity={0.8}>
        <ModeLabel id="ais" stack={stackIco} numberOfLines={1} color={aisLit ? dec : t.btnText}
              style={[st.btnText, { fontFamily: t.font, fontSize: inGrid && isWhite ? 15 : 13, color: aisLit ? dec : t.btnText }]}>
          AIS
        </ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  /* ★★★ beta96 THE MARITIME KEY — AIS's key, for AIS + DSC channel 70 together (never greyed: absent where it cannot run). */
  const marLit = !!decoderControls?.marOn;
  const marKey = (inGrid: boolean) => {
    const dc = decoderControls!;
    return (
      <NavItem key="maritime" onPress={() => dc.onMar?.()}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label="MARITIME" active={marLit} pip iconId="ais" stack={stackIco}
          onPress={() => dc.onMar?.()} fontSize={inGrid ? 13 : 12} />
      ) : (
      <TouchableOpacity ref={navRef as any}
        accessibilityLabel="Maritime: AIS ships and DSC channel 70 together"
        style={[st.btn, { borderColor: marLit ? dec : t.btnBorder, paddingVertical: stackIco ? 4 : inGrid && isWhite ? 12 : 10 },
                marLit && { backgroundColor: decBg },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => dc.onMar?.()} activeOpacity={0.8}>
        <ModeLabel id="ais" stack={stackIco} numberOfLines={1} color={marLit ? dec : t.btnText}
              style={[st.btnText, { fontFamily: t.font, fontSize: inGrid && isWhite ? 15 : 13, color: marLit ? dec : t.btnText }]}>
          MARITIME
        </ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  /* ★★ V12 THE AIRCRAFT DATALINK KEY — AIS's key, for ACARS / VDL2. */
  const avOff = !!decoderControls?.avdataWhy;
  const avLit = !!decoderControls?.avdataOn;
  /** ★★★ beta96 AIR & SEA LIVE — DATALINK's kind of key: lit while any air / sea whole-radio mode runs. */
  const airSeaKey = () => {
    const dc = decoderControls!;
    const lit = !!dc.airSeaOn;
    return (
      <NavItem key="airsea" onPress={() => dc.onAirSea?.()}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label="AIR & SEA LIVE" active={lit} pip iconId="adsb" stack={stackIco}
          onPress={() => dc.onAirSea?.()} fontSize={12} />
      ) : (
      <TouchableOpacity ref={navRef as any}
        accessibilityLabel="AIR & SEA LIVE — the map on this radio: it opens with the radio where it is and asks whether to use it to decode aircraft or ships (ADS-B, the datalink, AIS, maritime, NDB, VOR, sondes); its TUNE card switches between them"
        accessibilityState={{ selected: lit }}
        style={[st.btn, { borderColor: lit ? dec : t.btnBorder, paddingVertical: stackIco ? 4 : 10 },
                lit && { backgroundColor: decBg },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => dc.onAirSea?.()} activeOpacity={0.8}>
        <ModeLabel id="adsb" stack={stackIco} numberOfLines={1} color={lit ? dec : t.btnText}
              style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: lit ? dec : t.btnText }]}>
          AIR & SEA LIVE
        </ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  const avKey = () => {
    const dc = decoderControls!;
    return (
      <NavItem key="avdata" onPress={() => dc.onAvdata?.()}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label="DATALINK" active={avLit} pip iconId="acars" stack={stackIco}
          onPress={() => dc.onAvdata?.()} fontSize={12}
          style={avOff ? { opacity: 0.45 } : undefined} />
      ) : (
      <TouchableOpacity ref={navRef as any}
        accessibilityLabel={avOff ? `Aircraft datalink, unavailable: ${dc.avdataWhy}` : 'Aircraft datalink — ACARS and VDL2'}
        style={[st.btn, { borderColor: avLit ? dec : t.btnBorder, paddingVertical: stackIco ? 4 : 10 },
                avLit && { backgroundColor: decBg },
                avOff && { opacity: 0.45, borderStyle: 'dashed' as const },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => dc.onAvdata?.()} activeOpacity={0.8}>
        <ModeLabel id="acars" stack={stackIco} numberOfLines={1} color={avLit ? dec : t.btnText}
              style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: avLit ? dec : t.btnText }]}>
          DATALINK
        </ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  /* ★★ V12 THE SONDES KEY — the datalink's key, for RS41 radiosondes. */
  const sdOff = !!decoderControls?.sondesWhy;
  const sdLit = !!decoderControls?.sondesOn;
  const sdKey = () => {
    const dc = decoderControls!;
    return (
      <NavItem key="sondes" onPress={() => dc.onSondes?.()}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label="SONDES" active={sdLit} pip iconId="sondes" stack={stackIco}
          onPress={() => dc.onSondes?.()} fontSize={12}
          style={sdOff ? { opacity: 0.45 } : undefined} />
      ) : (
      <TouchableOpacity ref={navRef as any}
        accessibilityLabel={sdOff ? `Radiosondes, unavailable: ${dc.sondesWhy}` : 'Radiosondes — RS41, DFM, M10 and M20 weather balloons on 400 to 406 MHz'}
        style={[st.btn, { borderColor: sdLit ? dec : t.btnBorder, paddingVertical: stackIco ? 4 : 10 },
                sdLit && { backgroundColor: decBg },
                sdOff && { opacity: 0.45, borderStyle: 'dashed' as const },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => dc.onSondes?.()} activeOpacity={0.8}>
        <ModeLabel id="sondes" stack={stackIco} numberOfLines={1} color={sdLit ? dec : t.btnText}
              style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: sdLit ? dec : t.btnText }]}>
          SONDES
        </ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  /* ★★ V12 THE VOR MAP KEY — NDB's place, the sondes key's look: the whole radio sweeps 108–118 MHz into a map. */
  const vmOff = !!decoderControls?.vormapWhy;
  const vmLit = !!decoderControls?.vormapOn;
  const vmKey = () => {
    const dc = decoderControls!;
    return (
      <NavItem key="vormap" onPress={() => dc.onVormap?.()}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label="VOR MAP" active={vmLit} pip iconId="vormap" stack={stackIco}
          onPress={() => dc.onVormap?.()} fontSize={12}
          style={vmOff ? { opacity: 0.45 } : undefined} />
      ) : (
      <TouchableOpacity ref={navRef as any}
        accessibilityLabel={vmOff ? `VOR map, unavailable: ${dc.vormapWhy}` : 'VOR / ILS map — every VOR and localiser on 108 to 118 MHz, their radials and your fix on a map'}
        style={[st.btn, { borderColor: vmLit ? dec : t.btnBorder, paddingVertical: stackIco ? 4 : 10 },
                vmLit && { backgroundColor: decBg },
                vmOff && { opacity: 0.45, borderStyle: 'dashed' as const },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => dc.onVormap?.()} activeOpacity={0.8}>
        <ModeLabel id="vormap" stack={stackIco} numberOfLines={1} color={vmLit ? dec : t.btnText}
              style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: vmLit ? dec : t.btnText }]}>
          VOR MAP
        </ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  /* ★★ V12 THE SATELLITES KEY — the sondes key's look; it opens the box, and the box says why when it is greyed. */
  const satOff = !!decoderControls?.satWhy;
  const satLit = !!decoderControls?.satOn;
  const satKey = () => {
    const dc = decoderControls!;
    return (
      <NavItem key="sat" onPress={() => dc.onSat?.()}>{(navFocused, navRef) => pt.metal ? (
        <MetalKey navRef={navRef} focused={navFocused} label="SATELLITE" active={satLit} pip iconId="sat" stack={stackIco}
          onPress={() => dc.onSat?.()} fontSize={12}
          style={satOff ? { opacity: 0.45 } : undefined} />
      ) : (
      <TouchableOpacity ref={navRef as any}
        accessibilityLabel={satOff ? `Satellite mode, unavailable: ${dc.satWhy}` : 'Satellite mode — pick a satellite from the timetable: the radio tunes to it, follows its Doppler and decodes its pictures or packets'}
        style={[st.btn, { borderColor: satLit ? dec : t.btnBorder, paddingVertical: stackIco ? 4 : 10 },
                satLit && { backgroundColor: decBg },
                satOff && { opacity: 0.45, borderStyle: 'dashed' as const },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => dc.onSat?.()} activeOpacity={0.8}>
        <ModeLabel id="sat" stack={stackIco} numberOfLines={1} color={satLit ? dec : t.btnText}
              style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: satLit ? dec : t.btnText }]}>
          SATELLITE
        </ModeLabel>
      </TouchableOpacity>
      )}</NavItem>
    );
  };
  const clientKey = (k: DecId) => {
                // ★★ V12 out of this radio's reach (NAVTEX on a radio with no HF): greyed, a press says why
                const why = decoderControls!.decWhy?.[k];
                const active = !why && decoderControls!.decMode === k && decoderControls!.decOn;
                const selected = !why && decoderControls!.decMode === k && !decoderControls!.decOn;
                const dim = dimOf(k, active || selected);
                const press = why ? () => decoderControls!.onDecWhy?.(k.toUpperCase(), why) : () => decoderControls!.onDecToggle(k);
                return (
                  <NavItem key={k} onPress={press}>{(navFocused, navRef) => pt.metal ? (
                    <MetalKey navRef={navRef} focused={navFocused} label={k.toUpperCase()} active={active || selected} pip
                      onPress={press} iconId={k} stack={stackIco} style={why ? UNREACH : dim ? DIM : undefined} />
                  ) : (
                  <TouchableOpacity ref={navRef as any}
                    accessibilityLabel={why ? `${k.toUpperCase()}, unavailable: ${why}` : undefined}
                    style={[st.btn, { borderColor: (active || selected) ? dec : t.btnBorder, paddingVertical: icoPad },
                            active && { backgroundColor: decBg }, dim && DIM, why && UNREACH_FLAT,
                            navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
                    onPress={press} activeOpacity={0.8}>
                    <ModeLabel id={k} stack={stackIco} color={(active || selected) ? dec : t.btnText}
                               style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: (active || selected) ? dec : t.btnText }]}>
                      {k.toUpperCase()}
                    </ModeLabel>
                  </TouchableOpacity>
                  )}</NavItem>
                );
  };
  const scannerKey = () => (
              <NavItem key="scanner" onPress={() => decoderControls!.onScan?.()}>{(navFocused, navRef) => pt.metal ? (
                  <MetalKey navRef={navRef} focused={navFocused} label="SCANNER" active={!!decoderControls!.scanOn} pip
                    onPress={() => decoderControls!.onScan?.()} />
                ) : (
                <TouchableOpacity ref={navRef as any} accessibilityLabel="Scanner" accessibilityHint="Band, bookmark and manual scanning, in the decoder box"
                  accessibilityState={{ selected: !!decoderControls!.scanOn }}
                  style={[st.btn, { borderColor: decoderControls!.scanOn ? dec : t.btnBorder, paddingVertical: 10 },
                          decoderControls!.scanOn && { backgroundColor: decBg },
                          navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
                  onPress={() => decoderControls!.onScan?.()} activeOpacity={0.8}>
                  <Text numberOfLines={1} style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: decoderControls!.scanOn ? dec : t.btnText }]}>
                    SCANNER
                  </Text>
                </TouchableOpacity>
                )}</NavItem>
  );
  const galleryKey = () => (
              <NavItem key="gallery" onPress={() => decoderControls!.onGallery?.()}>{(navFocused, navRef) => pt.metal ? (
                  <MetalKey navRef={navRef} focused={navFocused} label="GALLERY" active={false}
                    onPress={() => decoderControls!.onGallery?.()} />
                ) : (
                <TouchableOpacity ref={navRef as any}
                  style={[st.btn, { borderColor: t.btnBorder, paddingVertical: 10 },
                          navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
                  onPress={() => decoderControls!.onGallery?.()} activeOpacity={0.8}>
                  <Text numberOfLines={1} style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: t.btnText }]}>
                    GALLERY
                  </Text>
                </TouchableOpacity>
                )}</NavItem>
  );
  // ★★★ V12 THE DX LOG, the gallery's twin (Stuart: "The DX Log should live next to the gallery")
  const dxLogKey = () => (
              <NavItem key="dxlog" onPress={() => decoderControls!.onDxLog?.()}>{(navFocused, navRef) => pt.metal ? (
                  <MetalKey navRef={navRef} focused={navFocused} label="DX LOG" active={false}
                    onPress={() => decoderControls!.onDxLog?.()} />
                ) : (
                <TouchableOpacity ref={navRef as any} accessibilityLabel="DX log"
                  accessibilityHint="The FM and DAB stations this server's DX scanner heard while nobody was listening"
                  style={[st.btn, { borderColor: t.btnBorder, paddingVertical: 10 },
                          navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
                  onPress={() => decoderControls!.onDxLog?.()} activeOpacity={0.8}>
                  <Text numberOfLines={1} style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: t.btnText }]}>
                    DX LOG
                  </Text>
                </TouchableOpacity>
                )}</NavItem>
  );
  const dabKey = () => (
              <NavItem key="dab" onPress={() => decoderControls!.onDab?.()}>{(navFocused, navRef) => pt.metal ? (
                  <MetalKey navRef={navRef} focused={navFocused} label="DAB" active={!!decoderControls!.dabOn} pip
                    onPress={() => decoderControls!.onDab?.()} iconId="dab" stack={stackIco} />
                ) : (
                <TouchableOpacity ref={navRef as any}
                  style={[st.btn, { borderColor: decoderControls!.dabOn ? dec : t.btnBorder, paddingVertical: icoPad },
                          decoderControls!.dabOn && { backgroundColor: decBg },
                          navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
                  onPress={() => decoderControls!.onDab?.()} activeOpacity={0.8}>
                  <ModeLabel id="dab" stack={stackIco} numberOfLines={1} color={decoderControls!.dabOn ? dec : t.btnText}
                        style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: decoderControls!.dabOn ? dec : t.btnText }]}>
                    DAB
                  </ModeLabel>
                </TouchableOpacity>
                )}</NavItem>
  );
  const advRdsKey = () => (
              <NavItem key="advrds" onPress={() => decoderControls!.onAdvRds?.()}>{(navFocused, navRef) => pt.metal ? (
                  <MetalKey navRef={navRef} focused={navFocused} label={advRdsLabel} active={!!decoderControls!.advRdsOn} pip
                    onPress={() => decoderControls!.onAdvRds?.()} iconId="rds" stack={stackIco}
                    style={dimOf('rds', !!decoderControls!.advRdsOn) ? DIM : undefined} />
                ) : (
                <TouchableOpacity ref={navRef as any}
                  style={[st.btn, { borderColor: decoderControls!.advRdsOn ? dec : t.btnBorder, paddingVertical: icoPad },
                          decoderControls!.advRdsOn && { backgroundColor: decBg }, dimOf('rds', !!decoderControls!.advRdsOn) && DIM,
                          navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
                  onPress={() => decoderControls!.onAdvRds?.()} activeOpacity={0.8}>
                  <ModeLabel id="rds" stack={stackIco} numberOfLines={1} color={decoderControls!.advRdsOn ? dec : t.btnText}
                        style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: decoderControls!.advRdsOn ? dec : t.btnText }]}>
                    {advRdsLabel}
                  </ModeLabel>
                </TouchableOpacity>
                )}</NavItem>
  );
  /** ★ DIGITAL SPOTS (SINGLE) — `inBands`: in the Amateur group, where it says DIGITAL SPOTS (BAND stays in its section)
   *  and dims away from the amateur bands. One key wide like every other (it is the legend the key size is set by). */
  const spotsKey = (inBands: boolean) => {
    const sc = spotsControls!;
    // ★ V12: where Band exists the key says which it is — SINGLE (the modes at your dial) beside BAND
    const lit = sc.band ? !!sc.singleOn : sc.spotsKind === 'digi';
    const label = sc.band && !inBands ? 'SPOTS: SINGLE' : SPOTS_LEGEND;
    const dim = inBands && dimOf('spots', lit) ? DIM : null;
    return (
      <NavItem key="spots" onPress={() => sc.onSpotsToggle('digi')}>{(nf, nr) => pt.metal ? (
        <MetalKey navRef={nr} focused={nf} label={label} active={lit} pip
          onPress={() => sc.onSpotsToggle('digi')} iconId="spots" stack={stackIco} style={dim ?? undefined} />
      ) : (
      <TouchableOpacity ref={nr as any} accessibilityLabel={sc.band ? 'Digital spots, single mode: the modes at your dial' : 'Digital spots'}
                        style={[st.btn, { borderColor: lit ? dec : t.btnBorder, paddingVertical: icoPad },
                                lit && { backgroundColor: decBg }, dim,
                                nf && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => sc.onSpotsToggle('digi')} activeOpacity={0.8}>
        <ModeLabel id="spots" stack={stackIco} numberOfLines={1} color={lit ? dec : t.btnText}
                   style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: lit ? dec : t.btnText }]}>{label}</ModeLabel>
      </TouchableOpacity>)}</NavItem>
    );
  };
  /** ★ The HFDL map (UberSDR's aircraft over HF) — in HF Aviation; VIEWS keeps the DIGI and CW maps (and HFDL where Aviation is not drawn). */
  const hfdlKey = () => (
    <NavItem key="hfdl" onPress={() => onServerMap!('hfdl')}>{(nf, nr) => pt.metal ? (
      <MetalKey navRef={nr} focused={nf} label="HFDL MAP" onPress={() => onServerMap!('hfdl')} iconId="hfdl" stack={stackIco}
        style={dimOf('hfdl', false) ? DIM : undefined} />
    ) : (
    <TouchableOpacity ref={nr as any} accessibilityLabel="HFDL map — aircraft heard over HF data link"
      style={[st.btn, { borderColor: t.btnBorder, paddingVertical: icoPad }, dimOf('hfdl', false) && DIM,
              nf && { borderColor: focusC.ring, borderWidth: 2 }]}
      onPress={() => onServerMap!('hfdl')} activeOpacity={0.8}>
      <ModeLabel id="hfdl" stack={stackIco} numberOfLines={1} color={t.btnText}
                 style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: t.btnText }]}>HFDL MAP</ModeLabel>
    </TouchableOpacity>)}</NavItem>
  );
  /** ★ THE BAND SKIMMER (once DIGITAL SPOTS: BAND) — a whole band's digital frequencies at once, its CW and RTTY too; the tune keys then step BANDS. It moves the radio
   *  itself, so it is a TUNES THE RADIO ITSELF key. Greyed with its reason where the owner has it off (never hidden). */
  const spotsBandKey = () => {
    const b = spotsControls!.band!;
    return (
      <NavItem key="spotsband" onPress={b.onPress}>{(nf, nr) => pt.metal ? (
        <MetalKey navRef={nr} focused={nf} label={BAND_LEGEND} active={b.on} pip onPress={b.onPress} iconId="spotsband" stack={stackIco}
          style={!b.ok ? { opacity: 0.45 } : undefined} />
      ) : (
      <TouchableOpacity ref={nr as any} accessibilityLabel={b.ok ? `Band skimmer. ${b.hint}` : `Band skimmer, unavailable: ${b.hint}`}
        accessibilityState={{ selected: b.on }}
        style={[st.btn, { borderColor: b.on ? dec : t.btnBorder, paddingVertical: icoPad },
                b.on && { backgroundColor: decBg },
                !b.ok && { opacity: 0.45, borderStyle: 'dashed' as const },
                nf && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={b.onPress} activeOpacity={0.8}>
        <ModeLabel id="spotsband" stack={stackIco} numberOfLines={1} color={b.on ? dec : t.btnText}
                   style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: b.on ? dec : t.btnText }]}>{BAND_LEGEND}</ModeLabel>
      </TouchableOpacity>)}</NavItem>
    );
  };
  /** Band's reason when it cannot run (the web's #spotsBandWhy), or what it covers — under whichever row holds the key. */
  const spotsBandCaption = () => (
    <Text style={[st.decCaption, { fontFamily: t.font, color: pt.metal ? undefined : t.btnText }, pt.metal && engraveText(pt, pt.note)]}>
      {spotsControls!.band!.ok ? spotsControls!.band!.hint : `Band skimmer unavailable — ${spotsControls!.band!.hint}`}
    </Text>
  );
  /* ★★★ TUNES THE RADIO ITSELF (Stuart, 2026-10-28: "any decoders that trigger their own view Digital Spots (Full Band) DAB
   *  ISM ADS-B etc need their own separate section that is always lit up as they tune the SDR themselves") — above the band
   *  tabs, never dimmed, in utils/decoderBands' order. Availability is each key's own rule, as before. */
  const wholeKeys: { id: string; node: React.ReactNode }[] = !decoderControls ? [] : WHOLE_RADIO_IDS.map(id => {
    switch (id) {
      case 'airsea': return { id, node: airSeaShown ? airSeaKey() : null };   // ★★★ beta96 AIR & SEA LIVE
      case 'adsb': return { id, node: adsbShown ? adsbKey(false) : null };
      case 'ais':  return { id, node: aisShown ? (marShown ? <>{aisKey(false)}{marKey(false)}</> : aisKey(false)) : null };   // ★★★ beta96 MARITIME beside AIS
      case 'avdata': return { id, node: avShown ? avKey() : null };
      case 'sondes': return { id, node: sdShown ? sdKey() : null };
      case 'sat':  return { id, node: decoderControls.satAvail ? satKey() : null };   // ★★★ V12 SATELLITE beside SONDES
      case 'dab':  return { id, node: decoderControls.dabAvail ? dabKey() : null };
      case 'ism':  return { id, node: ismShown ? ismKey(false) : null };
      case 'ndb':  return { id, node: ndbShown ? ndbKey(false) : null };
      case 'vormap': return { id, node: vmShown ? vmKey() : null };
      case 'spotsband': return { id, node: bandInWhole ? spotsBandKey() : null };
      default: return { id, node: null };
    }
  }).filter(k => !!k.node) as { id: string; node: React.ReactNode }[];
  if (scanShown && decoderControls) wholeKeys.push({ id: 'scanner', node: scannerKey() });
  /* ★★ beta92 THE SCANNER TUNES THE RADIO ITSELF (Stuart 11-23 — a tester could not find it: it sat on its own under the
   *  band groups, after AMATEUR). Last in the row; its own availability rule as before (hidden on a shared tuner). */
  /* ★★ V12 THE BAND GROUPS — one renderer per id (utils/decoderBands names them), so a decoder placed in two bands (DSC,
   *  CW, APRS, SSTV, DIGITAL SPOTS) is the same key in each. null = not on this radio / not allowed here (the rules above,
   *  unchanged — a locked range still hides ADS-B and the rest). */
  const decKeyFor = (id: string): React.ReactNode => {
    if (!decoderControls) return null;
    switch (id) {
      case 'rtty': case 'navtex': case 'wefax': case 'sstv': case 'time':
        return clientDecs.includes(id as DecId) ? clientKey(id as DecId) : null;
      case 'cw':   return cwShown ? srvKey('cw', 'CW', 'CW decoder') : null;
      case 'psk':  return pskShown ? srvKey('psk', 'PSK', 'PSK31 and PSK63 decoder') : null;
      case 'jtty': return jttyShown ? srvKey('jtty', 'JTTY', 'JTTY keyboard-mode decoder') : null;
      case 'ncdxf': return ncdxfShown ? srvKey('ncdxf', 'BEACONS', 'NCDXF beacon tracker') : null;
      case 'balloon': return balloonShown ? srvKey('balloon', 'BALLOONS', 'High-altitude balloon telemetry and pictures') : null;
      case 'tones': return tonesShown ? srvKey('tones', 'DTMF / 5-TONE', 'DTMF and 5-tone selective calling decoder') : null;
      // ★★★ METEOR LRPT has no key of its own (2026-11-20): SATELLITE picks a METEOR and the server decodes it
      case 'vor':   return vorShown ? srvKey('vor', 'VOR / ILS', 'VOR radial and ILS deviation decoder') : null;
      case 'sarsat': return sarsatShown ? srvKey('sarsat', '406 BEACONS', 'COSPAS-SARSAT 406 MHz distress beacon decoder') : null;
      case 'dsc':  return dscShown ? srvKey('dsc', 'DSC', 'Maritime DSC decoder') : null;
      case 'sitora': return sitoraShown ? srvKey('sitora', 'SITOR-A', 'SITOR-A maritime teleprinter decoder') : null;
      case 'same':   return sameShown ? srvKey('same', 'SAME', 'EAS and SAME emergency alert header decoder') : null;
      case 'selcal': return selcalShown ? srvKey('selcal', 'SELCAL', 'SELCAL aeronautical selective call decoder') : null;
      case 'ale':    return aleShown ? srvKey('ale', 'ALE', 'ALE decoder: HF soundings, calls and links') : null;
      case 'mfsk':
        return tmShown('mfsk') ? srvKey('mfsk', TEXT_FAMILY_KEY.mfsk, 'MFSK, OLIVIA, CONTESTIA, THOR, DOMINOEX and MT63 decoder, mode found automatically') : null;
      case 'hell':   return hellShown ? srvKey('hell', 'HELL', 'Feld Hell, drawn as it is heard') : null;
      case 'paging': return pagingShown ? srvKey('paging', 'PAGE', 'Pager decoder, POCSAG and FLEX, found automatically') : null;
      case 'aprs': return aprsShown ? srvKey('aprs', 'APRS', 'APRS packet decoder') : null;
      case 'rds':  return advRdsShown ? advRdsKey() : null;
      case 'spots': return spotsInBands ? spotsKey(true) : null;
      case 'hfdl': return hfdlInBands ? hfdlKey() : null;
      default: return null;
    }
  };
  /** Drawn here at all — the same rules as decKeyFor, without drawing (decKeyFor's keys read decTab). */
  const hasKey = (id: string): boolean => {
    if (!decoderControls) return false;
    switch (id) {
      case 'rtty': case 'navtex': case 'wefax': case 'sstv': case 'time': return clientDecs.includes(id as DecId);
      case 'cw': return cwShown;   case 'psk': return pskShown;   case 'jtty': return jttyShown;   case 'ncdxf': return ncdxfShown;   case 'balloon': return balloonShown;   case 'tones': return tonesShown;   case 'vor': return vorShown;   case 'sarsat': return sarsatShown;
      case 'dsc': return dscShown; case 'sitora': return sitoraShown; case 'same': return sameShown; case 'selcal': return selcalShown; case 'ale': return aleShown; case 'hell': return hellShown; case 'paging': return pagingShown;
      case 'mfsk': return tmShown('mfsk'); case 'aprs': return aprsShown;
      case 'rds': return advRdsShown;
      case 'spots': return spotsInBands; case 'hfdl': return hfdlInBands;
      default: return false;
    }
  };
  const decBands = RADIO_BANDS.map(b => b.id).filter(b => DECODER_PLACES[b].some(g => g.ids.some(hasKey)));
  const decTab: RadioBand = bandTab && decBands.includes(bandTab) ? bandTab : openingBand(dialHz ?? NaN, b => decBands.includes(b));
  const secColor = (secLbl as { color?: string }).color ?? t.btnText;
  const ndbWhyLine = ndbOff ? (
    <Text style={[st.decCaption, { fontFamily: t.font, color: pt.metal ? undefined : t.btnText }, pt.metal && engraveText(pt, pt.note)]}>
      {`NDB unavailable — ${decoderControls!.ndbWhy}`}
    </Text>
  ) : null;
  const aisWhyLine = aisOff ? (
    <Text style={[st.decCaption, { fontFamily: t.font, color: pt.metal ? undefined : t.btnText }, pt.metal && engraveText(pt, pt.note)]}>
      {`AIS unavailable — ${decoderControls!.aisWhy}`}
    </Text>
  ) : null;
  const avWhyLine = avOff ? (
    <Text style={[st.decCaption, { fontFamily: t.font, color: pt.metal ? undefined : t.btnText }, pt.metal && engraveText(pt, pt.note)]}>
      {`Aircraft datalink unavailable — ${decoderControls!.avdataWhy}`}
    </Text>
  ) : null;
  const sdWhyLine = sdOff ? (
    <Text style={[st.decCaption, { fontFamily: t.font, color: pt.metal ? undefined : t.btnText }, pt.metal && engraveText(pt, pt.note)]}>
      {`Radiosondes unavailable — ${decoderControls!.sondesWhy}`}
    </Text>
  ) : null;
  const vmWhyLine = vmOff ? (
    <Text style={[st.decCaption, { fontFamily: t.font, color: pt.metal ? undefined : t.btnText }, pt.metal && engraveText(pt, pt.note)]}>
      {`VOR map unavailable — ${decoderControls!.vormapWhy}`}
    </Text>
  ) : null;
  const ismWhyLine = ismOff ? (
    <Text style={[st.decCaption, { fontFamily: t.font, color: pt.metal ? undefined : t.btnText }, pt.metal && engraveText(pt, pt.note)]}>
      {`ISM unavailable — ${decoderControls!.ismWhy}`}
    </Text>
  ) : null;
  // ★ The reason, in the server's own words, where it can be read without pressing anything.
  const adsbWhyLine = adsbOff ? (
    <Text style={[st.decCaption, { fontFamily: t.font, color: pt.metal ? undefined : t.btnText }, pt.metal && engraveText(pt, pt.note)]}>
      {`ADS-B unavailable — ${decoderControls!.adsbWhy}`}
    </Text>
  ) : null;
  /* ★ The settings drop in under the key while it is selected, as RTTY's and TIME's do. AUTO detects the spoken
   *  language; a chosen language downloads its speech model once (the box says so). TRANSLATE TO is a list,
   *  one row per language (below).
   *  ★★ LANGUAGE IS A DROPDOWN LIST, like OWRX's DIGITAL / DECODERS (Stuart, 2026-10-15: "a scrollable list … that way
   *     we dont clutter the menu with lots of buttons") — so it can carry EVERY language the phone can transcribe,
   *     not a hand-picked twenty. Each row says whether it is on the phone; GET fetches one (speech model, and the
   *     translation pack through the system's own sheet) without listening, so AUTO can pick it from then on. */
  const [txListOpen, setTxListOpen] = useState(false);
  const txScroll = useRef<ScrollView | null>(null);
  const txItemY = useRef<Record<string, number>>({});
  const txChosen = tc?.languages.find(l => l.id === tc.language);
  /* ★★ ⚠ THE SDR'S LOCAL LANGUAGE IS NOT DOWNLOADED (Stuart, 2026-10-17: "put a warning triangle next to the AUTO
   *    mode and highlight the language row if the language is not installed"). The triangle rides on AUTO (the head
   *    and its row), the line under the head says which language and GETs it, and that language's row is outlined
   *    in the warn colour with its GET ready — and is where the list opens. */
  const txMissing = tc?.missing ?? null;
  const txWarnTri = txMissing ? '\u26A0 ' : '';
  const txHead = !tc ? '' : tc.language === 'auto'
    ? txWarnTri + (tc.likely ? `LIKELY · ${tc.likely.toUpperCase()}`
                 : tc.heard ? `AUTO · ${tc.heard.toUpperCase()}` : 'AUTO — DETECT THE LANGUAGE')
    : (txChosen?.name ?? tc.language).toUpperCase();
  // ★ The warn meaning, readable on every look: the clash-ruled amber (white on amber/neon text); a dark amber on the
  //   white default theme, where pale yellow would vanish.
  const txWarnC = t.name === 'white' ? '#9a5a00' : pt.ink.m.warn;
  // ★ The ⚠ line sits on the PLATE, not in the dark list window: on silver/black it is engraved in the plate's note
  //   colour like the decoder caption's ⚠ (pale amber on a silver plate would vanish).
  const txWarnPlate = pt.metal ? pt.note : txWarnC;
  useEffect(() => {
    if (!txListOpen || !tc) return;
    const id = setTimeout(() => {
      const y = txItemY.current[txMissing?.code ?? tc.language] ?? txItemY.current[tc.language];
      if (y != null) txScroll.current?.scrollTo({ y: Math.max(0, y - 60), animated: false });
    }, 60);
    return () => clearTimeout(id);
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [txListOpen]);
  const txPick = (id: string) => { setTxListOpen(false); tc?.onLanguage(id); };
  const txRows = tc ? [...(tc.chooseOnly ? [] : [{ id: 'auto', code: 'auto', name: tc.likely ? `${txWarnTri}LIKELY — the most likely language (no detection on Android 13)` : `${txWarnTri}AUTO — detect the language`, installed: true }]), ...tc.languages] : [];
  /* ★★ TRANSLATE TO IS A LIST (Stuart, 2026-10-17: "that button for english needs to be a list too for people who
   *    are multilingual themselves") — a PLAIN list, ONE ROW PER LANGUAGE (2026-10-17 night: no more Arabic (Saudi
   *    Arabia) + Arabic (UAE); written forms kept only where they differ — Chinese Simplified / Traditional,
   *    Portuguese Brazil / Portugal, English UK / US). OFF, the phone's own row first, then the rest. Speech already in
   *    the target language is never translated. (LANGUAGES I UNDERSTAND went the same night — Stuart: "not sure what
   *    the I understand thing is".) */
  const [trListOpen, setTrListOpen] = useState(false);
  const txTargets: { id: string; name: string; installed?: boolean; ids?: string[] }[] = !tc ? [] : (() => {
    const all = tc.translateLanguages?.length ? tc.translateLanguages
      : [tc.deviceLanguage, ...(sameLanguage(tc.deviceLanguage, 'en') ? [] : ['en'])].filter(Boolean).map(id => ({ id, name: translateTargetLabel(id) }));
    const dev = tc.deviceLanguage;
    const mine = all.find(l => l.id === dev || !!(l as any).ids?.includes(dev)) ?? (dev ? { id: dev, name: translateTargetLabel(dev) } : null);
    return [...(mine ? [mine] : []), ...all.filter(l => l !== mine && l.id !== mine?.id)];
  })();
  const trRow = !tc?.translateTo ? undefined : txTargets.find(l => l.id === tc.translateTo || !!l.ids?.includes(tc.translateTo));
  const trHead = !tc ? '' : tc.translateTo ? (trRow?.name ?? translateTargetLabel(tc.translateTo)).toUpperCase() : 'OFF';
  const trPick = (id: string) => { setTrListOpen(false); tc?.onTranslateTo(id); };
  /* ★ TRANSCRIBE's options — popped out of its key in VIEWS (KeyGrid), as every decoder's are. */
  const transcribeCallout = tc && txLit ? (
    <>
      <SubLabel label="LANGUAGE" />
      <NavRow><NavItem onPress={() => setTxListOpen(o => !o)}>{(navFocused, navRef) => pt.metal ? (
        <PopupKey ref={navRef as any} active pip onPress={() => setTxListOpen(o => !o)} focused={navFocused} height={38}
          style={{ alignSelf: 'stretch' }} accessibilityLabel={`Language: ${txHead}`}>
          {(legend) => (
            <View style={st.moreHeadMetal}>
              <Text style={[st.moreHeadText, { fontFamily: 'Atkinson Hyperlegible', fontWeight: '700', letterSpacing: 1, color: legend }]}
                    numberOfLines={1}>{txHead}</Text>
              <Text style={[st.moreChevron, { color: legend }]}>{txListOpen ? '▴' : '▾'}</Text>
            </View>
          )}
        </PopupKey>
      ) : (
        <TouchableOpacity ref={navRef as any} activeOpacity={0.8} onPress={() => setTxListOpen(o => !o)}
          style={[st.moreHead, { borderColor: dec, backgroundColor: decBg }, navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}>
          <Text style={[st.moreHeadText, { fontFamily: t.font, color: dec }]} numberOfLines={1}>{txHead}</Text>
          <Text style={[st.moreChevron, { color: t.btnText }]}>{txListOpen ? '▴' : '▾'}</Text>
        </TouchableOpacity>
      )}</NavItem></NavRow>
      {txMissing && (
        <NavRow><NavItem onPress={tc.onDownload && !tc.downloading ? () => tc.onDownload?.(txMissing.code) : undefined}>{(navFocused, navRef) => (
          <TouchableOpacity ref={navRef as any} activeOpacity={0.7} disabled={!tc.onDownload || !!tc.downloading}
            onPress={() => tc.onDownload?.(txMissing.code)} accessibilityRole="button"
            accessibilityLabel={`${txMissing.text.replace(/^\u26A0\s*/, '')}. Download it`}
            style={[st.txWarn, { borderColor: txWarnPlate }, navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}>
            <Text style={[st.txSide, { flex: 1, color: txWarnPlate, fontWeight: '600', fontFamily: pt.metal ? 'Atkinson Hyperlegible' : t.font },
                          pt.metal && engraveText(pt, pt.note)]}>
              {txMissing.text}
            </Text>
            {!!tc.onDownload && (
              <Text style={[st.txSide, { color: txWarnPlate, marginLeft: 8 }, pt.metal && engraveText(pt, pt.note)]}>{tc.downloading === txMissing.code ? 'GETTING…' : 'GET'}</Text>
            )}
          </TouchableOpacity>
        )}</NavItem></NavRow>
      )}
      {txListOpen && (
        <ScrollView ref={txScroll} nestedScrollEnabled keyboardShouldPersistTaps="handled" contentContainerStyle={scrollLane}
                    style={[st.moreList, { borderColor: t.btnBorder }, pt.metal && windowStyle(pt)]}>
          {txRows.map(l => {
            const on = l.id === tc.language;
            const rowText = pt.metal
              ? { fontFamily: 'Atkinson Hyperlegible', color: on ? pt.readout : pt.winText,
                  ...(on ? { textShadowColor: pt.readoutGlow, textShadowRadius: 4, textShadowOffset: { width: 0, height: 0 } } : null) }
              : { fontFamily: t.font, color: on ? dec : t.btnText };
            const side = l.id === 'auto' ? ''
              : tc.downloading === l.id ? 'GETTING…' : l.installed ? 'ON PHONE' : tc.onDownload ? 'GET' : '';
            const keyC = pt.metal ? pt.winText : t.btnText;
            const keyB = pt.metal ? pt.winText : t.btnBorder;
            const warnRow = !!txMissing && l.id === txMissing.code;
            /* ★★ PREFERRED FOR AUTO (Stuart, 2026-10-17: "I can say Auto mode try English, French, Dutch, German, Spanish
             *    first"). A ☆ adds the language to the END of the ★ list and shows its place (★1, ★2 …); tapping it
             *    again takes it out. ★★ AND ★ KEEPS IT (2026-10-17 night): on iOS a ★ language holds one of Apple's
             *    places, so the system never tidies it away — a ★ on a language not on the device GETs it first (same
             *    confirm as GET). At most 4 (the phone's language takes the fifth place); when full the ☆ dims and
             *    the line under the list says so. Android: ★ only on rows ON PHONE (it orders AUTO's allow-list). */
            const prefAt = tc.preferred && l.id !== 'auto' ? tc.preferred.indexOf(l.id) : -1;
            const canPrefer = !!tc.onPreferred && !!tc.preferred && l.id !== 'auto' && (!!l.installed || !!tc.starGets) && tc.downloading !== l.id;
            const prefFull = !!tc.preferred && tc.preferred.length >= (tc.preferredMax ?? 4);
            return (
              <NavRow key={l.id}><MoreItem onPress={() => txPick(l.id)}
                onReveal={() => {
                  const y = txItemY.current[l.id];
                  if (y != null) txScroll.current?.scrollTo({ y: Math.max(0, y - 60), animated: true });
                }}>{(navFocused, navRef) => (
                <TouchableOpacity ref={navRef as any} activeOpacity={0.7} onPress={() => txPick(l.id)}
                  onLayout={e => { txItemY.current[l.id] = e.nativeEvent.layout.y; }}
                  style={[st.moreItem, st.txItem, { borderBottomColor: pt.metal ? pt.winRule : t.barBorder },
                          warnRow && [st.txWarnRow, { borderColor: txWarnC }],
                          navFocused && { backgroundColor: focusC.tint(0.16) }]}>
                  <Text style={[st.moreItemText, { flex: 1 }, rowText]} numberOfLines={1}>
                    {on ? '✓ ' : ''}{warnRow ? '\u26A0 ' : ''}{l.name.toUpperCase()}
                  </Text>
                  {!!side && (side === 'GET' ? (
                    <TxKey label="GET" onPress={() => tc.onDownload?.(l.id)} color={warnRow ? txWarnC : keyC}
                      style={warnRow ? undefined : { borderColor: keyB }}
                      a11y={warnRow ? `Get ${l.name}, the SDR's local language` : `Get ${l.name}`} />
                  ) : (
                    <Text style={[st.txSide, { color: keyC, opacity: 0.6 }]}>{side}</Text>
                  ))}
                  {canPrefer && (
                    <TxKey label={prefAt >= 0 ? `\u2605${prefAt + 1}` : '\u2606'} color={keyC} style={[st.txStar, { borderColor: keyB }, prefAt < 0 && { opacity: prefFull ? 0.35 : 0.7 }]}
                      onPress={() => tc.onPreferred?.(l.id)}
                      a11y={prefAt >= 0 ? `${l.name} is starred ${prefAt + 1}: AUTO prefers it and it stays on this device. Remove the star`
                           : prefFull ? `Star ${l.name}: the stars are full (${tc.preferredMax ?? 4}). Take one off first`
                           : `Star ${l.name}: AUTO prefers it and it stays on this device`} />
                  )}
                </TouchableOpacity>
              )}</MoreItem></NavRow>
            );
          })}
        </ScrollView>
      )}
      {txListOpen && !!tc.preferred && !!tc.onPreferred && tc.preferred.length >= (tc.preferredMax ?? 4) && (
        <Text style={[st.btnText, { fontFamily: t.font, fontSize: 11, opacity: 0.7, marginTop: 4, textAlign: 'left' }, { color: t.btnText }]}>
          {'\u2605'} is full ({tc.preferredMax ?? 4} of {tc.preferredMax ?? 4}) {'\u2014'} take a {'\u2605'} off one to star another.
        </Text>
      )}
      {!!tc.downloadNote && (
        <Text style={[st.btnText, { fontFamily: t.font, fontSize: 11, marginTop: 4, textAlign: 'left' }, { color: t.btnText }]}>
          {tc.downloadNote}
        </Text>
      )}
      <SubLabel label="TRANSLATE TO" />
      <NavRow><NavItem onPress={() => setTrListOpen(o => !o)}>{(navFocused, navRef) => pt.metal ? (
        <PopupKey ref={navRef as any} active pip onPress={() => setTrListOpen(o => !o)} focused={navFocused} height={38}
          style={{ alignSelf: 'stretch' }} accessibilityLabel={`Translate to: ${trHead}`}>
          {(legend) => (
            <View style={st.moreHeadMetal}>
              <Text style={[st.moreHeadText, { fontFamily: 'Atkinson Hyperlegible', fontWeight: '700', letterSpacing: 1, color: legend }]}
                    numberOfLines={1}>{trHead}</Text>
              <Text style={[st.moreChevron, { color: legend }]}>{trListOpen ? '▴' : '▾'}</Text>
            </View>
          )}
        </PopupKey>
      ) : (
        <TouchableOpacity ref={navRef as any} activeOpacity={0.8} onPress={() => setTrListOpen(o => !o)}
          accessibilityLabel={`Translate to: ${trHead}`}
          style={[st.moreHead, { borderColor: dec, backgroundColor: decBg }, navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}>
          <Text style={[st.moreHeadText, { fontFamily: t.font, color: dec }]} numberOfLines={1}>{trHead}</Text>
          <Text style={[st.moreChevron, { color: t.btnText }]}>{trListOpen ? '▴' : '▾'}</Text>
        </TouchableOpacity>
      )}</NavItem></NavRow>
      {trListOpen && (
        <ScrollView nestedScrollEnabled keyboardShouldPersistTaps="handled" contentContainerStyle={scrollLane}
                    style={[st.moreList, { borderColor: t.btnBorder }, pt.metal && windowStyle(pt)]}>
          {[{ id: '', name: 'OFF — show only what is said' }, ...txTargets].map(l => {
            // ★ The ✓ follows the ROW: a target stored as a variant folded into it ('ar-AE') still ticks Arabic.
            const on = l.id === tc.translateTo || (!!tc.translateTo && !!(l as any).ids?.includes(tc.translateTo));
            const keyC = pt.metal ? pt.winText : t.btnText;
            const rowText = pt.metal
              ? { fontFamily: 'Atkinson Hyperlegible', color: on ? pt.readout : pt.winText,
                  ...(on ? { textShadowColor: pt.readoutGlow, textShadowRadius: 4, textShadowOffset: { width: 0, height: 0 } } : null) }
              : { fontFamily: t.font, color: on ? dec : t.btnText };
            return (
              <NavRow key={l.id || 'off'}><MoreItem onPress={() => trPick(l.id)} onReveal={() => {}}>{(navFocused, navRef) => (
                <TouchableOpacity ref={navRef as any} activeOpacity={0.7} onPress={() => trPick(l.id)}
                  style={[st.moreItem, st.txItem, { borderBottomColor: pt.metal ? pt.winRule : t.barBorder },
                          navFocused && { backgroundColor: focusC.tint(0.16) }]}>
                  <Text style={[st.moreItemText, { flex: 1 }, rowText]} numberOfLines={1}>
                    {on ? '✓ ' : ''}{l.name.toUpperCase()}
                  </Text>
                  {!!(l as any).installed && (
                    <Text style={[st.txSide, { color: keyC, opacity: 0.6 }]}>ON PHONE</Text>
                  )}
                </TouchableOpacity>
              )}</MoreItem></NavRow>
            );
          })}
        </ScrollView>
      )}
      <Text style={[st.btnText, { fontFamily: t.font, fontSize: 11, opacity: 0.7, marginTop: 6, textAlign: 'left' }, { color: t.btnText }]}>
        On this device, free and private — nothing is sent anywhere.{tc.autoNote ? ` ${tc.autoNote}` : ''} Clear speech works best; noisy SSB and airband will be patchy.
      </Text>
    </>
  ) : null;
  const isWhite = t.name === 'white';
  const [moreOpen, setMoreOpen] = useState(false);
  // ★★★ SYNC DEFAULTS ON FOR A DUAL-SIDEBAND MODE. On AM, SAM, DSB or any FM the passband IS
  // symmetric about the carrier — the two edges are one number wearing two hats — so starting with
  // them unlinked means every bandwidth change has to be made twice, and a user who moves only one
  // has quietly made the filter lopsided on a signal that has no reason to be
  // (Stuart, 2026-07-31). SSB and CW are the opposite: one sideband, edges genuinely independent.
  // ★★ Keyed on the CLASS, not the mode, so it flips only when crossing between symmetric and
  // single-sideband. Toggling it by hand within a mode therefore STICKS — switching AM→SAM will not
  // undo your choice, and we are not fighting the user every render.
  // ★★ b101 (Stuart 12-02, bwLink.ts): unlinked on arrival in a one-sided mode (USB/LSB/CW/ECSS); back to the listener's
  //    OWN symmetric-group choice (default linked) on arrival in AM/SAM/FM… — an unlink by hand in AM stays for AM.
  const symmetric = symmetricPassband(current);
  const [bwSync, setBwSyncRaw] = useState(() => linkOnArrival(current, bwLinkMem));
  useEffect(() => { setBwSyncRaw(linkOnArrival(current, bwLinkMem)); }, [symmetric]);   // eslint-disable-line react-hooks/exhaustive-deps
  const setBwSync = (f: (p: boolean) => boolean) => setBwSyncRaw(p => { const v = f(p); bwLinkMem = rememberLink(current, v, bwLinkMem); return v; });
  const bwStep = bwEdgeMax > 20000 ? 1000 : 50;
  const showBw = onFilterBoth != null;
  /* ★★ V12 AUTO: what the sliders show (AUTO's edges while it cuts — never sent back), and the manual override — a
   *  drag while AUTO is on turns it off for this session first, then moves the edge as it always did. */
  const { low: filterLow, high: filterHigh } = shownEdges({ low: ownLow, high: ownHigh }, !!autoBw?.on, autoBw?.state ?? null);
  // ★★ b101 narrowed = the SERVER says it is on and cutting (bwAuto.ts shownEdges' rule), never this key alone
  // ★★★ b101 …and narrower than the listener's own (opened in a broadcast band it can be WIDER: that is not "narrowed")
  const autoCutting = !!autoBw?.state?.on && !!autoBw.state?.cut && (filterLow > ownLow || filterHigh < ownHigh);
  const autoOffSent = useRef(false);   // ★ one "off" per drag, not one per slider event before the re-render lands
  useEffect(() => { if (autoBw?.on) autoOffSent.current = false; }, [autoBw?.on]);
  const dragBw = (low: number, high: number, edge: 'low' | 'high') => {
    // ★★★ b101 SSB's voice top (USB's high, LSB's low, unlinked): AUTO stays on and takes the new width as its ceiling
    if (autoBw?.on && dragKeepsAuto(current, edge, bwSync)) { autoBw.onCeiling?.(); onFilterBoth?.(low, high); return; }
    if (autoBw?.on && !autoOffSent.current) { autoOffSent.current = true; if (autoBw.onDragOff) autoBw.onDragOff(); else autoBw.onToggle(false); }
    onFilterBoth?.(low, high);
  };
  // Collapse the decoder dropdown when the sheet closes, so reopening it lands on
  // the current decoder (the scroll-to-active effect only fires on open) instead
  // of staying open scrolled to the top.
  useEffect(() => { if (!visible) setMoreOpen(false); }, [visible]);

  const list = modes && modes.length ? modes : MODES.map(m => ({ id: m, label: m.toUpperCase() }));
  const common = sortModes(list.filter(isCommon), m => m.id);   // ★★ MODE_ORDER: analogue, SAM/ECSS, then digital (Stuart 11-20)
  // Decoder/digital list — OWRX reports these in server-add order (no order at
  // all), so sort alphabetically by label to make the long list scannable.
  const others = useMemo(
    () => list.filter(m => !isCommon(m))
              .sort((a, b) => a.label.localeCompare(b.label, undefined, { sensitivity: 'base' })),
    [list],
  );
  const currentInOthers = others.find(m => m.id === current);
  const activeDecInOthers = activeDecoder ? others.find(m => m.id === activeDecoder) : undefined;
  // The carrier label for the "Decoding X over Y" caption (e.g. USB).
  const carrierLabel = (common.find(m => m.id === current) ?? list.find(m => m.id === current))?.label.toUpperCase() ?? String(current).toUpperCase();

  // Remember the spot: when the dropdown opens, jump to the active decoder so
  // the user lands where they were instead of scrolling a long list.
  const moreScroll = useRef<ScrollView | null>(null);
  const itemY = useRef<Record<string, number>>({});
  useEffect(() => {
    if (!moreOpen) return;
    const target = activeDecInOthers ?? currentInOthers;   // active decoder, else current mode
    if (!target) return;
    // Read the captured y INSIDE the delay so onLayout has populated it first.
    const id = setTimeout(() => {
      const y = itemY.current[target.id];
      if (y != null) moreScroll.current?.scrollTo({ y: Math.max(0, y - 8), animated: false });
    }, 60);
    return () => clearTimeout(id);
  }, [moreOpen, currentInOthers, activeDecInOthers]);

  /* ★★★ EACH DECODER'S OPTIONS, POPPED OUT OF ITS OWN KEY (Stuart, 2026-10-29: "these need to open in line … the
   *  background shaded to show they are the DSC controls" — "any decoder with options RTTY WEFAX etc"). Drawn by KeyGrid on
   *  the shaded panel under the row the key is in, while that decoder is the one selected; deselecting folds it away.
   *  NAVTEX and SSTV have no options (none on the web either), so their keys open nothing. */
  const capText = [st.decCaption, { fontFamily: t.font, color: pt.metal ? undefined : t.btnText }, pt.metal && engraveText(pt, pt.note)];
  const optionsFor = (id: string | null | undefined): React.ReactNode => {
    const dc = decoderControls;
    if (!id) return null;
    if (id === 'transcribe') return txShown ? transcribeCallout : null;
    if (!dc || dc.decMode !== id) return null;
    /* ★★ V12 beta90 BAND (Stuart 2026-11-21: "a band selection in the decoder box header and the normal tune buttons could
     *  fine tune it"): a pick puts the window on the band's segment; tuned off its centre the row reads "40 m · tuned" (or
     *  "—" on no band) — it never snaps back. Not drawn where no band's window fits. */
    const skimBandRow = (kind: SkimKind, width: number) => {
      const list = dc.skimBandsFor?.(kind, width) ?? [];
      if (!list.length) return null;
      const at = skimBandAtDial(list.map((x) => x.band), width, dc.tunedHz ?? 0);
      const exact = at.exact ? at.point : null;
      /* ★★ V12 beta90 follow-up: the band's WINDOWS (the server's points), drawn only for the band the dial is on and only
       *  when it has more than one — a band chip goes to its first window. */
      const cur = at.band ? list.find((x) => x.band.id === at.band!.id) : undefined;
      return (<>
        <SubLabel label="BAND" />
        <OptRow>
          {list.map((x) => (
            <SegBtn key={x.band.id} label={x.band.name} active={!!exact && exact.band.id === x.band.id} onPress={() => dc.onSkimBand?.(x.points[0].hz)} />
          ))}
        </OptRow>
        {!!cur && cur.points.length > 1 && (
          <OptRow>{cur.points.map((q) => (
            <SegBtn key={q.hz} label={skimPointLabel(q)} active={exact?.hz === q.hz} onPress={() => dc.onSkimBand?.(q.hz)} />
          ))}</OptRow>
        )}
        {!exact && <Text style={capText}>{'Band: ' + skimOffLabel(at)}</Text>}
      </>);
    };
    switch (id) {
      /* ★★ V12 RTTY: the VIEW row first where this server has the skimmer (docs/v12/RTTY-SKIMMER.md) — ONE SIGNAL keeps
       *  the decoder's own settings under it; SKIMMER has only its WIDTH (every signal's settings are found for it). */
      case 'rtty':
        return (<>
          {!!dc.rttySkimAvail && dc.skimAvail !== false && (<>
            <SubLabel label="VIEW" />
            <OptRow>
              <SegBtn label="ONE SIGNAL" active={!dc.rttySkim} onPress={() => dc.onRttyView?.(false)} />
              <SegBtn label="SKIMMER" active={!!dc.rttySkim} onPress={() => dc.onRttyView?.(true)} />
            </OptRow>
          </>)}
          {dc.rttySkimAvail && dc.rttySkim ? (<>
            {skimBandRow('rtty', dc.rttyWidth ?? CW_DEFAULT_WIDTH)}
            <SubLabel label="WIDTH" />
            <OptRow>{CW_WIDTHS.map((w) => (
              <SegBtn key={w} label={`${w / 1000} kHz`} active={(dc.rttyWidth ?? CW_DEFAULT_WIDTH) === w} onPress={() => dc.onRttyWidth?.(w)} />
            ))}</OptRow>
            <Text style={capText}>{rttySkimHintText(dc.rttyWidth ?? CW_DEFAULT_WIDTH)}</Text>
          </>) : dc.rttySettings && dc.onRttySettings ? <RttySettingsRows s={dc.rttySettings} onChange={dc.onRttySettings} /> : null}
        </>);
      /* ★★ THE STATION IS AUTO-PICKED FROM THE DIAL, and this is the override. Auto is right nearly always — nobody lands
          on 77.5 kHz by accident — but 60 kHz is genuinely TWO stations (MSF in the UK, WWVB in the US) and the tell is the
          RECEIVER's location, which not every server publishes (Stuart, 2026-08-13). AUTO is a real choice and the default. */
      case 'time':
        return (<>
          <SubLabel label="STATION" />
          <OptRow>{(['auto', 'msf', 'dcf77', 'tdf', 'wwv', 'wwvb', 'jjy', 'rwm'] as const).filter(v => v !== 'tdf' || dc.timeTdf).map(v => (
            <SegBtn key={v} label={v.toUpperCase()} active={(dc.timeStation ?? 'auto') === v} onPress={() => dc.onTimeStation?.(v)} />
          ))}</OptRow>
          {/* ★ where to tune for the station picked, and in which mode (the web's #timeHint, utils/timeStations) */}
          <Text style={capText}>{timeHintText(dc.timeStation ?? 'auto')}</Text>
        </>);
      /* ★ V12 CW: the web's VIEW and WIDTH rows and its hint (cwList cwHintText). WIDTH only for the skimmer. */
      case 'cw':
        return (<>
          {dc.skimAvail !== false && (<>
          <SubLabel label="VIEW" />
          <OptRow>
            <SegBtn label="ONE SIGNAL" active={!dc.cwSkim} onPress={() => dc.onCwView?.(false)} />
            <SegBtn label="SKIMMER" active={!!dc.cwSkim} onPress={() => dc.onCwView?.(true)} />
          </OptRow>
          </>)}
          {!!dc.cwSkim && (<>
            {skimBandRow('cw', dc.cwWidth ?? CW_DEFAULT_WIDTH)}
            <SubLabel label="WIDTH" />
            <OptRow>{CW_WIDTHS.map((w) => (
              <SegBtn key={w} label={`${w / 1000} kHz`} active={(dc.cwWidth ?? CW_DEFAULT_WIDTH) === w} onPress={() => dc.onCwWidth?.(w)} />
            ))}</OptRow>
          </>)}
          <Text style={capText}>{cwHintText(!!dc.cwSkim, dc.cwWidth ?? CW_DEFAULT_WIDTH)}</Text>
        </>);
      /* ★ V12 PSK: the web's VIEW and SEGMENT rows and its hint (cwList pskHintText). SEGMENT only for the skimmer. */
      case 'psk':
        return (<>
          {dc.skimAvail !== false && (<>
          <SubLabel label="VIEW" />
          <OptRow>
            <SegBtn label="ONE SIGNAL" active={!dc.pskSkim} onPress={() => dc.onPskView?.(false)} />
            <SegBtn label="SKIMMER" active={!!dc.pskSkim} onPress={() => dc.onPskView?.(true)} />
          </OptRow>
          </>)}
          {!!dc.pskSkim && (<>
            {skimBandRow('psk', dc.pskWidth ?? PSK_DEFAULT_WIDTH)}
            <SubLabel label="SEGMENT" />
            <OptRow>{PSK_WIDTHS.map((w) => (
              <SegBtn key={w} label={`${w / 1000} kHz`} active={(dc.pskWidth ?? PSK_DEFAULT_WIDTH) === w} onPress={() => dc.onPskWidth?.(w)} />
            ))}</OptRow>
          </>)}
          <Text style={capText}>{pskHintText(!!dc.pskSkim, dc.pskWidth ?? PSK_DEFAULT_WIDTH)}</Text>
        </>);
      /* ★ V12 JTTY: the announced calling frequencies this radio reaches (preliminary — WSJT-X 3.2 RCs) and the hint. */
      case 'jtty':
        return (<>
          {!!dc.jttyDials?.length && (<>
            <SubLabel label="BAND" />
            <OptRow>{dc.jttyDials.map((d) => (
              <SegBtn key={d.hz} label={d.label} active={Math.abs((dc.tunedHz ?? 0) - d.hz) < 3000} onPress={() => dc.onJttyDial?.(d.hz)} />
            ))}</OptRow>
          </>)}
          <Text style={capText}>{JTTY_HINT}</Text>
        </>);
      /* ★ V12 NCDXF beacons: the five beacon frequencies this radio reaches (CW) and the hint. */
      case 'ncdxf':
        return (<>
          {!!dc.ncdxfBands?.length && (<>
            <SubLabel label="BAND" />
            <OptRow>{dc.ncdxfBands.map((d) => (
              <SegBtn key={d.hz} label={d.label} active={Math.abs((dc.tunedHz ?? 0) - d.hz) < 1500} onPress={() => dc.onNcdxfBand?.(d.hz)} />
            ))}</OptRow>
          </>)}
          {!!dc.ncdxfFollow && (<>
            {/* ★★ V12 FOLLOW (Stuart 2026-11-16): one beacon, up the bands, on this listener's own dial only */}
            <SubLabel label="FOLLOW" />
            <OptRow>
              <SegBtn label={'\u2039'} active={false} onPress={() => dc.ncdxfFollow!.onStep(-1)} />
              <SegBtn label={dc.ncdxfFollow.call} active={false} onPress={() => dc.ncdxfFollow!.onStep(1)} />
              <SegBtn label={'\u203a'} active={false} onPress={() => dc.ncdxfFollow!.onStep(1)} />
              <SegBtn label="FOLLOW" active={dc.ncdxfFollow.on} onPress={dc.ncdxfFollow.onToggle} />
            </OptRow>
            <Text style={capText}>{NCDXF_FOLLOW_HINT}</Text>
          </>)}
          <Text style={capText}>{NCDXF_HINT}</Text>
        </>);
      /* ★★ V12 DTMF + 5-tone: which decoders run (never both off), the 5-tone STANDARD — AUTO, one table pinned under it — and
       *  the hint (where digits are shown). */
      case 'tones': {
        const ts = dc.tonesSettings;
        if (!ts) return <Text style={capText}>{TONES_HINT}</Text>;
        const set = (o: Partial<TonesOptions>) => {
          const n = { ...ts, ...o };
          if (!n.dtmf && !n.five) { if (o.dtmf === false) n.five = true; else n.dtmf = true; }
          dc.onTonesSettings?.(n);
        };
        return (<>
          <SubLabel label="DECODE" />
          <OptRow>
            <SegBtn label="DTMF" active={ts.dtmf} onPress={() => set({ dtmf: !ts.dtmf })} />
            <SegBtn label="5-TONE" active={ts.five} onPress={() => set({ five: !ts.five })} />
          </OptRow>
          <SubLabel label="5-TONE STANDARD" />
          <OptRow>{FIVE_TONE_STANDARDS.map((x) => (
            <SegBtn key={x.id} label={x.label} active={ts.standard === x.id} onPress={() => set({ standard: x.id })} />
          ))}</OptRow>
          <Text style={capText}>{TONES_HINT}</Text>
        </>);
      }
      /* ★★ V12 balloons: AUTO, and the pins under it — RTTY speed, bits, polarity, shift; Horus spacing — and the hint. */
      case 'balloon': {
        const bs = dc.balloonSettings;
        if (!bs) return <Text style={capText}>{BALLOON_HINT}</Text>;
        const row = (label: string, k: keyof BalloonSettings, vals: readonly number[]) => (<>
          <SubLabel label={label} />
          <OptRow>{vals.map((v) => (
            <SegBtn key={v} label={balloonPinLabel(k, v)} active={bs[k] === v} onPress={() => dc.onBalloonSettings?.({ ...bs, [k]: v })} />
          ))}</OptRow>
        </>);
        return (<>
          {row('RTTY SPEED', 'baud', BALLOON_BAUDS)}
          {row('BITS', 'bits', BALLOON_BITS)}
          {row('POLARITY', 'reverse', BALLOON_POLARITY)}
          {row('SHIFT', 'shift', BALLOON_SHIFTS)}
          {row('HORUS SPACING', 'horusSpacing', BALLOON_SPACINGS)}
          <Text style={capText}>{BALLOON_HINT}</Text>
        </>);
      }
      /* ★★ V12 DSC: DISTRESS (every band this radio reaches) and the ROUTINE channels (ITU-R M.541) of the band the dial is
          on — each tuned as a DSC receiver does (USB 1.7 kHz below the ASSIGNED frequency, or Ch 70 NFM) — and the hint. */
      case 'dsc':
        return (<>
          {!!dc.dscChans?.length && (<>
            <SubLabel label="DISTRESS" />
            <OptRow>{dc.dscChans.map((c) => (
              <SegBtn key={c.hz} label={c.label} active={dscChannelOn(c, dc.tunedHz ?? 0, String(current))} onPress={() => dc.onDscChan?.(c)} />
            ))}</OptRow>
          </>)}
          {!!dc.dscRoutine?.length && (<>
            <SubLabel label={`ROUTINE · ${dc.dscBandLabel ?? ''}`.replace(/ · $/, '')} />
            <OptRow>{dc.dscRoutine.map((c) => (
              <SegBtn key={c.hz} label={c.label} active={dscChannelOn(c, dc.tunedHz ?? 0, String(current))} onPress={() => dc.onDscChan?.(c)} />
            ))}</OptRow>
          </>)}
          <Text style={capText}>{DSC_HINT}</Text>
        </>);
      /* ★ V12 APRS: the web's PACKET row, its TUNE key and hint (tracks.ts aprsTuneFor / aprsHintText). */
      case 'aprs': {
        // ★★ V12 (docs/v12/AX25-9600-FX25-IL2P.md): AUTO · VHF 1200 · 9600 · HF 300 from the capability — the web's
        //    packetSegRender. A greyed choice is drawn with "·" round its label and its press says why (never hidden,
        //    never live). FX.25 / IL2P sit under 1200 and 9600; 9600 has no TUNE (no one channel). An older server: the
        //    two old choices, exactly as before.
        if (!dc.packetCaps || !dc.onPacketMode) return (<>
          <SubLabel label="PACKET" />
          <OptRow>
            <SegBtn label="VHF 1200" active={(dc.aprsBaud ?? 1200) === 1200} onPress={() => dc.onAprsBaud?.(1200)} />
            <SegBtn label="HF 300" active={dc.aprsBaud === 300} onPress={() => dc.onAprsBaud?.(300)} />
          </OptRow>
          <OptRow>
            <SegBtn label={aprsTuneFor(dc.aprsBaud ?? 1200, dc.aprsHz ?? 144.8e6).label} active={false} onPress={() => dc.onAprsTune?.()} />
          </OptRow>
          <Text style={capText}>{aprsHintText(dc.aprsBaud ?? 1200, dc.aprsHz ?? 144.8e6)}</Text>
        </>);
        const pm = dc.packetMode ?? '1200';
        const tune = packetTune(pm, dc.aprsHz ?? 144.8e6);
        const fx = dc.pktFx25 !== false, il = dc.pktIl2p !== false;
        return (<>
          <SubLabel label="PACKET" />
          <OptRow>{packetChoices(dc.packetCaps).map((c) => (
            <SegBtn key={c.id} label={c.why ? `\u00b7 ${c.label} \u00b7` : c.label} active={pm === c.id}
                    onPress={() => (c.why ? dc.onDecWhy?.(c.label, c.why) : dc.onPacketMode?.(c.id))} />
          ))}</OptRow>
          {packetFecShown(dc.packetCaps, pm) && (<>
            <SubLabel label="FEC" />
            <OptRow>
              <SegBtn label="FX.25" active={fx} onPress={() => dc.onPacketFec?.(!fx, il)} />
              <SegBtn label="IL2P" active={il} onPress={() => dc.onPacketFec?.(fx, !il)} />
            </OptRow>
          </>)}
          {!!tune && (
            <OptRow>
              <SegBtn label={tune.label} active={false} onPress={() => dc.onAprsTune?.()} />
            </OptRow>
          )}
          <Text style={capText}>{packetHint(pm, dc.aprsHz ?? 144.8e6)}</Text>
        </>);
      }
      /* ★ V12 EAS / SAME: no settings — the hint only. */
      case 'same':
        return <Text style={capText}>{SAME_HINT}</Text>;
      case 'selcal':
        return <Text style={capText}>{SELCAL_HINT}</Text>;
      /* ★ V12 VOR / ILS and 406 MHz beacons: no settings — AUTO; the hint only. */
      case 'vor':
        return <Text style={capText}>{VOR_HINT}</Text>;
      case 'sarsat':
        return <Text style={capText}>{SARSAT_HINT}</Text>;
      /* ★ V12 2G HF ALE: no settings — nothing to choose (the standard fixes the tones and rate; the dial is the channel). */
      case 'ale':
        return <Text style={capText}>{ALE_HINT}</Text>;
      /* ★ V12 FELD HELL: no settings — the hint only (the tone is found by itself). */
      case 'hell':
        return <Text style={capText}>{HELL_HINT}</Text>;
      /* ★★★ V12 AUTO DECODERS' FALLBACK CONTROLS, RTTY's pattern (autoModes.ts): a first row of AUTO and the groups, then
          the chosen group's own row — every key the SERVER's data, never a list of ours — and the hint. */
      case 'mfsk':
        return (<>
          <GroupedModeRows list={dc.tmModes?.mfsk ?? []} value={dc.tmMode?.mfsk ?? 'auto'} first="FAMILY" second="MODE"
                           onChange={(v) => dc.onTextMode?.('mfsk', v)} />
          <Text style={capText}>{TEXT_FAMILY_HINT.mfsk}</Text>
        </>);
      case 'paging':
        return (<>
          <GroupedModeRows list={dc.pagingModes ?? []} value={dc.pagingMode ?? 'auto'} first="PROTOCOL" second="RATE"
                           onChange={(v) => dc.onPagingMode?.(v)} />
          <Text style={capText}>{PAGING_HINT}</Text>
        </>);
      case 'wefax':
        return (<>
          <SubLabel label="LPM" />
          <OptRow>{[60, 120, 240].map(v => (
            <SegBtn key={v} label={String(v)} active={dc.wefaxLpm === v} onPress={() => dc.onWefaxLpm?.(v)} />
          ))}</OptRow>
        </>);
      default: return null;
    }
  };
  /** The key whose options are open: the selected decoder, or TRANSCRIBE while it is on / chosen. */
  const openDec = decoderControls?.decMode ?? null;
  const openOpts = optionsFor(openDec);
  const txOpts = optionsFor('transcribe');
  /* ★★★ VIEWS (Stuart, 2026-10-29: "Gallery and Transcribe need to move and live with the Map View as these are on device
   *  items anyway" — "Views is fine"): the MAP of what has been spotted, the server's GALLERY, and TRANSCRIBE (on this
   *  device). The same uniform keys; TRANSCRIBE's options pop out of it like a decoder's. */
  /** One VIEWS key: a plain action (no pip — it opens a view), its line glyph beside the legend like every other key. */
  const viewKey = (id: string, label: string, iconId: string | null, onPress: () => void, a11y?: string) => (
    <NavItem key={id} onPress={onPress}>{(nf, nr) => pt.metal ? (
      <MetalKey navRef={nr} focused={nf} label={label} onPress={onPress} iconId={iconId ?? undefined} stack={stackIco} />
    ) : (
    <TouchableOpacity ref={nr as any} accessibilityLabel={a11y}
      style={[st.btn, { borderColor: t.btnBorder, paddingVertical: iconId ? icoPad : 10 },
              nf && { borderColor: focusC.ring, borderWidth: 2 }]}
      onPress={onPress} activeOpacity={0.8}>
      {iconId
        ? <ModeLabel id={iconId} stack={stackIco} numberOfLines={1} color={t.btnText}
                     style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: t.btnText }]}>{label}</ModeLabel>
        : <Text numberOfLines={1} style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: t.btnText }]}>{label}</Text>}
    </TouchableOpacity>)}</NavItem>
  );
  /* ★★ Every map and picture page joins VIEWS as a uniform key (Stuart, 2026-10-29): the MAP of what has been spotted, an
   *  OpenWebRX's MAP and FILES (its combined map and its decoded-image gallery), an UberSDR's own HFDL / DIGI / CW maps,
   *  the server's GALLERY and TRANSCRIBE. The colour map and picture emoji became line glyphs like every other key's. */
  const viewItems = [
    { id: 'map', node: spotsShown && spotsControls?.showMap
        ? viewKey('map', spotsControls.mapLabel || 'MAP', 'map', () => spotsControls.onSpotsMap?.(),
                  spotsControls.mapLabel ? 'Digi modes map — the stations heard on the digital modes and APRS, background decoding and every listener' : 'Map of the spots') : null },
    // ★★★ V12 beta90 AVIATION and SHIPPING beside DIGI MODES (Stuart, 2026-11-21) — only where the server has something
    { id: 'avmap', node: decoderControls?.avMapAvail && decoderControls.onAvMap
        ? viewKey('avmap', 'AVIATION', 'acars', () => decoderControls.onAvMap?.(), 'Aviation map — every aircraft this server heard: ADS-B, ACARS, VDL2, HFDL and ADS-C') : null },
    { id: 'shipmap', node: decoderControls?.shipMapAvail && decoderControls.onShipMap
        ? viewKey('shipmap', 'SHIPPING', 'ais', () => decoderControls.onShipMap?.(), 'Shipping map — ships (AIS), DSC calls and NAVTEX') : null },
    { id: 'owrxmap', node: owrxPages ? viewKey('owrxmap', 'MAP', 'map', owrxPages.onMap, 'OpenWebRX map') : null },
    { id: 'owrxfiles', node: owrxPages
        ? viewKey('owrxfiles', 'FILES', 'files', owrxPages.onFiles, 'OpenWebRX files — the decoded pictures') : null },
    ...serverMapKeys.map((m) => ({ id: `srvmap-${m.kind}`, node: viewKey(`srvmap-${m.kind}`, m.label, m.icon,
                                                                         () => onServerMap!(m.kind), m.a11y) })),
    // ★★★ beta96 VIEWS' AIR & SEA right beside GALLERY (Stuart 11-26)
    { id: 'airseaview', node: decoderControls?.airSeaViewAvail && decoderControls.onAirSeaView
        ? viewKey('airseaview', 'AIR & SEA', 'adsb', () => decoderControls.onAirSeaView?.(), 'AIR & SEA — every aircraft, ship, NAVTEX station, sonde and navaid this server holds, on one map. A viewer: nothing here moves the radio') : null },
    { id: 'gallery', node: decoderControls?.galleryAvail ? galleryKey() : null },
    { id: 'dxlog', node: decoderControls?.dxLogAvail ? dxLogKey() : null },
    { id: 'transcribe', node: txShown ? transcribeKey : null },
  ].filter(v => !!v.node);
  /* The spots section's own toggles that are not views (an UberSDR's CW SPOTS and STT; DIGITAL SPOTS / BAND where the
   *  decoder section is not drawn). */
  const spotItems = !(spotsShown && spotsControls) ? [] : [
    { id: 'spots', node: !spotsInBands ? spotsKey(false) : null },
    { id: 'spotsband', node: !!spotsControls.band && !bandInWhole ? spotsBandKey() : null },
    { id: 'cwspots', node: spotsControls.showCwStt ? (
      <NavItem key="cwspots" onPress={() => spotsControls.onSpotsToggle('cw')}>{(nf, nr) => pt.metal ? (
        <MetalKey navRef={nr} focused={nf} label="CW SPOTS" active={spotsControls.spotsKind === 'cw'} pip
          onPress={() => spotsControls.onSpotsToggle('cw')} iconId="cw" stack={stackIco} />
      ) : (
      <TouchableOpacity ref={nr as any} style={[st.btn, { borderColor: spotsControls.spotsKind === 'cw' ? dec : t.btnBorder, paddingVertical: icoPad },
                                spotsControls.spotsKind === 'cw' && { backgroundColor: decBg },
                                nf && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={() => spotsControls.onSpotsToggle('cw')} activeOpacity={0.8}>
        <ModeLabel id="cw" stack={stackIco} color={spotsControls.spotsKind === 'cw' ? dec : t.btnText}
                   style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: spotsControls.spotsKind === 'cw' ? dec : t.btnText }]}>CW SPOTS</ModeLabel>
      </TouchableOpacity>)}</NavItem>
    ) : null },
    { id: 'stt', node: spotsControls.showCwStt ? (
      <NavItem key="stt" onPress={spotsControls.onSttToggle}>{(nf, nr) => pt.metal ? (
        <MetalKey navRef={nr} focused={nf} label="STT" active={spotsControls.sttActive || spotsControls.sttSelected} pip
          onPress={spotsControls.onSttToggle} />
      ) : (
      <TouchableOpacity ref={nr as any} style={[st.btn, { borderColor: (spotsControls.sttActive || spotsControls.sttSelected) ? dec : t.btnBorder, paddingVertical: 10 },
                                spotsControls.sttActive && { backgroundColor: decBg },
                                nf && { borderColor: focusC.ring, borderWidth: 2 }]}
        onPress={spotsControls.onSttToggle} activeOpacity={0.8}>
        <Text style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: (spotsControls.sttActive || spotsControls.sttSelected) ? dec : t.btnText }]}>STT</Text>
      </TouchableOpacity>)}</NavItem>
    ) : null },
  ].filter(v => !!v.node);

  const pick = (id: string) => { onSelect(id as Mode); onClose(); };

  // Keyboard / D-pad navigation — shared machinery (PanelNav). Each grid is a NavRow,
  // so up/down moves between grids and left/right within one.
  // ★ The decoders list is a dropdown the highlight opens with Enter (the [D] letter and its key cap went with the
  // rest of the shortcuts, 2026-10-18); Back leaves it without choosing, like every other dropdown.

  const { navCtx, scrollProps } = usePanelNav(visible, {
    onTimeout: onClose,
    // Back closes the decoder list first; only then does it close the card (SDRScreen).
    onBack: () => { if (moreOpen) { setMoreOpen(false); return true; } return false; },
  });

  return (
    <Modal visible={visible} transparent animationType="none" onRequestClose={onClose}
           supportedOrientations={['portrait', 'landscape', 'landscape-left', 'landscape-right']}>
      <RotateSheet><SheetRise>
      {/* ★★★ Transparency OFF: the tap-to-close view stays, the dim goes (§10.2). */}
      {/* ★★ NO DIM behind a bottom sheet (Stuart, 2026-10-04): the scrim filled only the space ABOVE the sheet, so on a
          wide window — sheets are capped at 640 pt — the top half went dark and the strips beside the sheet stayed
          clean. "I don't mind not having the transparency layer when the menu is up". The tap-to-close view stays. */}
      <PopupScrim style={st.backdrop} color="transparent" onPress={onClose} onTouchStart={noteTouchInteraction} />
      <Animated.View style={[{ transform: [{ translateY: sheetDrag.y }] }, st.sheet, sheetCap, { borderTopColor: t.barBorder }, surf.opaque && !pt.metal && { backgroundColor: surf.fill(SHEET_BG) },
                    metalFrame, metalFrame && { paddingTop: 0 }]} onTouchStart={noteTouchInteraction}>
        <PopupPlate />
        <PopupHandle drag={sheetDrag} />
        {/* Scrolls when the content (decoders + callout + extensions + maps) overflows on a
            small screen (§7). Capped so big screens render static as before. */}
        <ScrollView {...scrollProps} style={{ maxHeight: winH * 0.82 }} showsVerticalScrollIndicator={false}
                    keyboardShouldPersistTaps="handled">
        <NavCtx.Provider value={navCtx}>
        <Text style={[st.sheetLabel, secLbl]}>
          DEMODULATOR
        </Text>
        <View style={lockDim}>
        <NavRow><View style={st.grid}>
          {common.map(m => (
            <NavItem key={m.id} onPress={() => pick(m.id)}>{(navFocused, navRef) => pt.metal ? (
              <MetalKey navRef={navRef} focused={navFocused} label={m.label.toUpperCase()} active={m.id === current} pip
                onPress={() => pick(m.id)} fontSize={13} a11y={(m as { a11y?: string }).a11y} />
            ) : (
            <TouchableOpacity
              ref={navRef as any}
              style={[
                st.btn,
                { borderColor: t.btnBorder, paddingVertical: isWhite ? 12 : 10 },
                m.id === current && { backgroundColor: t.btnActiveBg, borderColor: t.btnActiveBdr },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 },
              ]}
              onPress={() => pick(m.id)}
              accessibilityRole="button" accessibilityState={{ selected: m.id === current }}
              accessibilityLabel={(m as { a11y?: string }).a11y ?? m.label}
            >
              <Text style={[
                st.btnText,
                { fontFamily: t.font, fontSize: isWhite ? 15 : 14, color: t.btnText },
                m.id === current && { color: t.btnActiveText },
              ]}>
                {m.label.toUpperCase()}
              </Text>
            </TouchableOpacity>
            )}</NavItem>
          ))}
          {dabInGrid && decoderControls?.dabAvail && (
            <NavItem key="dab" onPress={() => decoderControls.onDab?.()}>{(navFocused, navRef) => pt.metal ? (
              <MetalKey navRef={navRef} focused={navFocused} label="DAB" active={!!decoderControls.dabOn} pip
                onPress={() => decoderControls.onDab?.()} fontSize={13} iconId="dab" stack={stackIco} />
            ) : (
            <TouchableOpacity ref={navRef as any}
              style={[st.btn,
                { borderColor: t.btnBorder, paddingVertical: stackIco ? 4 : isWhite ? 12 : 10 },
                decoderControls.dabOn && { backgroundColor: t.btnActiveBg, borderColor: t.btnActiveBdr },
                navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
              onPress={() => decoderControls.onDab?.()} activeOpacity={0.8}>
              <ModeLabel id="dab" stack={stackIco} color={decoderControls.dabOn ? t.btnActiveText : t.btnText}
                style={[st.btnText,
                { fontFamily: t.font, fontSize: isWhite ? 15 : 14, color: t.btnText },
                decoderControls.dabOn && { color: t.btnActiveText }]}>
                DAB
              </ModeLabel>
            </TouchableOpacity>
            )}</NavItem>
          )}
          {dabInGrid && adsbShown && adsbKey(true)}
          {dabInGrid && ismShown && ismKey(true)}
          {dabInGrid && ndbShown && ndbKey(true)}
          {dabInGrid && aisShown && aisKey(true)}
          {dabInGrid && aisShown && marShown && marKey(true)}
        </View></NavRow>
        {dabInGrid && adsbShown && adsbWhyLine}
        {dabInGrid && ismShown && ismWhyLine}
        {dabInGrid && ndbShown && ndbWhyLine}
        {dabInGrid && aisShown && aisWhyLine}

        {/* ★★ V12 FreeDV: AUTO finds RADE / 700D / 700E / 1600; a sub-mode by hand is the fallback when it cannot settle (house
            rule: auto decoders keep manual controls underneath). Only while the mode is FreeDV, only the server's own
            sub-modes; the lit key is the one the server's report names. In place of the width row, which FreeDV does
            not offer — its passband is the SSB channel the server sets. */}
        {String(current).toLowerCase() === 'freedv' && !!freedv && freedv.subs.length > 0 && (<>
          <SubLabel label="FREEDV MODE" />
          <OptRow>
            {(['auto', ...freedv.subs] as FreeDvChoice[]).map((v) => (
              <SegBtn key={v} label={v === 'auto' ? 'AUTO' : v} active={freedv.sub === v} onPress={() => freedv.onSub(v)} />
            ))}
          </OptRow>
          {/* ★ V12 the sideband (Stuart 2026-11-16): AUTO follows FreeDV's convention (LSB below 10 MHz, USB above);
              USB / LSB by hand for a station that does not. The server applies it; the lit key is its report's "sbSel". */}
          {!!freedv.onSb && (<>
            <SubLabel label="FREEDV SIDEBAND" />
            <OptRow>
              {FREEDV_SIDEBANDS.map((v) => (
                <SegBtn key={v} label={freedvSidebandLabel(v)} active={(freedv.sb ?? 'auto') === v} onPress={() => freedv.onSb?.(v)} />
              ))}
            </OptRow>
          </>)}
          <Text style={capText}>{FREEDV_HINT}</Text>
        </>)}

        {/* Bandwidth — mirrored sliders around the carrier: slide the LEFT one
            LEFT to widen the lower sideband, the RIGHT one RIGHT to widen the
            upper. SYNC mirrors both edges (AM/FM symmetric). */}
        {showBw && (
          <View style={st.bwMirrorRow}>
            <Text style={[st.bwEdgeVal, !pt.metal && { color: pt.gold.value }, pt.metal && { ...engraveText(pt, pt.value), fontWeight: '700' }]}>{filterLow >= 0 ? '+' : '−'}{fmtHz(Math.abs(filterLow))}</Text>
            <NavSlider style={st.bwHalfSlider} mirror
              minimumValue={-bwEdgeMax} maximumValue={-bwEdgeMin} step={bwStep}
              value={Math.max(-bwEdgeMax, Math.min(-bwEdgeMin, filterLow))}
              onValueChange={(v: number) => {
                if (v === filterLow) return;   // ★★ V12 an echo of the value we drew (AUTO's edge moving it) is not a drag
                if (bwSync) dragBw(v, -v, 'low');
                else        dragBw(v, filterHigh, 'low');
              }}
              minimumTrackTintColor={bwRest} maximumTrackTintColor={bwFill}
              thumbTintColor={pt.gold.thumb} />
            {/* ★★ V12 AUTO stacked ABOVE SYNC in the middle column — only where the server offers it for this mode.
                Without it the column is SYNC alone, exactly the row it always was. */}
            {autoBw ? (
              <View style={st.bwMidCol}>
              <NavRow><NavItem onPress={() => autoBw?.onToggle(!autoBw.on)}>{(navFocused, navRef) => pt.metal ? (
                <PopupKey ref={navRef as any} label="AUTO" active={!!autoBw?.on} pip onPress={() => autoBw?.onToggle(!autoBw.on)}
                  focused={navFocused} height={32} fontSize={11} hitSlop={6} style={{ minWidth: 62 }}
                  accessibilityLabel={`Automatic bandwidth, ${autoBw?.on ? (autoCutting ? 'on, narrowed' : 'on') : 'off'}`} accessibilityHint={AUTO_BW_HELP} />
              ) : (
              <TouchableOpacity hitSlop={6} ref={navRef as any}
                style={[st.bwSyncBtn, { borderColor: pt.ink.keyBorder }, autoBw?.on && { borderColor: pt.gold.selBorder, backgroundColor: pt.ink.keyBgAct },
                        navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
                onPress={() => autoBw?.onToggle(!autoBw.on)} activeOpacity={0.7}
                accessibilityRole="button" accessibilityState={{ selected: !!autoBw?.on }}
                accessibilityLabel={`Automatic bandwidth, ${autoBw?.on ? (autoCutting ? 'on, narrowed' : 'on') : 'off'}`} accessibilityHint={AUTO_BW_HELP}>
                <Text style={[st.bwSyncTxt, { color: autoBw?.on ? pt.gold.sel : pt.ink.key }]}>AUTO</Text>
              </TouchableOpacity>
              )}</NavItem></NavRow>
              <NavRow><NavItem onPress={() => setBwSync(p => !p)}>{(navFocused, navRef) => pt.metal ? (
                <PopupKey ref={navRef as any} label="SYNC" active={bwSync} pip onPress={() => setBwSync(p => !p)}
                  focused={navFocused} height={32} fontSize={11} hitSlop={6} style={{ minWidth: 62 }} />
              ) : (
              <TouchableOpacity hitSlop={6} ref={navRef as any}
                style={[st.bwSyncBtn, { borderColor: pt.ink.keyBorder }, bwSync && { borderColor: pt.gold.selBorder, backgroundColor: pt.ink.keyBgAct },
                        navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
                onPress={() => setBwSync(p => !p)} activeOpacity={0.7}>
                <Text style={[st.bwSyncTxt, { color: bwSync ? pt.gold.sel : pt.ink.key }]}>SYNC</Text>
              </TouchableOpacity>
              )}</NavItem></NavRow>
              </View>
            ) : (
            <NavRow><NavItem onPress={() => setBwSync(p => !p)}>{(navFocused, navRef) => pt.metal ? (
              <PopupKey ref={navRef as any} label="SYNC" active={bwSync} pip onPress={() => setBwSync(p => !p)}
                focused={navFocused} height={32} fontSize={11} hitSlop={6} style={{ minWidth: 62 }} />
            ) : (
            <TouchableOpacity hitSlop={6} ref={navRef as any}
              style={[st.bwSyncBtn, { borderColor: pt.ink.keyBorder }, bwSync && { borderColor: pt.gold.selBorder, backgroundColor: pt.ink.keyBgAct },
                      navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
              onPress={() => setBwSync(p => !p)} activeOpacity={0.7}>
              <Text style={[st.bwSyncTxt, { color: bwSync ? pt.gold.sel : pt.ink.key }]}>SYNC</Text>
            </TouchableOpacity>
            )}</NavItem></NavRow>
            )}
            <NavSlider style={st.bwHalfSlider}
              minimumValue={bwEdgeMin} maximumValue={bwEdgeMax} step={bwStep}
              value={Math.min(bwEdgeMax, Math.max(bwEdgeMin, filterHigh))}
              onValueChange={(v: number) => {
                if (v === filterHigh) return;  // ★★ V12 the same: only a real move is a manual override
                if (bwSync) dragBw(-v, v, 'high');
                else        dragBw(filterLow, v, 'high');
              }}
              minimumTrackTintColor={bwFill} maximumTrackTintColor={bwRest}
              thumbTintColor={pt.gold.thumb} />
            <Text style={[st.bwEdgeVal, !pt.metal && { color: pt.gold.value }, pt.metal && { ...engraveText(pt, pt.value), fontWeight: '700' }]}>{filterHigh < 0 ? '−' : '+'}{fmtHz(Math.abs(filterHigh))}</Text>
          </View>
        )}

        {/* Combo dropdown: all the digital / decoder modes the server offers */}
        {others.length > 0 && (
          <View style={st.moreWrap}>
            <NavRow><NavItem onPress={() => setMoreOpen(o => !o)}>{(navFocused, navRef) => pt.metal ? (
              // ★ Silver / black: a dome key whose pip is lit while a digital mode / decoder is the one in use.
              <PopupKey ref={navRef as any} active={!!(activeDecInOthers || currentInOthers)} pip
                onPress={() => setMoreOpen(o => !o)} focused={navFocused} height={38} style={{ alignSelf: 'stretch' }}
                accessibilityLabel={activeDecInOthers?.label ?? currentInOthers?.label ?? 'Digital and decoders'}>
                {(legend) => (
                  <View style={st.moreHeadMetal}>
                    <Text style={[st.moreHeadText, { fontFamily: 'Atkinson Hyperlegible', fontWeight: '700', letterSpacing: 1,
                                  color: legend }]} numberOfLines={1}>
                      {activeDecInOthers ? activeDecInOthers.label.toUpperCase()
                        : currentInOthers ? currentInOthers.label.toUpperCase()
                        : `DIGITAL / DECODERS (${others.length})`}
                    </Text>
                    <Text style={[st.moreChevron, { color: legend }]}>{moreOpen ? '▴' : '▾'}</Text>
                  </View>
                )}
              </PopupKey>
            ) : (
            <TouchableOpacity
              ref={navRef as any}
              style={[st.moreHead, { borderColor: t.btnBorder },
                      currentInOthers && { borderColor: t.btnActiveBdr, backgroundColor: t.btnActiveBg },
                      activeDecInOthers && { borderColor: dec, backgroundColor: decBg },
                      navFocused && { borderColor: focusC.ring, borderWidth: 2 }]}
              onPress={() => setMoreOpen(o => !o)}
              activeOpacity={0.8}>
              <Text style={[st.moreHeadText, { fontFamily: t.font },
                            { color: activeDecInOthers ? dec : currentInOthers ? t.btnActiveText : t.btnText }]} numberOfLines={1}>
                {activeDecInOthers ? activeDecInOthers.label.toUpperCase()
                  : currentInOthers ? currentInOthers.label.toUpperCase()
                  : `DIGITAL / DECODERS (${others.length})`}
              </Text>
              <Text style={[st.moreChevron, { color: t.btnText }]}>{moreOpen ? '▴' : '▾'}</Text>
            </TouchableOpacity>
            )}</NavItem></NavRow>
            {moreOpen && (
              <ScrollView ref={moreScroll} style={[st.moreList, { borderColor: t.btnBorder }, pt.metal && windowStyle(pt)]}
                          /* ★ scroll lane: full-width text rows, each inset 12 pt by moreItem's own padding */
                          /* ★★ nestedScrollEnabled: on Android a ScrollView inside the sheet's own ScrollView
                           *  gets NO drags without it — the sheet takes them all, so a 42-mode OpenWebRX+ list
                           *  showed its first six and nothing below (GitHub #53). iOS ignores the prop. Every
                           *  other dropdown here (colour map, profiles, band limits) already had it. */
                          nestedScrollEnabled
                          keyboardShouldPersistTaps="handled">
                {others.map(m => (
                  <NavRow key={m.id}><MoreItem onPress={() => pick(m.id)}
                    onReveal={() => {
                      const y = itemY.current[m.id];
                      if (y != null) moreScroll.current?.scrollTo({ y: Math.max(0, y - 60), animated: true });
                    }}>{(navFocused, navRef) => (
                  <TouchableOpacity
                    ref={navRef as any}
                    // ★ Focus is a background TINT here, not a border. moreItem has only
                    // a hairline BOTTOM border, so adding a 2px border on all sides would
                    // shift every row in the list as focus moved down it.
                    style={[st.moreItem, { borderBottomColor: pt.metal ? pt.winRule : t.barBorder },
                            navFocused && { backgroundColor: focusC.tint(0.16) }]}
                    onPress={() => pick(m.id)}
                    onLayout={e => { itemY.current[m.id] = e.nativeEvent.layout.y; }}
                    activeOpacity={0.7}>
                    {/* ★ V12 mode icons: the decoder's category glyph before its name (ADS-B / HFDL / VDL2 an aircraft, AIS /
                        DSC / NAVTEX a ship…); a row without one keeps the same indent so the names stay in a column. */}
                    <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8 }}>
                    {(() => {
                      const sel = m.id === activeDecoder || m.id === current;
                      const ico = modeKeyIcon(m.id, 14);
                      const c = pt.metal ? (sel ? pt.readout : pt.winText)
                                         : m.id === activeDecoder ? dec : m.id === current ? t.btnActiveText : t.btnText;
                      return ico ? ico(c) : <View style={{ width: 14 }} />;
                    })()}
                    <Text style={[st.moreItemText, { fontFamily: t.font, flexShrink: 1 },
                                  // ★ Silver / black: the list is a recessed window — the text colour, the
                                  //   chosen row lit with the ✓ (neon under Nixie).
                                  pt.metal
                                    ? { fontFamily: 'Atkinson Hyperlegible',
                                        color: m.id === activeDecoder || m.id === current ? pt.readout : pt.winText,
                                        ...(m.id === activeDecoder || m.id === current
                                          ? { textShadowColor: pt.readoutGlow, textShadowRadius: 4, textShadowOffset: { width: 0, height: 0 } } : null) }
                                    : { color: m.id === activeDecoder ? dec : m.id === current ? t.btnActiveText : t.btnText }]}>
                      {m.id === activeDecoder || m.id === current ? '✓ ' : ''}{m.label.toUpperCase()}
                    </Text>
                    </View>
                  </TouchableOpacity>
                  )}</MoreItem></NavRow>
                ))}
              </ScrollView>
            )}
            {/* Advisory only for decoders that ride on a carrier (RTTY/WEFAX/SSTV
                etc., where the decoder id differs from the current demod). OWRX
                decodes whatever sideband you're on — we don't force it. Standalone
                decoders (ADSB/POCSAG, where current === the decoder) need nothing. */}
            {!!activeDecInOthers && activeDecoder !== current && (
              <Text style={[st.decCaption, { fontFamily: t.font, color: dec }, pt.metal && engraveText(pt, pt.note)]}>
                ⚠ {activeDecInOthers.label.toUpperCase()} decodes your demodulator's audio — set the correct sideband (USB/LSB) above before using it.
              </Text>
            )}
          </View>
        )}

        </View>

        {/* CLIENT DECODERS — relocated from MenuSheet (§4.3). Below the mode grid + passband: a decoder rides on the demod you
            set above. Selecting one starts DecoderClient; ★ V12 its settings POP OUT OF ITS KEY onto the row below it
            (KeyGrid); tapping again tears it down. */}
        {decSectionShown && decoderControls && (
          <View style={[dst.decWrap, rule]} onLayout={onPanelLayout}>
            <Text style={[st.sheetLabel, secLbl, { marginBottom: 8 }]}>
              DECODERS
            </Text>
            {/* ★★ V12 BAND TABS (Stuart, 2026-10-28) — HF (with LF / MF) · VHF · UHF, opening on the band of the dial the
                user SEES; the other bands are one tap away. Only bands with something in them get a tab, and no tab row at
                all when there is one. Within a band: Aviation · Maritime · Amateur · Utility / Broadcast / Sensors, each
                with its glyph; an empty group is not drawn (utils/decoderBands — shared with the web). */}
            {wholeKeys.length > 0 && (
              <View style={lockDim}>
                <View style={dst.groupHead} accessible accessibilityRole="header">
                  <Text style={[dst.groupText, secLbl]}>{WHOLE_RADIO_LABEL}</Text>
                </View>
                <KeyGrid items={wholeKeys} grid={keyGrid} shade={optShade} recess={optRecess} />
                <Text style={capText}>{WHOLE_RADIO_HINT}</Text>
                {bandInWhole && spotsBandCaption()}
                {/* the band decoders below get their own heading once this section is above them */}
                {decBands.length > 0 && <View style={[dst.wholeRule, rule]} />}
              </View>
            )}
            {decBands.length > 1 && (
              <OptRow>{decBands.map(b => (
                <SegBtn key={b} label={RADIO_BANDS.find(x => x.id === b)!.label} active={decTab === b} onPress={() => setBandTab(b)} />
              ))}</OptRow>
            )}
            <View style={lockDim}>
            {DECODER_PLACES[decTab].map(({ group, ids }) => {
              const keys = ids.map(id => ({ id, node: decKeyFor(id) })).filter(k => !!k.node);
              if (!keys.length) return null;
              const gi = modeIconFor(decoderGroupIcon(group, decTab));
              return (
                <View key={group}>
                  <View style={dst.groupHead} accessible accessibilityRole="header">
                    {gi && <ModeIcon name={gi} size={11} color={secColor} />}
                    <Text style={[dst.groupText, secLbl]}>{decoderGroupLabel(group, decTab)}</Text>
                  </View>
                  <KeyGrid items={keys} grid={keyGrid} openId={openDec} options={openOpts} shade={optShade} recess={optRecess} />
                </View>
              );
            })}
            </View>
            {/* ★ beta92 SCANNER moved into TUNES THE RADIO ITSELF (wholeKeys). (GALLERY and TRANSCRIBE are in VIEWS.) */}
            {adsbShown && adsbWhyLine}
            {ismShown && ismWhyLine}
            {ndbShown && ndbWhyLine}
            {aisShown && aisWhyLine}
            {avShown && avWhyLine}
            {sdShown && sdWhyLine}
            {vmShown && vmWhyLine}
          </View>
        )}

        {/* ★★★ VIEWS — MAP, an OpenWebRX's MAP / FILES, an UberSDR's server maps, GALLERY, TRANSCRIBE (Stuart, 2026-10-29).
            Drawn on every backend that has one of them (TRANSCRIBE is on-device, so OpenWebRX too). */}
        {viewItems.length > 0 && (
          <View style={[dst.decWrap, rule]} onLayout={onPanelLayout}>
            <Text style={[st.sheetLabel, secLbl, { marginBottom: 8 }]}>
              VIEWS
            </Text>
            <KeyGrid items={viewItems} grid={keyGrid} openId={txLit ? 'transcribe' : null} options={txOpts} shade={optShade} recess={optRecess} />
          </View>
        )}

        {/* SERVER EXTENSIONS / DECODED SPOTS — relocated from MenuSheet (§4.3). ★ V12: DIGITAL SPOTS itself moved into the
            band groups (Amateur) and the MAP into VIEWS, so the section is drawn only while it still has a toggle of its own:
            BAND or DIGITAL SPOTS where the decoder section is not drawn, an UberSDR's CW SPOTS / STT. */}
        {spotItems.length > 0 && spotsControls && (
          <View style={[dst.decWrap, rule]} onLayout={onPanelLayout}>
            <Text style={[st.sheetLabel, secLbl, { marginBottom: 8 }]}>
              {spotsControls.label}
            </Text>
            <View style={lockDim}><KeyGrid items={spotItems} grid={keyGrid} shade={optShade} recess={optRecess} /></View>
            {/* ★ Band's reason when it cannot run (the web's #spotsBandWhy), or what it covers. */}
            {!!spotsControls.band && !bandInWhole && spotsBandCaption()}
          </View>
        )}
        {legendMeasurer}

        {/* ★★ OWRX MAP + FILES and the SERVER MAPS were their own sections here (relocated from the MenuSheet); since
            2026-10-29 they are VIEWS keys (viewItems), one size with the rest. */}

        {/* ★★ THE SIGNAL IDENTIFICATION WIKI (Stuart, 2026-10-09: "at the bottom of the demodulators a link to the main
            signal identification wiki page where a user can then search for the signal they want to identify"). Opened
            unmodified in the in-app browser (utils/openWebPage). ★ Not on a TV: most have no browser to open it in, and
            a key that does nothing is the one thing not allowed (AGENTS.md). */}
        {!Platform.isTV && (
          // ★ The same section wrapper as every heading above (gap + hairline rule) — it had none, so its label sat
          //   squashed against the keys above it (Stuart, 2026-10-10).
          <View style={[st.mapsWrap, rule]}>
            <Text style={[st.sheetLabel, secLbl, { marginBottom: 8 }]}>NOT SURE WHAT A SIGNAL IS?</Text>
            <NavRow><View style={st.grid}>
              <NavItem key="sigid" onPress={() => openWebPage(SIGID_HOME)}>{(nf, nr) => pt.metal ? (
                <MetalKey navRef={nr} focused={nf} label="SIGNAL ID WIKI ↗" onPress={() => openWebPage(SIGID_HOME)} />
              ) : (
              <TouchableOpacity ref={nr as any}
                style={[st.btn, { borderColor: t.btnBorder, paddingVertical: 10 },
                        nf && { borderColor: focusC.ring, borderWidth: 2 }]}
                onPress={() => openWebPage(SIGID_HOME)} activeOpacity={0.8}
                accessibilityLabel="Open the Signal Identification Wiki">
                <Text style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: t.btnText }]}>SIGNAL ID WIKI ↗</Text>
              </TouchableOpacity>)}</NavItem>
              {/* ★★ V12 EXPORT FOR ANALYSIS beside it — closes the menu, then SDRScreen's panel takes over */}
              {onExportAnalysis && (
              <NavItem key="export" onPress={() => { onClose(); onExportAnalysis(); }}>{(nf, nr) => pt.metal ? (
                <MetalKey navRef={nr} focused={nf} label="EXPORT FOR ANALYSIS" onPress={() => { onClose(); onExportAnalysis(); }} />
              ) : (
              <TouchableOpacity ref={nr as any}
                style={[st.btn, { borderColor: t.btnBorder, paddingVertical: 10 },
                        nf && { borderColor: focusC.ring, borderWidth: 2 }]}
                onPress={() => { onClose(); onExportAnalysis(); }} activeOpacity={0.8}
                accessibilityLabel="Export for analysis: record 1 minute of unprocessed audio of this signal with a picture of the view and the settings, in a zip to share with a club, a forum, another app or an AI assistant">
                <Text style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: t.btnText }]}>EXPORT FOR ANALYSIS</Text>
              </TouchableOpacity>)}</NavItem>
              )}
            </View></NavRow>
            {/* ★★ V12 (2026-10-29) QRZ.COM ↗ and THE CW TERMS GUIDE. QRZ opens in the same in-app browser as the wiki (the
                site as it publishes it — nothing fetched or stored); every spotted or decoded callsign in the CW, PSK, JTTY
                and digital spots lists opens its own QRZ page the same way. The guide (CwTermsGuide) is the ham-CW
                vocabulary the PLAIN key reads from (utils/cwVocab), searchable, with the look-alikes. */}
            <NavRow><View style={[st.grid, { marginTop: 8 }]}>
              <NavItem key="qrz" onPress={() => openWebPage(QRZ_HOME)}>{(nf, nr) => pt.metal ? (
                <MetalKey navRef={nr} focused={nf} label="QRZ.COM ↗" onPress={() => openWebPage(QRZ_HOME)} />
              ) : (
              <TouchableOpacity ref={nr as any}
                style={[st.btn, { borderColor: t.btnBorder, paddingVertical: 10 },
                        nf && { borderColor: focusC.ring, borderWidth: 2 }]}
                onPress={() => openWebPage(QRZ_HOME)} activeOpacity={0.8}
                accessibilityLabel="Open QRZ.com, the callsign lookup">
                <Text style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: t.btnText }]}>QRZ.COM ↗</Text>
              </TouchableOpacity>)}</NavItem>
              <NavItem key="cwterms" onPress={() => setCwGuideOpen(true)}>{(nf, nr) => pt.metal ? (
                <MetalKey navRef={nr} focused={nf} label="CW TERMS GUIDE" onPress={() => setCwGuideOpen(true)} />
              ) : (
              <TouchableOpacity ref={nr as any}
                style={[st.btn, { borderColor: t.btnBorder, paddingVertical: 10 },
                        nf && { borderColor: focusC.ring, borderWidth: 2 }]}
                onPress={() => setCwGuideOpen(true)} activeOpacity={0.8}
                accessibilityLabel="Open the CW terms guide: Q-codes, abbreviations and prosigns">
                <Text style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: t.btnText }]}>CW TERMS GUIDE</Text>
              </TouchableOpacity>)}</NavItem>
            </View></NavRow>
            <Text style={[secLbl, { marginTop: 6, fontSize: 11, lineHeight: 15, letterSpacing: 0, textTransform: 'none', fontWeight: 'normal' }]}>
              {QRZ_SIGN_IN_NOTE}
            </Text>
            {/* ★★ V12 beta25 — WHAT IS THE DC SPIKE? Only while the red "DC Spike" label is on screen (FREE tuning on a radio
                with a real spike): a short explanation for listeners, opened in place under its key. */}
            {dcSpikeOnScreen && (
              <NavRow><View style={[st.grid, { marginTop: 8 }]}>
                <NavItem key="dcspike" onPress={() => setDcInfoOpen(o => !o)}>{(nf, nr) => pt.metal ? (
                  <MetalKey navRef={nr} focused={nf} label="WHAT IS THE DC SPIKE?" onPress={() => setDcInfoOpen(o => !o)} />
                ) : (
                <TouchableOpacity ref={nr as any}
                  style={[st.btn, { borderColor: t.btnBorder, paddingVertical: 10 },
                          nf && { borderColor: focusC.ring, borderWidth: 2 }]}
                  onPress={() => setDcInfoOpen(o => !o)} activeOpacity={0.8}
                  accessibilityLabel="What is the DC spike?" accessibilityState={{ expanded: dcInfoOpen }}>
                  <Text style={[st.btnText, { fontFamily: t.font, fontSize: 13, color: t.btnText }]}>WHAT IS THE DC SPIKE?</Text>
                </TouchableOpacity>)}</NavItem>
              </View></NavRow>
            )}
            {dcSpikeOnScreen && dcInfoOpen && (
              <Text style={[secLbl, { marginTop: 8, fontSize: 13, lineHeight: 18, letterSpacing: 0, textTransform: 'none', fontWeight: 'normal' }]}>
                {DC_SPIKE_EXPLAINED}
              </Text>
            )}
          </View>
        )}

        <NavRow><NavItem onPress={onClose}>{(nf, nr) => pt.metal ? (
          <PopupKey ref={nr as any} label="CLOSE" onPress={onClose} focused={nf} height={32}
            style={{ alignSelf: 'center', width: 110, marginTop: 14 }} />
        ) : (
        <TouchableOpacity ref={nr as any}
          style={[st.closeBtn, { borderColor: t.btnBorder },
                  nf && { borderColor: focusC.ring, borderWidth: 2 }]}
          onPress={onClose}
        >
          <Text style={[st.closeBtnText, { fontFamily: t.font, color: t.btnText }]}>CLOSE</Text>
        </TouchableOpacity>)}</NavItem></NavRow>
                </NavCtx.Provider>
        </ScrollView>
      </Animated.View>
      </SheetRise></RotateSheet>
      {/* ★ Inside this Modal, so it presents over the sheet (a second top-level Modal cannot on iOS). */}
      <CwTermsGuide visible={visible && cwGuideOpen} onClose={() => setCwGuideOpen(false)} />
    </Modal>
  );
}

const st = StyleSheet.create({
  askDim:       { opacity: 0.35 },   // ★★★ held back by ask-before-tuning: locked, never missing (the web's 0.35)
  backdrop:     { flex: 1 },
  sheet: {
    backgroundColor: 'rgba(8,6,1,0.97)',
    borderTopWidth: 1, borderRadius: 14,
    padding: 16, paddingBottom: 40,
  },
  sheetLabel:   { textAlign: 'center', fontSize: 10, letterSpacing: 3, marginBottom: 14 },
  // ★ The legends' measuring row (KeyGrid's key size): off to the side, never seen, never in the way of a touch.
  measure:      { position: 'absolute', left: 0, top: 0, width: 1200, opacity: 0, alignItems: 'flex-start' },
  grid:         { flexDirection: 'row', flexWrap: 'wrap', gap: 7 },
  bwMirrorRow:  { flexDirection: 'row', alignItems: 'center', gap: 4, marginTop: 12 },
  bwHalfSlider: { flex: 1, height: 32 },
  bwEdgeVal:    { color: BW_GOLD, fontFamily: 'Atkinson Hyperlegible', fontSize: 10, minWidth: 44, textAlign: 'center' },
  bwMidCol:     { gap: 6, alignItems: 'stretch' },   // ★ V12 AUTO above SYNC
  bwSyncBtn:    { borderWidth: 1, borderColor: 'rgba(255,255,255,0.30)', borderRadius: 5, paddingHorizontal: 12, paddingVertical: 8, alignItems: 'center', justifyContent: 'center' },
  bwSyncTxt:    { color: BW_MUTED, fontFamily: 'Atkinson Hyperlegible', fontSize: 12, fontWeight: 'bold', letterSpacing: 0.5 },
  btn: {
    flex: 1, minWidth: '22%', backgroundColor: 'transparent',
    borderWidth: 1, borderRadius: 3, paddingHorizontal: 4, alignItems: 'center',
  },
  btnText:      { textAlign: 'center' },
  mapsWrap:     { marginTop: 14, paddingTop: 12, borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: 'rgba(255,255,255,0.12)' },
  moreWrap:     { marginTop: 12 },
  moreHead: {
    flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between',
    borderWidth: 1, borderRadius: 3, paddingVertical: 10, paddingHorizontal: 12,
  },
  moreHeadText: { fontSize: 13, flex: 1 },
  moreHeadMetal: { flexDirection: 'row', alignItems: 'center', alignSelf: 'stretch', paddingHorizontal: 4 },
  moreChevron:  { fontSize: 13, marginLeft: 8 },
  moreList:     { marginTop: 4, maxHeight: 260, borderWidth: 1, borderRadius: 3 },
  moreItem:     { paddingVertical: 11, paddingHorizontal: 12, borderBottomWidth: StyleSheet.hairlineWidth },
  moreItemText: { fontSize: 14 },
  txItem:       { flexDirection: 'row', alignItems: 'center' },
  txSide:       { fontSize: 11, fontWeight: '600', letterSpacing: 0.5 },
  txGet:        { borderWidth: 1, borderRadius: 3, paddingVertical: 3, paddingHorizontal: 8, marginLeft: 8 },
  // ★ fixed width so ☆ / ★1 / ★12 line up down the list
  txStar:       { minWidth: 38, alignItems: 'center', paddingHorizontal: 4 },
  txWarn:       { flexDirection: 'row', alignItems: 'center', borderWidth: 1, borderRadius: 4, paddingVertical: 6,
                  paddingHorizontal: 8, marginTop: 6 },
  // ★ The highlighted row: an outline in the warn colour (no fill — a fill fights the metal window's dark glass).
  txWarnRow:    { borderWidth: 1.5, borderRadius: 3 },
  decCaption:   { color: DEC_COL, fontSize: 11, marginTop: 7, opacity: 0.85, lineHeight: 15 },
  closeBtn: {
    marginTop: 14, alignSelf: 'center', borderWidth: 1,
    borderRadius: 3, paddingVertical: 7, paddingHorizontal: 24,
  },
  closeBtnText: { fontSize: 11 },
});

// Decoder / spots section styles (moved with the decoders from MenuSheet §4.3).
const dst = StyleSheet.create({
  decWrap:      { marginTop: 14, paddingTop: 12, borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: 'rgba(255,255,255,0.12)' },
  // ★ Colours inline (the selected-item meaning on default, the rule on metal).
  callout:      { marginTop: 8, padding: 10, borderWidth: 1, borderRadius: 6 },
  // ★ V12 a band group's heading (AVIATION / MARITIME / AMATEUR / …): its glyph and name, smaller than a section's
  groupHead:    { flexDirection: 'row', alignItems: 'center', gap: 5, marginTop: 10, marginBottom: 6 },
  groupText:    { fontSize: 9, letterSpacing: 2 },
  wholeRule:    { marginTop: 10, borderTopWidth: StyleSheet.hairlineWidth },   // between TUNES THE RADIO ITSELF and the tabs
  subLabel:     { color: 'rgba(255,255,255,0.55)', fontSize: 10, letterSpacing: 1, marginTop: 6, marginBottom: 3 },
  optRow:       { flexDirection: 'row', flexWrap: 'wrap', gap: 5 },
  seg:          { flexGrow: 1, minWidth: '18%', borderWidth: 1, borderColor: 'rgba(255,255,255,0.25)', borderRadius: 3, paddingVertical: 7, alignItems: 'center' },
  segText:      { color: 'rgba(255,255,255,0.6)', fontSize: 11, fontWeight: '600' },
});
