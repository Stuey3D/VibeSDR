/**
 * ControlsBar — scales from 320dp (iPhone SE Display Zoom) to 430dp+
 *
 * PORTRAIT — 4 rows (locked, do not change):
 *   Row 1: signal bar + freq/mode pill
 *   Row 2: [STEP] [MENU] [CHAT] [SHARE]
 *   Row 3: [VFO drum flex:1] [Zoom drum flex:1]
 *   Row 4: clock · rec timer
 *
 * LANDSCAPE — single row:
 *   [VFO drum] [STEP/MENU col] [sig bar + pill flex:2] [CHAT/SHARE col] [Zoom drum]
 *
 * Scaling: useUiScale() — port of computeUiScale() from skin
 *   Portrait:  scale = clamp(0.75, W/390, 1.45)  → 320dp = 0.82
 *   Landscape: scale = clamp(0.58, W/926, 1.45)  → 568dp = 0.61
 */

import { useAmSyncSelect, useAmSyncShown } from '../services/amSyncStore';
import React, {
  useCallback, useEffect, useLayoutEffect, useMemo, useReducer, useRef, useState,
} from 'react';
import {
  Animated,
  Easing,
  AppState,
  NativeModules,
  Platform,
  Pressable,
  Share,
  StyleSheet,
  Text,
  TouchableOpacity,
  View, ViewStyle, type LayoutChangeEvent, useWindowDimensions,} from 'react-native';
import { useRegionHandback, useNavFocus } from './PanelNav';
import { BlurView } from 'expo-blur';
import SectionIcon from './SectionIcon';
import {
  Canvas,
  LinearGradient,
  Rect,
  Skia,
  vec,
} from '@shopify/react-native-skia';
import DrumWheel, { type DrumFinger } from './DrumWheel';
import { useFineAltLabel } from './fineIndicator';
import { askLocked, sharedBannerWords, dabFreeText, chatT, type AskState } from '../services/dialChat';
import { DomeKey, DomeText, DomeIcon, type IconStroke } from './DomeKey';
import ChassisPlate, { GlossPanel, RecessedWindow } from './ChassisPlate';
import { useDerivedValue, useSharedValue, type SharedValue } from 'react-native-reanimated';
import TunerKeys from './TunerKeys';
import { keyLightReach } from '../constants/keyLight';
import { appBarStops, peakTickOn, peakTickX, sigBarAdcOvlStops, SIG_OVL_WORD, type SigBarMap } from '../constants/sigBar';
import { useMacSilenced } from '../services/macAudio';
import NixieTubes, { nixieNaturalWidth } from './NixieTubes';
import LedVu from './LedVu';
import EdgeMeter, { GpuEdgeMeter } from './EdgeMeter';
import { GpuMeter, GpuReadout } from './native/GpuMeters';
import { NATIVE_METERS } from './nativeMetersOn';
import DabMeter from './DabMeter';
import { DAB_SEARCHING, type DabQuality } from '../utils/dabQuality';
import { DRM_SEARCHING } from '../utils/drmQuality';
import { GhostGrid, SegDigits, VfdFilaments } from './VfdParts';
import { TUBE_DESIGN, PIP_H, COLLAR_SHOWN, CLEAR, type NixieLayout } from '../constants/nixie';
import { composeModeLabel, modeBoxFit, MODE_BOX, segModeFont, segModeFieldWidth, segReadingGeometry, segUnitFont } from '../constants/modeBox';
import { segModeCells, segReadingCells, segUnitCells, SEG_ALL, SEG_DEMOD_CELLS, SEG_READ_GHOST, SEG_READ_OVER, SEG_UNIT_CELLS } from '../constants/segField';
import { SegField, segCellX, segFieldCellsWidth, type SegExtra } from './SegField';
import { stereoRingsPath, stereoMarkWidth } from './StereoMark';
import { DotField, type DotMark } from './DotField';
import { dotModeCellCol, dotPitch, dotReadingCells, dotUnitCells, dotUnitPitch, toDotCells, DOT_ADV, DOT_COLON, DOT_COLON_COL,
  DOT_MODE_CELLS, DOT_MODE_COLS, DOT_READ_CELLS, DOT_READ_COLS, DOT_READ_OVER, DOT_READ_SQL, DOT_RINGS, DOT_RINGS_COL, DOT_UNIT_CELLS,
  DOT_UNIT_COLS } from '../constants/dotField';
import { legendPath, LEGEND_CELL_H } from './AnnunciatorLegend';
import { placePath } from './vfdMesh';
import { StatusGhostContext, StatusRun } from './StatusField';
import { statusParts, type StatusPart } from '../constants/statusField';
import { androidGlass, frameRateCapHz, FONT_DOTO, FONT_HYPER, LAMP_OFF_LEGEND, rgba, NO_DROP_SHADOW, screenOneWeight, statusDisplayFor, type StatusDisplay } from '../constants/faceplate';
import { tunerKeysLayout } from '../constants/drumWell';
import { DECK, portraitDeck, phoneBarStack, landscapeDeck, compactKeyHitSlop, sqlClosedOf, type MeterKind, type DeckLayout,
  type LandscapeLayout, METER_SCALES, formatReading, meterReading, meterUnitOf, scaleMeterValues,
  makeScaledMeterState, type MeterUnit } from '../constants/meters';
import { statusGainParts, statusGainText, statusFit, statusFits, statusState, vfdFreqLayout, type StatusItem, type StatusRowSpec,
         cellWindow, screenString, segFieldCells, steppedOffset, VFD_STEP_MS } from '../constants/displayText';
import Svg, { Path as SvgPath } from 'react-native-svg';
import { SupplementField, supplementWidth } from './SupplementField';
import { deckSupplement, syncSupplement, type Supplement } from '../constants/deckSupplement';
import { dspGlassParts, nrBadgeNoLevel, nrBadgePlain, nrBadgeWorst, nrPlainInRow, SERVER_NR } from '../constants/nrBadge';
import { isAmSync, type AmSyncState } from '../services/amSync';
import type { SatDopBadge } from '../services/satellites';
import { DECODER_MEANING, meaningsFor } from '../constants/decoderTokens';

/**
 * ★★ THE STATUS DISPLAY (§8.1): the status row in the DISPLAY's font and colour — faceplate.ts statusDisplayFor()
 *   from `fp.screen` (★ 2026-10-06: it was Doto on every metal Display). Recessed on silver / black; bare on the
 *   default chassis. Only the default deck on HYPER keeps today's footer exactly — the context is null there and every
 *   status piece draws as it always has. A context rather than props because the pieces (ClockRow, LinkIndicator,
 *   DspBadges, the bars' own inline texts) are spread through both bars.
 */
const StatusDisplayContext = React.createContext<StatusDisplay | null>(null);

/** A text child as one string, or null when it is not plain text. */
function childText(children: React.ReactNode): string | null {
  if (typeof children === 'string' || typeof children === 'number') return String(children);
  if (Array.isArray(children) && children.every(c => typeof c === 'string' || typeof c === 'number')) return children.join('');
  return null;
}

/** A status run in the Display's cells (VCR / DOT): `parts` in the display colour, or `color` for a meaning colour. */
type VfdStatus = StatusDisplay & { face: 'seg' | 'dot' };
function StatusCells({ sd, parts, label, color, glow, frames, opacity }: {
  sd: VfdStatus; parts: readonly StatusPart[]; label?: string;
  color?: string; glow?: string | null; frames?: ReadonlyArray<readonly [number, number]>; opacity?: number;
}) {
  return <StatusRun parts={parts} face={sd.face} size={sd.size} color={color ?? sd.color}
    glow={glow === undefined ? sd.glow : glow} ghostColor={rgba(sd.rgb, 0.10)} label={label} frames={frames}
    opacity={opacity} />;
}

/** A status text: today's style on the default deck; the display's font and colour elsewhere (Nixie One neon, Atkinson —
 *  2026-10-06); on VCR / DOT the
 *  Display's own cells (StatusField — symbols ⛛ ⚡ ⚿ 👤 ↑ ↓ drawn as logos).
 *  `keepColor` for meaning colours (the recording red) that no faceplate colour may replace. */
function StatusText({ style, keepColor = false, children, ...rest }:
    React.ComponentProps<typeof Text> & { keepColor?: boolean }) {
  const sd = React.useContext(StatusDisplayContext);
  if (!sd) return <Text style={style} {...rest}>{children}</Text>;
  const flat = StyleSheet.flatten(style) ?? {};
  const text = sd.face ? childText(children) : null;
  if (sd.face && text !== null) {
    return <StatusCells sd={sd as VfdStatus} parts={statusParts(text)}
      label={rest.accessibilityLabel ?? text}
      color={keepColor ? (flat.color as string | undefined) : undefined}
      glow={keepColor ? ((flat.textShadowColor as string | undefined) ?? null) : undefined}
      opacity={typeof flat.opacity === 'number' ? flat.opacity : undefined} />;
  }
  return (
    <Text {...rest} style={[flat, {
      fontFamily: sd.font, fontSize: sd.size, fontWeight: 'normal', letterSpacing: 0.4,
      color: keepColor ? flat.color : sd.color,
      textShadowColor: keepColor ? undefined : sd.glow, textShadowRadius: 4, textShadowOffset: { width: 0, height: 0 },
    }]}>{children}</Text>
  );
}


/** The gain arrow, DRAWN (Doto has no arrow glyph) — Deck.mockup's 7 × 8 stroke. */
function GainArrow({ dir, color, size }: { dir: 'up' | 'down'; color: string; size: number }) {
  const k = size / 12;
  return (
    <Svg width={7 * k} height={8 * k} viewBox="0 0 7 8" style={{ marginLeft: 3 * k, marginRight: 1 * k,
         transform: dir === 'up' ? [{ rotate: '180deg' }] : undefined }}>
      <SvgPath d="M3.5 0v6M1 3.5l2.5 3 2.5-3" fill="none" stroke={color} strokeWidth={1.4} />
    </Svg>
  );
}

/**
 * ★ What the TUBES need that the formatted string does not carry: the frequency as a number, the
 *   unit (which bulb lights), and the radio's fixed tube row. A context, not three more props,
 *   because this file's bars keep hand-written copies of their prop lists and a name missing from
 *   one of them has already been fatal twice (see the note on `readOnly` in ControlsBar).
 */
interface FreqReadout { hz: number; unit: FreqUnit; layout: NixieLayout }

/**
 * ★★★ THE DAB RECEPTION METER (Stuart, 2026-10-06) — null outside DAB. A context, like FreqReadout, for the
 *   same reason: the meter slots it replaces are in PortraitBar, LandscapeBar, CompactDisplay, MeterHousing and
 *   the mode box, and each of those keeps a hand-written prop list where a missing name is dead or fatal.
 *   Set ⇒ the signal bar's slot draws DabMeter and the mode box's reading is the verdict's one word: in DAB
 *   the ordinary reading is passband power ("S9" on a multiplex that never played a sound).
 */
const DabMeterContext = React.createContext<DabQuality | null>(null);
/** ★★ The zoom drum / keys go unlit in DAB ONLY (a multiplex has nothing to zoom into). NOT read from DabMeterContext:
 *  DRM shares that meter but its zoom works and is needed (Stuart 2026-11-21: "drm is greying out the zoom when zoom
 *  still works and is a needed control"). */
const ZoomLampOffContext = React.createContext(false);
const FreqReadoutContext = React.createContext<FreqReadout>({ hz: 0, unit: 'khz', layout: 'hf' });
/**
 * ★★ THE SUPPLEMENTAL LINE above the unit (b101, Stuart 12-02 — constants/deckSupplement): the airband tag's slot, in
 *   its own unchanged text, now ONE line for the satellite Doppler ("DOPPLER ▲ 8.5 kHz"), the AM-sync lock ("SYNC +5.4
 *   Hz") and the airband channel tag, by priority. A context, like DabMeter, for the reason the old badge's was one: the
 *   slot is in DisplayFreq, FreqModePill and CompactDisplay, each with a hand-written prop list. null = nothing to show.
 */
/** ★★ 12-20 `live` = an AM-sync mode whose figure SupplementTag reads from amSyncStore itself; the text here is empty then. */
type LiveSupplement = Supplement & { live?: string };
const SupplementContext = React.createContext<LiveSupplement | null>(null);
/** The line in the tag's style: the unit's grey, the given font and size. */
function SupplementTag({ h, font }: { h: number; font?: string }) {
  const sup = React.useContext(SupplementContext);
  const dk = useFaceplate().deck;
  if (sup?.live) return <LiveSyncTag mode={sup.live} h={h} font={font} />;
  return <SupplementField sup={sup} h={h} color={dk.unit} font={font} />;
}
/** ★★ 12-20 the AM-sync line, following its own figure: SYNC +3.2 → +3.3 redraws this text, not the bar round it. */
function LiveSyncTag({ mode, h, font }: { mode: string; h: number; font?: string }) {
  const sync = useAmSyncShown();
  const dk = useFaceplate().deck;
  return <SupplementField sup={syncSupplement(sync, mode, true)} h={h} color={dk.unit} font={font} />;
}

/** Guard for the keys' handler — never expected to run. */
const noStep = (_d: -1 | 1) => {};

export type Rect = { x: number; y: number; w: number; h: number };

/**
 * Wraps a control slot and reports its SCREEN rect, so a pointer scroll landing on
 * it can drive that control (BRIEF-inputs §3: "hover decides the target"). Measured
 * in WINDOW coordinates because that is what the native scroll event reports; a
 * layout-relative box would be wrong the moment anything above it moved.
 */
function ControlSlot({ report, style, children }: {
  report?: (r: Rect) => void; style?: ViewStyle; children: React.ReactNode;
}) {
  const ref = useRef<View | null>(null);
  const measure = useCallback(() => {
    ref.current?.measureInWindow((x, y, w, h) => {
      if (w > 0 && h > 0) report?.({ x, y, w, h });
    });
  }, [report]);

  return (
    <View ref={ref} style={style} onLayout={measure} collapsable={false}>
      {children}
    </View>
  );
}
import { useTheme } from '../contexts/ThemeContext';
import { useFaceplate, useFaceplateOnTrial, useFaceplateSettings, useMotionEffects } from '../contexts/FaceplateContext';
import { explainMeterFault } from '../services/faceplateGuard';
import type { PlateTokens } from '../constants/faceplate';
import { useUiScale, UiScaleOverride, uprightBandScale } from '../hooks/useUiScale';
import { usePortraitScheme } from '../services/portraitScheme';
import { stepsForFreq, type SDRMode } from '../services/sdrTypes';
import { STEP_833, type AirChannel } from '../utils/airband';
import { tourRef, mergeRefs } from './Coachmark';
import { screenNavRef } from './ScreenNav';
import { isRotation, notifyRevealed, rotSlide } from '../services/rotateReveal';
import { IS_TV } from '../utils/tv';
import { serverZoneAt } from '../utils/serverZone';   // ★ the receiver's clock from the phone's own tz rules (2026-11-12)
import { minuteKey } from '../services/renderChurn';
import { type LiveValue } from '../utils/liveValue';

// ── Helpers ───────────────────────────────────────────────────────────────────

export type FreqUnit = 'hz' | 'khz' | 'mhz';

// Display follows the user's chosen unit (FreqModal selection) and always
// shows full Hz resolution — never silently truncates digits.
function formatHz(hz: number, unit: FreqUnit): string {
  if (unit === 'hz')  return Math.round(hz).toLocaleString('en-US');
  if (unit === 'mhz') return (hz / 1e6).toFixed(6);
  return (hz / 1_000).toFixed(3);
}
function freqUnitLabel(unit: FreqUnit): string {
  return unit === 'hz' ? 'Hz' : unit === 'mhz' ? 'MHz' : 'kHz';
}

function formatStep(s: number): string {
  if (s === STEP_833) return '8.33k';        // the airband raster, 25/3 kHz — see utils/airband.ts
  return s >= 1_000_000 ? s / 1_000_000 + 'M'
       : s >= 1_000     ? s / 1_000 + 'k'
       :                  s + 'Hz';
}

// ── Signal gradient ───────────────────────────────────────────────────────────
// ★ 12-02: fixed colour zones on the bar's whole scale (constants/sigBar.ts); the colours are the chassis's meterZones.

// ── SNR text — port of snrToDisplay() ────────────────────────────────────────
// ── Meter bus ─────────────────────────────────────────────────────────────────
// Meter values arrive ~7×/s; routing them through screen-level React state
// re-rendered the entire SDRScreen tree per update (CPU profile: React task
// execution ≈ a third of all JS time). The bus lets ONLY the two leaf widgets
// that display them (SignalCanvas, FreqModePill) subscribe and re-render.
/** link: 0=disconnected, 1=poor(red), 2=fluctuating(yellow), 3=good(green) */
export interface MeterValues {
  level: number; peak: number; snr: number;
  /** ★ The level BEFORE the meter smoothing (same 0..1 bar scale as `level`). The analogue needle
   *  springs from it (§4.5 TRAP: smoothing first and then springing doubles the lag) and the LED VU's
   *  σ is its spread (§4.4). Absent on a backend that only has the smoothed one → use `level`. */
  raw?: number;
  /** Peak power in the passband, dBFS — feeds the S-meter / dBFS readouts. */
  dbfs: number;
  active: boolean; link: 0|1|2|3;
  /** Squelch threshold as a bar-normalised position (0..1), in the SAME scale the bar draws, so the
   *  red squelch line sits on the shown meter. -1 = squelch off / not applicable (no line, no SQL). */
  sql?: number;
  /** ★★★ The same squelch threshold in the READOUT's own quantity — the unit meterReading() reads for
   *  the current signal readout (dB in S-meter / dBFS mode, SNR dB in SNR mode), visual trim included.
   *  The LED ring and the analogue red hand are placed from it on the calibrated scale, so they sit
   *  under the label the mode box would name at the gate. Absent = not stated: no ring, never a wrong one. */
  sqlVal?: number;
  /** ★★ V12 VFO A/B round 3 — each VFO's own squelch row while VFO B is on (the Audio menu): its level (bar scale,
   *  smoothed and raw), its threshold's bar position (-1 = off) and whether its gate is shut. The fields above stay
   *  the METER's — the selected VFO's. Absent with one VFO. */
  ab?: { aLevel: number; aRaw: number; aSql: number; aGate: boolean;
         bLevel: number; bRaw: number; bSql: number; bGate: boolean };
  /** Is the gate ACTUALLY closed (muting) right now? Computed from the same quantity the gate
   *  itself compares — not from bar geometry. In S-meter/dBFS mode the bar is a smoothed dBFS fill
   *  while the UberSDR gate compares raw SNR, so "fill < line" could redden while audio flowed (and
   *  miss real mutes). undefined = this backend can't say; fall back to geometry. */
  gate?: boolean;
  /** ★ 12-02 the map `level` is drawn on (constants/sigBar.ts SigBarMap) — places the bar's fixed colour zones. Absent = 'snr'. */
  barMap?: SigBarMap;
  /** ★★★ b101 the overload edge in the bar map's OWN quantity (calibrated dB on 'dbfs', SNR dB on 'snr') — a VibeServer
   *  radio that sends sig.ovlDbfs (constants/sigBar.ts). Absent = the map's fixed edge (every other server type). */
  ovlEdge?: number;
  /** ★★★ b101 the converter overloaded (sig.adcOvl, held SIG_BAR_ADC_OVL_HOLD_MS): the whole revealed bar is overload red. */
  adcOvl?: boolean;
  /** Incoming SPECTRUM data rate (KB/s) and frame rate (fps) — the connection-meter readout. Audio
   *  bytes are decoded natively on the phone, so this is the JS-visible (spectrum) rate. */
  kbps?: number;
  /**
   * ★★★ WHAT VIBEAGC IS DOING, SHORT ENOUGH FOR A PHONE. The server says it in full — "OVERLOAD:
   *     GAIN ↓ 8.7 dB · pk −4 dBFS" — which is right on a browser status line and far too much on
   *     a handset, where it would push the rate readout off the row. Stuart asked for the short
   *     form: "GAIN ↑ 8.7 dB" (2026-08-22).
   *  ★ Empty when the server has no such loop, so nothing appears on an Airspy or an RSP, which
   *    manage their own gain and have nothing to report here.
   */
  agcText?: string;
  /** ★ THE TUNER'S IF FILTER, in the same short form as the gain — "IF 1430k auto" or "IF 700k".
   *  ★★ It matters BECAUSE IT IS INVISIBLE: zoomed in, a narrowed filter is doing the most useful
   *     thing on the receiver and nothing on screen would otherwise say so. Stuart, of the web
   *     client's version: "so a user knows its working". Empty on a radio that has no such filter. */
  ifText?: string;
  /** ★★★ AN SDRplay's AGC, AT A GLANCE (2026-10-30): "RF 3 · IF 42" — the LNA state and the IF gain reduction the AGC
   *  has chosen — plus a short reason while it is stuck ("· IF RAIL"). Stuart: "do we get to see a readout of what the
   *  AGC is doing for both the RF and IF so I can see if it is working or got stuck". Rides AFTER the gain item, in it
   *  (so the row's fitting drops it with the gain); written at most twice a second and only on a change
   *  (SDRScreen's onRspStat — rspstat itself arrives ~10 Hz). Empty on every other radio. */
  rspText?: string;
  /** Amber: the AGC has stuck — see src/services/rspAgcReadout.ts for the rules and the latch. */
  rspWarn?: boolean;
  /** ★ hwinfo's `ds`: the direct-sampling mode the radio is in NOW (0 tuner, 1 I, 2 Q). Above 0 the
   *  gain item reads "Direct Sample" instead of agcText — see statusGainText. */
  dsLive?: number;
  fps?:  number;
}
export interface MeterBus {
  value: MeterValues;
  subs:  Set<(v: MeterValues) => void>;
  emit:  (v: MeterValues) => void;
}
export function createMeterBus(): MeterBus {
  const bus: MeterBus = {
    value: { level: 0, peak: 0, snr: 0, dbfs: -120, active: false, link: 0, sql: -1, kbps: 0, fps: 0,
             agcText: '' },
    subs:  new Set(),
    emit(v: MeterValues) { bus.value = v; bus.subs.forEach(f => f(v)); },
  };
  return bus;
}
export function useMeters(bus?: MeterBus): MeterValues | null {
  const [v, setV] = useState<MeterValues | null>(bus ? bus.value : null);
  useEffect(() => {
    if (!bus) return;
    const f = (nv: MeterValues) => setV(nv);
    bus.subs.add(f);
    return () => { bus.subs.delete(f); };
  }, [bus]);
  return bus ? v : null;
}
/**
 * ★★★ A VALUE DERIVED FROM THE METER, re-rendering its owner only when THAT changes (the diet, Moto G35, 2026-10-11).
 * useMeters re-renders on EVERY sample — about 40 a second. In the mode box that was the whole frequency display:
 * the digits, the tubes, and the analogue meter's Skia canvas re-recorded from scratch 41 times a second (counted on
 * the G35 — the largest single cost on the JS thread while just listening). The reading's TEXT changes a few times
 * a second; the display renders then.
 * ★ The selector runs at render against the bus's latest sample, so its other inputs (the unit, DAB) apply at once.
 */
export function useMeterSelect<T>(bus: MeterBus | undefined, select: (m: MeterValues | null) => T,
                                  same: (a: T, b: T) => boolean = Object.is,
                                  /** ★ At most one re-render per this many ms (0 = every change). A change inside the
                                   *  interval is not lost: one trailing render shows the latest value when it ends. */
                                  minIntervalMs = 0): T {
  const [, bump] = useReducer((x: number) => x + 1, 0);
  const cur = select(bus ? bus.value : null);
  const ref = useRef({ select, same, cur });
  ref.current = { select, same, cur };
  useEffect(() => {
    if (!bus) return;
    let last = 0;
    let timer: ReturnType<typeof setTimeout> | null = null;
    const f = (nv: MeterValues) => {
      const r = ref.current;
      if (r.same(r.select(nv), r.cur)) return;
      if (minIntervalMs <= 0) { bump(); return; }
      if (timer) return;                                  // a trailing render is already due
      const wait = last + minIntervalMs - Date.now();
      if (wait <= 0) { last = Date.now(); bump(); return; }
      timer = setTimeout(() => { timer = null; last = Date.now(); bump(); }, wait);
    };
    bus.subs.add(f);
    return () => { bus.subs.delete(f); if (timer) clearTimeout(timer); };
  }, [bus, minIntervalMs]);
  return cur;
}

/** Exported so the WATCH can mirror the phone's meter verbatim rather than picking
 *  its own metric. It used to render SNR specifically — which OWRX, Kiwi and FM-DX
 *  do not have (they send an absolute S-meter / dBf and no noise reference), so the
 *  wrist showed a permanent "—" on those backends while the bar moved fine beneath
 *  it. Sending the TEXT means the watch can never disagree with the phone, and a
 *  future backend with some other metric works for free. Same reasoning as shipping
 *  the palette as a LUT instead of reimplementing the colour maps in Swift. */
/* ★★★ ONE CHAIN (constants/meters.ts): the reading, its text, and — on the LED / analogue meters — its
 *  position on the printed scale all come from meterReading(unit, m), so the three cannot disagree.
 *  The S-meter is the classic HF one from passband dBFS (6 dB/S-unit, S9 ≈ −73). */
export function meterText(mode: MeterUnit, m: Pick<MeterValues, 'dbfs' | 'snr'> & Partial<MeterValues>): string {
  return formatReading(mode, meterReading(mode, m));
}

// ── Clock — port of tick() ────────────────────────────────────────────────────
/* ★★★ THE RECEIVER'S CLOCK, NOT THE PHONE'S.
 *
 *  This row read "17:13 UTC · 18:13 BST", where the second half was the LISTENER's time — the one
 *  number the phone is already showing in its own status bar, two centimetres above. What it could
 *  not tell you is the time AT THE AERIAL, which is what explains the band: whether the receiver is
 *  in daylight, on greyline, or deep in its night.
 *  ★★ Stuart, 2026-09-21: "we already do for the local time anyway which when every computer and
 *     phone has a clock visible is a bit redundant. Knowing the time of the server is important."
 *     He then demonstrated the gap himself — he had Kiko's receiver in Paraná down as US East Coast
 *     time, two hours out, and nothing on screen was ever going to put him right.
 *  ★★★ THE ZONE ABBREVIATION IS THE LABEL. The row already ended in one, so swapping the listener's
 *      for the receiver's costs NO extra width — which is what kills the "Server 18:13" idea that
 *      would clip this line. On a UK receiver it still reads "18:13 BST"; on Kiko's it reads
 *      "14:13 -03", which is unmistakably not your own clock.
 *  ★★★ AND IT NEEDS THE GLYPH AFTER ALL. This note used to argue the opposite — "no glyph needed:
 *      a symbol has to be learnt". The abbreviation only distinguishes the two clocks when the two
 *      zones DIFFER: on a UK listener with a UK receiver the row reads "22:07 UTC · 23:07 BST" and
 *      nothing says which half is whose, and on a receiver whose box is set to UTC it reads
 *      "22:07 UTC · 22:07 UTC" and looks simply broken (Stuart, 2026-09-24, on the Lenovo — whose
 *      zone really was Etc/UTC). The symbol does not have to be learnt here: it is the SAME node
 *      mark already sitting in the stats row of this very bar, next to the phone glyph, where it
 *      means "the server end" (it was the old rack box here until 2026-09-29).
 *  ★ Falls back to the phone's clock when the server has not said (an older build), so the row is
 *    never blank — but it is then labelled with the PHONE's zone, which is the honest reading. */
/** ★ A UTC offset as few characters as it takes — "UTC", "+1", "-3", "+5:30" (Stuart, 2026-10-03: "could shorten
 *  the timezone to a simple UTC offset so +1 -3 etc"). A plain hyphen: the status display's dot-matrix face
 *  may not carry U+2212. */
function shortOffset(min: number): string {
  if (min === 0) return 'UTC';
  const a = Math.abs(min);
  return (min > 0 ? '+' : '-') + Math.floor(a / 60) + (a % 60 ? ':' + String(a % 60).padStart(2, '0') : '');
}

function useClock(srvOffsetMin?: number | null, srvAbbr?: string, srvTzId?: string) {
  const [now, setNow] = useState(() => new Date());
  useEffect(() => {
    // Background audio keeps JS alive when locked — don't re-render the
    // controls every second behind a screen nobody can see.
    /* ★★ AND ONLY WHEN THE MINUTE TURNS. Both clocks draw HH:MM, but a fresh Date every second
     *  re-rendered the whole controls bar sixty times a minute to draw the same pixels — plus two
     *  Intl formatting calls a second for the phone-clock fallback (power audit, 2026-10-01).
     *  ★ 12-17 native-everything: no 1 s tick — ONE timer aimed just past the next minute boundary (every zone's clock
     *    turns on a whole UTC minute, the half-hour ones too), so the minute lands within ~50 ms of turning (it was within
     *    a second) and JS wakes once a minute, not sixty times. Coming back to the foreground checks at once. */
    let id: ReturnType<typeof setTimeout> | null = null;
    const check = () => {
      const t = Date.now();
      if (AppState.currentState === 'active') setNow((prev) => (minuteKey(prev.getTime()) === minuteKey(t) ? prev : new Date(t)));
      if (id) clearTimeout(id);
      id = setTimeout(check, 60_000 - (t % 60_000) + 50);
    };
    id = setTimeout(check, 60_000 - (Date.now() % 60_000) + 50);
    const app = AppState.addEventListener('change', (st) => { if (st === 'active') check(); });
    return () => { if (id) clearTimeout(id); app.remove(); };
  }, []);
  const utc = now.toUTCString().slice(17, 22);
  if (srvOffsetMin === null || srvOffsetMin === undefined) {
    const local = now.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit', hour12: false });
    const tz    = now.toLocaleDateString([], { timeZoneName: 'short' }).split(', ')[1] || '';
    // ★ The PHONE's clock — so no server glyph: claiming this came from the receiver would be a lie.
    return { utc: `${utc} UTC`, srv: `${local} ${tz}`, srvShort: `${local} ${shortOffset(-now.getTimezoneOffset())}`,
             fromServer: false };
  }
  /* ★ Shift UTC by the receiver's offset and read it back in UTC: that gives its wall clock without
   *  needing an IANA zone name or the phone's tz database, and it is right for the half-hour and
   *  three-quarter-hour zones too (India +330, the Chathams +765).
   *  ★★★ The OFFSET, though, comes from the phone's own rules when the server named its zone and Intl knows
   *      it (serverZone.ts) — Kiko's pre-2019 box sent -120 "BRST" in November; Sao_Paulo is -03 all year.
   *      No name, no Intl timeZone, an unknown zone: the server's figures, exactly as before. Re-run per
   *      minute (with `now`), so a DST change at the receiver lands on time. */
  const { offsetMin: tzOffsetMin, abbr: tzAbbr } = serverZoneAt(now, srvTzId, srvOffsetMin, srvAbbr ?? '');
  const at  = new Date(now.getTime() + tzOffsetMin * 60_000);
  const hhmm = at.toISOString().slice(11, 16);
  const mins = Math.abs(tzOffsetMin);
  const label = tzAbbr || (tzOffsetMin === 0 ? 'UTC'
    : (tzOffsetMin > 0 ? '+' : '-') + String(Math.floor(mins / 60)).padStart(2, '0')
      + (mins % 60 ? ':' + String(mins % 60).padStart(2, '0') : ''));
  return { utc: `${utc} UTC`, srv: `${hhmm} ${label}`, srvShort: `${hhmm} ${shortOffset(tzOffsetMin)}`, fromServer: true };
}

/** The clock row: UTC, then the RECEIVER's wall clock behind the node mark that means "server end"
 *  everywhere else in this bar (the connection meter beneath it).
 *  ★ Row 9 (§8.2): `hide` drops `utc` / `localTime` in the landscape row; `onUnit` is the measuring
 *    row's hook — each item wrapped and reporting its natural width (see LandscapeStatus). */
function ClockRow({ clock, color, font, size, hide, onUnit }:
    { clock: { utc: string; srv: string; fromServer: boolean }; color: string; font?: string; size: number;
      hide?: Partial<Record<StatusItem, boolean>>; onUnit?: OnUnit }) {
  const sd = React.useContext(StatusDisplayContext);
  if (sd?.face) {
    // ★ VCR / DOT (2026-10-06): the clocks in the Display's cells, the colon its electrode in the gap; the server
    //   mark is an electrode in the receiver clock's own run (two cells before "18:03 BST"), so the two are one item.
    const vfd = sd as VfdStatus;
    return (
      <View style={pm.clockRow}>
        {!hide?.utc && <Unit id="utc" onUnit={onUnit}><StatusCells sd={vfd} parts={statusParts(clock.utc)} label={clock.utc} /></Unit>}
        {!hide?.localTime && <Unit id="localTime" onUnit={onUnit}>
          <StatusCells sd={vfd} label={clock.srv}
            parts={clock.fromServer ? [{ kind: 'node' }, ...statusParts(clock.srv)] : statusParts(clock.srv)} />
        </Unit>}
      </View>
    );
  }
  if (sd) {
    // §8.1: `08:37 UTC 09:37 BST` — the display's font and colour, one run; the node mark stays (it means
    // "the receiver's clock"), drawn in the display's colour.
    return (
      <View style={pm.clockRow}>
        {!hide?.utc && <Unit id="utc" onUnit={onUnit}><StatusText numberOfLines={1}>{clock.utc}</StatusText></Unit>}
        {!hide?.localTime && <Unit id="localTime" onUnit={onUnit} gap={4}>
          {clock.fromServer ? <SectionIcon name="instance" size={Math.round(sd.size * 1.1)} color={sd.color} /> : null}
          <StatusText numberOfLines={1}>{clock.srv}</StatusText>
        </Unit>}
      </View>
    );
  }
  return (
    <View style={pm.clockRow}>
      {!hide?.utc && <Unit id="utc" onUnit={onUnit}>
        <Text numberOfLines={1} style={{ color, fontFamily: font, fontSize: size }}>{clock.utc}</Text>
      </Unit>}
      {!hide?.localTime && <Unit id="localTime" onUnit={onUnit} gap={4}>
      <Text numberOfLines={1} style={{ color, fontFamily: font, fontSize: size, opacity: 0.6 }}>·</Text>
      {/* ★★ THE NODE, NOT THE RACK (Stuart, 2026-09-29: "wrong server icon next to the clock").
          The connection meter directly beneath this row draws the server end as the network-NODE
          mark (SectionIcon 'instance' — the same server mark as the menu and the watch); this row
          still drew the old server-rack box, so one bar used two symbols for one thing. Same
          component now, in this row's own colour, sized to the clock text. */}
      {clock.fromServer ? <SectionIcon name="instance" size={Math.max(11, Math.round(size * 1.45))} color={color} /> : null}
      <Text numberOfLines={1} style={{ color, fontFamily: font, fontSize: size }}>{clock.srv}</Text>
      </Unit>}
    </View>
  );
}

/** Row 9's measuring hook: (unit id, natural width in pt). */
type OnUnit = (id: string, w: number) => void;

/**
 * ★ One item of the landscape status row. In the real row it is its children and nothing else — no
 *   extra View, so every row lays out exactly as it did (the siblings keep their parent's gap). In the
 *   MEASURING row (`onUnit` given) it wraps them in a View that reports their natural width; `gap` is
 *   the parent's gap between them, so the wrapper measures what the row would have laid out.
 */
function Unit({ id, onUnit, gap = 0, children }:
    { id: string; onUnit?: OnUnit; gap?: number; children: React.ReactNode }) {
  if (!onUnit) return <>{children}</>;
  return (
    <View style={{ flexDirection: 'row', alignItems: 'center', gap }}
          onLayout={(e) => onUnit(id, e.nativeEvent.layout.width)}>
      {children}
    </View>
  );
}

// ── SVG paths (from mockup HTML) ──────────────────────────────────────────────
/* ★ REACH key legends (iPhone Duo front screen, Stuart): the action the tap will do. SHRINK = four corner arrows
 *  pointing IN to the centre; EXPAND = the same four pointing OUT. 20-unit box, stroked like the other legends. */
const SHRINK_PATH = Skia.Path.MakeFromSVGString('M3 3l5 5M8 4.5V8H4.5M17 3l-5 5M12 4.5V8h3.5M3 17l5-5M8 15.5V12H4.5M17 17l-5-5M12 15.5V12h3.5')!;
const EXPAND_PATH = Skia.Path.MakeFromSVGString('M8 8L3 3M3 6.5V3h3.5M12 8l5-5M17 6.5V3h-3.5M8 12l-5 5M3 13.5V17h3.5M12 12l5 5M17 13.5V17h-3.5')!;
const CHAT_PATH   = Skia.Path.MakeFromSVGString('M3 4.5A1.5 1.5 0 0 1 4.5 3h11A1.5 1.5 0 0 1 17 4.5v8A1.5 1.5 0 0 1 15.5 14H7l-4 3V4.5Z')!;
// Speaker: cone body (fill) + two concentric sound-wave arcs (authored 20×20)
const SPEAKER_BODY = Skia.Path.MakeFromSVGString('M3 8H6L10 4V16L6 12H3Z')!;
const SPEAKER_W1   = Skia.Path.MakeFromSVGString('M12.5 8a3 3 0 0 1 0 4')!;
const SPEAKER_W2   = Skia.Path.MakeFromSVGString('M14.5 6a6 6 0 0 1 0 8')!;
/* ★★ MUTED (the Mac VOLUME / MUTE — services/macAudio.ts): a PROHIBITION SIGN — a ring with a slash from
 *   top-left to bottom-right, the "no sound" road sign — round the SAME speaker, scaled 0.7 about its own
 *   centre so the cone and both waves sit inside the ring. Drawn in the key's LEGEND colour like every other
 *   legend: never red, because a user who chose red controls would never see it (Stuart). The waves are a
 *   touch thinner than the ring so the two arcs stay apart at the deck's 20 pt. */
const MUTE_RING    = Skia.Path.MakeFromSVGString('M10 10m-8.9 0a8.9 8.9 0 1 0 17.8 0a8.9 8.9 0 1 0 -17.8 0')!;
const MUTE_SLASH   = Skia.Path.MakeFromSVGString('M3.707 3.707L16.293 16.293')!;
const MUTE_BODY    = Skia.Path.MakeFromSVGString('M5.45 8.6H7.55L10.35 5.8V14.2L7.55 11.4H5.45Z')!;
const MUTE_W1      = Skia.Path.MakeFromSVGString('M12.1 8.6a2.1 2.1 0 0 1 0 2.8')!;
const MUTE_W2      = Skia.Path.MakeFromSVGString('M13.5 7.2a4.2 4.2 0 0 1 0 5.6')!;
// Record disc: outline ring + solid inner dot (authored 20×20)
const RECORD_RING  = Skia.Path.MakeFromSVGString('M10 10m-7 0a7 7 0 1 0 14 0a7 7 0 1 0 -14 0')!;
const RECORD_DOT   = Skia.Path.MakeFromSVGString('M10 10m-4 0a4 4 0 1 0 8 0a4 4 0 1 0 -8 0')!;

// ── Props ─────────────────────────────────────────────────────────────────────

export interface ControlsBarProps {
  /** ★ The RECEIVER's clock — signed minutes from UTC and its zone name, from hwinfo. Undefined on
   *  a server too old to say, and the row then falls back to the phone's own time. See useClock. */
  srvTzOffsetMin?: number | null;
  srvTzAbbr?: string;
  /** ★★★ The receiver's IANA zone name ('' from an older server). When the phone's Intl knows it, the
   *  offset comes from the PHONE's rules (src/utils/serverZone.ts) — the server's device may be stale. */
  srvTzId?: string;
  frequency:     number;
  mode:          SDRMode;
  step:          number;
  connected:     boolean;
  signalLevel?:  number;
  peakLevel?:    number;
  snrDb?:        number;
  signalActive?: boolean;
  /** Meter bus — values bypass React screen state; only the meter leaves
   *  subscribe. Preferred over the 4 legacy props above. */
  meterBus?:     MeterBus;
  /** Readout mode for the pill text (menu SIGNAL METER toggles). */
  signalMode?:   'snr' | 'smeter' | 'dbfs';
  /** WFM stereo pilot detected (local hardware) → "ST" badge on the mode pill. */
  fmStereo?:     boolean;
  /** Active client decoder id (rtty/wefax/…) — composes the mode readout as
   *  `<mode>: <decoder>` (e.g. USB: RTTY) so the running decoder is visible (§5.1). */
  activeDecoder?: string | null;
  bottomInset:   number;
  /** ★★ 12-11 `finger` from the drum (DrumWheel DrumFinger) — the SDR screen's fine-by-speed; others may ignore it. */
  onVfoDelta:    (px: number, finger?: DrumFinger) => number | void;   // number = fine clicks (DrumWheel.onDelta)
  onBwDelta:     (px: number) => void;
  onMode:        (m: SDRMode) => void;
  onStep:        (s: number)  => void;
  onMenu:        () => void;
  onChat?:       () => void;
  /** Opens the AUDIO sheet (NR/NB/squelch/notch/REC + server NR). */
  onAudio?:      () => void;
  /** ★★★ THE AUDIO CHAIN'S STANDING STATE — noise reduction, noise blanker, auto-notch. Shown only
   *  when ON (see DspBadges), because the case worth reporting is the one the listener has
   *  forgotten about. These exist so the settings can be REMEMBERED across sessions: NR was never
   *  persisted precisely because an invisible one sounds like a broken receiver. */
  dspNr?:        boolean;
  dspNb?:        boolean;
  dspAn?:        boolean;
  /** ★★★ 12-12 the badges STAY on broadcast FM (the rule below hides them there): the TEF / FM-DX screen, where NR is the
   *  listener's own deliberate choice on an FM-only receiver and the web's TEF status row shows NRxx (Stuart on 627: "the
   *  NRxx indicator still isn't there" — it flashed for a second while the dial was still 0 Hz = "AM", then went). */
  dspOnBroadcastFm?: boolean;
  /** FM-DX: the AUDIO sheet is REC-only, so show a record glyph (not a speaker). */
  audioAsRecord?: boolean;
  /** Deep-link share (instance URL + freq/mode params). Falls back to text. */
  onShare?:      () => void;
  onFreqTap?:    () => void;
  onModeTap?:    () => void;
  freqUnit?:     FreqUnit;
  instanceHost?: string;
  isRecording?:  boolean;
  recSeconds?:   number;
  chatUnread?:   boolean;
  /** Grey out chat + share (local hardware has no server chat / shareable URL). */
  chatShareDisabled?: boolean;
  /** Grey out chat only (e.g. KiwiSDR has no chat, but still has a shareable URL). */
  chatDisabled?: boolean;
  /** FM-DX tuner: no bandwidth/zoom — render only the full-width VFO drum. */
  singleDrum?: boolean;
  /** Disable VFO-drum fling inertia (FM-DX shared tuner: lift = stop). */
  vfoNoInertia?: boolean;
  /** Override the STEP-button cycle list (Hz). FM-DX locks this to FM steps
   *  instead of the freq-derived HF/VHF defaults. */
  stepList?: number[];
  /** Static text shown under the mode label (the meter-text slot) when there's
   *  no meter bus — FM-DX puts its "26.2 dBf" reading here. */
  meterLabel?: string;
  /** ★★ 12-14 the readout's unit when the screen knows better than meterLabel's FM-DX dBf — a VibeServer TEF reads
   *  S-units / Adaptive NR's SNR as the web's (TunerScreen). Absent = as before (meterUnitOf). */
  meterUnitOverride?: MeterUnit;
  /** ★★★ 12-17 this screen's meter runs NATIVELY (SDRScreen: `NATIVE_METERS` from nativeMetersOn.ts) — it no longer emits
   *  per-frame readings on meterBus, so the bar, LED strip, edgewise needles and the mode box's reading are drawn on the
   *  GPU from the native meter core. Absent / false (TunerScreen's TEF bus, Android) = the JS meters, unchanged. Has no
   *  effect unless NATIVE_METERS (iOS with the views and the core installed). */
  gpuMeters?: boolean;
  /** Render the MENU button as a Back (‹) button — FM-DX has no menu; onMenu
   *  becomes the back action. */
  menuAsBack?: boolean;
  /** Override the frequency string formatting (FM-DX shows 3-dp MHz instead of
   *  the unit-based full-resolution format HF needs). */
  freqFormat?: (hz: number) => string;
  /** SpyServer: another client owns the tuner — grey the drums, disable tuning. */
  readOnly?: boolean;
  /** ★★★ WHO ELSE IS ON THIS DIAL — the answer to the only question that matters before you turn
   *  it. On a shared-VFO receiver anybody may tune and the server stops nobody, so the etiquette is
   *  the whole mechanism; but asking in the chat every time would be absurd when you are the only
   *  person here. Stuart, 2026-08-20: *"the app needs a user counter on the shared tuner so that
   *  you know if its safe to tune without asking the chat."*
   *  ★★ ALONE IS THE LOAD-BEARING STATE, so it gets words rather than a number: "Only you" is
   *     instantly readable as permission, where "1 listening" makes you count. */
  sharedDial?: { listeners: number; max: number; alone: boolean; tuning: string;
                 /** ★ FM-DX: one tuner fanned out, no session cap — say "You+N" rather than a
                  *  total over a denominator it does not have (Stuart's wording, 2026-09-22). */
                 youPlus?: boolean;
                 /** ★ The chat's language (dialChat chatLang) — not read here; its change is what redraws the banner's
                  *  words (sharedTunerText / askBannerText speak it). */
                 lang?: string;
                 /** ★★ A CHAT LINE JUST ARRIVED (Stuart, 2026-10-09: "I was asking if I could tune and getting no
                  *  answer — not sure if our chat notification is too subtle"). Set by SDRScreen for ~8 s, flashed on
                  *  and off at first; while set the banner SAYS it ("User 2: Can I tune?") — the one line everyone
                  *  on a shared dial is already looking at. */
                 said?: string;
                 /** ★★★ V12: AN OWNER'S SCAN HOLDS THE RADIO — the line to show now ("ADMIN TRIGGERED A SCAN" / "PLEASE
                  *  WAIT · n / N", alternated by SDRScreen). Outranks everything; the drum dims as for the ask lock. */
                 scanLock?: string;
                 /** ★★★ ASK BEFORE TUNING (docs/TUNING-ETIQUETTE.md) — the server's word, present only while the
                  *  owner's lock is in force. Locked: the VFO drum / keys dim, and a touch calls onLockedTouch
                  *  (SDRScreen flashes the chat key and this banner) instead of tuning. */
                 ask?: AskState;
                 /** ★★ V12 beta83 DAB with own stations on (the report's own.on): the ask line names the multiplex and
                  *  EXIT DAB, and while `dabFree` (SDRScreen alternates it) the banner says any station is free to choose. */
                 dabOwn?: boolean;
                 dabFree?: boolean;
                 onLockedTouch?: () => void } | null;
  /** ★ STORMS — sferics about, decided by the SERVER on the wide FFT (rate per minute, seconds
   *  since the last flash). Answers "what are those lines across the waterfall?" before it is
   *  asked; the number rides in the accessibility label, as the web's tooltip. */
  /** ★★★ 12-17 a HOLDER (utils/liveValue) — only StormBadge watches it, so a change never re-renders the bar or the screen. */
  storms?: LiveValue<{ rate: number; ago: number } | null> | null;
  /** ★ In DAB the pill says DAB — the server's demodulator is idle and its name is a lie there. */
  dabOn?: boolean;
  /** ★★★ The DAB reception verdict (utils/dabQuality.ts) — drawn in the signal bar's place while `dabOn`.
   *  Null before the first report of a multiplex: the meter then says it is searching. */
  dabMeter?: DabQuality | null;
  /** ★★★ V12 DRM's reception verdict (utils/drmQuality.ts) — DAB's meter, in DRM (Stuart, 2026-11-12: the decoder read
   *  17–20 dB on a signal the S-meter called S9+20 and the R36S 42 dB): the signal bar's slot draws the decoder's verdict
   *  and the mode box the DECODER's own SNR, exactly as DAB. Drawn while `drmOn`; null before the first report. */
  drmOn?: boolean;
  drmMeter?: DabQuality | null;
  /** ★★ THE AIRBAND CHANNEL, when tuned on one (118–137 MHz, AM) — computed by the parent from
   *  utils/airband.ts, null everywhere else. Like an aviation radio the readout then shows the
   *  channel NAME ("118.010"), with the spacing and the true frequency ("8.33 · 118.0083") small
   *  above the unit. Only in MHz: a listener who chose kHz or Hz keeps their digits, and the name
   *  moves into the small line instead. */
  airChannel?: AirChannel | null;
  /** ★★ V12 SATELLITE DOPPLER: the badge (glyph + ▲ / ▼) beside the digits while a lock runs (the digits stay on the
   *  NOMINAL — brief §10); the supplemental line (SupplementContext). null = none. */
  satDop?: SatDopBadge | null;
  /** ★★ b101 the AM-sync family's carrier lock (amSync.ts) — the supplemental line's SYNC +5HZ while a sync mode runs. */
  amSync?: AmSyncState | null;
  /** ★★ 12-17 read the lock from amSyncStore (SDRScreen) instead of `amSync`; `amSyncOff` = none (DAB). */
  amSyncFromStore?: boolean;
  amSyncOff?: boolean;
  /** ★ The Nixie display's FIXED tube row for this radio (§7): `hf` network radios (8 tubes),
   *  `wide` a local radio to 2 GHz (10), `fm` the FM tuner screen (3 + bulb + 3). Never per frequency. */
  tubeLayout?: NixieLayout;
  /** ★★ ADMIN SESSIONS ARE NOT TIMED, so this slot says WHY rather than counting down. An admin is
   *  exempt from the session limit, and the honest thing to show where a countdown would be is
   *  what is actually true of this session (Stuart, 2026-08-12). Takes precedence over
   *  `sessionLeft`: an admin who is also inside a limit is still not going to be disconnected. */
  adminMode?: boolean;
  /** Control mode per control — the drums are the default and stay untouched;
   *  these swap EITHER control independently for the HiFi tuner keys. Four
   *  combinations, two settings, no global switch (BRIEF-inputs §2). */
  vfoKeys?:  boolean;
  zoomKeys?: boolean;
  /** One step in `dir`, for the keys. Only needed when the keys are shown. */
  onVfoStep?:  (dir: -1 | 1) => void;
  onZoomStep?: (dir: -1 | 1) => void;
  /** Per-tick zoom while sweeping — finer than a tap, see TunerKeys. */
  onZoomSweep?: (dir: -1 | 1) => void;
  /** Steps/sec ceiling for the VFO sweep — derived from step size + visible span
   *  so signals cross the screen at a consistent rate. */
  vfoSweepRate?: () => number;
  /** ★★ DAB (2026-10-05): the multiplex the tuning keys step, drawn ABOVE them. Set only in DAB,
   *  where SDRScreen also forces the VFO control to the keys (the drum's flicks retuned the
   *  multiplex faster than the server could re-acquire). The zoom control keeps the user's choice. */
  vfoMuxLabel?: string;
  /** ★★ V12 DAB / ISM / DIGI BAND (2026-11-03): the current block or band bold in `vfoMuxLabel`'s row, and where each key
   *  goes on the key itself — set while any of the three runs; SDRScreen forces the keys then (services/hopKeys.ts).
   *  Wins over `vfoMuxLabel`. */
  vfoHopStrip?: { legend: string; prev?: string; cur: string; next?: string; spoken: string };
  /** ★★ V12 VFO A/B: the VFO the tune controls act on while A/B is on ('A' | 'B'), null/absent = off. The keys get an
   *  A/B key between them, the drum a letter beside its radio glyph (and a press-and-hold on the window switches). */
  vfoAB?: 'A' | 'B' | null;
  onVfoSwap?: () => void;
  /** ★★ 12-11 FINE under the tune keys' glyph (TunerKeys fine) — null where it is not offered. */
  vfoFine?: { on: boolean; onPress: () => void } | null;
  /** ★★ 12-11 fine tuning is ENGAGED (any way: drum, stick, wheel, MIDI, the FINE key) — its step, Hz. The step button then
   *  alternates FINE ↔ this step (components/fineIndicator useFineAltLabel). null / absent = the step as ever. */
  fineStep?: number | null;
  /** Screen rects of the two control slots, so a pointer scroll can be
   *  HOVER-SCOPED to whichever control it is over. */
  onControlRects?: (r: { vfo?: Rect; zoom?: Rect }) => void;
  /** ★ Landscape only: the window x of the VFO drum's + and the zoom drum's −, the station strip's text anchors
   *  (Stuart, 2026-10-03). null when there is no landscape pair (portrait, a single drum). */
  onDrumAnchors?: (a: { left: number; right: number } | null) => void;
  /** ★★ The deck's frame in WINDOW coordinates + corner radius while it is OPAQUE and settled (Transparency off, or a
   *  metal plate), else null — the waterfall skips shading what it hides (WaterfallView deckOcclusion). */
  onDeckFrame?: (f: (Rect & { r: number }) | null) => void;
  /** ★★ 12-11 the deck's box in WINDOW coordinates, whatever its look (opaque or not) — the TEF screen lets its last rows
   *  sit in the room beside the deck instead of reserving the deck's whole height under them. */
  onDeckBox?: (f: Rect | null) => void;
  /** Changes whenever the caller moves the deck's wrapper (a lift clear of the camera): the deck re-measures. */
  measureKey?: string | number;
  /** ★★ iPhone Duo, folded front screen in portrait: the REACH key between the drums (DeckReach owns the state).
   *  Undefined = no key, the drums sit as they always have. */
  reachToggle?: { reach: boolean; onToggle: () => void };
}

// ── Signal bar canvas ─────────────────────────────────────────────────────────

// ── (the fill's gradient: constants/sigBar.ts — fixed zones on the whole track) ──

/* ★★★ 12-17 THE GPU METERS (native-everything; Stuart: "make EVERYTHING native … GPU accelerate things like the analogue
 *   needle meter too"). True only when the SCREEN says its meter runs natively (ControlsBar `gpuMeters`, SDRScreen with
 *   NATIVE_METERS) — then it no longer emits per-frame readings on the bus, and the bar, the LED strip, the edgewise
 *   needles and the mode box's reading are drawn by modules/vibe-spectrum/VibeGpuMeters.mm straight from the native
 *   meter core: no JS per frame. Every other screen (TunerScreen's TEF bus) and every platform without the views keeps
 *   the JS meters exactly as they were. Each meter picks its GPU or JS child by this — hooks never change order. */
const GpuMetersContext = React.createContext(false);

/** The FRAME RATE cap (Hz, 0 = none) for the GPU meters' display link — the cap the JS meters pace to (uiFrameCapHz). */
function useGpuCapHz(): number {
  const f = useFaceplateSettings();
  return frameRateCapHz(f.settings, f.frameRateAutoHz);
}

function SignalCanvas(p: { width: number; height: number; signal?: number; peak?: number; bus?: MeterBus }) {
  return React.useContext(GpuMetersContext) ? <GpuSignalCanvas width={p.width} /> : <JsSignalCanvas {...p} />;
}

/** The bar on the GPU: the same track, revealed gradient, peak tick and squelch line (VibeGpuMeterCore drawBar). */
function GpuSignalCanvas({ width }: { width: number }) {
  const ct = useFaceplate().chassis;
  const capHz = useGpuCapHz();
  const zones = useMemo(() => [...ct.meterZones], [ct.meterZones]);
  if (width < 4) return null;
  return (
    <GpuMeter kind="bar" style={StyleSheet.absoluteFill} meterTrack={ct.meterTrack} meterZones={zones}
      peakLine={ct.peakLine} sqlLine={ct.sqlLine} sqlHalo={ct.sqlHalo} capHz={capHz} />
  );
}

function JsSignalCanvas({ width, height, signal: sigProp = 0, peak: peakProp = 0, bus }:
  { width: number; height: number; signal?: number; peak?: number; bus?: MeterBus }) {
  const ct = useFaceplate().chassis;
  /* ★★ THE MOVING PARTS ARE SHARED VALUES (the diet, Moto G35, 2026-10-11). This canvas re-rendered on every meter
   *   sample (~40 a second), and every re-render re-records a Skia canvas from scratch on the JS thread. Now only
   *   what can CHANGE THE PICTURE'S STRUCTURE is React state — whether there is a fill, the bar's map, squelch on,
   *   the gate's verdict — and the fill's width, the peak tick and the squelch line move on the UI thread. */
  const sel = (m: MeterValues | null) => {
    const signal = m ? m.level : sigProp;
    const sql = m ? (m.sql ?? -1) : -1;
    const sqlOn = sql >= 0;
    return {
      on: signal > 0.001,
      map: (m?.barMap ?? 'snr') as SigBarMap,
      edge: m?.ovlEdge,
      adcOvl: !!m?.adcOvl,
      sqlOn,
      // Prefer the gate's OWN verdict; bar geometry is only a fallback (see MeterValues.gate).
      closed: sqlOn && (m?.gate ?? (signal < sql)),
    };
  };
  const { on, map, edge, adcOvl, sqlOn, closed } = useMeterSelect(bus, sel,
    (a, b) => a.on === b.on && a.map === b.map && a.edge === b.edge && a.adcOvl === b.adcOvl
           && a.sqlOn === b.sqlOn && a.closed === b.closed);
  const sig = useSharedValue(0), pk = useSharedValue(0), sq = useSharedValue(-1);
  useEffect(() => {
    const put = (m: MeterValues | null) => {
      sig.value = m ? m.level : sigProp;
      pk.value  = m ? m.peak : peakProp;
      sq.value  = m ? (m.sql ?? -1) : -1;
    };
    put(bus ? bus.value : null);
    if (!bus) return;
    bus.subs.add(put);
    return () => { bus.subs.delete(put); };
  }, [bus, sigProp, peakProp, sig, pk, sq]);

  const fillW   = useDerivedValue(() => width * Math.min(1, Math.max(0, sig.value)), [width]);
  // Squelch: while the signal is BELOW the line the gate is closed (muting) and the fill dims a touch.
  const fillOp  = useDerivedValue(() => (fillW.value > 1 ? (closed ? 0.55 : 1) : 0), [closed]);
  const peakX   = useDerivedValue(() => peakTickX(pk.value, width), [width]);
  const peakOp  = useDerivedValue(() => (peakTickOn(pk.value, width) ? 1 : 0), [width]);
  const sqlHalo = useDerivedValue(() => width * Math.min(1, Math.max(0, sq.value)) - 2, [width]);
  const sqlLine = useDerivedValue(() => sqlHalo.value + 1);
  /* ★★★ ONE GRADIENT ON THE WHOLE TRACK, the fill only REVEALS it (Stuart, 2026-12-02 — constants/sigBar.ts): red to S3,
   *   red → amber to S6, amber → green to S9, green to S9+40, then a hard edge to overload red. It used to be stretched
   *   across the FILL, so a weak signal's tip was green. Colours and positions are constant per (chassis, map), so
   *   nothing here moves per sample — and, colours and stops coming from one call, they can never disagree in length
   *   (the b16 native abort, "Positions array must have the same size as colors array"). */
  /* ★★★ b101 and the edge MOVES with a VibeServer radio's gain (sig.ovlDbfs + cal — quantised upstream, so this rebuilds
   *   only on a real move); the converter's own overload paints the whole revealed bar overload red. */
  const stops = useMemo(() => (adcOvl ? sigBarAdcOvlStops(ct.meterZones) : appBarStops(map, ct.meterZones, edge)),
    [map, edge, adcOvl, ct.meterZones]);

  if (width < 4) return null;
  return (
    <Canvas style={StyleSheet.absoluteFill}>
      <Rect x={0} y={0} width={width} height={height} color={ct.meterTrack} />
      {on && (
        <Rect x={0} y={0} width={fillW} height={height} opacity={fillOp}>
          <LinearGradient start={vec(0, 0)} end={vec(width, 0)} colors={stops.colors} positions={stops.positions} />
        </Rect>
      )}
      <Rect x={peakX} y={0} width={2} height={height} color={ct.peakLine} opacity={peakOp} />
      {sqlOn && (
        <>
          {/* White halo so the red squelch line stays visible over any fill colour. */}
          <Rect x={sqlHalo} y={0} width={4} height={height} color={ct.sqlHalo} />
          <Rect x={sqlLine} y={0} width={2} height={height} color={ct.sqlLine} />
        </>
      )}
    </Canvas>
  );
}

// ── Link quality bars (replaces the old connection dot) ───────────────────────
// Mobile-signal style: 3 green = solid link, 2 yellow = jitter/some drops,
// 1 red = stalling/reconnecting, all dim = disconnected.
function LinkBars({ q }: { q: 0 | 1 | 2 | 3 }) {
  const ct = useFaceplate().chassis;
  const sd = React.useContext(StatusDisplayContext);
  // ★ VCR / DOT (2026-10-06): the bars are three electrodes / dot columns in one cell, every one a ghost, the count lit;
  //   disconnected, that cell is the ✕ — still in the link's red, the meaning colour.
  if (sd?.face) {
    const vfd = sd as VfdStatus;
    return q === 0
      ? <StatusCells sd={vfd} parts={[{ kind: 'cross' }]} color={ct.linkBad} glow={null} label="Disconnected" />
      : <StatusCells sd={vfd} parts={[{ kind: 'bars', q }]} label={`Link quality ${q} of 3`} />;
  }
  // Disconnected (q=0) → a clear red ✕ rather than ambiguous dim bars.
  if (q === 0) {
    return (
      <View style={pm.linkWrap}>
        <Text style={{ color: ct.linkBad, fontSize: 14, fontWeight: '900', lineHeight: 14 }}>✕</Text>
      </View>
    );
  }
  // ★ In the status display the bars are the display's own segments (Deck.mockup: currentColor, the
  //   unlit ones at α .28) — the COUNT carries the quality. The ✕ above stays red on every chassis.
  const litColor = sd ? sd.color : q === 3 ? ct.linkGood : q === 2 ? ct.linkFair : ct.linkBad;
  const unlit = sd ? rgba(sd.rgb, 0.28) : ct.linkUnlit;
  return (
    <View style={pm.linkWrap}>
      {[0, 1, 2].map(i => (
        <View key={i} style={[pm.linkBar, {
          height: 4 + i * 3,
          backgroundColor: i < q ? litColor : unlit,
        }]} />
      ))}
    </View>
  );
}

// ── Link indicator cluster: 📱 ⇄ bars ⇄ server ───────────────────────────────
// Lives in the bottom row so the metaphor is explicit: quality of the path
// between THIS phone and the SDR server.
function PhoneGlyph({ color }: { color: string }) {
  return (
    <View style={[pm.phoneGlyph, { borderColor: color }]}>
      <View style={[pm.phoneDot, { backgroundColor: color }]} />
    </View>
  );
}
/** ★★★ WHAT IS BEING DONE TO THE AUDIO — shown ONLY when something is.
 *
 *  Noise reduction is the reason this exists. It was deliberately never saved across sessions,
 *  because a listener who has forgotten it is on hears the artefacts and concludes the RECEIVER is
 *  broken (Stuart, 2026-09-24: "if a user forgets theyve enabled it they dont know its on and
 *  wonders why the audio sounds funny"). That reasoning is right, and it is also what has kept the
 *  setting from persisting — which is what an Airspy owner reported as a bug on the same day.
 *  Both are answered by making the state VISIBLE: once you can see it, remembering it is safe.
 *
 *  ★★ NOTHING IS DRAWN WHEN NOTHING IS ON, and that is the whole design. A row of greyed
 *     placeholders would cost permanent space on every screen to describe the case nobody needs
 *     telling about; appearing only in the exception is what makes it affordable at all — and the
 *     status rows are already full enough to be truncating on a 17 Pro Max.
 *  ★ Tapping opens the audio sheet, so the badge is the way to the thing it is warning about
 *    rather than a dead ornament.
 */
/** ★★★ ADAPTIVE NR's live level for the NR badge ("NR75", "NR40" …) — set by SDRScreen, read by every DspBadges (a tiny
 *  store, so the many status rows that draw the badge need no new prop). '' = the plain "NR". */
let nrBadgeText = '';
const nrBadgeSubs = new Set<() => void>();
export function setNrBadgeText(t: string) { if (t !== nrBadgeText) { nrBadgeText = t; nrBadgeSubs.forEach((f) => f()); } }
function useNrBadgeText(): string {
  return React.useSyncExternalStore((cb) => { nrBadgeSubs.add(cb); return () => { nrBadgeSubs.delete(cb); }; }, () => nrBadgeText);
}
/** ★★ b101 ELECTRIC NOTCH's "EN" badge (Stuart 12-04: "Status row gets an EN badge too") — the same tiny store as the NR
 *  level, so every status row that draws DspBadges shows it without a new prop through each bar. Set by SDRScreen: on,
 *  and in a mode it acts in. */
let enBadgeOn = false;
const enBadgeSubs = new Set<() => void>();
export function setEnBadge(on: boolean) { if (on !== enBadgeOn) { enBadgeOn = on; enBadgeSubs.forEach((f) => f()); } }
function useEnBadge(): boolean {
  return React.useSyncExternalStore((cb) => { enBadgeSubs.add(cb); return () => { enBadgeSubs.delete(cb); }; }, () => enBadgeOn);
}
export function DspBadges({ nr, nb, an, onPress, font, color, nrPlain, nrWorst }:
    { nr?: boolean; nb?: boolean; an?: boolean; onPress?: () => void;
      font?: string; color?: string;
      /** ★★ b101 the narrow-row rule: the level's digits trimmed — plain "NR"; on the glass the digit cells go dark. */
      nrPlain?: boolean;
      /** The measuring twin's badge: the level at its widest (three digits), so the row's decision never flaps. */
      nrWorst?: boolean }) {
  const ct = useFaceplate().chassis;
  const sd = React.useContext(StatusDisplayContext);
  const on: string[] = [];
  const nrStore = useNrBadgeText();
  const nrText = nrWorst ? nrBadgeWorst(nrStore) : nrPlain ? nrBadgeNoLevel(nrStore) : nrStore;
  if (nr) on.push(nrBadgePlain(nrText));   // ★ b101 a level (constants/nrBadge); the server's own NR: its mark + NR
  const serverNr = !!nr && nrText === SERVER_NR;
  if (nb) on.push('NB');
  if (an) on.push('AN');
  const en = useEnBadge();
  if (en) on.push('EN');   // ★★ b101 ELECTRIC NOTCH
  if (!on.length) return null;                 // ★ the ordinary case costs nothing
  if (sd?.face) {
    // ★ VCR / DOT (2026-10-06): the tags in the Display's cells — framed electrodes on VCR (a boxed annunciator),
    //   bracketed on DOT (a character display's way) — one run for all of them.
    /* ★★★ FIXED ELEMENTS (b101, Stuart 12-02: "real VFDs have fixed elements"): on the glass the NR tag is "NR" and
     *  THREE digit cells, always — the level right-aligned in them ("NR 72", the hundreds cell a dim ghost; plain NR
     *  leaves all three dark), so the box is the 3-digit box whatever the level and never resizes as it moves. */
    const t = dspGlassParts(nr ? nrText : null, on.slice(nr ? 1 : 0), sd.face);
    const cells = <StatusCells sd={sd as VfdStatus} parts={t.parts} frames={t.frames} label={(serverNr ? 'server ' : '') + on.join(' ')} />;
    return onPress
      ? <TouchableOpacity /* nav-registered: the readout carries screenNavRef on its parent */ onPress={onPress} activeOpacity={0.7} hitSlop={8}>{cells}</TouchableOpacity>
      : cells;
  }
  const body = (
    <View style={pm.dspRow}>
      {on.map((k, i) => {
        const tagStyle = [pm.dspTag, sd
          ? { fontFamily: sd.font, fontWeight: 'normal' as const, color: sd.color, borderColor: rgba(sd.rgb, 0.55),
              backgroundColor: rgba(sd.rgb, 0.12), textShadowColor: sd.glow, textShadowRadius: 4 }
          : { fontFamily: font, color: color ?? ct.dspTagText,
              borderColor: ct.dspTagBorder, backgroundColor: ct.dspTagBg }];
        if (i === 0 && serverNr) {
          /* ★★ b101 THE SERVER'S OWN NR (Stuart 12-02: "a small server icon then NR"): the server mark — the status
           *  row's own glyph for "the server" — inside the same box, in the tag's colour, then NR. */
          const tc = sd ? sd.color : color ?? ct.dspTagText;
          return (
            <View key={k} accessible accessibilityLabel="Server NR"
                  style={[StyleSheet.flatten(tagStyle), { flexDirection: 'row', alignItems: 'center', gap: 2 }]}>
              <SectionIcon name="instance" size={11} color={tc} />
              <Text style={{ fontFamily: sd ? sd.font : font, fontSize: 11, lineHeight: 13, letterSpacing: 1,
                             fontWeight: sd ? 'normal' : '700', color: tc,
                             ...(sd ? { textShadowColor: sd.glow, textShadowRadius: 4 } : null) }}>NR</Text>
            </View>
          );
        }
        return <Text key={k} style={tagStyle}>{k}</Text>;
      })}
    </View>
  );
  return onPress
    ? <TouchableOpacity /* nav-registered: the readout carries screenNavRef on its parent */ onPress={onPress} activeOpacity={0.7} hitSlop={8}>{body}</TouchableOpacity>
    : body;
}

/** What the connection meter shows, as the few values that are actually DRAWN. */
interface LinkReadout { q: 0 | 1 | 2 | 3; showRate: boolean; kbps: number; fps: number; agcText: string; ifText: string;
  /** ★ The gain item in amber — an SDRplay AGC that has stuck (MeterValues.rspWarn). */
  gainWarn?: boolean }
/** ★ The gain item's text: our VibeAGC's (or "AGC"), then an SDRplay's "RF n · IF nn" (MeterValues.rspText). */
function joinGain(a: string, rsp?: string): string { return a && rsp ? `${a} · ${rsp}` : (a || rsp || ''); }

/**
 * The connection meter's readout from the bus. ★ It re-renders only when something DRAWN changes —
 * the bus ticks ~7×/s, the rounded rate about once a second — so the landscape row that reads it
 * (and its measuring twin, row 9) is not re-laid-out seven times a second for identical text.
 */
function useLinkReadout(bus?: MeterBus): LinkReadout {
  // ★ LATCH, don't gate on the live value. Requiring fps > 0 to show the readout
  // meant a single second with no counted frames BLANKED it — so on a backend
  // whose frames arrive unevenly (Kiwi) it flashed on and off once a second.
  // ★★ And hiding is the wrong response anyway: a stall is precisely when
  // "0k/s · 0fps" is worth seeing. Blanking turns the most informative moment
  // into no information at all. Show it once a rate has ever arrived, then keep
  // showing it — zeros included.
  const everHadRate = useRef(false);
  const derive = (m: MeterValues | null): LinkReadout => {
    const q = m ? m.link : 0;
    if ((m?.fps ?? 0) > 0 || (m?.kbps ?? 0) > 0) everHadRate.current = true;
    if (q === 0) everHadRate.current = false;      // disconnected — start clean again
    // Incoming rate readout — spectrum KB/s (the phone's audio is decoded natively, so JS can't see
    // its bytes) + frame rate, the same "what's actually arriving" cue the web client shows. Only once
    // a link exists, so a disconnected meter stays clean.
    return { q, showRate: !!m && q > 0 && everHadRate.current,
             kbps: Math.round(m?.kbps ?? 0), fps: Math.round(m?.fps ?? 0),
             // ★ "Direct Sample" in place of the gain while the tuner is bypassed — HERE, the one
             //   place the drawn readout is derived, so the row, its measuring twin and statusFit's
             //   widths all see the same text (statusGainText).
             agcText: joinGain(statusGainText(m?.agcText ?? '', m?.dsLive), m?.rspText), ifText: m?.ifText ?? '',
             gainWarn: !!m?.rspWarn && !!m?.rspText };
  };
  const [r, setR] = useState<LinkReadout>(() => derive(bus ? bus.value : null));
  useEffect(() => {
    if (!bus) return;
    const f = (v: MeterValues) => {
      const n = derive(v);
      setR((p) => (p.q === n.q && p.showRate === n.showRate && p.kbps === n.kbps && p.fps === n.fps
                   && p.agcText === n.agcText && p.ifText === n.ifText && p.gainWarn === n.gainWarn) ? p : n);
    };
    bus.subs.add(f);
    f(bus.value);
    return () => { bus.subs.delete(f); };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [bus]);
  return r;
}

export function LinkIndicator({ bus, hide, noNode = false, readout, onUnit, oneLine = false }: { bus?: MeterBus;
    /** ★★ NEVER WRAP (2026-10-03, emulator at the SE's size: the landscape status "flickered into a 2nd line trying
     *  to show gain"). The rows that FIT themselves (landscape, the portrait stats line) decide what to drop from
     *  the LAST render's measurements, so for one frame a newly longer reading (AGC → GAIN 36.4dB) is drawn before
     *  it is dropped — wrapping, that frame was a whole second line. One line: at worst the end clips for a frame. */
    oneLine?: boolean;
    /** §8.1 / §9: on a shared server SHARED TUNER sits in the landscape status row's centre, REPLACING
     *  the node icon here (the phone ⇄ bars stay: the connection meter is never dropped). */
    noNode?: boolean;
    /** ★ Row 9 (§8.2): items the landscape status row has dropped to fit, by STATUS_DROP_ORDER.
     *  The bars are never hidden — the connection meter is never dropped. */
    hide?: Partial<Record<StatusItem, boolean>>;
    /** The readout, when the caller already reads it (the landscape row and its measuring twin share
     *  one); otherwise this reads the bus itself. */
    readout?: LinkReadout;
    /** Row 9's MEASURING row: every unit reports its natural width, and no tour ref is claimed. */
    onUnit?: OnUnit }) {
  const own = useLinkReadout(readout ? undefined : bus);
  const r = readout ?? own;
  const ct = useFaceplate().chassis;
  const sd = React.useContext(StatusDisplayContext);
  const q = r.q;
  const dim = ct.linkDim;
  const showRate = r.showRate;
  const rateTxt  = showRate ? `${r.kbps}k/s · ${r.fps}fps` : '';
  return (
    // ★ collapsable={false} so the tour can measure it — a plain View can be flattened
    //   away by RN and then measureInWindow has nothing to report. Same as the other
    //   tour targets.
    <View ref={onUnit ? undefined : tourRef('linkMeter')} collapsable={false}
          style={[pm.linkRow, onUnit && { flexWrap: 'nowrap', justifyContent: 'flex-start' },
                  oneLine && { flexWrap: 'nowrap', overflow: 'hidden', minWidth: 0, flexShrink: 1 }]}>
      {sd ? (<>
        {/* §8.1: `[bars][node] 6k/s 5fps · GAIN ↓25.4dB · IF 2800k` — the phone and ⇄ go (they are
            the first icons row 9 drops anyway), the arrow is DRAWN. */}
        <Unit id="meter" onUnit={onUnit}><LinkBars q={q} /></Unit>
        {!hide?.linkIcons && !noNode && <Unit id="linkIconsB" onUnit={onUnit}>
          {sd.face
            ? <StatusCells sd={sd as VfdStatus} parts={[{ kind: 'node' }]} label="Server" />
            : <SectionIcon name="instance" size={Math.round(sd.size * 1.1)} color={sd.color} />}
        </Unit>}
        {showRate && !hide?.rate ? <Unit id="rate" onUnit={onUnit}><StatusText>{`${r.kbps}k/s ${r.fps}fps`}</StatusText></Unit> : null}
        {r.agcText && !hide?.gain ? <Unit id="gain" onUnit={onUnit}>{(() => {
          // ★ An SDRplay AGC that has stuck: the whole item in the warn colour (the clash rule — amber text → white).
          if (r.gainWarn) return <StatusText keepColor style={{ color: meaningsFor(sd.rgb).warn }}>{`· ${r.agcText}`}</StatusText>;
          const g = statusGainParts(r.agcText);
          if (!g) return <StatusText>{`· ${r.agcText}`}</StatusText>;
          // ★ VCR / DOT: one run, the arrow its own cell — always there (dark when steady), so the value never
          //   shifts by a cell when the loop starts or stops stepping.
          /* ★ VCR rounds the gain to whole dB (Stuart, 2026-10-06): the 14-segment decimal point is so small that
           *  "40.2dB" read as "402dB". A tenth of a dB means nothing at a glance; DOT keeps it, its point is clear. */
          const gv = sd.face === 'seg' ? `${Math.round(parseFloat(g.value))}dB` : g.value;
          if (sd.face) return <StatusCells sd={sd as VfdStatus} label={r.agcText}
            parts={[...statusParts('· ' + g.label), { kind: 'arrow', dir: g.dir }, ...statusParts(gv + g.tail)]} />;
          return (
            <View style={{ flexDirection: 'row', alignItems: 'center' }}>
              <StatusText>{`· ${g.label}`}</StatusText>
              {g.dir ? <GainArrow dir={g.dir} color={sd.color} size={sd.size} /> : <StatusText> </StatusText>}
              <StatusText>{g.value + g.tail}</StatusText>
            </View>
          );
        })()}</Unit> : null}
        {r.ifText && !hide?.if ? <Unit id="if" onUnit={onUnit}><StatusText>{`· ${r.ifText}`}</StatusText></Unit> : null}
      </>) : (<>
      {!hide?.linkIcons && <Unit id="linkIconsA" onUnit={onUnit} gap={4}>
        <PhoneGlyph color={dim} />
        <Text style={[pm.linkArrows, { color: ct.linkDim }]}>⇄</Text>
      </Unit>}
      <Unit id="meter" onUnit={onUnit}><LinkBars q={q} /></Unit>
      {/* The network-NODE triangle — the same server mark used everywhere else (menu, watch), not
          the old server-rack box. ★ Replaced by SHARED TUNER on a shared server in landscape (§8.1). */}
      {!hide?.linkIcons && !noNode && <Unit id="linkIconsB" onUnit={onUnit} gap={4}>
        <Text style={[pm.linkArrows, { color: ct.linkDim }]}>⇄</Text>
        <SectionIcon name="instance" size={13} color={dim} />
      </Unit>}
      {showRate && !hide?.rate ? <Unit id="rate" onUnit={onUnit}><Text style={[pm.linkRate, { color: ct.linkRate }]}>{rateTxt}</Text></Unit> : null}
      {/* ★ After the rate, because it changes rarely — a value that moves once a minute beside one
             that moves every second reads as part of the same reading if it comes first. */}
      {r.agcText && !hide?.gain ? <Unit id="gain" onUnit={onUnit}><Text style={[pm.linkRate, { color: r.gainWarn ? DECODER_MEANING.warn : ct.linkRate }]}>{`· ${r.agcText}`}</Text></Unit> : null}
      {/* ★ Last: it moves least of all — it changes only when somebody zooms. */}
      {r.ifText && !hide?.if ? <Unit id="if" onUnit={onUnit}><Text style={[pm.linkRate, { color: ct.linkRate }]}>{`· ${r.ifText}`}</Text></Unit> : null}
      </>)}
    </View>
  );
}

// ── Freq + mode pill ──────────────────────────────────────────────────────────
// All sizes passed as props from parent so they scale with useUiScale()

// Classic interlocking-rings stereo symbol (two overlapping ring outlines),
// shown on the mode pill when a WFM stereo pilot is locked.
function StereoIcon({ size, color }: { size: number; color: string }) {
  const bw = Math.max(1.2, size * 0.13);
  const ring = { position: 'absolute' as const, top: 0, width: size, height: size,
                 borderRadius: size / 2, borderWidth: bw, borderColor: color, backgroundColor: 'transparent' };
  return (
    <View style={{ width: size * 1.62, height: size, marginLeft: 5, justifyContent: 'center' }}>
      <View style={[ring, { left: 0 }]} />
      <View style={[ring, { left: size * 0.62 }]} />
    </View>
  );
}

/** The unit field's ghost: every electrode of its three cells. */
const SEG_UNIT_GHOST: readonly string[] = Array<string>(SEG_UNIT_CELLS).fill(SEG_ALL);

/**
 * ★★ The VCR window's frequency unit as a FIXED three-cell 14-segment field (2026-10-06): "KHZ" / "MHZ" / " HZ"
 * lit over all-on ghosts, meshed — the mode box's SegField, in the digits' own colour and glow, so it reads as
 * the same glass as the 7-segment frequency beside it rather than a printed label laid over it.
 */
const SegUnit = React.memo(function SegUnit({ unit, unitFontSize, columnW }: {
  unit: string; unitFontSize: number; columnW: number;
}) {
  const dk = useFaceplate().deck;
  const fs = segUnitFont(unitFontSize, columnW);
  const lit = useMemo(() => segUnitCells(unit), [unit]);
  return (
    <SegField fs={fs} width={segFieldCellsWidth(SEG_UNIT_CELLS, fs)}
      ghost={SEG_UNIT_GHOST} lit={lit} color={dk.core} glow={dk.glow} ghostColor={rgba(dk.rgb, 0.10)}
      accessibilityLabel={unit} />
  );
});

/** The DOT unit field's cells: three, one dead column apart. */
const DOT_UNIT_CELL_COLS: readonly number[] = Array.from({ length: DOT_UNIT_CELLS }, (_, i) => i * DOT_ADV);

/**
 * ★★ The DOT window's frequency unit as a FIXED three-cell dot-matrix field (2026-10-06): "kHz" / "MHz" / " Hz" —
 * spelled properly, a dot matrix has lower case — lit over every cell's 35 ghost dots, in the digits' own colour and
 * glow. Its pitch is HALF the Doto digits' beside it (constants/dotField dotUnitPitch), so its dots fall on their
 * grid; never wider than the label column it replaces, so the digits do not move.
 */
const DotUnit = React.memo(function DotUnit({ unit, freqDotFont, columnW }: {
  unit: string; freqDotFont: number; columnW: number;
}) {
  const dk = useFaceplate().deck;
  const pitch = dotUnitPitch(freqDotFont, columnW);
  const lit = useMemo(() => dotUnitCells(unit), [unit]);
  return (
    <DotField pitch={pitch} cols={DOT_UNIT_COLS} cellCols={DOT_UNIT_CELL_COLS} lit={lit}
      color={dk.core} glow={dk.glow} ghostColor={rgba(dk.rgb, 0.10)} accessibilityLabel={unit} />
  );
});

/**
 * The frequency window for the tube / dot-matrix / segment displays (§7). ★ Exactly the pill's
 * height under Hyperlegible (the text's line height + its vertical padding), so switching Display
 * never changes the deck's height; the tubes and cells shrink into it, the window does not grow.
 * ★ The unit label has a FIXED width, so kHz / MHz / Hz cannot shift the digits beside it (§7 TRAP).
 */
/* ★★★ THE DISPLAY IGNORES THE PHONE'S FONT-SIZE SETTING, AS THE DRAWN ONES DO (S10 report, 2026-10-15: the default
 *  display's frequency shrank to a speck; Nixie / analogue fine). Its size is already worked out from the window.
 *  With Android's font size turned up, the digits came out bigger than their box. Android's shrink-to-fit then
 *  stepped the font down, but the fixed lineHeight does not shrink with it, so the box never fitted and the text
 *  fell to RN's 4 dp floor. Nixie tubes are drawn, never typeset, so they never saw the setting. minimumFontScale bounds
 *  any other squeeze: a clipped digit reads, a speck does not. */
const DISPLAY_TEXT = { allowFontScaling: false, minimumFontScale: 0.6 } as const;
function DisplayFreq({ freqStr, unit, chanTag, freqFontSize, freqWidth, unitFontSize, pillPadH, pillPadV, gap, shared,
  winH, land = false, fill = false, extra = 0 }: {
  freqStr: string; unit: string; chanTag: string | null; freqFontSize: number; freqWidth: number;
  unitFontSize: number; pillPadH: number; pillPadV: number; gap: number; shared: boolean;
  /** ★ Points the phone portrait window took from the panel's bezel (PortraitBar `bezelBack`): the digits /
   *  tubes grow by it instead of sitting at the §4.1 size in a taller window (Stuart, 2026-11-02). */
  extra?: number;
  /** ★ The LED / analogue frequency window (§4.1): its height, which the deck's fixed block decided
   *  (48 / 38 / 46 / 35 at scale 1). Absent = the bar's pill, sized from the text as before. The
   *  compact window takes the §4.1 digit / tube sizes and FILLS its width. */
  winH?: number;
  /** The landscape LED / analogue window (§9): Deck.mockup `fvL` — tubes 15 × 27, Doto 22, 7-segment 23. */
  land?: boolean;
  /** ★★ The phone landscape bar's full-width window (Stuart, 2026-10-03): the digits are sized by the
   *  window's HEIGHT and shrink only to its width — not by the width-derived UI scale, which on the SE in
   *  Display Zoom (0.61) made them a third of the window. */
  fill?: boolean;
}) {
  const dk = useFaceplate().deck;
  const s = useUiScale();
  const ro = React.useContext(FreqReadoutContext);
  const compact = winH != null;
  const H = compact ? winH : Math.round(freqFontSize * 1.12) + 2 * pillPadV;
  const unitW = Math.round(unitFontSize * 2.6);
  // ★★ A FIXED WIDTH for the airband channel label — sized for its longest form ("8.33 · 128.5917", 15
  //    characters) — so tuning between 25 kHz and 8.33 kHz channels never changes the room the digits
  //    sit in, and the CENTRED digits never move (B11, Stuart: centred, there is room for the details).
  // The Doto digits' size (dot): the unit field's dots are set on their pitch.
  const dotSize = fill ? H : compact ? s.r(land ? 22 : shared ? 23 : 27) + extra : s.r(shared ? 24 : 28);
  const dotFont = Math.min(dotSize, Math.floor((H - 2) / 1.1));
  // ★★ The supplemental line's room (b101): FIXED per kind (supplementWidth), the airband tag's 15-character rule.
  const sup = React.useContext(SupplementContext);
  const suppH = Math.max(8, Math.round(unitFontSize * 0.72));
  const tagW = sup ? Math.round(Math.max(supplementWidth(sup, suppH), unitW)) : 0;
  const labelW = Math.max(unitW, tagW);
  const label = (
    // ★ flexShrink 0 + one line: in a narrow Mac window the column was squeezed and "MHz" broke as "MH" / "z"
    //   (Stuart, 2026-10-03). The digits beside it shrink to fit; the unit never does.
    <View style={[pm.chanCol, { width: labelW, flexShrink: 0, height: H, paddingBottom: Math.max(2, pillPadV), paddingRight: 3,
                                position: dk.style === 'nixie' ? 'absolute' : 'relative', right: 0, bottom: 0 }]}>
      <SupplementTag h={suppH} font={dk.unitFont} />
      {dk.style === 'seg' ? (
        // ★★ VCR: the unit through the window's OWN segments, in capitals — "KHZ" / "MHZ" (Stuart, 2026-10-06;
        //    memory vfd_units_in_segments: no font on a VFD). A fixed three cells, so KHZ ⇄ MHZ moves nothing.
        <SegUnit unit={unit} unitFontSize={unitFontSize} columnW={unitW - 3} />
      ) : dk.style === 'dot' ? (
        // ★★ DOT: the unit in the window's own dots, case kept — "kHz" / "MHz" (2026-10-06). A fixed three cells.
        <DotUnit unit={unit} freqDotFont={dotFont} columnW={unitW - 3} />
      ) : (
        // ★ "MHz" read "M…" on an iPhone 12 under Nixie (2026-10-16): the column is fixed (unitW, so the digits never
        //   move) and the unit face's M is wide — the word shrinks to its column rather than lose two letters.
        <Text style={[pm.unit, { color: dk.unit, fontFamily: dk.unitFont, fontSize: unitFontSize, paddingBottom: 0 }]}
              numberOfLines={1} adjustsFontSizeToFit {...DISPLAY_TEXT}>
          {unit}
        </Text>
      )}
    </View>
  );
  if (dk.style === 'nixie' && compact) {
    // ★★★ The LED / analogue window: 22 × 36 tubes (shared 18 × 29), bar = false, the window's full
    //   width. The TUBE shrinks to the window, never the other way (§7 TRAP) — the smallest case is
    //   analogue + shared = 35 pt against a 37 pt design stack (test_faceplate_meters.ts).
    const design = land ? TUBE_DESIGN.meterLand : shared ? TUBE_DESIGN.meterShared : TUBE_DESIGN.meter;
    const stackH = design.th + PIP_H + COLLAR_SHOWN + 2 * CLEAR;
    return (
      <NixieTubes hz={ro.hz} unit={ro.unit} layout={ro.layout}
        design={design} bar={false}
        // ★ fill: the stack (glass + pip + collar + clearance) is the window's height; the width still fits it.
        //   `extra` (the phone portrait window grown into the bezel): the same — the tubes take the taller window.
        scale={fill ? H / (TUBE_DESIGN.meterLand.th + PIP_H + COLLAR_SHOWN + 2 * CLEAR) : extra > 0 ? Math.max(s.scale, H / stackH) : s.scale}
        // ★ grow: landscape, and the grown portrait window — the window has room either side, so a 10-tube radio's
        //   tubes take it (Stuart, 2026-10-16 / 11-02). Still never wider than the window.
        radius={8} reserveRight={labelW} grow={land || extra > 0} style={{ flex: 1, height: H, minWidth: 0 }}>
        {label}
      </NixieTubes>
    );
  }
  if (dk.style === 'nixie') {
    // ★ Bar-meter window: 16 pt tubes, 1 pt gaps; the SHARED banner and landscape take the mockup's
    //   smaller designs. The LED / analogue windows take the branch above.
    const design = shared ? TUBE_DESIGN.barShared : s.isLandscape ? TUBE_DESIGN.barLand : TUBE_DESIGN.bar;
    const want = Math.ceil(nixieNaturalWidth(ro.layout, design, true, s.scale)) + labelW + 4;
    return (
      <NixieTubes hz={ro.hz} unit={ro.unit} layout={ro.layout} design={design} bar scale={s.scale}
        radius={5} reserveRight={labelW} style={{ width: want, height: H, flexShrink: 1, minWidth: 0 }}>
        {label}
      </NixieTubes>
    );
  }
  // dot / seg: a black VFD window. Doto over the ghost-dot grid, or the DRAWN 7-segment cells.
  const winW = Math.round(freqWidth * 1.1);
  // ★ Compact (LED / analogue) window: Deck.mockup `fv0` — Doto 27 (shared 23), 7-segment 29 (25) —
  //   centred in the full-width window; the bar pill keeps its own sizes.
  const cellBox: ViewStyle = compact ? { flex: 1, minWidth: 0, alignItems: 'center' }
                                     : { width: winW, flexShrink: 1, minWidth: 0 };
  const segH = fill ? H - 6 : compact ? Math.min(s.r(land ? 23 : shared ? 25 : 29) + extra, H - 4) : s.r(shared ? 27 : 30);
  return (
    <View style={[{ flexDirection: 'row', alignItems: 'stretch', height: H, paddingHorizontal: pillPadH, gap,
                    flexShrink: 1, minWidth: 0 }, compact && { flex: 1 }]}>
      {dk.style === 'dot' ? (
        // ★ Centred, like the 7-segment digits below (the airband label's width is fixed — tagW).
        <View style={[cellBox, { justifyContent: 'center', alignItems: 'center' }]}>
          <GhostGrid rgb={dk.rgb} pitch={3.4} dot={0.8} />
          <Text style={[pm.freq, {
            color: dk.freq, fontFamily: dk.freqFont, letterSpacing: dk.freqSpacing,
            textShadowColor: dk.freqGlow, textShadowRadius: 5,
            fontSize: dotFont,
            lineHeight: H, includeFontPadding: false,
          }]} numberOfLines={1} adjustsFontSizeToFit {...DISPLAY_TEXT}>
            {freqStr}
          </Text>
        </View>
      ) : (
        // ★★ CENTRED, airband included (Stuart): the airband label's width is FIXED above (tagW), so it
        //    can no longer push the digits about as you tune.
        // ★ vfdFreqLayout: the Hz digits stay dark until they are in use, with as many dark cells on the
        //   left, so 104.200 sits centred — not 104.200000 — and those cells are drawn ¾ size on the
        //   baseline, so the readout never crowds the airband label (Stuart, 2026-10-02).
        <SegDigits {...vfdFreqLayout(freqStr, unit)} rgb={dk.rgb} core={dk.core} glow={dk.glow}
          designH={segH} style={cellBox} align="center" />
      )}
      {label}
    </View>
  );
}

type SharedTuner = NonNullable<ControlsBarProps['sharedDial']>;

/** ★★★ ASK BEFORE TUNING — laid over a locked VFO drum / keys. The control under it is dimmed by its slot; a touch
 *  here does not tune, it nudges (SDRScreen flashes the chat key and the banner). Drawn only while locked, so an
 *  unlocked dial — and every server without the owner's switch — is exactly as before. */
function AskLockShield({ st }: { st?: SharedTuner | null }) {
  if (!st || !askLocked(st.ask)) return null;
  // nav-skip: a touch-only shield, not a control — a pad or key reaching the drum goes through onVfoStep's askGate.
  return (
    <Pressable style={[StyleSheet.absoluteFill, { zIndex: 6 }]} onPressIn={st.onLockedTouch}
      accessibilityRole="button" accessibilityLabel="Tuning locked"
      accessibilityHint="Ask in the chat before tuning — other people are listening" />
  );
}
const askDim = (st?: SharedTuner | null) => (st && (st.scanLock || askLocked(st.ask)) ? 0.35 : 1);

/** The SHARED TUNER banner's words — one copy for the bar's banner and the LED / analogue one (§4.1). */
function sharedBannerText(st: SharedTuner, tight: boolean): string {
  if (st.scanLock) return st.scanLock;
  if (st.said) return st.said;
  // ★★ V12 beta83 the stations line, alternating with whatever the ask line is (a pick is not a dial move — dialChat).
  if (st.dabOwn && st.dabFree && !st.alone) return dabFreeText();
  // ★★ ONE helper for every other state, so the head-count is never dropped from the ask-before-tuning lines, in the
  //    chat's language (dialChat sharedBannerWords).
  return sharedBannerWords(st as any, tight);
}
function sharedBannerLabel(st: SharedTuner): string {
  // ★ V12 beta83 a screen reader gets both halves of the alternation at once.
  if (st.dabOwn && !st.alone && !st.scanLock && !st.said)
    return `${sharedBannerLabelBase(st)} Any station in the list is free to choose — only changing multiplex or leaving DAB needs asking.`;
  return sharedBannerLabelBase(st);
}
function sharedBannerLabelBase(st: SharedTuner): string {
  if (st.scanLock) return 'The owner triggered a scan of this receiver. Please wait — the controls come back, and the radio returns to where it was, when it ends.';
  if (st.said) return `Chat: ${st.said}`;
  const who = st.alone ? '' : st.youPlus
    ? ` You and ${Math.max(1, st.listeners - 1)} other${st.listeners - 1 === 1 ? '' : 's'} listening.`
    : ` ${st.listeners}${st.max > 1 ? ` of ${st.max}` : ''} listening.`;
  if (askLocked(st.ask)) return `Shared tuner.${who} Tuning is locked until you ask in the chat — a yes, or no answer in 15 seconds, lets you in.`;
  return st.alone ? 'Shared tuner. Nobody else is listening — free to tune.'
    : st.youPlus
      ? `Shared tuner. You and ${Math.max(1, st.listeners - 1)} other${st.listeners - 1 === 1 ? '' : 's'} listening — ask before tuning.`
      : `Shared tuner. ${st.listeners}${st.max > 1 ? ` of ${st.max}` : ''} listening — ask before tuning.`;
}

interface ModeReading { text: string; active: boolean; sqlClosed: boolean; breathe: Animated.Value;
  /** ★★★ b101 the converter is overloading (sig.adcOvl, debounced + held by the server) and this meter has NO BAR to
   *  turn red (LED VU, ANALOGUE): the reading shows SIG_OVL_WORD in the warning colour instead of its number, for as
   *  long as the flag holds. Outranks SQL — a fault before a state (an overloading front end can be WHY it is shut). */
  ovl: boolean;
  /** The readout's unit — the VCR readout lights its dB / F / S legends from it. */
  unit: MeterUnit;
  /** ★ 12-17 the GPU draws the reading (GpuLiveModeReadout): text / sqlClosed / ovl above are unused — the native view
   *  reads the board itself. `fallback` = the screen's static label while nothing live; `noBar` = OVER shows here. */
  gpu?: { fallback: string; noBar: boolean } }

/**
 * The mode box's live reading, shared by every meter (§4.6): the S-reading, or — while the squelch
 * is MUTING — a breathing "SQL" in `dk.sqlClosed` (red; neon under Nixie, the rule outranks red).
 * ★ Squelch: when the live signal is BELOW the threshold the gate is closed (muting NOW) — the
 *   readout flips to "SQL" (no extra screen space), and the meter dims.
 */
/** The mode box's reading text: at most one change per this many ms (10 a second) — see useModeReading. */
const READING_TEXT_MIN_MS = 100;

function useModeReading(bus: MeterBus | undefined, snrText: string | undefined, meterMode: MeterUnit | undefined,
                        signalActive: boolean | undefined, noBar = false): ModeReading {
  // Skin parity (lsvSnrDisp): plain "NNdb", not a synthetic S-meter reading.
  /* ★★★ The LIVE reading comes off the bus through the meters' own chain (meterText), so the needle and
   *  the LEDs stand under the label this text names. The screen's static label (FM-DX "28 dBf", from
   *  its 5 Hz state) only shows while the bus has nothing live — paused, or before the first frame. */
  const dab = React.useContext(DabMeterContext);
  /* ★★ IN DAB THE READING IS THE RECEPTION VERDICT ("Weak"), not the passband's S-reading — which said S9 for an
   *  hour on a multiplex that never played (2026-10-06) — and never SQL: squelch does not gate DAB. */
  /* ★ The box shows the multiplex's MER (DAB's SNR) — the bar beside it already says "Weak"; repeating the
   *  word wasted the box (Stuart, 2026-10-06). The word only while there is no MER yet. */
  // ★ Selected, not subscribed (useMeterSelect): the box re-renders when the text / lamp / SQL changes, not per sample.
  /* ★★ THE READING'S TEXT AT ≤ 10 A SECOND (Stuart, 2026-10-12: "that text can be slowed down as it sometimes acts
   *  like a stopwatch … 10 times a second would be enough for the S9+ reading as long as the bar still responds
   *  correctly"). It changed with every meter sample — ≈30 a second on a fading AM signal — unreadable as digits, and
   *  on the dot / VCR faces each change re-recorded a Skia canvas (XCover 4s: the reading field 31 redraws/s). The bar,
   *  the needle and the LEDs read the bus themselves and are untouched; the lamp and SQL below stay immediate. */
  const text = useMeterSelect(bus, m =>
    dab ? (dab.merDb !== undefined ? formatReading('snr', dab.merDb) : dab.short)
      : m && (m.active || !snrText) ? meterText(meterMode ?? 'snr', m) : (snrText ?? ''),
    Object.is, READING_TEXT_MIN_MS);
  const { active, sqlClosed, ovl } = useMeterSelect(bus, m => ({
    active: m ? m.active : !!signalActive,
    sqlClosed: !dab && sqlClosedOf(m ? (m.sql ?? -1) : -1, m?.gate, m ? m.level : 0),
    // ★ b101 immediate, not on the text's 10 Hz clock: it comes and goes with the server's held flag
    ovl: noBar && !dab && !!m?.adcOvl,
  }), (a, b) => a.active === b.active && a.sqlClosed === b.sqlClosed && a.ovl === b.ovl);
  const breathe = useRef(new Animated.Value(1)).current;
  useEffect(() => {
    if (!sqlClosed) { breathe.setValue(1); return; }
    const loop = Animated.loop(Animated.sequence([
      Animated.timing(breathe, { toValue: 0.3, duration: 650, useNativeDriver: true }),
      Animated.timing(breathe, { toValue: 1.0, duration: 650, useNativeDriver: true }),
    ]));
    loop.start();
    return () => loop.stop();
  }, [sqlClosed, breathe]);
  // ★ an overload outranks SQL: the box shows the steady warning word, not a breathing SQL
  return { text, active, sqlClosed: sqlClosed && !ovl, ovl, breathe, unit: dab ? 'snr' : (meterMode ?? 'snr') };
}

/** The mode label (+ stereo rings) over the reading / breathing SQL — the mode box's contents. */
/** ★ Room for the stereo rings: whenever they are lit, and always in WFM (where they come and go). */
function stereoSlot(modeLabel: string, fmStereo: boolean | undefined): boolean {
  return !!fmStereo || /^(WFM|AM-ST)\b/i.test(modeLabel);   // ★ V12 AM stereo: the same rings, lit by its 25 Hz pilot
}

/** Text → 14-segment cells, one string per cell ('' = dark): displayText's toSegCells, the VTS strip's own rules
 *  (a dB unit's d as 'J-', 2026-10-06 — segFieldCells). */
const segCells = segFieldCells;

/** ★ A label too long for the field steps through it a WHOLE cell at a time (the VTS strip's rule), never cut. */
function useSegMarquee(count: number, n: number, key: string): number {
  const [offset, setOffset] = useState(0);
  useEffect(() => {
    setOffset(0);
    if (count <= n || n <= 0) return;
    const t0 = Date.now();
    // ★ Not while backgrounded (VfdStrip's power rule): the offset is a function of the clock.
    const id = setInterval(() => {
      if (AppState.currentState === 'active') setOffset(steppedOffset(Date.now() - t0, count, n, true));
    }, VFD_STEP_MS / 3);
    return () => clearInterval(id);
  }, [count, n, key]);
  return offset;
}

/**
 * ★★★ THE VCR MODE BOX (Stuart, 2026-10-06: "The demodulator button is the only one not in the correct font for
 * the skin"). The label and the reading as FIXED 14-segment fields (constants/segField, components/SegField):
 *   mode     ten cells, " AM" / "USB:RTTY" / "MESHTASTIC" — in WFM the last three cells' room is the stereo rings'
 *            slot, cut and meshed like the RDS mark; in every other mode it is cells ("replace the stereo rings
 *            with more digits"). The width is the same in every mode, so nothing beside it moves.
 *   reading  "-88+88 dB F S", every electrode a ghost, the value lit; the legends light per meter mode.
 * Both carry the RDS mark's grid mesh. The other Displays keep ModeReadout's text.
 */
/** The 14-segment readout while the squelch is shut (one array, so the memoised field sees no change). */
const SEG_READ_SQL: readonly string[] = ['', 'S', 'Q', 'L', '', ''];

function SegModeReadout({ reading, modeLabel, fmStereo, modeFontSize, readingFontSize }: {
  reading: ModeReading; modeLabel: string; fmStereo: boolean; modeFontSize: number; readingFontSize?: number;
}) {
  const dk = useFaceplate().deck;
  const fs = segModeFont(modeFontSize);
  const width = segModeFieldWidth(modeFontSize);
  const ghostCol = rgba(dk.rgb, 0.10);
  const lay = useMemo(() => segModeCells(modeLabel, stereoSlot(modeLabel, fmStereo), segCells), [modeLabel, fmStereo]);
  const offset = useSegMarquee(lay.cells.length, lay.textCells, `${modeLabel}|${lay.textCells}`);
  /* ★★ STABLE ARRAYS FOR THE MEMOISED FIELD (2026-10-12, XCover 4s, dot face on AM): built fresh on every render,
   *  the mode field's `lit` / marks / extras broke its React.memo — so every change of the READING below (≈30 a second
   *  on a fading AM signal) re-recorded the MODE field's canvas too, for a mode that had not changed. Counted: the two
   *  fields ≈30 redraws/s each; the JS thread 65 % + its GC 42 % on the dot face against 34 % on the default one. */
  const lit = useMemo(() => (lay.marquee ? cellWindow(lay.cells, lay.textCells, offset, '') : lay.cells),
                      [lay, offset]);
  const ghost = useMemo(() => Array<string>(lay.textCells).fill(SEG_ALL), [lay.textCells]);
  // The rings, centred in their slot: the room after the text cells.
  const rings = useMemo(() => {
    if (!lay.stereoSlot) return null;
    const x0 = segCellX(lay.textCells, fs);
    const size = Math.round(fs * 2) / 2;
    const x = Math.round((x0 + (width - x0 - stereoMarkWidth(size)) / 2) * 2) / 2;
    return { path: stereoRingsPath(size, x, (fs - size) / 2), key: `rings|${size}|${x}` };
  }, [lay.stereoSlot, lay.textCells, fs, width]);
  const modeExtras = useMemo((): SegExtra[] => (rings ? [{ path: rings.path, lit: fmStereo }] : []), [rings, fmStereo]);

  // ── The readout ──
  const rf = readingFontSize ?? Math.max(9, Math.round(modeFontSize * 0.75));
  const rl = readingFontSize ? Math.round(readingFontSize * 1.15) : Math.round(Math.max(9, modeFontSize * 0.75) * 1.15);
  const g = useMemo(() => segReadingGeometry(rf), [rf]);
  const legends = useMemo(() => {
    const k = g.lh / LEGEND_CELL_H, y = g.fs - g.lh;
    return { dB: placePath(legendPath('dB'), k, g.dB.x, y), F: placePath(legendPath('F'), k, g.F.x, y),
             S: placePath(legendPath('S'), k, g.S.x, y) };
  }, [g]);
  const sql = reading.sqlClosed, ovl = reading.ovl;
  const rd = useMemo(() => segReadingCells(reading.text, reading.unit), [reading.text, reading.unit]);
  // ★ SQL in the readout's own cells, in the squelch colour, breathing — the other Displays' rule.
  // ★★★ b101 OVER (the converter overloading, no bar to show it) in the same fixed cells, right-aligned, steady.
  const readLit = ovl ? SEG_READ_OVER : sql ? SEG_READ_SQL : rd.cells;
  const word = sql || ovl;
  const readExtras = useMemo((): SegExtra[] => [
    { path: legends.dB, lit: !word && rd.dB }, { path: legends.F, lit: !word && rd.F }, { path: legends.S, lit: !word && rd.S },
  ], [legends, word, rd]);
  const readLabel = ovl ? 'Overload' : sql ? 'Squelch closed' : reading.text;
  return (<>
    <View style={{ height: Math.round(modeFontSize * 1.15), justifyContent: 'center' }}>
      <SegField fs={fs} width={width} ghost={ghost} lit={lit}
        colonAfter={lay.split ? SEG_DEMOD_CELLS - 1 : null} colonLit={lay.colon}
        extras={modeExtras} extrasKey={rings?.key ?? ''}
        color={dk.mode} glow={dk.modeGlow} ghostColor={ghostCol}
        accessibilityLabel={`${modeLabel}${lay.stereoSlot ? (fmStereo ? ', stereo' : ', mono') : ''}`} />
    </View>
    {reading.gpu ? (
      <GpuReading g={reading.gpu} unit={reading.unit} face="seg" rf={rf} rl={rl} width={g.width} />
    ) : <Animated.View style={{ height: rl, justifyContent: 'center', opacity: sql ? reading.breathe : 1 }}>
      <SegField fs={g.fs} width={g.width} ghost={SEG_READ_GHOST} lit={readLit}
        extras={readExtras} extrasKey={`leg|${g.fs}`}
        color={word ? dk.sqlClosed : dk.reading} glow={word ? dk.sqlGlow : dk.modeGlow} ghostColor={ghostCol}
        accessibilityLabel={readLabel} />
    </Animated.View>}
  </>);
}

/** The DOT mode field's cells' first dot columns (the colon column sits after the demod's three). */
const DOT_MODE_CELL_COLS: readonly number[] = Array.from({ length: DOT_MODE_CELLS }, (_, i) => dotModeCellCol(i));
/** The DOT mode field's cells for a PLAIN mode (no decoder): one dead column apart, no colon column. */
const DOT_PLAIN_CELL_COLS: readonly number[] = Array.from({ length: DOT_MODE_CELLS }, (_, i) => i * DOT_ADV);
/** The DOT readout's cells' first dot columns. */
const DOT_READ_CELL_COLS: readonly number[] = Array.from({ length: DOT_READ_CELLS }, (_, i) => i * DOT_ADV);

/**
 * ★★★ THE DOT MODE BOX (Stuart, 2026-10-06: "Dot matrix needs to also have the same treatment, except being dot matrix
 * means a lot more flexibility"). VCR's four fixed fields as true DOT-MATRIX fields (constants/dotField,
 * components/DotField), on Doto's own dots at the type size the Doto label had:
 *   mode     ten 5 × 7 cells, " AM" / "USB:RTTY" / "MESHTASTIC" — the demod right-aligned in three, a two-dot colon
 *            column of its own, seven more; in WFM the last three cells' room is the stereo rings IN DOTS on the same
 *            grid, in every other mode it is cells. One width in every mode.
 *   reading  "S9+27 dBFS" in ten cells, every dot a ghost: a real S, a real plus and minus, dB for any dB value, F S for
 *            dBFS only and a lower-case f for dBf.
 * The cell layout is segModeCells' — one rule for both Displays.
 */
function DotModeReadout({ reading, modeLabel, fmStereo, modeFontSize, readingFontSize }: {
  reading: ModeReading; modeLabel: string; fmStereo: boolean; modeFontSize: number; readingFontSize?: number;
}) {
  const dk = useFaceplate().deck;
  const pitch = dotPitch(modeFontSize);
  const ghostCol = rgba(dk.rgb, 0.10);
  const lay = useMemo(() => segModeCells(modeLabel, stereoSlot(modeLabel, fmStereo), toDotCells, DOT_MODE_CELLS),
                      [modeLabel, fmStereo]);
  const offset = useSegMarquee(lay.cells.length, lay.textCells, `${modeLabel}|${lay.textCells}`);
  /* ★★ STABLE ARRAYS FOR THE MEMOISED FIELD (2026-10-12, XCover 4s, dot face on AM): built fresh on every render,
   *  the mode field's `lit` / marks / extras broke its React.memo — so every change of the READING below (≈30 a second
   *  on a fading AM signal) re-recorded the MODE field's canvas too, for a mode that had not changed. Counted: the two
   *  fields ≈30 redraws/s each; the JS thread 65 % + its GC 42 % on the dot face against 34 % on the default one. */
  const lit = useMemo(() => (lay.marquee ? cellWindow(lay.cells, lay.textCells, offset, '') : lay.cells),
                      [lay, offset]);
  // ★ The colon column exists only while the field is SPLIT (a decoder running): a plain mode is one tight word on
  //   the plain cell pitch — "MESHTASTIC" no longer has a dead colon column between its S and H (2026-10-06).
  const cellCols = useMemo(() => (lay.split ? DOT_MODE_CELL_COLS : DOT_PLAIN_CELL_COLS).slice(0, lay.textCells),
                           [lay.split, lay.textCells]);
  const marks = useMemo(() => {
    const m: DotMark[] = lay.split ? [{ col: DOT_COLON_COL, rows: DOT_COLON, lit: lay.colon }] : [];
    if (lay.stereoSlot) m.push({ col: DOT_RINGS_COL, rows: DOT_RINGS, lit: fmStereo });
    return m;
  }, [lay, fmStereo]);

  // ── The readout ──
  const rf = readingFontSize ?? Math.max(9, Math.round(modeFontSize * 0.75));
  const rl = readingFontSize ? Math.round(readingFontSize * 1.15) : Math.round(Math.max(9, modeFontSize * 0.75) * 1.15);
  const sql = reading.sqlClosed, ovl = reading.ovl, word = sql || ovl;
  const rd = useMemo(() => dotReadingCells(reading.text, reading.unit), [reading.text, reading.unit]);
  return (<>
    <View style={{ height: Math.round(modeFontSize * 1.15), justifyContent: 'center' }}>
      <DotField pitch={pitch} cols={DOT_MODE_COLS} cellCols={cellCols} lit={lit} marks={marks}
        color={dk.mode} glow={dk.modeGlow} ghostColor={ghostCol}
        accessibilityLabel={`${modeLabel}${lay.stereoSlot ? (fmStereo ? ', stereo' : ', mono') : ''}`} />
    </View>
    {/* ★ SQL in the readout's own cells, in the squelch colour, breathing — the other Displays' rule. */}
    {reading.gpu ? (
      <GpuReading g={reading.gpu} unit={reading.unit} face="dot" rf={rf} rl={rl} width={DOT_READ_COLS * dotPitch(rf)} />
    ) : <Animated.View style={{ height: rl, justifyContent: 'center', opacity: sql ? reading.breathe : 1 }}>
      {/* ★★★ b101 OVER (the converter overloading, no bar to show it): the same cells, right-aligned, steady. */}
      <DotField pitch={dotPitch(rf)} cols={DOT_READ_COLS} cellCols={DOT_READ_CELL_COLS}
        lit={ovl ? DOT_READ_OVER : sql ? DOT_READ_SQL : rd.cells}
        color={word ? dk.sqlClosed : dk.reading} glow={word ? dk.sqlGlow : dk.modeGlow} ghostColor={ghostCol}
        accessibilityLabel={ovl ? 'Overload' : sql ? 'Squelch closed' : reading.text} />
    </Animated.View>}
  </>);
}

/* ★★★ THE READING IS SUBSCRIBED HERE, IN THE MODE BOX — NOT IN THE WINDOW AROUND IT. The pill and the LED /
 *  analogue window both called useModeReading themselves, so every change of the reading's text ("S9+19 dB", ~5 a
 *  second on a live signal) re-rendered the WHOLE window — the frequency digits too, and on a dot / VCR face that is
 *  a Skia canvas re-recorded from scratch for a frequency that had not moved. Counted on the XCover 4s (2026-10-12,
 *  black metal, FT8): CompactDisplay 5 renders/s, DotField 11/s. Only the box shows the reading, so only the box
 *  re-renders for it. */
type LiveModeReadoutProps = {
  bus: MeterBus | undefined; snrText: string | undefined; meterMode: MeterUnit | undefined; signalActive: boolean | undefined;
  /** ★ b101 the meter beside this box has no bar (LED VU, ANALOGUE) — an ADC overload shows here as SIG_OVL_WORD. */
  noBar?: boolean;
} & Omit<React.ComponentProps<typeof ModeReadout>, 'reading'>;
/* ★ 12-17 the GPU reading wherever the meter is native — except DAB, whose box shows the multiplex's MER from
 *   DabMeterContext, not the board's reading: that stays the JS path (it changes a few times a second at most). */
function LiveModeReadout(p: LiveModeReadoutProps) {
  const gpu = React.useContext(GpuMetersContext);
  const dab = React.useContext(DabMeterContext);
  return gpu && !dab ? <GpuLiveModeReadout {...p} /> : <JsLiveModeReadout {...p} />;
}
function JsLiveModeReadout({ bus, snrText, meterMode, signalActive, noBar = false, ...rest }: LiveModeReadoutProps) {
  const reading = useModeReading(bus, snrText, meterMode, signalActive, noBar);
  return <ModeReadout reading={reading} {...rest} />;
}
/** The mode box with its reading on the GPU: this component never re-renders for the signal — only for its props. */
function GpuLiveModeReadout({ bus: _bus, snrText, meterMode, signalActive: _sa, noBar = false, ...rest }: LiveModeReadoutProps) {
  const breathe = useRef(new Animated.Value(1)).current;
  const reading = useMemo((): ModeReading => ({
    text: '', active: true, sqlClosed: false, ovl: false, breathe, unit: meterMode ?? 'snr',
    gpu: { fallback: snrText ?? '', noBar },
  }), [breathe, meterMode, snrText, noBar]);
  return <ModeReadout reading={reading} {...rest} />;
}

/** The reading's native view, sized as the face's own field (the Text's width / height, the seg / dot field). */
function GpuReading({ g, unit, face, rf, rl, width }: {
  g: NonNullable<ModeReading['gpu']>; unit: MeterUnit; face: 'hyper' | 'nixie' | 'dot' | 'seg'; rf: number; rl: number;
  /** Undefined = the box's width (a Text with no width is centred in it — the same place). */
  width?: number;
}) {
  const dk = useFaceplate().deck;
  const capHz = useGpuCapHz();
  const vfd = face === 'dot' || face === 'seg';
  return (
    <GpuReadout field="reading" face={face}
      style={width !== undefined ? { width, height: rl } : { alignSelf: 'stretch', height: rl }}
      fontSize={rf} lineHeight={rl} color={dk.reading} sqlColor={dk.sqlClosed}
      glow={vfd ? dk.modeGlow : undefined} sqlGlow={dk.sqlGlow ?? undefined}
      ghostColor={rgba(dk.rgb, 0.10)} unit={unit} noBar={g.noBar} fallbackText={g.fallback} capHz={capHz} />
  );
}

function ModeReadout({ reading, modeLabel, fmStereo, modeFontSize, modeLs, snrWidth, readingFontSize, oneLine = false }: {
  reading: ModeReading; modeLabel: string; fmStereo: boolean; modeFontSize: number; modeLs: number;
  snrWidth?: number;
  /** LED / analogue window: the mockup's 11 pt reading. Absent = the bar's (today's) sizing. */
  readingFontSize?: number;
  /** ★★★ The LED / analogue box (CompactDisplay): the label is ONE line, whatever happens — the box is
   *  sized to it (constants/modeBox.ts), and if a label nobody foresaw still does not fit, it shrinks
   *  rather than wrap ("USB:" / "RTTY" / "S9+1" was three lines). Absent = the bar's pill, which grows
   *  to its content as it always has. */
  oneLine?: boolean;
}) {
  const dk = useFaceplate().deck;
  if (dk.style === 'seg') {
    return <SegModeReadout reading={reading} modeLabel={modeLabel} fmStereo={fmStereo}
             modeFontSize={modeFontSize} readingFontSize={readingFontSize} />;
  }
  if (dk.style === 'dot') {
    return <DotModeReadout reading={reading} modeLabel={modeLabel} fmStereo={fmStereo}
             modeFontSize={modeFontSize} readingFontSize={readingFontSize} />;
  }
  const rf = readingFontSize ?? Math.max(9, Math.round(modeFontSize * 0.75));
  const rl = readingFontSize ? Math.round(readingFontSize * 1.15) : Math.round(Math.max(9, modeFontSize * 0.75) * 1.15);
  const dot = dk.modeFont === FONT_DOTO;
  // ★ One-weight faces (Doto, and Nixie One since 2026-10-06) are never asked for bold — the platform would substitute.
  const oneWeight = dot || dk.style === 'nixie';
  return (<>
    <View style={[{ flexDirection: 'row', alignItems: 'center', justifyContent: 'center' }, oneLine && { maxWidth: '100%' }]}>
      <Text style={[pm.modeLbl, {
        color: dk.mode, fontSize: modeFontSize, letterSpacing: modeLs, fontFamily: dk.modeFont,
        textShadowColor: dk.modeGlow,
        // ★ Doto is ONE weight (the Black cut is the file); asking it for bold makes Android
        //   fall back to the system font.
        ...(oneWeight ? { fontWeight: 'normal' as const } : null),
        lineHeight: Math.round(modeFontSize * 1.15), includeFontPadding: false,
      }, oneLine && { flexShrink: 1 }]}
        {...(oneLine ? { numberOfLines: 1, adjustsFontSizeToFit: true, minimumFontScale: 0.6 } : null)}>
        {modeLabel}
      </Text>
      {/* WFM stereo: V5's pilot-PLL lock (+ blend) is reliable, so the icon
          is back — shows the interlocking-rings symbol when stereo is active. */}
      {/* ★★ THE RINGS' ROOM IS ALWAYS KEPT IN WFM — they go INVISIBLE, never away. On a weak station
          the pilot locks and unlocks several times a second, and a box that grew and shrank with the
          rings made the frequency beside it wobble (Stuart, 2026-10-02). Same width with or without. */}
      {/* (The VFD Displays draw their rings inside their fixed fields — SegModeReadout, DotModeReadout.) */}
      {stereoSlot(modeLabel, fmStereo) && (
        <View style={{ opacity: fmStereo ? 1 : 0 }} accessibilityElementsHidden={!fmStereo}
              importantForAccessibility={fmStereo ? 'auto' : 'no-hide-descendants'}>
          <StereoIcon size={Math.round(modeFontSize * 0.95)} color={dk.mode} />
        </View>
      )}
    </View>
    {reading.gpu ? (
      <GpuReading g={reading.gpu} unit={reading.unit} face={dk.style === 'nixie' ? 'nixie' : 'hyper'} rf={rf} rl={rl}
        width={snrWidth} />
    ) : reading.sqlClosed ? (
      <Animated.Text style={[pm.snr, {
        color: dk.sqlClosed, fontFamily: dk.modeFont, width: snrWidth,
        fontSize: rf, lineHeight: rl,
        includeFontPadding: false, fontWeight: oneWeight ? 'normal' : '800', opacity: reading.breathe,
        // §4.6: neon under Nixie (`#ff9a55`, the rule outranks red), red elsewhere, with the mockup's
        // glow; the default deck keeps today's unglowing SQL.
        ...(dk.sqlGlow ? { textShadowColor: dk.sqlGlow, textShadowRadius: 4, textShadowOffset: { width: 0, height: 0 } } : null),
      }]}>
        SQL
      </Animated.Text>
    ) : reading.ovl ? (
      /* ★★★ b101 the converter overloading, no bar to turn red (LED VU / ANALOGUE): the warning word in the squelch's
       *  colour (red; neon under Nixie) with its glow — steady, not breathing — for as long as sig.adcOvl holds. */
      <Text accessibilityLabel="Overload" style={[pm.snr, {
        color: dk.sqlClosed, fontFamily: dk.modeFont, width: snrWidth,
        fontSize: rf, lineHeight: rl,
        includeFontPadding: false, fontWeight: oneWeight ? 'normal' : '800',
        ...(dk.sqlGlow ? { textShadowColor: dk.sqlGlow, textShadowRadius: 4, textShadowOffset: { width: 0, height: 0 } } : null),
      }]}>
        {SIG_OVL_WORD}
      </Text>
    ) : (
      <Text style={[pm.snr, {
        color: dk.reading, fontFamily: dk.modeFont, width: snrWidth,
        fontSize: rf, lineHeight: rl,
        includeFontPadding: false,
        fontWeight: oneWeight ? 'normal' : '700',
        /* ★★ ALWAYS SOLID (Stuart, 2026-10-04: "why is the S+8 readout fading in and out? It should be solid … only the LED
         *  VU Meter Signal bar should have that fading"). It dimmed to 0.65 whenever `active` was false — SNR ≤ 6 dB — and on
         *  DAB, which fills the whole passband, the measured SNR sits on that line, so the number blinked. A reading is a
         *  reading; the LED VU carries the signal's liveliness. */
      }]}>
        {reading.text}
      </Text>
    )}
  </>);
}

/** The banner's type size, from the pill's frequency size (see FreqModePill). */
const sharedBannerFont = (freqFontSize: number) => Math.max(9, Math.min(13, Math.round(freqFontSize * 0.34)));
/** Can the bar frame hold the SHARED TUNER banner AND the pill (its frequency at the shared 80 %)? The banner is
 *  its line + pm.sharedBox's 2 + 2 padding, 1 + 1 border and 3 margin; 2 pt of meter ring stays visible. */
function barFitsBanner(frameH: number, freqFontSize: number, pillPadV: number): boolean {
  const banner = Math.round(sharedBannerFont(freqFontSize) * 1.25) + 9;
  const pill = Math.round(Math.round(freqFontSize * 0.8) * 1.12) + 2 * Math.max(1, Math.round(pillPadV * 0.6));
  return banner + pill + 2 <= frameH;
}

/** The SHARED TUNER banner as a strip of its own (see PortraitBar bannerOut) — FreqModePill's own box. */
function SharedBanner({ st, fontSize, tight }: { st: SharedTuner; fontSize: number; tight: boolean }) {
  const fp = useFaceplate();
  return (
    <View style={[pm.sharedBox, { backgroundColor: fp.chassis.pillBg, borderColor: fp.chassis.sharedBorder, alignSelf: 'center' }]}
          accessibilityRole="text" accessibilityLabel={sharedBannerLabel(st)}>
      <Text style={[pm.sharedTxt, { fontFamily: fp.deck.bannerFont, fontSize: fontSize * fp.screen.sizeK,
                    color: st.alone ? fp.deck.bannerFree : fp.deck.bannerAsk }, screenOneWeight(fp.screen)]}
            numberOfLines={1} adjustsFontSizeToFit minimumFontScale={0.7}>
        {screenString(fp.deck.style, sharedBannerText(st, tight))}
      </Text>
    </View>
  );
}

function FreqModePill({ freqStr, unit, chanTag = null, chanMain = false, modeLabel, snrText, connected, signalActive,
  onFreqTap, onModeTap, freqFontSize, freqWidth, unitFontSize, modeFontSize,
  modeLs, snrWidth, pillPadH, pillPadV, modePadH, modePadV, gap, bus, meterMode,
  tight = false, fmStereo = false, wide = false, sharedTuner = null,
  /** ★★ The phone landscape bar (Stuart, 2026-10-03): the pill takes the display column's whole width and
   *  height `full`, the frequency flexes into it, and the signal meter is a thin strip beneath — see
   *  LandscapeBar. Absent = today's pill, centred inside the meter. */
  full = 0,
}: any) {
  /* ★★ THE TEXT ROLES ARE THE FACEPLATE'S (fp.deck): frequency, unit, mode, reading, banner — each
   *  with its own font, because under the Nixie display (§2) the frequency and banner are Nixie One
   *  in neon while the mode box is not. Default settings resolve to today's white-theme values. */
  const suppOn = !!React.useContext(SupplementContext);
  const fp = useFaceplate();
  const ct = fp.chassis;
  const dk = fp.deck;
  /* ★★ A SHARED DIAL SAYS SO WHERE YOU TUNE (Stuart, 2026-09-19) — the web client's #mShared, here. A box of its
   *  own above the frequency and mode boxes, spanning both; the text steps down ~20 % so the pill still fits the
   *  meter frame. Shared-VFO radios only. */
  /* ★★ IT GROWS WITH THE PILL, NOT WITH A GUESS (Stuart, 2026-09-20: "room to increase the font by a tiny
   *  amount" on a Mac, then "not enough room" on the phone — both true of the same fixed number). The pill's
   *  own frequency size already knows how much width this layout has, so the banner takes a share of it and
   *  is clamped at both ends: never smaller than the 9 it shipped at, never bigger than a phone can hold. */
  const sharedFontSize = sharedBannerFont(freqFontSize);
  if (sharedTuner) {
    freqFontSize = Math.round(freqFontSize * 0.8); modeFontSize = Math.round(modeFontSize * 0.8);
    unitFontSize = Math.round(unitFontSize * 0.85); pillPadV = Math.max(1, Math.round(pillPadV * 0.6));
    modePadV = Math.max(1, Math.round(modePadV * 0.6));
  }
  return (
    // maxWidth cap: the pill must NEVER swallow the signal bar — on narrow
    // screens (SE / Moto G35) and with Android font metrics the fixed dp
    // widths overflow the frame; the freq text's adjustsFontSizeToFit
    // absorbs the squeeze (meter stays visible ≥13% each side).
    <View style={full ? { flex: 1, alignSelf: 'stretch' } : { maxWidth: tight ? '66%' : '74%', alignSelf: 'center', alignItems: 'stretch' }}>
    {sharedTuner && (
      /* ★★ CONTEXT-AWARE (noobish via Stuart, 2026-09-19): alone, you may just tune; with company, ask — and
       *    the room's count lives HERE, where the question is asked, not in a corner badge. */
      <View style={[pm.sharedBox, { backgroundColor: ct.pillBg, borderColor: ct.sharedBorder }]}
            accessibilityRole="text"
            accessibilityLabel={sharedBannerLabel(sharedTuner)}>
        <Text style={[pm.sharedTxt, { fontFamily: dk.bannerFont, fontSize: sharedFontSize * fp.screen.sizeK,
                      color: sharedTuner.alone ? dk.bannerFree : dk.bannerAsk }, screenOneWeight(fp.screen)]}
              numberOfLines={1} adjustsFontSizeToFit minimumFontScale={0.7}>
          {screenString(dk.style, sharedBannerText(sharedTuner, tight))}
        </Text>
      </View>
    )}
    <View style={[pm.row, full ? { flex: 1 } : null]}>
      <TouchableOpacity
        ref={mergeRefs(tourRef('freqBox'), screenNavRef('freqBox', onFreqTap))}
        style={[pm.freqBox, full ? { flex: 1, justifyContent: 'center', alignItems: dk.style === 'hyper' ? 'flex-end' : 'stretch' } : null,
          dk.style === 'hyper'
          ? { backgroundColor: ct.pillBg, paddingHorizontal: pillPadH, paddingVertical: pillPadV, gap }
          // ★ The display windows draw their own glass (the Nixie recess, the VFD's black) edge to edge.
          : { backgroundColor: dk.style === 'nixie' ? '#060403' : '#050505', overflow: 'hidden' }]}
        onPress={onFreqTap} activeOpacity={0.80} hitSlop={8}
      >
        {dk.style === 'hyper' ? (<>
        <Text style={[pm.freq, {
          // ★ A channel name is seven characters where the frequency is ten, so the digits give up
          //   the room the small spacing/true-frequency line needs — the pill does not grow.
          color: dk.freq, fontSize: freqFontSize,
          ...(full ? { flex: 1 } : { width: chanTag && chanMain ? Math.round(freqWidth * 0.74) : freqWidth }),
          fontFamily: dk.freqFont, textShadowColor: dk.freqGlow, letterSpacing: dk.freqSpacing,
          // Tight line metrics — Atkinson's tall default line-height (and
          // Android's extra font padding) inflated the pill to fill the
          // whole meter frame, hiding the signal ring around it
          lineHeight: Math.round(freqFontSize * 1.12),
          includeFontPadding: false,
        }]} numberOfLines={1} adjustsFontSizeToFit {...DISPLAY_TEXT}>
          {freqStr}
        </Text>
        {suppOn ? (
          <View style={pm.chanCol}>
            <SupplementTag h={Math.max(8, Math.round(unitFontSize * 0.72))} font={dk.freqFont} />
            <Text style={[pm.unit, { color: dk.unit, fontFamily: dk.freqFont, fontSize: unitFontSize }]} numberOfLines={1} {...DISPLAY_TEXT}>
              {unit}
            </Text>
          </View>
        ) : (
          <Text style={[pm.unit, { color: dk.unit, fontFamily: dk.freqFont, fontSize: unitFontSize }]} numberOfLines={1} {...DISPLAY_TEXT}>
            {unit}
          </Text>
        )}
        </>) : (
          <DisplayFreq freqStr={freqStr} unit={unit} chanTag={chanTag} freqFontSize={freqFontSize}
            freqWidth={freqWidth} unitFontSize={unitFontSize} pillPadH={pillPadH} pillPadV={pillPadV}
            gap={gap} shared={!!sharedTuner} {...(full ? { winH: full, land: true, fill: true } : null)} />
        )}
        {/* ★ The VFD glass's filament wires, frontmost (lighting brief §1) — dot / seg only. */}
        {(dk.style === 'dot' || dk.style === 'seg') && <VfdFilaments radius={5} />}
      </TouchableOpacity>
      <TouchableOpacity
        ref={mergeRefs(tourRef('modeBtn'), screenNavRef('modeBtn', onModeTap))}
        style={[pm.modeBtn, { backgroundColor: ct.pillBg, borderLeftColor: ct.modeDivider, paddingHorizontal: modePadH, paddingVertical: modePadV, minWidth: full ? 56 : tight ? 72 : 84 }]}
        onPress={onModeTap} activeOpacity={0.80} hitSlop={8}
      >
        {/* ★ The bar's button grows to its label (minWidth + content) — the rule the LED / analogue box
            now copies. Under any faceplate but the untouched default it is also held to ONE line, so a
            pill squeezed by the meter frame shrinks the label rather than wrap it; the default deck
            keeps today's exactly (§13.1). */}
        <LiveModeReadout bus={bus} snrText={snrText} meterMode={meterMode} signalActive={signalActive}
          modeLabel={modeLabel} fmStereo={fmStereo}
          modeFontSize={modeFontSize} modeLs={modeLs} snrWidth={snrWidth} oneLine={!!ct.plate || dk.style !== 'hyper'} />
      </TouchableOpacity>
    </View>
    </View>
  );
}

/**
 * ★★★ THE LED / ANALOGUE DISPLAY (§4.1, Deck.mockup `isVu`): [SHARED TUNER banner] / frequency window
 * with the mode box inside it / the meter housing — stacked in a column of FIXED height (the deck's
 * block less the keys), in which only the frequency window flexes. So neither the meter type nor a
 * shared server can change the deck's height: the window gives the room back (48 → 38, 46 → 35).
 * The bar deck keeps FreqModePill inside the bar, exactly as today (§4.2).
 */
function CompactDisplay({ dl, land, meterKind, freqStr, unit, chanTag, chanMain, modeLabel, snrText, signalActive, bus,
  meterMode, fmStereo = false, onFreqTap, onModeTap, sharedTuner = null, tight = false, freqWidth, extra = 0 }: any) {
  /* ★ `land` (a LandscapeLayout, §9): the same column in the landscape band — the mockup's `fvL`
   *  sizes (digits 25, tubes 15 × 27, Doto 22, 7-segment 23) and the mode box's type shrunk to the
   *  window, the LED strip at 9 / 6.5 (or unlabelled), the edgewise card in its 24 pt window. */
  const L = land as LandscapeLayout | undefined;
  const fp = useFaceplate();
  const dk = fp.deck;
  const s = useUiScale();
  const shared = !!sharedTuner;
  const lip = fp.chassis.plate?.windowLip ?? 'rgba(255,255,255,0.06)';
  const winBg = dk.style === 'nixie' ? '#060403' : dk.style === 'hyper' ? '#0a0807' : '#050505';
  const unitFont = L ? Math.min(s.r(11), Math.max(8, Math.floor(dl.freqH * 0.42))) : s.r(11);
  // §4.1 "digits 32 (shared 27)" — capped by the window it has to sit in. Landscape: 25 (§9).
  const digit = L ? L.digit : Math.min(s.r(shared ? 27 : 32) + extra, Math.floor((dl.freqH - 4) / 1.12));
  /* ★★★ THE MODE BOX FITS ITS LABEL ON ONE LINE (Stuart, 2026-10-01: "USB:" / "RTTY" / "S9+1" in a
   *  fixed 70 pt box beside a window with lots of spare width). The default deck's rule, applied here:
   *  70 pt is the MINIMUM and the box grows to the label, out of the frequency window (which flexes —
   *  the tubes narrow, §7), up to MODE_BOX_MAX_SHARE of the window. Only past that does the label's
   *  spacing tighten, and only past THAT does the type shrink. constants/modeBox.ts; the longest label
   *  the app can compose is proven to fit at every size by test_faceplate_meters / _landscape. */
  const [winW, setWinW] = useState(0);
  const modeFont0 = L ? L.modeFont : s.r(15);
  const readingFont = L ? L.readingFont : s.r(11);
  const mb = useMemo(() => modeBoxFit({
    label: modeLabel, stereo: stereoSlot(modeLabel, fmStereo),
    face: dk.style === 'seg' ? 'seg' : dk.style === 'dot' ? 'dot' : dk.modeFont === FONT_DOTO ? 'doto' : dk.style === 'nixie' ? 'nixie' : 'hyper',
    fontSize: modeFont0, letterSpacing: L ? 1.5 : 2, readingFont,
    minW: s.r(MODE_BOX.minW), padH: s.r(MODE_BOX.padH), windowW: winW,
  }), [modeLabel, fmStereo, dk.modeFont, dk.style, modeFont0, L, readingFont, s, winW]);
  return (
    <View style={{ height: dl.displayH }}>
      {sharedTuner && (
        <View style={[cd.banner, { height: dl.bannerH, marginBottom: dl.bannerGap }]}
              accessibilityRole="text" accessibilityLabel={sharedBannerLabel(sharedTuner)}>
          <Text style={[cd.bannerTxt, { fontFamily: dk.bannerFont, fontSize: s.f(10.5) * fp.screen.sizeK * (L ? 1 : Math.max(1, dl.bannerH / s.r(DECK.bannerH))),
                        color: sharedTuner.alone ? dk.bannerFree : dk.bannerAsk,
                        textShadowColor: fp.chassis.plate ? dk.glow : 'transparent' }, screenOneWeight(fp.screen)]}
                numberOfLines={1} adjustsFontSizeToFit minimumFontScale={0.7}>
            {screenString(dk.style, sharedBannerText(sharedTuner, tight))}
          </Text>
          <View pointerEvents="none" style={[cd.lip, { backgroundColor: 'rgba(255,255,255,0.18)' }]} />
        </View>
      )}
      <View style={[cd.window, { height: dl.freqH, backgroundColor: winBg }]}
            onLayout={(e: LayoutChangeEvent) => {
              const w = Math.round(e.nativeEvent.layout.width);
              setWinW(p => (p === w ? p : w));
            }}>
        <TouchableOpacity ref={mergeRefs(tourRef('freqBox'), screenNavRef('freqBox', onFreqTap))} onPress={onFreqTap} activeOpacity={0.80} hitSlop={8}
          style={[cd.freqArea, dk.style === 'hyper' && { paddingHorizontal: s.r(8), gap: s.r(8) }]}>
          {dk.style === 'hyper' ? (<>
            <Text style={[pm.freq, {
              color: dk.freq, fontSize: digit, fontFamily: dk.freqFont, textShadowColor: dk.freqGlow,
              letterSpacing: dk.freqSpacing, lineHeight: Math.round(digit * 1.12), includeFontPadding: false,
              flexShrink: 1,
            }]} numberOfLines={1} adjustsFontSizeToFit {...DISPLAY_TEXT}>
              {freqStr}
            </Text>
            <View style={[pm.chanCol, { paddingBottom: L ? Math.max(2, Math.round(dl.freqH * 0.16)) : s.r(7), alignSelf: 'stretch' }]}>
              <SupplementTag h={Math.max(8, Math.round(unitFont * 0.72))} font={dk.freqFont} />
              <Text style={[pm.unit, { color: dk.unit, fontFamily: dk.freqFont, fontSize: unitFont, paddingBottom: 0 }]} numberOfLines={1} {...DISPLAY_TEXT}>
                {unit}
              </Text>
            </View>
          </>) : (
            <DisplayFreq freqStr={freqStr} unit={unit} chanTag={chanTag} freqFontSize={digit}
              freqWidth={freqWidth} unitFontSize={unitFont} pillPadH={s.r(6)}
              pillPadV={L ? Math.max(2, Math.round(dl.freqH * 0.16)) : s.r(7)}
              gap={s.r(6)} shared={shared} winH={dl.freqH} land={!!L} extra={extra} />
          )}
        </TouchableOpacity>
        <TouchableOpacity ref={mergeRefs(tourRef('modeBtn'), screenNavRef('modeBtn', onModeTap))} onPress={onModeTap} activeOpacity={0.80} hitSlop={8}
          style={[cd.modeBox, { width: mb.width, paddingHorizontal: s.r(MODE_BOX.padH),
                                borderLeftColor: 'rgba(255,255,255,0.10)' }]}>
          <LiveModeReadout bus={bus} snrText={snrText} meterMode={meterMode} signalActive={signalActive}
            noBar={meterKind === 'vu' || meterKind === 'edge'}
            modeLabel={modeLabel} fmStereo={fmStereo} oneLine
            modeFontSize={mb.fontSize} modeLs={mb.letterSpacing} readingFontSize={readingFont} />
        </TouchableOpacity>
        {/* The glass's inner shadow at the top and the lip below (`inset 0 2px 7px`, `0 1px 0 .25`). */}
        {/* ★ Not over the tubes: the Nixie recess draws its own lip shadows (§7), and a second
            shade would darken the domes' tips in the 35 pt window where they sit closest to it. */}
        {dk.style !== 'nixie' && <View pointerEvents="none" style={cd.shade} />}
        <View pointerEvents="none" style={[cd.lip, { backgroundColor: 'rgba(255,255,255,0.25)' }]} />
        {/* ★ The VFD glass's filament wires, frontmost (lighting brief §1) — dot / seg only. */}
        {(dk.style === 'dot' || dk.style === 'seg') && <VfdFilaments radius={8} />}
      </View>
      <View style={{ height: dl.meterGap }} />
      <MeterHousing kind={meterKind} height={dl.housingH} shared={shared} lip={lip} bus={bus} land={L}
        unit={meterMode ?? 'snr'} />
    </View>
  );
}

/**
 * ★★★ THE METER BUS ON THE CALIBRATED SCALE. The LED VU and the analogue meter take a bus of their own
 * whose level / raw / sql are the readout's POSITION on the printed scale (constants/meters.ts
 * scaleMeterValues) — the same reading the mode box shows, in the same unit — so their uniform table
 * lands on the labels. The bar keeps the screen's bus untouched (§4.2: today's meter, unchanged).
 * ★ The unit is read live from a ref, so switching the signal readout re-scales the next frame without
 *   re-subscribing the meters.
 */
function useScaledMeterBus(bus: MeterBus | undefined, unit: MeterUnit): MeterBus | undefined {
  const unitRef = useRef(unit);
  unitRef.current = unit;
  const out = useMemo(() => (bus ? createMeterBus() : undefined), [bus]);
  useEffect(() => {
    if (!bus || !out) return;
    const st = makeScaledMeterState();
    const f = (m: MeterValues) => out.emit(scaleMeterValues(m, unitRef.current, st));
    f(bus.value);
    bus.subs.add(f);
    return () => { bus.subs.delete(f); };
  }, [bus, out]);
  return out;
}

/** The LED strip's scale — the readout's own labels (S1 … +60, or dB), under the segments. LedVu's
 *  built-in row prints the S-meter's only, so the housing draws it (LedVu runs with labelH 0). Same
 *  geometry and type as LedVu's: padX, the 4 pt gap, one flex cell per LED. */
function VuScaleLabels({ unit, padX, top, labelH }: { unit: MeterUnit; padX: number; top: number; labelH: number }) {
  const s = useUiScale();
  return (
    <View style={{ position: 'absolute', left: padX, right: padX, top, height: labelH, flexDirection: 'row',
                   gap: s.r(4) }} pointerEvents="none">
      {METER_SCALES[unit].labels.map(l => (
        <Text key={l} style={{ flex: 1, textAlign: 'center', fontFamily: FONT_HYPER, fontSize: labelH,
                               lineHeight: labelH, fontWeight: '600', letterSpacing: 0.3,
                               color: 'rgba(255,255,255,0.45)', includeFontPadding: false }}
              numberOfLines={1} adjustsFontSizeToFit>{l}</Text>
      ))}
    </View>
  );
}

/** ★ 12-17 the LED strip on the GPU: LedVu's canvas (the same padX / padTop / LED height, the 4 pt gap, PAD/2 below)
 *  in LedVu's own box — the eye filter, σ, steady LEDs and the squelch ring step natively (meter_ballistics.h). The
 *  labels stay VuScaleLabels (RN Text, static). */
function GpuLedVu({ height, padX, padTop, ledH }: { height: number; padX: number; padTop: number; ledH: number }) {
  const s = useUiScale();
  const motion = useMotionEffects();
  const steady = useFaceplate().settings.steadyLeds || !motion;   // LedVu's rule: the setting, or MOTION EFFECTS off
  const capHz = useGpuCapHz();
  return (
    <View style={{ height }} pointerEvents="none">
      <GpuMeter kind="vu" style={{ position: 'absolute', left: 0, right: 0, top: 0, height: padTop + ledH + 7 }}
        padX={padX} padTop={padTop} ledH={ledH} gap={s.r(4)} steadyLeds={steady} capHz={capHz} />
    </View>
  );
}

/** The LED strip's / edgewise meter's black housing (§4.3 / §4.5): `#030303 → #0b0b0b`, inset shadow,
 *  the chassis lip below, and the meter in it. */
// ★ Memo (the diet, G35): the mode box above re-renders when its reading's text changes; the meters below do not
//   need to — a re-render re-records a Skia canvas from scratch. They take the bus, not the reading.
const MeterHousing = React.memo(function MeterHousing({ kind, height, shared, lip, bus, land, unit }: {
  kind: MeterKind; height: number; shared: boolean; lip: string; bus?: MeterBus;
  /** Landscape (§9): the strip's / card's own geometry from landscapeDeck. */
  land?: LandscapeLayout;
  /** The signal readout's unit: the scale printed, and the one the needle / LEDs read. */
  unit: MeterUnit;
}) {
  const s = useUiScale();
  const scaled = useScaledMeterBus(bus, unit);
  const gpu = React.useContext(GpuMetersContext);
  const capHz = useGpuCapHz();
  // ★★★ A METER CANNOT TAKE THE APP DOWN: a throw in its frame callback is caught there and lands
  //   here once — the BAR goes back, and the user is told (a crash on launch: faceplate.ts CRASH SAFETY).
  const { set: setFaceplate } = useFaceplateSettings();
  const onFault = useCallback((message: string) => {
    setFaceplate({ meter: 'bar' });
    explainMeterFault(kind, message);
  }, [kind, setFaceplate]);
  // LedVu's own geometry (its defaults in portrait, landscapeDeck's in landscape) — with ITS label row
  // off; VuScaleLabels draws the readout's labels in the same place.
  const g = land ? { padTop: land.ledPadTop, padX: land.ledPadX, ledH: land.ledH, labelH: land.labelH, labelGap: land.labelGap }
    : { padTop: s.r(shared ? 3 : 6), padX: s.r(7), ledH: s.r(13), labelH: s.r(DECK.ledLabel), labelGap: s.r(DECK.ledLabelGap) };
  const ledGeom = useMemo(() => ({ padTop: g.padTop, padX: g.padX, ledH: g.ledH, labelH: 0, labelGap: g.labelGap }),
    [g.padTop, g.padX, g.ledH, g.labelGap]);
  const dab = React.useContext(DabMeterContext);
  if (dab) {
    // ★ DAB: the reception meter in the same housing, at the same height — the deck does not move.
    return (
      <View style={[cd.housing, { height, justifyContent: 'center' }]}>
        <View pointerEvents="none" style={cd.housingShade} />
        <View pointerEvents="none" style={[cd.lip, { backgroundColor: kind === 'vu' ? 'rgba(255,255,255,0.22)' : lip }]} />
        <DabMeter q={dab} height={height} variant="housing" padH={land ? land.ledPadX : s.r(8)} />
      </View>
    );
  }
  return (
    <View style={[cd.housing, { height }]}>
      <View pointerEvents="none" style={cd.housingShade} />
      <View pointerEvents="none" style={[cd.lip, { backgroundColor: kind === 'vu' ? 'rgba(255,255,255,0.22)' : lip }]} />
      {kind === 'vu' && (gpu
        ? <GpuLedVu height={height} padX={g.padX} padTop={g.padTop} ledH={g.ledH} />
        : <LedVu bus={scaled} height={height} shared={shared} geom={ledGeom} onFault={onFault} />)}
      {kind === 'vu' && g.labelH > 0 && (
        <VuScaleLabels unit={unit} padX={g.padX} top={g.padTop + g.ledH + g.labelGap} labelH={g.labelH} />
      )}
      {kind === 'edge' && (land ? (
        // §9: a 24 pt window, padding 2, the 28 pt print shown 2 pt up (Deck.mockup `svgTop: -2px`).
        <View style={{ padding: land.edgePad }}>
          {gpu
            ? <GpuEdgeMeter unit={unit} height={land.edgeWindow} printH={land.edgePrintH} printTop={land.edgePrintTop} capHz={capHz} />
            : <EdgeMeter bus={scaled} unit={unit} height={land.edgeWindow} printH={land.edgePrintH} printTop={land.edgePrintTop}
                onFault={onFault} />}
        </View>
      ) : (
        // §4.5: a 28 pt window in the 34 pt housing (padding 3; 2 with the shared banner).
        <View style={{ padding: s.r(shared ? DECK.edgePadShared : DECK.edgePad) }}>
          {/* ★ height − padding = the 28 pt window at the §4.1 housing; taller when the portrait deck grows it */}
          {gpu
            ? <GpuEdgeMeter unit={unit} height={height - 2 * s.r(shared ? DECK.edgePadShared : DECK.edgePad)} capHz={capHz} />
            : <EdgeMeter bus={scaled} unit={unit} height={height - 2 * s.r(shared ? DECK.edgePadShared : DECK.edgePad)} onFault={onFault} />}
        </View>
      ))}
    </View>
  );
});

const cd = StyleSheet.create({
  banner:    { borderRadius: 6, backgroundColor: '#070605', alignItems: 'center', justifyContent: 'center',
               paddingHorizontal: 8 },
  bannerTxt: { letterSpacing: 1.8, fontWeight: '600', textShadowOffset: { width: 0, height: 0 }, textShadowRadius: 5 },
  window:    { flexDirection: 'row', alignItems: 'stretch', borderRadius: 8 },
  freqArea:  { flex: 1, minWidth: 0, flexDirection: 'row', alignItems: 'center', justifyContent: 'center',
               borderTopLeftRadius: 8, borderBottomLeftRadius: 8, overflow: 'hidden' },
  modeBox:   { borderLeftWidth: 1, alignItems: 'center', justifyContent: 'center', gap: 1 },
  shade:     { position: 'absolute', left: 0, right: 0, top: 0, height: 4, borderTopLeftRadius: 8,
               borderTopRightRadius: 8, backgroundColor: 'rgba(0,0,0,0.55)' },
  lip:       { position: 'absolute', left: 6, right: 6, bottom: -1, height: 1 },
  housing:   { borderRadius: 6, backgroundColor: '#070707' },
  housingShade: { position: 'absolute', left: 0, right: 0, top: 0, height: 3, borderTopLeftRadius: 6,
                  borderTopRightRadius: 6, backgroundColor: 'rgba(0,0,0,0.6)' },
});

const pm = StyleSheet.create({
  row:      { flexDirection: 'row', alignItems: 'stretch', justifyContent: 'center' },
  sharedBox:{ borderRadius: 5, paddingHorizontal: 8, paddingVertical: 2, marginBottom: 3, alignItems: 'center',
              borderWidth: 1,   // colour: ct.sharedBorder
              shadowColor: '#000', shadowOpacity: 0.6, shadowRadius: 4, shadowOffset: { width: 0, height: 1 }, elevation: 3 },
  /* ★ The SIZE comes from the pill (see sharedFontSize) — a fixed 11 fitted a Mac and crowded a phone, and a
   *  fixed 9 wasted the room a Mac has. Only the constants that do not depend on width live here. */
  sharedTxt:{ letterSpacing: 1.1, fontWeight: '700' },
  linkWrap: { flexDirection: 'row', alignItems: 'flex-end', gap: 1.5, alignSelf: 'center', flexShrink: 0 },
  linkBar:  { width: 3, borderRadius: 1 },
  /* ★★★ IT MUST WRAP, OR IT TRUNCATES — and it was truncating on a 17 PRO MAX, which is the
     biggest phone Apple sells: "IF 2800k au" with the rest simply gone (Stuart, 2026-09-24).
     Portrait has a full-width row and never showed it; LANDSCAPE puts this same indicator in the
     narrow column under the zoom keys, where a no-wrap row has nowhere to put the overflow.
     ★★ The content is already conditional (rate, AGC, IF each appear only when known), so the row
        is usually short — wrapping costs a second line only in the case that was previously
        losing information altogether.
     ★ It also protects the SE in Display Zoom, which is the narrowest layout we support and has
       caught this class of fault before. */
  linkRow:    { flexDirection: 'row', alignItems: 'center', gap: 4,
                flexWrap: 'wrap', justifyContent: 'center' },
  linkArrows: { fontSize: 9, lineHeight: 11 },   // colour: ct.linkDim
  /* ★ Same size and rhythm as the link stats beside them — these are a reading, not a button, and
     should not shout. The colour is the amber the rest of the active state uses. */
  dspRow:     { flexDirection: 'row', alignItems: 'center', gap: 6 },
  /* ★★★ AN ACTIVE BADGE MUST LOOK ACTIVE. These render ONLY when the treatment is on, so the
   *  reading "grey = inactive" is exactly backwards — and at 9 px they were, in Stuart's words,
   *  "a couple of grey initials [that] could mean anything" (2026-09-24). They are the only clue
   *  that the audio is being processed, which is the whole reason NR is allowed to persist across
   *  sessions: an invisible NR sounds like a broken receiver.
   *  ★ A tinted pill, not just coloured text: two letters at the edge of a dense status row need a
   *    shape to be found at a glance. Non-interactive in appearance, but still opens AUDIO. */
  dspTag:     { fontSize: 11, lineHeight: 13, letterSpacing: 1, fontWeight: '700',
                paddingHorizontal: 5, paddingVertical: 1, borderRadius: 4, overflow: 'hidden',
                borderWidth: 1 },   // ★ border + fill colours: the faceplate's dspTag tokens
  linkRate:   { fontSize: 9, lineHeight: 11, marginLeft: 4, fontVariant: ['tabular-nums'] },
  phoneGlyph: { width: 8, height: 13, borderWidth: 1, borderRadius: 2,
                alignItems: 'center', justifyContent: 'flex-end', paddingBottom: 1.5 },
  phoneDot:   { width: 2.5, height: 1.5, borderRadius: 1 },
  clockRow:   { flexDirection: 'row', alignItems: 'center', gap: 4, flexShrink: 1, minWidth: 0 },
  freqBox: { flexDirection: 'row', alignItems: 'flex-end', borderTopLeftRadius: 5, borderBottomLeftRadius: 5, flexShrink: 1 },
  freq:    { letterSpacing: 1.5, textAlign: 'center', textShadowOffset: { width: 0, height: 0 }, textShadowRadius: 6, flexShrink: 1 },
  unit:    { letterSpacing: 1, alignSelf: 'flex-end', paddingBottom: 2, flexShrink: 0 },
  /* ★ The airband channel's small line sits ABOVE the unit, so "MHz" keeps its baseline beside the digits. */
  chanCol: { alignItems: 'flex-end', justifyContent: 'flex-end', flexShrink: 0 },
  chanTag: { letterSpacing: 0.5, fontWeight: '700', includeFontPadding: false },
  modeBtn: { borderTopRightRadius: 5, borderBottomRightRadius: 5,
             borderLeftWidth: 1,   // colour: ct.modeDivider
             alignItems: 'center', justifyContent: 'center', gap: 1, flexShrink: 0 },
  modeLbl: { fontWeight: 'bold',   // glow colour: ct.modeGlow
             textShadowOffset: { width:0,height:0 }, textShadowRadius: 5 },
  snr:     { fontSize: 9, textAlign: 'center' },
});

// ── Cog icon ──────────────────────────────────────────────────────────────────
// Replaces the hamburger on the menu button. Once the ServersChip owns "leaving",
// this button is honestly just settings — and a cog says so, where the hamburger
// read as "exit" and hid the way back to the instance list. Colour matches the
// row's other glyphs (the faceplate's key legend), not a hard white.
// Authored in a 24×24 space (Feather "settings"); scale to the canvas.
// ★★ THE REAL FEATHER `settings` PATH, exactly as docs/faceplates/Deck.mockup.dc.html draws it. Ours had been
//   a corrupted copy since the start (8 19.4 for 9 19.4, H2 for H3, 3.6 8 for 4.6 9, H8 for 9 4.68 …) — the
//   left and top teeth pulled out of true: the "lopsided cog" Stuart saw in every version (B9).
const COG_GEAR   = Skia.Path.MakeFromSVGString('M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06A1.65 1.65 0 0 0 4.68 15a1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06A1.65 1.65 0 0 0 9 4.68a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06A1.65 1.65 0 0 0 19.4 9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z')!;
const COG_CENTER = Skia.Path.MakeFromSVGString('M15 12a3 3 0 1 1-6 0 3 3 0 0 1 6 0z')!;

// ★ The key legends are DomeIcons: the same paths, drawn in the resolved legend colour with the
//   §5 flare (and, on silver/black, the controls-colour glow and the engraving's shadow).
const COG_STROKES:   IconStroke[] = [{ path: COG_GEAR, width: 1.7 }, { path: COG_CENTER, width: 1.7 }];
const AUDIO_STROKES: IconStroke[] = [{ path: SPEAKER_BODY, fill: true }, { path: SPEAKER_W1 }, { path: SPEAKER_W2 }];
/* ★★ 12-14 MUTED IS RED, on every faceplate (Stuart, the blue VFD skin: "sometimes it is quite hard to spot that its
 *  muted"). The legend colour of the skin made the muted speaker read like any other key; red is the warning. */
const MUTE_RED = '#ff3b30';
const AUDIO_MUTED_STROKES: IconStroke[] = [
  { path: MUTE_BODY, fill: true, color: MUTE_RED }, { path: MUTE_W1, width: 1.2, color: MUTE_RED }, { path: MUTE_W2, width: 1.2, color: MUTE_RED },
  { path: MUTE_RING, width: 1.5, color: MUTE_RED }, { path: MUTE_SLASH, width: 1.5, color: MUTE_RED },
];
const CHAT_STROKES:  IconStroke[] = [{ path: CHAT_PATH }];
const SHRINK_STROKES: IconStroke[] = [{ path: SHRINK_PATH }];
const EXPAND_STROKES: IconStroke[] = [{ path: EXPAND_PATH }];

function Cog({ size, progress }: { size: number; progress?: SharedValue<number> }) {
  return <DomeIcon size={size} k={size / 24} strokes={COG_STROKES} progress={progress} />;
}

// ── Share icon canvas ─────────────────────────────────────────────────────────

function ChatIcon({ size, progress, legend }: { size: number; progress?: SharedValue<number>; legend?: typeof LAMP_OFF_LEGEND }) {
  return <DomeIcon size={size} k={size / 20} strokes={CHAT_STROKES} progress={progress} legend={legend} />;
}

// ★ LAMP_OFF_LEGEND — the unlit key (chat on a server with no chat; the zoom drum / keys in DAB — not DRM, ZoomLampOffContext) — lives in
//   constants/faceplate.ts since 2026-10-07, so the drum and the tuner keys draw the same dark lamp.
const NOOP = () => {};

function AudioIcon({ size, progress, muted }: { size: number; progress?: SharedValue<number>; muted?: boolean }) {
  // Speaker cone (filled) + two sound-wave arcs; muted = the same speaker inside a prohibition sign.
  return <DomeIcon size={size} k={size / 20} strokes={muted ? AUDIO_MUTED_STROKES : AUDIO_STROKES} progress={progress} />;
}

/** The AUDIO key's legend. ★ The Mac MUTE (or its fader at zero) wins even over FM-DX's record disc: the
 *  key opens the popup that holds the MUTE key, so it is where a silent Mac has to say why. Only the
 *  LEGEND changes — the key's lighting, its gap light and the recording pulse overlay are untouched. */
function AudioKeyLegend({ size, progress, asRecord, muted }: {
  size: number; progress?: SharedValue<number>; asRecord?: boolean; muted: boolean;
}) {
  if (muted) return <AudioIcon size={size} progress={progress} muted />;
  return asRecord ? <RecordIcon size={size} progress={progress} /> : <AudioIcon size={size} progress={progress} />;
}

// FM-DX audio button = REC panel; a filled record disc reads clearer than a speaker.
function RecordIcon({ size, progress }: { size: number; progress?: SharedValue<number> }) {
  const dot = useFaceplate().chassis.recordDot;
  const strokes = useMemo<IconStroke[]>(() => [
    { path: RECORD_RING }, { path: RECORD_DOT, fill: true, color: dot },
  ], [dot]);
  return <DomeIcon size={size} k={size / 20} strokes={strokes} progress={progress} />;
}

/** The status rows: bare on the default glass deck, in a recessed window on a metal plate. */
function StatusWell({ plate, gap, size, style, children }: {
  plate: PlateTokens | null; gap: number;
  /** The default deck's footer size (CLOCK_FONT) — the size the row keeps there in the display's font. */
  size: number;
  style?: ViewStyle; children: React.ReactNode;
}) {
  const fp = useFaceplate();
  const s = useUiScale();
  const screen = fp.screen;
  const scaled = s.f(12);
  const sd = useMemo<StatusDisplay | null>(() => statusDisplayFor(screen, !!plate, scaled, size),
                                           [screen, plate, scaled, size]);
  if (!sd) return <>{children}</>;
  if (!plate) return <StatusDisplayContext.Provider value={sd}>{children}</StatusDisplayContext.Provider>;
  return (
    <StatusDisplayContext.Provider value={sd}>
      <RecessedWindow lip={plate.windowLip} style={{ gap, ...style }}>
        {/* ★ No ghost grid: VCR / DOT runs carry their own ghosts on their own pitch, and a dot grid under Nixie One
            or Atkinson would be a second display in one window (2026-10-06 — it was there for the Doto run). */}
        {children}
        {/* ★ Wires only on VFD glass (lighting brief §1), as the frequency window: VCR / DOT. Nixie and Hyperlegible
            draw none there either. 4 = the window's 5 pt corner less its 1 pt border. */}
        {sd.face && <VfdFilaments radius={4} />}
      </RecessedWindow>
    </StatusDisplayContext.Provider>
  );
}

// ── PORTRAIT ──────────────────────────────────────────────────────────────────

// Android: exclude the drum band from the system back-edge swipe so a horizontal
// drag on the VFO/zoom drum doesn't trigger (and animate, blocking the drum) the
// in-app-handled back gesture. Returns a ref + onLayout for the drum container.
function useDrumSwipeGuard() {
  const ref = useRef<View>(null);
  const setExcl = (NativeModules.VibePowerModule as { setSwipeExclusion?: (t: number, h: number) => void } | undefined)?.setSwipeExclusion;
  const onLayout = useCallback((e: { nativeEvent: { layout: { height: number } } }) => {
    if (Platform.OS !== 'android' || !setExcl) return;
    const lh = e.nativeEvent.layout.height;
    // Set the exclusion immediately (the drum sits high in the portrait controls,
    // so top=0 covers it) — measureInWindow's callback proved unreliable here and
    // often never fires. Still try to refine the absolute Y when measure works.
    setExcl(0, lh);
    ref.current?.measureInWindow((_x, y, _w, h) => { if (h > 0) setExcl(y, h); });
  }, [setExcl]);
  useEffect(() => () => { if (Platform.OS === 'android') setExcl?.(0, 0); }, [setExcl]);
  return { ref, onLayout };
}

/**
 * The handback flash, shared by the portrait and landscape bars.
 *
 * ★ Stuart: when focus moves from the decoder box back to tune/zoom, the drums or keys should
 * flash too. The decoder box's departure flash says "leaving"; without this nothing says
 * "arriving here", and on a TV across the room the controls that just became live are exactly
 * what you need to find.
 */
function useHandbackFlash() {
  const handback = useRegionHandback();
  const value = useRef(new Animated.Value(0)).current;
  useEffect(() => {
    if (!handback) return;                    // not on mount, only on a real handback
    value.setValue(1);
    Animated.timing(value, { toValue: 0, duration: 450, useNativeDriver: true }).start();
  }, [handback, value]);
  return value;
}

/** ★★ 103-2 the gap between the recording timer and the NR badge on the times row (Stuart 12-07: "record timer too squished
 *  up against the NR badge" — 0:01:04 touched NR65). The measuring twin carries it too, so the row's fit sums stay true. */
const REC_BADGE_GAP = 8;
/** ★ The recording pulse on the AUDIO key (0↔1, 2.5 s each way, native driver) — ONE for the portrait and the
 *  landscape bars, so the two can never drift apart again (2026-10-06: landscape had lost it to a static outline). */
function useRecPulse(isRecording: boolean | undefined): Animated.Value {
  const recPulse = useRef(new Animated.Value(0)).current;
  useEffect(() => {
    if (isRecording) {
      const a = Animated.loop(Animated.sequence([
        Animated.timing(recPulse, { toValue: 1, duration: 2500, useNativeDriver: true }),
        Animated.timing(recPulse, { toValue: 0, duration: 2500, useNativeDriver: true }),
      ]));
      a.start();
      return () => { a.stop(); recPulse.setValue(0); };
    }
    recPulse.setValue(0);
  }, [isRecording, recPulse]);
  return recPulse;
}

/**
 * ★★★ UNREAD CHAT, SEEN AT A GLANCE (Stuart, 2026-10-11, the G35: "there is an unread chat but the button illumination
 * is so subtle you wouldnt be able to tell"). It was a 1 pt edge — steady in landscape — and in a blue Controls colour
 * the panel-gap light round EVERY key is that same blue edge. Now, on the chat key in both orientations: a 2 pt ring
 * and a message-waiting LAMP in its corner (a lit dot with a hot centre), breathing together on the record key's
 * 2.5 s pulse, native driver. The lamp is a point of light, not an edge, so it reads in any Controls colour.
 */
function UnreadChatMark({ pulse, radius, colour, size }: {
  pulse: Animated.Value; radius: number; colour: string; size: number;
}) {
  const lamp = pulse.interpolate({ inputRange: [0, 1], outputRange: [0.45, 1] });
  const d = Math.max(5, Math.round(size));
  return (
    <>
      <Animated.View pointerEvents="none"
        style={[StyleSheet.absoluteFill, { borderRadius: radius, borderWidth: 2, borderColor: colour, opacity: pulse }]} />
      <Animated.View pointerEvents="none"
        style={{ position: 'absolute', top: Math.round(d * 0.7), right: Math.round(d * 0.7), width: d, height: d,
                 borderRadius: d / 2, backgroundColor: colour, opacity: lamp,
                 shadowColor: colour, shadowOpacity: 1, shadowRadius: d, shadowOffset: { width: 0, height: 0 } }}>
        <View style={{ position: 'absolute', left: d * 0.3, top: d * 0.3, width: d * 0.4, height: d * 0.4,
                       borderRadius: d * 0.2, backgroundColor: 'rgba(255,255,255,0.85)' }} />
      </Animated.View>
    </>
  );
}

function PortraitBar({ freqStr, unit, chanTag, chanMain, modeLabel, snrText, connected, signalActive, bus, meterMode, fmStereo = false,
  signal, peak, stepLabel, onFreqTap, onModeTap, onStep, onChat, onMenu, onAudio, audioAsRecord,
  dspNr, dspNb, dspAn,
  onVfoDelta, onBwDelta, clock, isRecording, recTime, chatUnread, csDisabled, chatOff, singleDrum, menuAsBack, vfoNoInertia,
  readOnly, sharedDial, storms, adminMode, vfoKeys, zoomKeys, onVfoStep, onZoomStep, onZoomSweep, vfoSweepRate,
  vfoMuxLabel, vfoHopStrip, vfoAB, onVfoSwap, vfoFine, onControlRects, plateInset, reachToggle }: any) {
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  const handbackFlash = useHandbackFlash();

  const { theme: t } = useTheme();
  // ★ Colours are the faceplate's: the chassis for keys, glass and status; the key LEGENDS resolve
  //   separately (§2 — white, or neon when the controls are neon, and Nixie One only when neon).
  const fp = useFaceplate();
  const ct = fp.chassis;
  // (The key legends — colour, font, glow, flare — are DomeText / DomeIcon's, from fp.keyLegend.)
  const s = useUiScale();
  const [sigW, setSigW] = useState(0);

  // Recording / chat-unread pulses. These drive an OVERLAY border's OPACITY with
  // the NATIVE driver (UI thread) — NOT borderColor with useNativeDriver:false.
  // The JS driver fires setNativeProps ~60fps, and under the New Architecture each
  // one forces a full-tree Yoga layout; on the FM-DX tuner (a large dial + many
  // absolutely-positioned tick/label nodes) that pegged the JS thread and iOS
  // killed the app for exceeding its background-CPU limit. Native opacity costs
  // nothing on the JS thread.
  const recPulse = useRecPulse(isRecording);
  const macMuted = useMacSilenced();   // ★ the Mac MUTE's legend — false on anything but a Mac

  const chatPulse = useRef(new Animated.Value(0)).current;
  useEffect(() => {
    if (chatUnread) {
      const a = Animated.loop(Animated.sequence([
        Animated.timing(chatPulse, { toValue: 1, duration: 2500, useNativeDriver: true }),
        Animated.timing(chatPulse, { toValue: 0, duration: 2500, useNativeDriver: true }),
      ]));
      a.start();
      return () => { a.stop(); chatPulse.setValue(0); };
    }
    chatPulse.setValue(0);
  }, [chatUnread, chatPulse]);

  // All dp values go through s.r() — port of applyUiScale()'s r() function
  // (The bar's height — 40, taller on tablet so the meter shows above/below the tall two-line pill —
  //  is the deck's: dl.displayH below.)
  const DRUM_H     = s.r(60);
  const ROW_GAP    = s.r(7);
  const COL_GAP    = s.r(8);
  // ★ Silver/black keys sit in the mockup's 58 pt slot with a 54 pt cap (§4.1, bar meter); the
  //   default key stays today's 44 pt minimum (a11y minimum touch target — was 36, misses).
  const isCap      = ct.dome.look === 'cap';
  const gloss      = !!ct.plate?.gloss && !!plateInset;
  /* ★★★ ONE DECK HEIGHT (§4.1). The display area and the keys come out of ONE fixed block per
   *  chassis (constants/meters.ts portraitDeck): on the LED / analogue deck the frequency window
   *  flexes and the keys take the §4.1 slot, so neither the meter type nor a shared server can grow
   *  or shrink the deck. The bar keeps today's sizes (§4.2); on silver / black its frame is the
   *  mockup's 72 pt so the bar deck is the same height as the other two. */
  const meterKind  = fp.settings.meter;
  /* ★★★ THE TUNING ROW IS NEVER SMALLER THAN THE MENU ROW (Stuart, 2026-10-16 — constants/meters.ts capKeys). With
   *  TUNE = keys, ‹ › / − + are keys in the 60 pt well (44 pt; 36 under DAB's MUX label); the menu keys are capped
   *  at that and the display takes back the room. Drums are the whole 60 pt well — nothing to cap against. */
  const tuneKeyH   = IS_TV || !(vfoKeys || (zoomKeys && !singleDrum)) ? undefined
    : Math.min(vfoKeys ? tunerKeysLayout(0, DRUM_H, false, s.r, (vfoMuxLabel != null || vfoHopStrip != null)).keyH : Infinity,
               zoomKeys && !singleDrum ? tunerKeysLayout(0, DRUM_H, false, s.r, false).keyH : Infinity);
  const dl0        = portraitDeck({ cap: isCap, meter: meterKind, shared: !!sharedDial, tablet: s.isTablet,
                                    rowGap: ROW_GAP, r: s.r, maxKey: tuneKeyH });
  // Freq/mode sizing — read from theme so white mode can increase them
  // Pill sized to leave the signal bar visible around it (the white theme's
  // 28pt/168w pill covered the whole frame — screenshots 2026-06-11; 23/138
  // was still too wide on a 390pt screen). Android renders the same dp
  // sizes WIDER (font metrics) and the pill swallowed the meter on the G35
  // AND the iPhone SE — tighter sizes on Android and on narrow screens
  // (screenshots 2026-06-12).
  const tight      = Platform.OS === 'android' || s.isSmall;
  const FREQ_FONT  = s.r(tight ? 19 : 22);
  /* ★★ THE SHARED TUNER BANNER LEAVES THE METER WHEN IT CANNOT SHARE IT (found on an emulator at the SE in
   *  Display Zoom's 320 × 568, 2026-10-03): the bar frame is r(40) = 33 pt there, the banner ~20 of it, and the
   *  frequency underneath was cut in half. Shrinking the digits to fit would have left them ~9 pt, so instead the
   *  banner becomes its own strip above the frame — as the LED / analogue display already draws it — and the
   *  pill keeps the whole frame. */
  /* ★★★ THE PHONE BAR: FREQUENCY ACROSS, METER UNDER — portrait too (Stuart, 2026-10-03, after landscape had it:
   *  "that signal meter … its massive and reduces the space available to tune frequency and shared tuner message
   *  … go to the line meter we have in landscape just scaled up a tiny amount"). The bar frame drew a gradient
   *  the full height of the display with the pill floating at 66–74 % of it. Now the display's own height holds
   *  [SHARED TUNER banner] / the full-width pill / a 6 pt line meter. Phone windows only; tablets / Mac keep today's.
   *  ★★★ AND THE READOUT COMES FIRST (2026-10-16, ChicopeeRadio2009's iPhone 12): that column was today's 40 pt
   *    bar under 44 pt keys, so the frequency window was 30 pt — SMALLER than the keys under it, on every phone.
   *    constants/meters.ts phoneBarStack shares the same block out so the window is never smaller than the keys:
   *    the keys step down to the compact deck's sizes first (default 44 → 34, the window 30 → 40; metal + shared
   *    58 → 44 with the banner inside). The deck's height is unchanged; a shared default deck still adds the
   *    banner strip above it, as before. */
  /* ★ Phones only: a large tablet held upright takes the LANDSCAPE bar (see `band` in ControlsBar), a small one keeps
   *  today's tablet deck, and the Apple TV — a "tablet" by its 1080 pt short side — keeps its bar exactly as it was. */
  const pStack     = !dl0.compact && !s.isTablet;
  const P_THIN     = Math.max(6, s.r(7));
  const P_GAP      = Math.max(2, s.r(3));
  const P_BANNER_H = Math.round(sharedBannerFont(FREQ_FONT) * 1.25) + 9;   // SharedBanner's box + its 3 pt margin
  /* ★★ DAB (2026-10-06): the thin line becomes the reception meter — bars and a line of text — so it takes a
   *  text line's height out of the pill, never below the 26 pt the banner rule already calls usable. */
  const dab        = React.useContext(DabMeterContext);
  const zoomLampOff = React.useContext(ZoomLampOffContext);
  // ★ The phone bar stack takes the UNCAPPED deck and the tuning keys' height itself (it shares the room out).
  const stack      = pStack ? phoneBarStack({ base: portraitDeck({ cap: isCap, meter: meterKind, shared: !!sharedDial,
                                                tablet: false, rowGap: ROW_GAP, r: s.r }),
                                              shared: !!sharedDial, bannerH: P_BANNER_H, thinH: P_THIN,
                                              dabLineH: dab ? s.r(13) : null, gap: P_GAP, r: s.r, maxKey: tuneKeyH }) : null;
  const dl         = stack ? { ...dl0, keySlot: stack.keySlot, legendScale: stack.legendScale, displayH: stack.displayH } : dl0;
  // ★ Keys below the chassis's own bar key are drawn as the compact deck draws its keys (radius, hitSlop).
  const keysCompact = dl.compact || (stack ? stack.keysCompact : !!dl0.keysCompact);
  const KEY_SLOT   = dl.keySlot;
  const pulseR     = !isCap ? 4 : keysCompact ? s.r(8) : 10;
  const ICON_SZ    = Math.round(s.r(20) * dl.legendScale);
  // ★ §4.1 TRAP: a 34 pt key is below 44 pt — its hitSlop reaches into the gaps round it.
  const keySlop    = keysCompact ? compactKeyHitSlop(KEY_SLOT, ROW_GAP, COL_GAP) : undefined;
  // ★★ THE PANEL-GAP LIGHT (constants/keyLight.ts): each key's light may take its share of the tightest
  //   gap round it — the row gap to the display above and the drums below, the column gap to its
  //   neighbours — so two keys' lights never run together into one glowing bar.
  const lightReach = keyLightReach(Math.min(ROW_GAP, COL_GAP));
  const keyProps   = keysCompact
    ? { height: KEY_SLOT, radius: s.r(8), lightReach, hitSlop: keySlop && { top: keySlop.top, bottom: keySlop.bottom,
                                                               left: keySlop.left, right: keySlop.right } }
    : { height: KEY_SLOT, minHeight: true, lightReach };
  const FREQ_W     = s.r(tight ? 112 : 130);

  const { ref: drumRowRef, onLayout: guardDrums } = useDrumSwipeGuard();
  const UNIT_FONT  = s.r(9);
  const MODE_FONT  = s.r(tight ? 12 : 13);
  const MODE_LS    = s.f(t.modeLs);
  const SNR_W      = s.r(tight ? 50 : 58);
  const PILL_PAD_H = s.r(7);
  // Slim vertical paddings — the pill must float INSIDE the meter frame
  // with the signal ring visible above and below (boxes were touching the
  // frame edges on SE/G35, screenshots 2026-06-12 eve)
  const PILL_PAD_V = s.r(3);
  const MODE_PAD_H = s.r(10);
  const MODE_PAD_V = s.r(3);
  const PILL_GAP   = s.r(5);
  const BTN_FONT   = s.f(t.btnSize);
  const CLOCK_FONT = s.f(8);
  const bannerIn   = !!stack?.bannerIn;
  const P_LINE     = stack ? stack.lineH : P_THIN;
  const P_PILL     = stack ? stack.pillH : 0;
  const FRAME_DAB_H = s.r(14);
  // ★ Tablets / Mac: the banner leaves the bar frame only when the two cannot share it (barFitsBanner).
  const bannerOut  = !!stack?.bannerOut
                     || (!pStack && !dl.compact && !!sharedDial && !barFitsBanner(dl.displayH, FREQ_FONT, PILL_PAD_V));
  /* ★★ THE PILL GROWS WITH THE FRAME ON A TABLET (Stuart, 2026-11-11, NickB's 13" Android tablet on TALL: "the portrait
   *  mode controls still look misproportioned and the signal meter is huge around tiny little frequency box and
   *  demodulator box"). The frame runs the window's width — ~1000 pt upright on that tablet — while the frequency and
   *  mode pill kept the phone's 19 pt digits and 112 pt window. Tablets / Mac only (the bar frame, not the phone
   *  stack): the pill scales by one factor until it fills ~58 % of the frame's width or ~72 % of its height, whichever
   *  comes first, so the meter still shows round it; never below today's size. The deck's height does not change. */
  const pk = React.useMemo(() => {
    if (pStack || dl.compact || !s.isTablet || sigW <= 0) return 1;
    const pillH = FREQ_FONT * 1.12 + 2 * PILL_PAD_V + (bannerOut || !sharedDial ? 0 : sharedBannerFont(FREQ_FONT) * 1.25 + 9);
    const pillW = FREQ_W + 2 * PILL_PAD_H + PILL_GAP + MODE_FONT * 4.2 + 2 * MODE_PAD_H + SNR_W;
    const k = Math.min((sigW * 0.58) / pillW, ((dl.displayH - (dab ? FRAME_DAB_H : 0)) * 0.72) / pillH);
    return Math.max(1, Math.min(2.4, k));
  }, [pStack, dl.compact, dl.displayH, s.isTablet, sigW, FREQ_FONT, PILL_PAD_V, PILL_PAD_H, PILL_GAP, MODE_FONT, MODE_PAD_H,
      SNR_W, FREQ_W, bannerOut, sharedDial, dab, FRAME_DAB_H]);

  /* ★★ THE READOUT TAKES THE BEZEL (Stuart, 2026-11-02, iPhone, analogue + Nixie on a shared server: "the bezel
   *  around the frequency and signal meter is a bit much and feels like wasted space … expanding the frequency and
   *  signal meters to fit"). Phone portrait, LED / analogue deck: the panel's padding round the display column
   *  (the plate's 14 pt top and sides, black's 12 pt under it) comes down to 6 pt, and the column takes it — the
   *  frequency window grows (and its tubes / digits with it), the analogue meter takes a share and runs nearer
   *  the edges ("it doesnt matter too much if the analog VU meter touches the sides"). The LED strip keeps its
   *  own padding inside the housing (LedVu padX: "an LED wont be on the edge of a real stereo") and its height —
   *  its window does not scale. The plate, the keys and the drums do not move: the outer card is the same size. */
  const bz = React.useMemo(() => {
    const none = { grow: 0, top: 0, bottom: 0, side: 0, freq: 0, dl };
    if (!dl.compact || s.isTablet || !plateInset) return none;
    const keep = s.r(6);
    const top = Math.max(0, plateInset.top - keep), bottom = gloss ? Math.max(0, s.r(12) - keep) : 0;
    const side = Math.max(0, plateInset.h - keep);
    const grow = top + bottom;
    if (grow <= 0 && side <= 0) return none;
    /* ★ "the dragging on the corner trick that youd do to a window" (Stuart): the WHOLE column scales by one factor —
     *  banner, gaps, frequency window and the analogue meter — rather than one part taking all of it. The LED strip
     *  is the exception (an LED does not get bigger): its housing keeps its height and the window takes that share. */
    const k = (dl.displayH + grow) / dl.displayH;
    const bannerH = Math.round(dl.bannerH * k), bannerGap = Math.round(dl.bannerGap * k), meterGap = Math.round(dl.meterGap * k);
    const housingH = meterKind === 'edge' ? Math.round(dl.housingH * k) : dl.housingH;
    const displayH = dl.displayH + grow;
    const freqH = displayH - bannerH - bannerGap - meterGap - housingH;
    return { grow, top, bottom, side, freq: Math.max(0, freqH - dl.freqH),
             dl: { ...dl, displayH, bannerH, bannerGap, meterGap, housingH, freqH } };
  }, [dl, s, plateInset, gloss, meterKind]);

  /* Row 4's left group — the clocks and what sits beside them — drawn in the row AND in its measuring twin. */
  const row4Left = (<>
    <ClockRow clock={clock} color={ct.clock} font={t.font} size={CLOCK_FONT} />
    {/* Time-limited receiver: how long before the server drops us. */}
    {adminMode ? (
      <StatusText style={{ color: ct.clock, fontFamily: t.font, fontSize: CLOCK_FONT,
                     opacity: 0.9 }}
            accessibilityLabel="Admin mode — this session is not time limited">
        ⚿ Admin Mode
      </StatusText>
    ) : null}
    {/* ★★★ NO SECOND COUNTDOWN HERE. The session timer already has a large, legible card over
        the spectrum ("GUARANTEED TIME ENDS IN 29:13"), and repeating it as a 9pt shield in
        the status row was both redundant and the thing that pushed this row over its width —
        the clock printed straight through the link icons because of it.
        ★★ Stuart, 2026-09-20: "that super tiny shield and countdown in the clock confused me and
           that was what caused the earlier clipping and isnt needed as there is a large easier
           to see clock in the spectrum anyway."
        ★ The ADMIN chip above STAYS: an admin session shows no card over the spectrum
          (see SDRScreen's rxClock, which is suppressed when adminOk), so this is its only
          indication — removing it would leave nothing at all. */}
    {/* The room, beside the clock — the same kind of fact as "how long have I got", and read
        at the same moment. ★ Green when you are alone: a colour you can take in without
        reading, because the point is to answer "may I just tune?" at a glance. */}
    {/* ★ Who is moving the dial. The room's COUNT moved to the shared-tuner banner (2026-09-19). */}
    {!!sharedDial?.tuning && (
      <StatusText style={{ color: ct.clock, fontFamily: t.font, fontSize: CLOCK_FONT, opacity: 0.9 }}
            numberOfLines={1}>
        {sharedDial.tuning}
      </StatusText>
    )}
    {/* ★★★ 12-17 ⚡ STORMS moved under the receiver's name on the waterfall (components/StormBadge) — no room left here */}
  </>);
  /* ★★★ THE NARROW-ROW RULE (b101 12-02, "trim the fat"): row 4 never drops, it shrinks — and on the narrowest phones
   *  (a 320 pt SE on Nixie / Hyperlegible: 303 / 294 pt of content in 288) the first thing to give is the NR badge's
   *  LEVEL: plain "NR" (on VCR / DOT the box stays, its three digit cells dark) before anything else squeezes. The twin
   *  measures every piece at its natural width with the level at three digits, so the choice never flaps as the level
   *  moves (constants/nrBadge nrPlainInRow; scripts/test_faceplate_screenfont.ts). */
  const [row4, setRow4] = useState<Record<string, number>>({});
  const onRow4Unit = useCallback<OnUnit>((id, wd) => {
    const v = Math.ceil(wd * 2) / 2;
    setRow4((p) => (p[id] === v ? p : { ...p, [id]: v }));
  }, []);
  const onRow4Layout = useCallback((e: LayoutChangeEvent) => {
    const v = Math.floor(e.nativeEvent.layout.width) - 2 * 2;      // por.clockRow's 2 pt padding each side
    setRow4((p) => (p.avail === v ? p : { ...p, avail: v }));
  }, []);
  const enB4 = useEnBadge();   // ★★ b101 ELECTRIC NOTCH's badge counts as a DSP badge too
  const dspOn4 = !!(dspNr || dspNb || dspAn || enB4);
  const nrPlain4 = !!dspNr && nrPlainInRow({ avail: row4.avail ?? 0,
    need: (row4.left ?? 0) + (isRecording ? 8 + (row4.rec ?? 0) : 0) + (dspOn4 ? 8 + (row4.dsp ?? 0) : 0) });

  return (
    <View style={{ gap: ROW_GAP }}>

      {/* Row 1 — signal bar.
          ★ On black it sits on the GLOSS ACRYLIC PANEL, which runs to the plate's top and side edges
            (Deck.mockup `displayPanel`: margin −14, padding 14 14 12) with its trim line beneath. */}
      <View style={gloss ? { marginHorizontal: -plateInset.h, marginTop: -plateInset.top,
                             paddingHorizontal: plateInset.h - bz.side, paddingTop: plateInset.top - bz.top,
                             paddingBottom: s.r(12) - bz.bottom }
                         : bz.grow ? { marginHorizontal: -bz.side, marginTop: -bz.top } : undefined}>
      {gloss && <GlossPanel radius={plateInset.radius} squareBottom />}
      {bannerOut && <SharedBanner st={sharedDial!} fontSize={sharedBannerFont(FREQ_FONT)} tight={tight} />}
      {dl.compact ? (
        <CompactDisplay dl={bz.dl} meterKind={meterKind}
          freqStr={freqStr} unit={unit} chanTag={chanTag} chanMain={chanMain} modeLabel={modeLabel} snrText={snrText}
          signalActive={signalActive} bus={bus} meterMode={meterMode} fmStereo={fmStereo}
          onFreqTap={onFreqTap} onModeTap={onModeTap} sharedTuner={sharedDial ?? null} tight={tight}
          freqWidth={FREQ_W} extra={bz.freq} />
      ) : pStack ? (
      <View style={{ height: dl.displayH, gap: P_GAP }} onLayout={(e: any) => setSigW(e.nativeEvent.layout.width)}>
        {bannerIn && <SharedBanner st={sharedDial!} fontSize={sharedBannerFont(FREQ_FONT)} tight={tight} />}
        <FreqModePill full={P_PILL}
          freqStr={freqStr} unit={unit} chanTag={chanTag} chanMain={chanMain} modeLabel={modeLabel} snrText={snrText}
          connected={connected} signalActive={signalActive} bus={bus} meterMode={meterMode} fmStereo={fmStereo}
          onFreqTap={onFreqTap} onModeTap={onModeTap}
          freqFontSize={Math.floor((P_PILL - 2 * PILL_PAD_V) / 1.12)} freqWidth={FREQ_W} unitFontSize={UNIT_FONT}
          modeFontSize={MODE_FONT} modeLs={MODE_LS} snrWidth={SNR_W}
          pillPadH={PILL_PAD_H} pillPadV={PILL_PAD_V}
          modePadH={MODE_PAD_H} modePadV={MODE_PAD_V} gap={PILL_GAP}
          tight={tight} sharedTuner={null}
        />
        {dab ? <DabMeter q={dab} height={P_LINE} variant="line" /> : (
        <View style={[por.sigFrame, { height: P_THIN, borderRadius: P_THIN / 2 }]}>
          <SignalCanvas width={sigW} height={P_THIN} signal={signal} peak={peak} bus={bus} />
        </View>
        )}
      </View>
      ) : (
      <View style={[por.sigFrame, { height: dl.displayH }, dab ? { paddingBottom: FRAME_DAB_H } : null]}
            onLayout={(e: any) => setSigW(e.nativeEvent.layout.width)}>
        {/* ★ DAB on a tablet / Mac: the frame keeps its height and its track; the reception meter runs along
            its foot and the pill centres in what is above it (the padding). */}
        {dab ? (<>
          <View style={[StyleSheet.absoluteFill, { backgroundColor: ct.meterTrack }]} />
          <View style={{ position: 'absolute', left: 0, right: 0, bottom: 0 }}>
            <DabMeter q={dab} height={FRAME_DAB_H} variant="frame" padH={s.r(10)} />
          </View>
        </>) : <SignalCanvas width={sigW} height={dl.displayH} signal={signal} peak={peak} bus={bus} />}
        <FreqModePill
          freqStr={freqStr} unit={unit} chanTag={chanTag} chanMain={chanMain} modeLabel={modeLabel} snrText={snrText}
          connected={connected} signalActive={signalActive} bus={bus} meterMode={meterMode} fmStereo={fmStereo}
          onFreqTap={onFreqTap} onModeTap={onModeTap}
          freqFontSize={Math.round(FREQ_FONT * pk)} freqWidth={Math.round(FREQ_W * pk)} unitFontSize={Math.round(UNIT_FONT * pk)}
          modeFontSize={Math.round(MODE_FONT * pk)} modeLs={MODE_LS} snrWidth={Math.round(SNR_W * pk)}
          pillPadH={Math.round(PILL_PAD_H * pk)} pillPadV={Math.round(PILL_PAD_V * pk)}
          modePadH={Math.round(MODE_PAD_H * pk)} modePadV={Math.round(MODE_PAD_V * pk)} gap={Math.round(PILL_GAP * pk)}
          tight={tight} sharedTuner={bannerOut ? null : sharedDial ?? null}
        />
      </View>
      )}
      </View>

      {/* Row 2 — 4 equal buttons */}
      <View style={{ flexDirection: 'row', gap: COL_GAP }}>

        {/* ★★★ THE FOUR MAIN KEYS ARE DOME KEYS (§5) on every chassis — they had no haptics at all
            before. Default keeps today's outline key at rest; it now snaps and clicks. The ACTION
            is on release; the depress, click and flare are on touch-down. */}
        {/* STEP */}
        <DomeKey ref={mergeRefs(tourRef('stepBtn'), screenNavRef('stepBtn', onStep))} style={por.key} {...keyProps}
          onPress={onStep} accessibilityLabel="Tuning step">
          {p => <DomeText progress={p} style={[por.btnTxt, { fontSize: BTN_FONT * dl.legendScale }]}>{stepLabel}</DomeText>}
        </DomeKey>

        {/* AUDIO — opens the audio sheet; breathes red↔white while recording
            (REC lives inside the sheet, so this is the tap target to stop it). */}
        <DomeKey ref={mergeRefs(tourRef('audioBtn'), screenNavRef('audioBtn', onAudio))} style={por.key} {...keyProps} onPress={onAudio}
          accessibilityLabel={`${audioAsRecord ? 'Record' : 'Audio'}${macMuted ? ', muted' : ''}`}
          overlay={<Animated.View pointerEvents="none"
            style={[StyleSheet.absoluteFill, { borderRadius: pulseR, borderWidth: 1, borderColor: ct.keyPulseRec, opacity: recPulse }]} />}>
          {p => <AudioKeyLegend size={ICON_SZ} progress={p} asRecord={audioAsRecord} muted={macMuted} />}
        </DomeKey>

        {/* MENU */}
        <DomeKey ref={mergeRefs(tourRef('menuBtn'), screenNavRef('menuBtn', onMenu))} style={por.key} {...keyProps} onPress={onMenu}
          accessibilityLabel={menuAsBack ? 'Back' : 'Settings'}>
          {p => menuAsBack
            ? <DomeText progress={p} style={{ fontSize: s.f(t.btnSize) * dl.legendScale }}>‹ Back</DomeText>
            : <Cog size={ICON_SZ} progress={p} />}
        </DomeKey>

        {/* CHAT */}
        <DomeKey ref={mergeRefs(tourRef('chatBtn'), screenNavRef('chatBtn', chatOff ? undefined : onChat))} style={por.key} {...keyProps} lightReach={chatOff ? 0 : keyProps.lightReach}
          onPress={chatOff ? NOOP : onChat} accessibilityLabel="Chat"
          accessibilityHint={chatOff ? 'Chat is not available on this server' : undefined}
          overlay={chatUnread
            ? <UnreadChatMark pulse={chatPulse} radius={pulseR} colour={ct.keyPulseChat} size={ICON_SZ * 0.3} />
            : undefined}>
          {p => <ChatIcon size={ICON_SZ} progress={p} legend={chatOff ? LAMP_OFF_LEGEND : undefined} />}
        </DomeKey>

      </View>

      {/* Row 3 — drums (single full-width VFO for FM-DX; vfo+zoom otherwise).
          Greyed and inert on a read-only receiver: another client owns the tuner,
          so the drums would spin and change nothing.
          ★★★ ABSENT ON APPLE TV. A drum is a DRAG control: you throw it and it spins with
          inertia. There is nothing on a Siri Remote to drag it with — the ring TUNES directly and
          the touch surface moves the highlight — so on a TV it would be a control that cannot be
          operated at all. Removed rather than disabled, per AGENTS.md: an inert control reads as
          a broken FEATURE, not a missing one. Tuning is not lost; the ring does it, always. */}
      {!IS_TV && <View ref={mergeRefs(drumRowRef, tourRef('vfoDrum'))} onLayout={guardDrums}
            pointerEvents={readOnly ? 'none' : 'auto'}
            style={{ flexDirection: 'row', gap: COL_GAP, opacity: readOnly ? 0.35 : 1 }}>
        {/* ★ HANDBACK FLASH. When the decoder box gives the keyboard back, the controls that
            just became live announce themselves — the same arrival/departure idea, applied to
            the other end of the move. Drawn as a glow OVER the row rather than inside the two
            controls, so it works for the drums and the keys without either knowing about it.
            pointerEvents none: a signal, never a target. */}
        <Animated.View pointerEvents="none"
          style={{
            position: 'absolute', left: -4, right: -4, top: -4, bottom: -4,
            borderRadius: 12, borderWidth: 2, borderColor: focusC.ring,
            backgroundColor: ct.handbackBg,
            opacity: handbackFlash, zIndex: 3,
          }} />
        <ControlSlot style={{ flex: 1, opacity: askDim(sharedDial) }} report={r => onControlRects?.({ vfo: r })}>
          {vfoKeys
            ? <TunerKeys type="vfo" height={DRUM_H} onStep={onVfoStep ?? noStep} sweepRate={vfoSweepRate} centreLabel={vfoMuxLabel} centreStrip={vfoHopStrip}
                         abLetter={vfoAB} onAbPress={onVfoSwap} fine={vfoFine} />
            : <DrumWheel type="vfo" height={DRUM_H} onDelta={onVfoDelta} noInertia={vfoNoInertia}
                         vfoLetter={vfoAB} onTrapHold={onVfoSwap} />}
          <AskLockShield st={sharedDial} />
        </ControlSlot>
        {/* ★★★ REACH (iPhone Duo, folded front screen in portrait only — Stuart 2026-11-25): a small key BETWEEN the
            drums. Tap: the whole deck shrinks and lines up on the right (SHRINK legend → EXPAND); tap again: full
            size, centred. The caller owns the state (DeckReach); absent everywhere else, so the drums sit as today. */}
        {reachToggle && (
          <DomeKey style={{ width: Math.max(s.r(30), 30), alignSelf: 'stretch' }} height={DRUM_H} lightReach={keyProps.lightReach}
            hitSlop={{ top: 4, bottom: 4, left: Math.floor(COL_GAP / 2), right: Math.floor(COL_GAP / 2) }}
            onPress={reachToggle.onToggle}
            accessibilityLabel={reachToggle.reach ? 'Expand controls' : 'Shrink controls'}>
            {p => <DomeIcon size={Math.round(s.r(18))} k={Math.round(s.r(18)) / 20}
                            strokes={reachToggle.reach ? EXPAND_STROKES : SHRINK_STROKES} progress={p} />}
          </DomeKey>
        )}
        {!singleDrum && (
          <ControlSlot style={{ flex: 1 }} report={r => onControlRects?.({ zoom: r })}>
            {zoomKeys
              ? <TunerKeys type="zoom" height={DRUM_H} onStep={onZoomStep ?? noStep} onSweepStep={onZoomSweep} lampOff={zoomLampOff} />
              : <DrumWheel type="zoom" height={DRUM_H} onDelta={onBwDelta} lampOff={zoomLampOff} />}
          </ControlSlot>
        )}
      </View>}

      {/* Rows 4–5 — the status. ★ On silver / black it is the recessed STATUS DISPLAY (§8.1), two lines in portrait —
          the clocks, then the link — in the DISPLAY's font and colour (2026-10-06: faceplate.ts statusDisplayFor). The
          default deck on HYPER keeps today's two-line footer untouched. */}
      <StatusWell plate={ct.plate} gap={ROW_GAP} size={CLOCK_FONT}>
      {/* Row 4 — clock · link quality · rec */}
      <View style={por.clockRow} onLayout={onRow4Layout}>
        {/* Row 4's measuring twin (absolute, invisible): each piece at its natural width, the NR level at three digits. */}
        <View style={lnd.statusGhost} pointerEvents="none"
              accessibilityElementsHidden importantForAccessibility="no-hide-descendants">
          <StatusGhostContext.Provider value={true}>
            <Unit id="left" onUnit={onRow4Unit}>
              <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8 }}>{row4Left}</View>
            </Unit>
            {isRecording && <Unit id="rec" onUnit={onRow4Unit}><View style={[por.recRow, { marginRight: REC_BADGE_GAP }]}>
              <RecTimer text={recTime} font={t.font} size={CLOCK_FONT} dotStyle={por.recDot} textStyle={por.recTime} />
            </View></Unit>}
            {dspOn4 && <Unit id="dsp" onUnit={onRow4Unit}>
              <DspBadges nr={dspNr} nb={dspNb} an={dspAn} font={t.font} nrWorst />
            </Unit>}
          </StatusGhostContext.Provider>
        </View>
        {/* ★★ minWidth 0 + shrink, OR THE CLOCK RUNS UNDER THE LINK ICONS. A row child's default
            minWidth is its content, so `flex: 1` alone does not let this group get smaller than the
            clock plus whatever else is in it — it overflowed instead, and on the phone the time was
            printed straight through the icons and the rate ("the clock is clipping the status
            icons", Stuart, 2026-09-20). Shrinking is what should give when the row is tight. */}
        <View style={{ flex: 1, minWidth: 0, flexShrink: 1, flexDirection: 'row', alignItems: 'center', gap: 8 }}>
          {row4Left}
        </View>
        {/* ★★ THE RECORDING TIMER BELONGS BESIDE THE CLOCK, not out on the right. Pinned to the
            right-hand end it collided with the connection stats, which have grown as the AGC
            readouts were added — "now the recording clock clips" (Stuart, 2026-09-20), with
            0:00:10 printed through "IF wide auto".
            ★★ And it is the same shape as landscape: CLOCK ON THE LEFT, STATUS ON THE RIGHT. The two
               orientations now read the same way round, which is what he asked for.
            ★ It is a time, so it sits with the other times — the grouping was always wrong; it was
              only invisible while the stats were short enough to leave a gap. */}
        {isRecording && (
          <View style={[por.recRow, { flexShrink: 0, marginRight: REC_BADGE_GAP }]}>
            <RecTimer text={recTime} font={t.font} size={CLOCK_FONT} dotStyle={por.recDot} textStyle={por.recTime} />
          </View>
        )}
        {/* ★★★ THE AUDIO CHAIN, ON THE END OF THE TIMES ROW — and the STATS get a line of their
            own below. The two were sharing one line and the stats were losing: "IF 2800k au" with
            the rest cut off, on a 17 Pro Max (Stuart, 2026-09-24). A row that truncates the thing
            it exists to report is not a status row.
            ★★ The pill grows DOWNWARD into space that was dead anyway — non-interactive text, so
               it may sit close to the bottom, but it stays clear of the home indicator (the safe
               area inset is applied by the screen, not here). */}
        <DspBadges nr={dspNr} nb={dspNb} an={dspAn} onPress={onAudio}
                   font={t.font} nrPlain={nrPlain4} />
      </View>

      {/* Row 5 — the connection stats, on their own line so they can no longer be truncated. */}
      <PortraitStats bus={bus} />
      </StatusWell>

    </View>
  );
}

const por = StyleSheet.create({
  sigFrame: { borderRadius: 7, overflow: 'hidden', justifyContent: 'center' },   // track: SignalCanvas draws ct.meterTrack
  // ★ The key's outline and tint are DomeKey's (today's values on the default chassis); the bar
  //   only shares the row out.
  key:      { flex: 1 },
  btnTxt:   { letterSpacing: 0.5, textAlign: 'center' },
  clockRow: { flexDirection: 'row', justifyContent: 'space-between', alignItems: 'center', paddingHorizontal: 2 },
  /* ★ Its own line, centred like landscape's. The stats are the widest thing in the bar and the
     only one that was being cut off; given a row to themselves they simply fit. */
  statsRow: { flexDirection: 'row', justifyContent: 'center', alignItems: 'center',
              paddingHorizontal: 2, marginTop: 1 },
  clock:    { letterSpacing: 1 },
  recRow:   { flexDirection: 'row', alignItems: 'center', gap: 4 },
  recDot:   { width: 6, height: 6, borderRadius: 3 },   // colour: ct.recRed
  recTime:  { letterSpacing: 1 },
});

// ── LANDSCAPE ─────────────────────────────────────────────────────────────────

function LandscapeBar({ freqStr, unit, chanTag, chanMain, modeLabel, snrText, connected, signalActive, bus, meterMode, fmStereo = false,
  signal, peak, stepLabel, onFreqTap, onModeTap, onStep, onChat, onMenu, onAudio, audioAsRecord,
  dspNr, dspNb, dspAn,
  onVfoDelta, onBwDelta, clock, isRecording, recTime, chatUnread, chatOff, singleDrum, menuAsBack, vfoNoInertia,
  /* ★★★ sharedDial WAS MISSING FROM THIS LIST AND USED IN THE BODY. The props arrive as {...shared}, so the
   *  name simply was not in scope and the landscape bar threw "Property 'sharedDial' doesn't exist" the moment
   *  it rendered — the whole app bounced back to the server list (Stuart, 2026-09-20). PortraitBar destructures
   *  it and worked; its twin did not, which is why it survived review: the same JSX, one bar broken.
   *  ★★ A destructured prop list is a hand-maintained copy of the props — anything the body uses must be in it. */
  sharedDial,
  vfoKeys, zoomKeys, onVfoStep, onZoomStep, onZoomSweep, vfoSweepRate, vfoMuxLabel, vfoHopStrip, vfoAB, onVfoSwap, vfoFine, onDrumAnchors }: any) {
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  const handbackFlash = useHandbackFlash();
  const recPulse = useRecPulse(isRecording);   // ★ the AUDIO key breathes while recording, as in portrait
  const chatPulse = useRecPulse(chatUnread);   // ★ …and the CHAT key while a message is unread (UnreadChatMark)
  const { theme: t } = useTheme();
  /* ★ The station strip anchors its text between the VFO drum's + and the zoom drum's − (DrumWheel draws them
   *  max(3, 5 % of the drum) in from its edges). Measured in WINDOW coordinates, like onControlRects. */
  const drumRects = useRef<{ vfo?: Rect; zoom?: Rect }>({});
  const reportAnchors = useCallback(() => {
    const { vfo, zoom } = drumRects.current;
    if (!vfo || !zoom) return;
    onDrumAnchors?.({ left: vfo.x + vfo.w - Math.max(3, vfo.w * 0.05), right: zoom.x + Math.max(3, zoom.w * 0.05) });
  }, [onDrumAnchors]);
  const onVfoRect = useCallback((r: Rect) => { drumRects.current.vfo = r; reportAnchors(); }, [reportAnchors]);
  const onZoomRect = useCallback((r: Rect) => { drumRects.current.zoom = r; reportAnchors(); }, [reportAnchors]);
  useEffect(() => () => onDrumAnchors?.(null), [onDrumAnchors]);
  useEffect(() => { if (singleDrum) { drumRects.current.zoom = undefined; onDrumAnchors?.(null); } }, [singleDrum, onDrumAnchors]);
  // ★ Colours are the faceplate's: the chassis for keys, glass and status; the key LEGENDS resolve
  //   separately (§2 — white, or neon when the controls are neon, and Nixie One only when neon).
  const fp = useFaceplate();
  const ct = fp.chassis;
  // (The key legends — colour, font, glow, flare — are DomeText / DomeIcon's, from fp.keyLegend.)
  const s = useUiScale();
  const [sigW, setSigW] = useState(0);
  const macMuted = useMacSilenced();   // ★ the Mac MUTE's legend — false on anything but a Mac

  /* ★★★ THE LANDSCAPE DECK (§9) — constants/meters.ts landscapeDeck, pure and tested
   *  (scripts/test_faceplate_landscape.ts). ONE band for every meter × shared state. On the SE it is
   *  TODAY's band (the taller of the 44 pt drum and the bar frame; 62 on a tablet); on a taller phone it
   *  GROWS with the window's height in points to the mockup's 62 pt (landscapeBand — build 356, "the
   *  Nixies are tiny in landscape on a 17 Pro Max"). The LED / analogue column is fitted into it — the
   *  frequency window flexes, then the labels go, and on the SE the analogue card becomes the bar.
   *  ★ The default chassis's BAR keeps today's band everywhere (§3.1 pixel for pixel). */
  const isCap     = ct.dome.look === 'cap';
  const lay       = landscapeDeck({ plate: ct.plate ? { screws: ct.plate.screws, gloss: ct.plate.gloss } : null,
                                    meter: fp.settings.meter, tablet: s.isTablet, W: s.W, scale: s.scale, r: s.r,
                                    singleDrum: !!singleDrum, H: s.H, display: fp.settings.display });
  const BAND_H    = lay.bandH;
  const SIG_H     = lay.barH;                // the bar frame (bar meter only)
  const GAP       = lay.rowGap;
  const COL_GAP   = lay.colGap;
  const BTN_W     = lay.keyW;
  const { ref: drumRowRef, onLayout: guardDrums } = useDrumSwipeGuard();
  // Pill enlarged toward portrait proportions — at 20pt in a 48pt frame the
  // signal bar visually swallowed it (screenshots 2026-06-11).
  const FREQ_FONT = s.r(24);
  const FREQ_W    = s.r(148);
  const UNIT_FONT = s.r(9);
  const MODE_FONT = s.r(15);
  const MODE_LS   = s.f(t.modeLs > 1.5 ? 1.2 : 1.0);
  const SNR_W     = s.r(74);
  const PILL_PAD_H = s.r(5);
  const PILL_PAD_V = s.r(3);
  const MODE_PAD_H = s.r(7);
  const MODE_PAD_V = s.r(4);
  const PILL_GAP  = s.r(4);
  /* ★★ LEGIBILITY FLOORS, IN POINTS (Stuart, 2026-10-03, the SE in Display Zoom: "the clock though is
   *  basically just a blur and nothing can be read on it"). The landscape scale is the WIDTH over 926, so the
   *  SE's 568 pt took the clock to 4.3 pt and the key legends to 6.7 — a scale is not a floor. These only
   *  bite on the smallest windows; from an iPhone 14 up the scaled sizes are already above them. */
  const CLOCK_FONT = Math.max(9, s.f(7));
  /* ★★★ EVERY LANDSCAPE KEY IS KEY_H TALL, SET, NOT NEGOTIATED (brief §11). The keys used to be
     `flex: 1` in their column, and a flex item's share is argued out against its CONTENT: the step
     key's Text (scaled lineHeight, adjustsFontSizeToFit) and the cog's Skia Canvas report different
     intrinsic heights, so on a live screenshot "1k" sat SHORTER than the cog beneath it and the
     audio/chat pair disagreed too. Now each key is exactly half the band less the gap (the mockup's
     28 / 28 rows on a tablet) — in every step size and in the menu-as-back state.
     ★ The icon is capped to the key rather than the key grown to the icon: a key must never be the
       thing that makes the bar taller. On a cap key (silver / black) the legends are the mockup's
       78 % of the portrait legend, inside the cap (the slot less its 2 pt inset top and bottom). */
  const KEY_H     = lay.keyH;
  // ★★ The panel-gap light (constants/keyLight.ts) — its share of the tightest gap round a landscape key:
  //   the row gap between the two stacked keys, the column gap to the drum and the display.
  const lightReach = keyLightReach(Math.min(GAP, COL_GAP));
  // ★ Floors (see CLOCK_FONT): a 12 / 14 pt icon and a 9 pt legend, still capped to the key.
  const ICON_SZ   = isCap ? Math.max(8, Math.min(Math.max(12, Math.round(s.r(20) * lay.legendScale)), KEY_H - 6))
                          : Math.min(Math.max(14, s.r(18)), KEY_H - 2);   // − the 1 pt border top and bottom
  const KEY_FONT  = Math.max(9, isCap ? s.f(t.btnSize) * lay.legendScale : s.f(11));
  const KEY_LH    = isCap ? Math.round(KEY_FONT * 1.27) : Math.max(s.f(14), Math.round(KEY_FONT * 1.27));   // default: today's where no floor bites
  const compact   = lay.meter !== 'bar';
  /* The LED / analogue column as CompactDisplay reads it: the band, no banner (§9: the SHARED TUNER
     banner lives in the status row in landscape, so the display column never grows). */
  const dl        = useMemo<DeckLayout>(() => ({
    compact: true, displayH: BAND_H, keySlot: KEY_H, legendScale: lay.legendScale, bannerH: 0, bannerGap: 0,
    meterGap: lay.meterGap, housingH: lay.housingH, freqH: lay.freqH, blockH: BAND_H,
  }), [BAND_H, KEY_H, lay.legendScale, lay.meterGap, lay.housingH, lay.freqH]);
  /* ★★★ THE PHONE BAR: FREQUENCY ACROSS, METER UNDER (Stuart, 2026-10-03, the SE in Display Zoom: "there is a
   *  huge amount of signal meter and not much frequency … expand the frequency to the full width and put a very
   *  thin signal meter underneath it rather than surrounding it"). The pill was capped at 74 % of the bar frame
   *  so the meter showed either side of it, which on a phone left the digits a third of the column.
   *  ★ Phone windows only (by size, not device): a tablet's or Mac's bar keeps today's look. */
  const stack     = !compact && !s.isTablet;
  const THIN_H    = Math.max(4, s.r(7));
  const THIN_GAP  = Math.max(2, s.r(3));
  /* ★★ DAB (2026-10-06): the thin line becomes the reception meter and takes a text line's height out of the
   *  pill (never below 26 pt) — as in PortraitBar. The band does not change height. */
  const dab       = React.useContext(DabMeterContext);
  const zoomLampOff = React.useContext(ZoomLampOffContext);
  const LINE_H    = dab ? Math.max(THIN_H, Math.min(s.r(13), BAND_H - THIN_GAP - 26)) : THIN_H;
  const PILL_H    = BAND_H - LINE_H - THIN_GAP;
  const FRAME_DAB_H = s.r(14);
  const dispH     = compact || stack ? BAND_H : SIG_H;

  return (
    /* ★ A COLUMN NOW: the controls in one row, the status in another beneath it. This function's
       root used to BE the drum row, which is why the clock and the stats had to be tucked inside
       the drum columns — there was nowhere else for them to go. */
    <View>
    <View ref={drumRowRef} onLayout={guardDrums} style={{ flexDirection: 'row', alignItems: 'stretch', justifyContent: 'center', gap: COL_GAP, height: BAND_H }}>

      {/* ★ Handback flash — see useHandbackFlash. The landscape bar has its own drum row, so
          without this the announcement simply vanished on rotation. */}
      <Animated.View pointerEvents="none"
        style={{
          position: 'absolute', left: -4, right: -4, top: -4, bottom: -4,
          borderRadius: 12, borderWidth: 2, borderColor: focusC.ring,
          backgroundColor: ct.handbackBg,
          opacity: handbackFlash, zIndex: 3,
        }} />

      {/* VFO drum. ★ §9: the well stretches to its column and is sized to the BAND, not flex-stretched —
          `flex: 1` on the drum let its view grow past the height its canvas was drawn at (a tablet's
          44 pt drum sat in a 62 pt band). The trapezoid is 40 % of it (25 pt of the mockup's 62). */}
      <View ref={tourRef('vfoDrum')} style={{ flex: 1, minWidth: s.r(80) }}>
        <ControlSlot style={{ flex: 1, opacity: askDim(sharedDial) }} report={onVfoRect}>
        {vfoKeys
          ? <TunerKeys type="vfo" height={BAND_H} onStep={onVfoStep ?? noStep} sweepRate={vfoSweepRate} centreLabel={vfoMuxLabel} centreStrip={vfoHopStrip} landscape
                       abLetter={vfoAB} onAbPress={onVfoSwap} fine={vfoFine} />
          : <DrumWheel type="vfo" height={BAND_H} onDelta={onVfoDelta} noInertia={vfoNoInertia}
                       vfoLetter={vfoAB} onTrapHold={onVfoSwap} />}
        <AskLockShield st={sharedDial} />
        </ControlSlot>
      </View>

      {/* STEP + MENU column */}
      <View style={{ width: BTN_W, gap: GAP, justifyContent: 'center' }}>
        {/* ★ Dome keys (§5), KEY_H tall exactly (§11). Under 44 pt, so hitSlop reaches into the gaps. */}
        <DomeKey ref={mergeRefs(tourRef('stepBtn'), screenNavRef('stepBtn', onStep))} style={lnd.lsKey} height={KEY_H} radius={6} lightReach={lightReach}
          onPress={onStep} accessibilityLabel="Tuning step">
          {/* ★ ONE line: "100k" / "500Hz" / "8.33k" SHRINK to fit the key; two lines let the text
              ask for a taller box, which is the bug this key had. */}
          {p => <DomeText progress={p} style={[lnd.lsTxt, { fontSize: KEY_FONT, lineHeight: KEY_LH }]}
                  numberOfLines={1} adjustsFontSizeToFit minimumFontScale={0.6}>{stepLabel}</DomeText>}
        </DomeKey>
        <DomeKey ref={mergeRefs(tourRef('menuBtn'), screenNavRef('menuBtn', onMenu))} style={lnd.lsKey} height={KEY_H} radius={6} lightReach={lightReach}
          onPress={onMenu} accessibilityLabel={menuAsBack ? 'Back' : 'Settings'}>
          {/* ★ SET, not the cog, where the key is small (Stuart, 2026-10-03, the SE in Display Zoom: "the cog is the
              weak icon here, maybe change it to say SET instead") — at 14 pt its teeth blur, letters do not. The
              tour's menu card says so (SDRScreen sdrTour 'menu'). */}
          {p => menuAsBack
            ? <DomeText progress={p} style={{ fontSize: KEY_FONT, lineHeight: KEY_LH }} numberOfLines={1}>‹</DomeText>
            : KEY_H < 24
              ? <DomeText progress={p} style={[lnd.lsTxt, { fontSize: KEY_FONT, lineHeight: KEY_LH }]}
                  numberOfLines={1} adjustsFontSizeToFit minimumFontScale={0.7}>SET</DomeText>
              : <Cog size={ICON_SZ} progress={p} />}
        </DomeKey>
      </View>

      {/* ★★★ THE DISPLAY COLUMN — frequency on top, meter underneath (§9), or today's bar.
          TOP-ALIGNED, NOT CENTRED: justifyContent:'center' inside a row whose alignItems is
          'stretch' floated this box in the middle of the tallest column, leaving black padding
          above AND below it — "Landscape is wasting space, there is black padding above the
          frequency/signal meter box" (Stuart, 2026-09-24). */}
      <View style={{ width: lay.dispW, justifyContent: 'flex-start' }}
            onLayout={(e: any) => setSigW(e.nativeEvent.layout.width)}>
        {/* ★ Black: the gloss panel wraps the frequency AND the meter together (§9; Deck.mockup
            landscape `gloss`, radius 10). Drawn 4 pt OUTSIDE the column, in the gaps, so it adds no
            height to the band (the mockup pads 4 INSIDE a 62 pt column; ours is today's band, and
            the window cannot spare 8 pt). */}
        {ct.plate?.gloss && <GlossPanel radius={10} trim={false}
          style={{ top: -lay.glossOut, left: -lay.glossOut, right: -lay.glossOut, bottom: 'auto',
                   height: dispH + 2 * lay.glossOut }} />}
        {compact ? (
          <CompactDisplay dl={dl} land={lay} meterKind={lay.meter}
            freqStr={freqStr} unit={unit} chanTag={chanTag} chanMain={chanMain} modeLabel={modeLabel} snrText={snrText}
            signalActive={signalActive} bus={bus} meterMode={meterMode} fmStereo={fmStereo}
            onFreqTap={onFreqTap} onModeTap={onModeTap} sharedTuner={null} tight={false}
            freqWidth={FREQ_W} />
        ) : stack ? (
        <View style={{ height: BAND_H, gap: THIN_GAP }}>
          <FreqModePill full={PILL_H}
            freqStr={freqStr} unit={unit} chanTag={chanTag} chanMain={chanMain} modeLabel={modeLabel} snrText={snrText}
            connected={connected} signalActive={signalActive} bus={bus} meterMode={meterMode} fmStereo={fmStereo}
            onFreqTap={onFreqTap} onModeTap={onModeTap}
            freqFontSize={Math.floor((PILL_H - 2 * PILL_PAD_V) / 1.12)} freqWidth={FREQ_W}
            unitFontSize={Math.max(8, UNIT_FONT)}
            modeFontSize={Math.max(10, MODE_FONT)} modeLs={MODE_LS} snrWidth={SNR_W}
            pillPadH={PILL_PAD_H} pillPadV={PILL_PAD_V}
            modePadH={MODE_PAD_H} modePadV={MODE_PAD_V} gap={PILL_GAP}
            sharedTuner={null}
          />
          {dab ? <DabMeter q={dab} height={LINE_H} variant="line" /> : (
          <View style={[lnd.sigFrame, { height: THIN_H, borderRadius: THIN_H / 2 }]}>
            <SignalCanvas width={sigW} height={THIN_H} signal={signal} peak={peak} bus={bus} />
          </View>
          )}
        </View>
        ) : (
        <View style={[lnd.sigFrame, { height: SIG_H }, dab ? { paddingBottom: FRAME_DAB_H } : null]}>
          {/* ★ DAB: the reception meter along the frame's foot, the pill centred above it — as PortraitBar. */}
          {dab ? (<>
            <View style={[StyleSheet.absoluteFill, { backgroundColor: ct.meterTrack }]} />
            <View style={{ position: 'absolute', left: 0, right: 0, bottom: 0 }}>
              <DabMeter q={dab} height={FRAME_DAB_H} variant="frame" padH={s.r(10)} />
            </View>
          </>) : <SignalCanvas width={sigW} height={SIG_H} signal={signal} peak={peak} bus={bus} />}
          {/* ★ No banner in the pill: in landscape the SHARED TUNER banner lives in the status row
              (§9, Deck.mockup `sharedInBar: false`), so the frequency keeps its size on a shared dial. */}
          <FreqModePill
            freqStr={freqStr} unit={unit} chanTag={chanTag} chanMain={chanMain} modeLabel={modeLabel} snrText={snrText}
            connected={connected} signalActive={signalActive} bus={bus} meterMode={meterMode} fmStereo={fmStereo}
            onFreqTap={onFreqTap} onModeTap={onModeTap}
            freqFontSize={FREQ_FONT} freqWidth={FREQ_W} unitFontSize={UNIT_FONT}
            modeFontSize={MODE_FONT} modeLs={MODE_LS} snrWidth={SNR_W}
            pillPadH={PILL_PAD_H} pillPadV={PILL_PAD_V}
            modePadH={MODE_PAD_H} modePadV={MODE_PAD_V} gap={PILL_GAP}
            sharedTuner={null}
          />
        </View>
        )}
      </View>

      {/* AUDIO + CHAT column */}
      <View style={{ width: BTN_W, gap: GAP, justifyContent: 'center' }}>
        {/* ★ Recording / unread chat: the outline turns red / blue on the default key (today's
            signal); a cap has no outline, so there it is a ring round the slot. */}
        <DomeKey ref={mergeRefs(tourRef('audioBtn'), screenNavRef('audioBtn', onAudio))} style={lnd.lsKey} height={KEY_H} radius={6} lightReach={lightReach} onPress={onAudio}
          /* ★★ BREATHES, as the portrait key does (Stuart, 2026-10-06: the breathing went missing when the control
              customisation arrived — this key got a STATIC red outline). One pulse on every chassis: a ring that
              fades in and out on the same recPulse as portrait. */
          overlay={isRecording ? <Animated.View pointerEvents="none" style={[StyleSheet.absoluteFill,
            { borderRadius: 6, borderWidth: 1, borderColor: ct.keyPulseRec, opacity: recPulse }]} /> : undefined}
          accessibilityLabel={`${audioAsRecord ? 'Record' : 'Audio'}${macMuted ? ', muted' : ''}`}>
          {p => <AudioKeyLegend size={ICON_SZ} progress={p} asRecord={audioAsRecord} muted={macMuted} />}
        </DomeKey>
        <DomeKey ref={mergeRefs(tourRef('chatBtn'), screenNavRef('chatBtn', chatOff ? undefined : onChat))} style={lnd.lsKey} height={KEY_H} radius={6} lightReach={chatOff ? 0 : lightReach}
          onPress={chatOff ? NOOP : onChat}
          accessibilityHint={chatOff ? 'Chat is not available on this server' : undefined}
          overlay={chatUnread
            ? <UnreadChatMark pulse={chatPulse} radius={6} colour={ct.keyPulseChat} size={ICON_SZ * 0.3} />
            : undefined}
          accessibilityLabel="Chat">
          {p => <ChatIcon size={ICON_SZ} progress={p} legend={chatOff ? LAMP_OFF_LEGEND : undefined} />}
        </DomeKey>
      </View>

      {/* Zoom drum (omitted for FM-DX single-drum tuner) — sized to the band, like the VFO's. */}
      {!singleDrum && (
        <ControlSlot style={{ flex: 1, minWidth: s.r(80) }} report={onZoomRect}>
          {zoomKeys
            ? <TunerKeys type="zoom" height={BAND_H} onStep={onZoomStep ?? noStep} onSweepStep={onZoomSweep} landscape lampOff={zoomLampOff} />
            : <DrumWheel type="zoom" height={BAND_H} onDelta={onBwDelta} lampOff={zoomLampOff} />}
        </ControlSlot>
      )}

      </View>

      {/* ★★★ ONE FULL-WIDTH STATUS ROW, BENEATH EVERYTHING — Stuart's layout, 2026-09-24:
          "have a clear row at the bottom … Server time/UTC Recording Timer | NR/NB/AN | sig 25KB
          20FPS Gain 29db IF Wide".
          ★★ It replaces two cramped half-rows tucked under the drums, and it is why the stats can
             stop truncating: they had the width of ONE COLUMN and now have the bar.
          ★ Times left, audio chain centre, link right — and the recording slot keeps its reserved
            space so nothing resizes under a thumb when recording starts (the reason it was pulled
            out of the tuning column in the first place).
          ★★ §8.1 / §9: ONE line in landscape, and on a shared dial SHARED TUNER sits in the CENTRE
             (replacing the node icon at the link's end) — the banner moved here so the display
             column never grows. */}
      <LandscapeStatus plate={ct.plate} marginTop={GAP} clock={clock} font={t.font} clockFont={CLOCK_FONT}
        isRecording={isRecording} recTime={recTime} sharedDial={sharedDial}
        dspNr={dspNr} dspNb={dspNb} dspAn={dspAn} onAudio={onAudio} bus={bus} />

    </View>
  );
}

/**
 * ★ SHARED TUNER in the landscape status row (§8.1 / §9): the banner's own words and colours (free /
 * ask), on one line. In the status display it is the display's font (2026-10-06) in the banner's colours; on
 * the default deck it is today's banner font at the row's size.
 * ★★ Row 9 (§8.2): it is never SQUEEZED (dot matrix and segments fall apart below 10 pt) — when the
 *    row is short of room it shortens to `SHARED` (`short`), and after that it is dropped.
 *    The accessibility label keeps the whole sentence either way.
 */
function SharedStatus({ st, size, short = false }: { st: SharedTuner; size: number; short?: boolean }) {
  const dk = useFaceplate().deck;
  const colour = st.alone ? dk.bannerFree : dk.bannerAsk;
  return (
    <View style={{ flexShrink: 1, minWidth: 0 }} accessibilityRole="text" accessibilityLabel={sharedBannerLabel(st)}>
      <SharedText text={short ? chatT('bannerShort') : sharedBannerText(st, true)} colour={colour} size={size} />
    </View>
  );
}
function SharedText({ text, colour, size }: { text: string; colour: string; size: number }) {
  const dk = useFaceplate().deck;
  const sd = React.useContext(StatusDisplayContext);
  return (
    <StatusText keepColor numberOfLines={1}
      style={[lnd.sharedTxt, sd
        ? { color: colour, textShadowColor: sd.glow, textShadowRadius: 4 }
        : { color: colour, fontFamily: dk.bannerFont, fontSize: Math.max(9, size * 1.15), fontWeight: '700' }]}>
      {text}
    </StatusText>
  );
}

/**
 * ★★★ THE LANDSCAPE STATUS ROW (§8.1 / §8.2 / §9) — one line: times left, SHARED TUNER + the DSP
 * badges centre, the link right; on the default deck today's footer, on silver / black the status
 * display. Row 9 makes it FIT rather than squeeze:
 *
 *  ★★ MEASURED, NEVER BY DEVICE MODEL. A measuring twin (StatusMeasure) lays every item out at its
 *     natural width, invisibly and out of the layout; the row's own width comes from its onLayout.
 *     statusFit() (constants/displayText.ts, tested) turns the two into what to hide: first the sides
 *     PACK (so nothing goes where it fits at all), then items drop strictly in STATUS_DROP_ORDER —
 *     IF, GAIN, the phone ⇄ node icons, local time, DSP, rate, SHARED TUNER (→ `SHARED` first), UTC,
 *     the recording timer. The CONNECTION METER is never dropped.
 *  ★ No thrash: hiding an item changes neither the twin (it always holds everything) nor the row's
 *    width (it is stretched by its parent), so a decision cannot feed back into its own inputs. The
 *    twin re-lays out only when its text changes, and onLayout fires only when a width does.
 *  ★ No flapping: bringing an item back needs 8 pt to spare (statusFit's hysteresis), so a rate that
 *    ticks from 9k/s to 10k/s at the edge cannot make IF blink.
 *  ★ Portrait never drops — it does not use this row; it is the full two-line readout.
 */
function LandscapeStatus({ plate, marginTop, clock, font, clockFont, isRecording, recTime, sharedDial,
    dspNr, dspNb, dspAn, onAudio, bus }: {
  plate: PlateTokens | null; marginTop: number;
  clock: { utc: string; srv: string; fromServer: boolean }; font?: string; clockFont: number;
  isRecording?: boolean; recTime?: string; sharedDial?: SharedTuner | null;
  dspNr?: boolean; dspNb?: boolean; dspAn?: boolean; onAudio?: () => void; bus?: MeterBus;
}) {
  const ct = useFaceplate().chassis;
  const s = useUiScale();
  const link = useLinkReadout(bus);
  const enB = useEnBadge();   // ★★ b101 ELECTRIC NOTCH
  const dspOn = !!(dspNr || dspNb || dspAn || enB);
  /* ★★ LANDSCAPE SHOWS THE RECEIVER'S CLOCK ONLY (Stuart, 2026-10-03, the SE in Display Zoom: "I dont like the
   *  shared tuner message being off centre … I think landscape we drop the UTC and show just the server
   *  timezone"). Two clocks made the left side the widest, the sides could not take equal halves, the row
   *  packed and SHARED TUNER slid off centre. The receiver's clock keeps its zone label (a UTC receiver reads
   *  "UTC"); portrait still shows both. */
  /* ★★ …BUT ONLY WHEN THE ROW IS SHORT OF ROOM — the WINDOW decides, never the device (Stuart, 2026-10-04, the
   *  Mac app full screen: "our iPhone SE optimisations bled across … even when it is massive on a mac and can
   *  show the UTC time too"). Wide = the whole row at step 0 — UTC, the receiver's full clock, everything else,
   *  sides equal, nothing dropped — fits with 8 pt to spare (to switch on; it stays on while it fits at all).
   *  Otherwise the SE form: no UTC, the zone as an offset ("19:40 +1"). */
  const clockFull = clock;
  const clockShort = useMemo(() => ({ ...clock, srv: (clock as any).srvShort ?? clock.srv }), [clock]);
  const wideRef = useRef(false);
  // ★ The reserved slot holds the timer's own shape, so it does not grow when recording starts.
  const recText = isRecording && recTime ? recTime : '0:00:00';
  const sharedFull = sharedDial ? sharedBannerText(sharedDial, true) : null;

  const [measured, setMeasured] = useState<Record<string, number>>({});
  const onUnit = useCallback((id: string, w: number) => {
    // ★ Rounded UP: ten items each rounded down could sum 2 pt short and truncate the last one.
    const v = Math.ceil(w * 2) / 2;
    setMeasured((p) => (p[id] === v ? p : { ...p, [id]: v }));
  }, []);
  const [avail, setAvail] = useState(0);
  const onRowLayout = useCallback((e: LayoutChangeEvent) => {
    // The row's content box: its width less lnd.statusRow's 4 pt padding each side.
    const v = Math.floor(e.nativeEvent.layout.width) - 2 * ROW_PAD;
    setAvail((p) => (p === v ? p : v));
  }, []);

  const w = (id: string) => measured[id] ?? 0;
  const specFor = (noUtc: boolean): StatusRowSpec => ({
    sectionGap: SECTION_GAP,
    sharedShort: sharedDial ? w('sharedShort') : undefined,
    // leads = the gaps the row lays out: pm.clockRow 4, lnd.statusSide 8, lnd.statusCentre 8, pm.linkRow 4
    // ★ The recording timer takes room only WHILE recording (2026-10-03): its idle reservation was an invisible
    //   0:00:00 that alone tipped the row into packing.
    left:   [{ item: 'utc', width: noUtc ? 0 : w('utc'), lead: 0 },
             { item: 'localTime', width: noUtc ? w('localTimeShort') : w('localTime'), lead: 4 },
             { item: 'rec', width: isRecording ? w('rec') : 0, lead: 8 }],
    centre: [{ item: 'shared', width: sharedDial ? w('shared') : 0, lead: 8 },
             { item: 'dsp', width: dspOn ? w('dsp') : 0, lead: 8 }],
    right:  [{ item: 'linkIcons', width: plate ? 0 : w('linkIconsA'), lead: 4 },
             { item: null, width: w('meter'), lead: 4 },                     // the meter: never dropped
             { item: 'linkIcons', width: sharedDial ? 0 : w('linkIconsB'), lead: 4 },
             { item: 'rate', width: link.showRate ? w('rate') : 0, lead: 4 },
             { item: 'gain', width: link.agcText ? w('gain') : 0, lead: 4 },
             { item: 'if', width: link.ifText ? w('if') : 0, lead: 4 }],
  });
  const wide = avail > 0 && w('localTimeShort') > 0
    && statusFits(avail - (wideRef.current ? 0 : s.r(8)), specFor(false), statusState(0));
  wideRef.current = wide;
  const noUtc = !wide;
  clock = noUtc ? clockShort : clockFull;
  const spec = specFor(noUtc);
  const stepRef = useRef<number | undefined>(undefined);
  let fit = statusState(0);
  if (avail > 0) {
    // ★ centreFirst 3: IF, GAIN and the link icons drop with the centre still centred, before the row packs.
    fit = statusFit(avail, spec, { prevStep: stepRef.current, hysteresis: s.r(8), centreFirst: 3 });
    stepRef.current = fit.step;
  }
  const hide: Partial<Record<StatusItem, boolean>> = noUtc ? { utc: true } : {};
  fit.hidden.forEach((it) => { hide[it] = true; });
  const showShared = !!sharedDial && !hide.shared;
  const showDsp = dspOn && !hide.dsp;
  const side = fit.packed ? lnd.statusSidePacked : lnd.statusSide;

  return (
    <StatusWell plate={plate} gap={0} size={clockFont} style={{ marginTop }}>
      <View style={[lnd.statusRow, plate && { marginTop: 0 }]} onLayout={onRowLayout}>
        <View style={side}>
          {(!hide.utc || !hide.localTime) &&
            <ClockRow clock={clock} color={ct.clock} font={font} size={clockFont} hide={hide} />}
          {/* ★ Only while recording (2026-10-03) — the idle reservation pushed SHARED TUNER off centre. */}
          {!hide.rec && isRecording && <RecSlot recording text={recText} font={font} size={clockFont} />}
        </View>
        {/* ★ Only when there is something to centre — an empty box would add a gap to today's row. */}
        {(showShared || showDsp) && <View style={lnd.statusCentre}>
          {showShared && <SharedStatus st={sharedDial!} size={clockFont} short={fit.sharedShort} />}
          {showDsp && <DspBadges nr={dspNr} nb={dspNb} an={dspAn} onPress={onAudio} font={font} />}
        </View>}
        <View style={[side, { justifyContent: 'flex-end' }]}>
          <LinkIndicator readout={link} hide={hide} noNode={!!sharedDial} oneLine />
        </View>
      </View>
      <StatusMeasure onUnit={onUnit} utc={clockFull.utc} srv={clockFull.srv} srvShort={clockShort.srv}
        fromServer={clock.fromServer}
        clockColor={ct.clock} font={font} clockFont={clockFont} recText={recText}
        sharedFull={sharedFull} dspNr={!!dspNr} dspNb={!!dspNb} dspAn={!!dspAn}
        link={link} noNode={!!sharedDial} />
    </StatusWell>
  );
}
const ROW_PAD = 4;       // lnd.statusRow paddingHorizontal
const SECTION_GAP = 8;   // lnd.statusRow gap

/** The recording timer's reserved slot (§8.1): laid out whether or not recording, so nothing moves. */
function RecSlot({ recording, text, font, size }: { recording: boolean; text: string; font?: string; size: number }) {
  return (
    <View style={[lnd.recRow, !recording && { opacity: 0 }]} pointerEvents="none">
      <RecTimer text={text} font={font} size={size} dotStyle={lnd.recDot} textStyle={lnd.recTime} />
    </View>
  );
}

/** The recording dot and timer, in the recording red (a meaning colour, never the faceplate's). ★ VCR / DOT
 *  (2026-10-06): one run in the Display's cells — the dot a round electrode / a 5 × 7 disc in the first cell, the
 *  timer's colons electrodes in the gaps. */
function RecTimer({ text, font, size, dotStyle, textStyle }: {
  text?: string; font?: string; size: number; dotStyle: ViewStyle; textStyle: object;
}) {
  const ct = useFaceplate().chassis;
  const sd = React.useContext(StatusDisplayContext);
  if (sd?.face) {
    return <StatusCells sd={sd as VfdStatus} parts={[{ kind: 'rec' }, ...statusParts(text ?? '')]}
                        color={ct.recRed} glow={null} label={`Recording ${text ?? ''}`} />;
  }
  return (<>
    <View style={[dotStyle, { backgroundColor: ct.recRed }]} />
    <StatusText keepColor style={[textStyle, { color: ct.recRed, fontFamily: font, fontSize: size }]}>{text}</StatusText>
  </>);
}

/**
 * ★ Row 9's MEASURING TWIN: every status item at its natural width, invisible, out of the layout
 * (absolute), in the same context — so the same fonts, the same 10 pt floor — and never hidden, so
 * a dropped item's width is still known when there is room for it again. Memoised on the TEXT, so it
 * re-renders (and re-measures) only when something it draws changes.
 */
/**
 * ★★ THE PORTRAIT STATS LINE FITS ONE LINE — IT DROPS, IT DOES NOT WRAP (Stuart, 2026-10-03, the SE in Display
 * Zoom: "the status message is too big, we need to drop stuff rather than grow to 3 lines"). `22k/s 10fps ·
 * GAIN 36.4dB · IF 1000k auto` wrapped onto a third status line. Same rule as the landscape row (Row 9): a
 * measuring twin gives every unit's natural width, and items go in STATUS_DROP_ORDER — IF, GAIN, the link
 * icons, the rate — until the rest fits; the CONNECTION BARS are never dropped. 8 pt to spare before an item
 * comes back, so a rate ticking 9k → 10k at the edge cannot make IF blink.
 */
const PORTRAIT_STATS_ORDER = ['if', 'gain', 'linkIcons', 'rate'] as const;
function PortraitStats({ bus }: { bus?: MeterBus }) {
  const link = useLinkReadout(bus);
  const [measured, setMeasured] = useState<Record<string, number>>({});
  const onUnit = useCallback((id: string, w: number) => {
    const v = Math.ceil(w * 2) / 2;
    setMeasured((p) => (p[id] === v ? p : { ...p, [id]: v }));
  }, []);
  const [avail, setAvail] = useState(0);
  const dropped = useRef(0);
  const w = (id: string) => measured[id] ?? 0;
  const widthWith = (hide: Partial<Record<StatusItem, boolean>>) => {
    const parts = [
      hide.linkIcons ? 0 : w('linkIconsA'), w('meter'), hide.linkIcons ? 0 : w('linkIconsB'),
      link.showRate && !hide.rate ? w('rate') : 0, link.agcText && !hide.gain ? w('gain') : 0,
      link.ifText && !hide.if ? w('if') : 0,
    ].filter(v => v > 0);
    return parts.reduce((a, b) => a + b, 0) + 4 * Math.max(0, parts.length - 1);   // pm.linkRow gap
  };
  const hideFor = (k: number) => {
    const h: Partial<Record<StatusItem, boolean>> = {};
    PORTRAIT_STATS_ORDER.slice(0, k).forEach((it) => { h[it] = true; });
    return h;
  };
  let k = 0;
  if (avail > 0) {
    while (k < PORTRAIT_STATS_ORDER.length && widthWith(hideFor(k)) > avail) k++;
    // Hysteresis: only bring an item back with 8 pt to spare.
    if (k < dropped.current && widthWith(hideFor(k)) > avail - 8) k = dropped.current;
    dropped.current = k;
  }
  return (
    <View style={por.statsRow} onLayout={(e: LayoutChangeEvent) => {
      const v = Math.floor(e.nativeEvent.layout.width); setAvail((p) => (p === v ? p : v)); }}>
      <LinkIndicator readout={link} hide={hideFor(k)} oneLine />
      <View style={lnd.statusGhost} pointerEvents="none"
            accessibilityElementsHidden importantForAccessibility="no-hide-descendants">
        <StatusGhostContext.Provider value={true}>
          <LinkIndicator readout={link} onUnit={onUnit} />
        </StatusGhostContext.Provider>
      </View>
    </View>
  );
}

const StatusMeasure = React.memo(function StatusMeasure({ onUnit, utc, srv, srvShort, fromServer, clockColor, font,
    clockFont, recText, sharedFull, dspNr, dspNb, dspAn, link, noNode }: {
  onUnit: OnUnit; utc: string; srv: string; srvShort?: string; fromServer: boolean; clockColor: string; font?: string;
  clockFont: number; recText: string; sharedFull: string | null;
  dspNr: boolean; dspNb: boolean; dspAn: boolean; link: LinkReadout; noNode: boolean;
}) {
  const clock = useMemo(() => ({ utc, srv, fromServer }), [utc, srv, fromServer]);
  const enM = useEnBadge();   // ★★ b101 ELECTRIC NOTCH: the twin measures the badge row with it
  // ★ The SE form's clock too ("19:40 +1"), as `localTimeShort` — so the row can tell which one fits.
  const clockShort = useMemo(() => ({ utc, srv: srvShort ?? srv, fromServer }), [utc, srv, srvShort, fromServer]);
  const onShort = useCallback<OnUnit>((id, wd) => { if (id === 'localTime') onUnit('localTimeShort', wd); },
                                       [onUnit]);
  return (
    <View style={lnd.statusGhost} pointerEvents="none"
          accessibilityElementsHidden importantForAccessibility="no-hide-descendants">
      {/* ★ VCR / DOT: the runs measure as empty boxes of their computed width — no canvases in the twin. */}
      <StatusGhostContext.Provider value={true}>
      <ClockRow clock={clock} color={clockColor} font={font} size={clockFont} onUnit={onUnit} />
      <ClockRow clock={clockShort} color={clockColor} font={font} size={clockFont} onUnit={onShort} />
      <Unit id="rec" onUnit={onUnit}><RecSlot recording text={recText} font={font} size={clockFont} /></Unit>
      {sharedFull !== null && <Unit id="shared" onUnit={onUnit}><SharedText text={sharedFull} colour={clockColor} size={clockFont} /></Unit>}
      {sharedFull !== null && <Unit id="sharedShort" onUnit={onUnit}><SharedText text={chatT('bannerShort')} colour={clockColor} size={clockFont} /></Unit>}
      {(dspNr || dspNb || dspAn || enM) && <Unit id="dsp" onUnit={onUnit}><DspBadges nr={dspNr} nb={dspNb} an={dspAn} font={font} /></Unit>}
      <LinkIndicator readout={link} noNode={noNode} onUnit={onUnit} />
      </StatusGhostContext.Provider>
    </View>
  );
});

const lnd = StyleSheet.create({
  /* ★ The bar's own bottom row. `flex: 1` on each side with the badges in the middle keeps the
     audio chain centred regardless of how long the clock or the stats are. */
  statusRow:  { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between',
                gap: 8, paddingHorizontal: 4, marginTop: 3 },
  statusSide: { flex: 1, minWidth: 0, flexShrink: 1, flexDirection: 'row',
                alignItems: 'center', gap: 8 },
  /* ★ Row 9 (§8.2): PACKED — the sides take their content's width (space-between spreads them) when
     the equal halves above would not hold them. Still shrinkable, as the last resort of all.
     ★ A whole style, NOT an override of statusSide: Yoga reads `flex: 1` as basis 0 whenever the
       basis is 'auto', so `{ flex: 1, flexGrow: 0, flexBasis: 'auto' }` is a side of width ZERO. */
  statusSidePacked: { flexShrink: 1, minWidth: 0, flexDirection: 'row', alignItems: 'center', gap: 8 },
  /* The measuring twin: out of the layout, invisible, wide enough that nothing in it ever wraps. */
  statusGhost: { position: 'absolute', left: 0, top: 0, width: 4000, opacity: 0,
                 flexDirection: 'column', alignItems: 'flex-start' },
  /* The centre: SHARED TUNER on a shared dial, then the DSP badges — shrinks before the sides do. */
  statusCentre: { flexShrink: 1, minWidth: 0, flexDirection: 'row', alignItems: 'center', gap: 8 },
  sharedTxt:  { letterSpacing: 1.1 },
  sigFrame: { borderRadius: 7, overflow: 'hidden', justifyContent: 'center', alignSelf: 'stretch' },   // track: ct.meterTrack
  // ★ No flex: the height is KEY_H at the use site (see LandscapeBar). overflow hidden so nothing
  //   inside can push the key taller than its neighbours.
  // ★ The outline, tint and overflow are DomeKey's now; the step legend carries the 4 pt side
  //   padding itself (lsTxt), because a cap's absolute layers must not be inset by it.
  lsKey:    {},
  // ★★ NO FIXED lineHeight HERE — it is set at the use site, SCALED, alongside fontSize.
  // A constant 14 lived here while the font is s.f(11), which scales: on a Mac window (and any
  // iPad wide enough to clamp the scale at 1.45) the text renders at ~16pt inside a 14pt line
  // box, and the tops of the glyphs are sliced off — "500Hz" and "100k" both showed it. The
  // portrait button next door has never had the fault because it sets no lineHeight at all.
  // ★ A length that must track fontSize cannot be a constant when fontSize is not one.
  lsTxt:    { letterSpacing: 0.5, textAlign: 'center', paddingHorizontal: 4 },
  clock:    { letterSpacing: 1, marginTop: 3, textAlign: 'center' },
  recRow:   { flexDirection: 'row', alignItems: 'center', justifyContent: 'center', gap: 3, marginTop: 1 },
  recDot:   { width: 5, height: 5, borderRadius: 2.5 },   // colour: ct.recRed
  recTime:  { letterSpacing: 1 },
});

/**
 * ★★ ROTATION ONLY: THE CONTROLS DROP OFF THE SCREEN AND SLIDE BACK UP COMPLETE (Stuart, 2026-10-11: "for rotation only
 * not resizing the controls drop off the screen and pop up when moved"). Android turns at once and shows the bar being
 * rebuilt in its new shape; here, the moment the window's width and height SWAP (a rotation — a resize, a Mac window, a
 * fold opening never swaps them), the bar is moved below the screen, rebuilds there, and once it has laid out and had
 * SLIDE_BUILD_MS to draw it slides up (SLIDE_UP_MS, native driver). Capped: it is never away longer than SLIDE_MAX_MS.
 * Anything else — every resize — is untouched.
 */
/* ★ SLIDE_MIN_MS (Stuart, the Moto: "the iOS style rotation hiding works best just extend the time"): never back before
 *  the REST of the screen — the band plan, the waterfall — has found its new size, ~0.6 s on the G35. */
/* ★★ …AND NOT UNTIL THE JS THREAD IS FREE (Stuart, the Moto: "the drums work when rotated but the buttons for settings
 *  etc dont … they take a while to start working after rotation"). The drums are gestures on the UI thread; the keys
 *  are Pressables on the JS thread, which is still rebuilding the screen after a turn — a press waits in its queue.
 *  So the bar comes back only when a SLIDE_PROBE_MS timer fires on time (late by < SLIDE_LAG_MS = the thread is idle),
 *  capped at SLIDE_MAX_MS. When the keys can be seen, they can be pressed. */
const SLIDE_OFF = 600, SLIDE_BUILD_MS = 150, SLIDE_MIN_MS = 600, SLIDE_MAX_MS = 1500, SLIDE_UP_MS = 220;
const SLIDE_PROBE_MS = 40, SLIDE_LAG_MS = 25;
function useRotateSlide(W: number, H: number, onSettled?: React.MutableRefObject<(() => void) | undefined>) {
  const slide = rotSlide;   // ★ shared with the station strip (services/rotateReveal), so the two move together
  /* ★★ DECIDED IN THE RENDER, NOT AFTER IT (the tab, 20:02: "dropping off the screen is the issue"): moving the bar
   *  away in an effect let the first half-built frame of the new shape reach the screen before it went. The render that
   *  carries the swapped size already knows — it draws the bar invisible (a plain opacity, beside the native-driven
   *  slide), so no frame of the rebuild is ever seen. */
  const prev = useRef({ W, H });
  const away = useRef(false);
  const sliding = useRef(false);   // between the reveal and the slide landing — the deck is not where it will be
  const awayAt = useRef(0);
  const p = prev.current;
  if (p.W !== W || p.H !== H) {
    if (isRotation(p, W, H)) { away.current = true; awayAt.current = Date.now(); }
    prev.current = { W, H };
  }
  const [, show] = useReducer((n: number) => n + 1, 0);
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const cap = useRef<ReturnType<typeof setTimeout> | null>(null);
  const reveal = useCallback((force?: boolean) => {
    if (!away.current) return;
    const wait = SLIDE_MIN_MS - (Date.now() - awayAt.current);
    if (wait > 0 && !force) { if (timer.current) clearTimeout(timer.current); timer.current = setTimeout(reveal, wait); return; }
    if (!force) {
      // Is the JS thread free? A short timer that fires on time says so; a late one means the rebuild is still running.
      const t0 = Date.now();
      if (timer.current) clearTimeout(timer.current);
      timer.current = setTimeout(() => {
        if (Date.now() - t0 - SLIDE_PROBE_MS < SLIDE_LAG_MS) reveal(true); else reveal();
      }, SLIDE_PROBE_MS);
      return;
    }
    if (timer.current) { clearTimeout(timer.current); timer.current = null; }
    if (cap.current) { clearTimeout(cap.current); cap.current = null; }
    slide.setValue(SLIDE_OFF);
    away.current = false;
    sliding.current = true;
    show();
    notifyRevealed();
    Animated.timing(slide, { toValue: 0, duration: SLIDE_UP_MS, easing: Easing.out(Easing.cubic), useNativeDriver: true })
      .start(() => { sliding.current = false; onSettled?.current?.(); });
  }, [slide, onSettled]);
  const awayNow = away.current;
  useLayoutEffect(() => {
    if (!awayNow) return;
    slide.setValue(SLIDE_OFF);
    if (cap.current) clearTimeout(cap.current);
    cap.current = setTimeout(() => reveal(true), SLIDE_MAX_MS);
  }, [awayNow, W, H, slide, reveal]);
  const onLayout = useCallback(() => {
    if (!away.current) return;
    if (timer.current) clearTimeout(timer.current);
    timer.current = setTimeout(() => reveal(), SLIDE_BUILD_MS);
  }, [reveal]);
  useEffect(() => () => { if (timer.current) clearTimeout(timer.current); if (cap.current) clearTimeout(cap.current); }, []);
  return { slide, onLayout, hidden: awayNow, sliding };
}

// ── Root ──────────────────────────────────────────────────────────────────────

function ControlsBar({
  reachToggle, measureKey,
  srvTzOffsetMin = null, srvTzAbbr = '', srvTzId = '',
  frequency, mode, step, connected, bottomInset,
  signalLevel, peakLevel, snrDb = 40, signalActive, meterBus, signalMode = 'snr',
  fmStereo = false, activeDecoder = null, dabOn = false, dabMeter = null, drmOn = false, drmMeter = null,
  onVfoDelta, onBwDelta, onMode, onStep, fineStep = null,
  onMenu, onChat, onAudio, audioAsRecord = false, onFreqTap, onModeTap,
  // ★ The audio chain's standing state — drawn only when ON, see DspBadges.
  dspNr = false, dspNb = false, dspAn = false, dspOnBroadcastFm = false,
  instanceHost = 'ubersdr',
  isRecording = false, recSeconds = 0, chatUnread = false,
  freqUnit = 'khz',
  onShare: onShareProp,
  chatShareDisabled = false,
  chatDisabled = false,
  singleDrum = false,
  vfoNoInertia = false,
  stepList,
  meterLabel,
  meterUnitOverride,
  gpuMeters = false,
  menuAsBack = false,
  freqFormat,
  vfoKeys = false,
  zoomKeys = false,
  onVfoStep,
  onZoomStep,
  onZoomSweep,
  vfoSweepRate,
  vfoMuxLabel,
  vfoHopStrip,
  vfoAB = null, onVfoSwap, vfoFine = null,
  onControlRects, onDrumAnchors, onDeckFrame, onDeckBox,
  /* ★★★ AND THE FIVE THE BARS NEED. They are declared in ControlsBarProps and were arriving from SDRScreen,
   *  but this destructure never took them — so `shared` could not pass them on, and my first attempt at that
   *  fix referenced names that were not in scope, which threw "Property 'readOnly' doesn't exist" and bounced
   *  the app to the server list (Stuart, 2026-09-20). Three layers each keep their own hand-written copy of
   *  the prop list; a name has to appear in ALL of them or it is either dead or fatal. */
  readOnly,
  sharedDial,
  storms,
  adminMode,
  airChannel = null,
  satDop = null,
  amSync: amSyncProp = null,
  amSyncFromStore = false,
  amSyncOff = false,
  tubeLayout = 'hf',
}: ControlsBarProps) {
  // ★★★ Entering a receiver is where the faceplate is really drawn: on trial from this first render
  //   (constants/faceplate.ts CRASH SAFETY) — a crash in the next few seconds brings the next launch up safe.
  useFaceplateOnTrial();
  // ★ Flashes when a captured region hands the keyboard back — see useRegionHandback.
  const handback = useRegionHandback();
  const handbackFlash = useRef(new Animated.Value(0)).current;
  useEffect(() => {
    if (!handback) return;                       // not on first mount, only on a real handback
    handbackFlash.setValue(1);
    Animated.timing(handbackFlash, { toValue: 0, duration: 450, useNativeDriver: true }).start();
  }, [handback, handbackFlash]);

  const { theme: t } = useTheme();
  const fpTheme = useFaceplate();
  const ct = fpTheme.chassis;
  /* ★★★ TRANSPARENCY EFFECTS OFF (default chassis): the island made opaque — no BlurView, no tint
   *  layer. Silver / black are already an opaque plate; OFF only takes their drop shadow (below). */
  const solidDeck = fpTheme.opaque && !ct.plate;
  const s = useUiScale();
  const deckSettled = useRef<(() => void) | undefined>(undefined);
  /* ★★★ A ROTATION IS THE WINDOW'S, NOT THE LAYOUT'S. useUiScale's W / H follow a UiWindowOverride (iPhone Duo,
   *  half-open: the deck laid out for its half), so turning the phone from half-open portrait to landscape was NOT a
   *  width / height swap here (669 x 447 → 951 x 669) while it was one for the window — the deck never went away and
   *  came back, so it never called notifyRevealed, and everything waiting on that (RotateFade: the decoder box; the
   *  station strip) stayed invisible. Stuart, open inner screen in landscape: "decoder box should be in landscape mode".
   *  The real window here, as RotateFade and the strip read it. With no override the two are the same numbers. */
  const win = useWindowDimensions();
  const rot = useRotateSlide(win.width, win.height, deckSettled);

  /* ★★ THE CHANNEL NAME IS THE READOUT ON THE RASTER (airband only — airChannel is null elsewhere). An
   *  8.33 kHz channel's name is not its frequency (118.010 tunes 118.0083 MHz), and the name is what a
   *  pilot, a controller and every frequency list quote, so it is what an aviation radio displays. The
   *  true frequency is not hidden: it rides in `chanTag`, small, above the unit. */
  const chanMain  = !!airChannel && freqUnit === 'mhz' && !freqFormat;
  const freqStr   = useMemo(() => chanMain ? airChannel!.name
    : freqFormat ? freqFormat(frequency) : formatHz(frequency, freqUnit),
    [frequency, freqUnit, freqFormat, chanMain, airChannel]);
  const airTag    = useMemo(() => {
    if (!airChannel) return null;
    // ★★ b103 (Stuart 12-07: every supplemental line in ONE 11-character size): the channel, or — when the channel name is
    //    the big readout — the TRUE frequency an 8.33 channel hides ("128.5917"), "25 kHz" on the 25 kHz raster.
    if (!chanMain) return `CH ${airChannel.name}`;
    return airChannel.spacing === 833 ? airChannel.trueText : '25 kHz';
  }, [airChannel, chanMain]);
  /* ★★ b101 THE SUPPLEMENTAL LINE (deckSupplement: sat > sync > air). The sync line is keyed on what it DRAWS, so a
   *  report that changes nothing on screen (q, the edges) does not re-render the deck. */
  /* ★★ 12-20 from the store (the SDR screen) the bar asks only whether the line is UP; SupplementTag follows the figure. */
  const syncMode  = isAmSync(String(mode));
  const syncUp    = useAmSyncSelect((s) => amSyncFromStore && !amSyncOff && syncSupplement(s, String(mode), syncMode) !== null);
  const syncSup   = amSyncFromStore ? null : syncSupplement(amSyncProp, String(mode), syncMode);
  const syncKey   = syncSup?.text ?? '';
  const supplement = useMemo<LiveSupplement | null>(() => deckSupplement({ sat: satDop,
      sync: syncUp ? { kind: 'sync', text: '', label: '', dim: false, live: String(mode) } as LiveSupplement : syncSup, airTag }),
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [satDop, syncUp, mode, syncKey, airTag]);
  /** The airband tag only while it holds the line (the digits' width rule reads it). */
  const chanTag   = supplement?.kind === 'air' ? airTag : null;
  const unit      = useMemo(() => freqUnitLabel(freqUnit),       [freqUnit]);
  /* The tubes read the NUMBER. On the airband raster the channel name IS the readout (see chanMain),
   * so the tubes show the name's digits; a custom format (the FM tuner screen) is MHz. */
  const readout   = useMemo<FreqReadout>(() => ({
    hz: chanMain ? Math.round(parseFloat(airChannel!.name) * 1e6) || frequency : frequency,
    unit: freqFormat ? 'mhz' : freqUnit,
    layout: tubeLayout,
  }), [chanMain, airChannel, frequency, freqFormat, freqUnit, tubeLayout]);
  // ★★ 12-11 fine engaged → FINE ↔ the fine step, through the step's own formatter (units match)
  const stepLabel = useFineAltLabel(useMemo(() => formatStep(step), [step]), fineStep ? formatStep(fineStep) : null);
  const snrText   = meterLabel ?? ''; // FM-DX static reading; live text comes from the bus + meterText()
  /* ★★★ THE READOUT'S UNIT, for the mode box AND the LED / analogue scales: the signal readout setting,
   *  or FM-DX's dBf (the tuner screen passes its own label and has no such setting). */
  const meterUnit = meterUnitOverride ?? meterUnitOf(signalMode, meterLabel !== undefined);
  const clock     = useClock(srvTzOffsetMin, srvTzAbbr, srvTzId);

  const cycleStep = useCallback(() => {
    const list = stepList ?? stepsForFreq(frequency);
    const idx = list.indexOf(step);
    onStep(list[(idx + 1) % list.length] ?? list[0]);
  }, [step, onStep, frequency, stepList]);

  // Parent supplies the deep-link share (instance URL + freq/mode/bw/zoom
  // params — tappable straight into the station); plain text is the fallback
  const handleShare = useCallback(async () => {
    if (onShareProp) { onShareProp(); return; }
    await Share.share({ message: `VibeSDR — ${freqStr} ${unit} ${mode.toUpperCase()} — ${instanceHost}` });
  }, [onShareProp, freqStr, unit, mode, instanceHost]);

  const hh = Math.floor(recSeconds / 3600);
  const mm = Math.floor((recSeconds % 3600) / 60);
  const ss = recSeconds % 60;
  const recTime = `${hh}:${String(mm).padStart(2,'0')}:${String(ss).padStart(2,'0')}`;

  // Bar padding scales with screen
  // ★ A metal plate (silver / black) takes the mockup's padding and 16 pt corners: 14 all round in
  //   portrait; landscape 10 top and bottom, 24 at the sides on silver so the screws clear the drums
  //   (§9), 12 on black. The default island keeps today's numbers.
  const plate   = ct.plate;
  /* ★★★ A TABLET HELD UPRIGHT TAKES THE LANDSCAPE BAR (Stuart, 2026-11-08, NickB's large Android tablet: "shouldnt it
   *  be landscape controls in portrait mode since it is wide enough for them and it would put the tune and zoom under
   *  the thumbs at the edges of the screen"). 600 pt across is wider than an SE held sideways (568), which the
   *  landscape bar already serves. Sized by the window's WIDTH (uprightBandScale), not the tablet's long side — at
   *  that size the frequency window and keys left the drums 47 pt on Nick's tablet, 2 pt on silver.
   *  ★★ LARGE TABLETS ONLY (Stuart, same day: "the samsung tab a9 that I have is too small for that to work and needs
   *     the portrait controls instead and the same for the iPad mini potentially"). UPRIGHT_BAND_MIN_W = 800 pt across:
   *     10" Android tablets (800 dp) and every full-size iPad (810–1024) take the band; the Tab A9 (601) and the iPad
   *     mini (744) keep the portrait deck.
   *  ★ By the window, not the device: a big tablet in split screen narrower than that gets the portrait deck.
   *  ★★ AND THE OWNER CHOOSES (CONTROL CUSTOMISATION · PORTRAIT CONTROLS WIDE / TALL, services/portraitScheme): the
   *     width only sets the default, and a choice is kept for the window width it was made at — split screen or a
   *     freeform window of another width gets its own best fit. */
  const scheme = usePortraitScheme(s.W);
  const band = !IS_TV && (s.isLandscape || (s.isTablet && scheme === 'wide'));
  const upright = band && s.isPortrait;
  const bandScale = useMemo(() => (upright ? uprightBandScale(s) : null), [upright, s]);
  const PAD_H   = !plate ? s.r(12) : band ? s.r(plate.screws ? 24 : 12) : s.r(14);
  const PAD_TOP = !plate ? s.r(8)  : band ? s.r(10) : s.r(14);
  const RADIUS  = !plate ? s.r(18) : s.r(plate.radius);

  /* ★★ THE OPAQUE DECK'S FRAME, for the waterfall (onDeckFrame). Measured after every layout and when the rotation
   *  slide lands; null while it is see-through, away, or sliding — the waterfall then draws everywhere, as before. */
  const deckRef = useRef<View | null>(null);
  const deckOpaque = !!plate || solidDeck;
  const deckAway = rot.hidden;
  const measureDeck = useCallback(() => {
    if (onDeckBox) deckRef.current?.measureInWindow((x, y, w, h) => onDeckBox(w > 0 && h > 0 ? { x, y, w, h } : null));
    if (!onDeckFrame) return;
    if (!deckOpaque || deckAway || rot.sliding.current) { onDeckFrame(null); return; }
    deckRef.current?.measureInWindow((x, y, w, h) => {
      onDeckFrame(w > 0 && h > 0 ? { x, y, w, h, r: RADIUS } : null);
    });
  }, [onDeckFrame, onDeckBox, deckOpaque, deckAway, RADIUS]);
  deckSettled.current = measureDeck;
  useEffect(() => { measureDeck(); }, [measureDeck]);
  /* ★★ RE-MEASURE WHEN THE DECK'S PARENT MOVES IT (Stuart, Duo folded landscape: "our avoidance has left a large black
   *  gap"). Lifting the deck clear of a camera moves its wrapper, not the deck inside it, so the deck's own onLayout
   *  never fires and the waterfall kept its hole where the deck USED to be — a black band under the lifted deck.
   *  The caller bumps `measureKey` whenever it moves the deck; one frame later the hole follows. */
  useEffect(() => {
    if (measureKey == null) return;
    const t = setTimeout(() => deckSettled.current?.(), 34);
    return () => clearTimeout(t);
  }, [measureKey]);
  useEffect(() => () => onDeckFrame?.(null), [onDeckFrame]);
  const onDeckLayout = useCallback(() => { rot.onLayout(); measureDeck(); }, [rot.onLayout, measureDeck]);

  // ★★ MAX-WIDTH CAP — the Mac app IS the iPad app, so on a Mac window (and
  // especially an ultrawide) the landscape bar's edge-to-edge thumb-reach
  // layout becomes four enormous near-empty buttons spanning the glass. The
  // web client fixes this with no detection at all: content-sized island,
  // capped and centred. Same trick here.
  // ★ Why no platform branch is needed: an iPad tops out at 1366 pt wide in
  // landscape (13" Pro), so a cap ABOVE that can only ever be hit by a Mac
  // window or a genuinely huge display — hand-held iPad ergonomics are
  // untouched by construction. Deliberately NOT pointer detection
  // (isiOSAppOnMac / GCMouse): both need native code, and with a Magic
  // Keyboard the screen is still touchable, so auto-narrowing would be a
  // guess about intent.
  // ★ Bonus of being WINDOW-driven rather than device-driven: an iPad pushed
  // onto an external display gets the same cap for free — no extra code.
  const MAX_BAR_W = 1400;

  /* ★ Broadcast FM, and DAB is not it (DAB borrows the WFM demod internally). See the badge note
   *  in `shared` below. */
  const bcastFm = !dabOn && String(mode).toLowerCase() === 'wfm' && !dspOnBroadcastFm;
  const shared = {
    freqStr, unit, chanTag, chanMain,
    // §5.1: compose the running decoder onto the demod — USB → USB: RTTY (wefax reads FAX); a standalone
    // OWRX digimode is its own mode (MESHCORE, not "MESHCORE: MESHCORE") — constants/modeBox.ts.
    modeLabel: composeModeLabel(String(mode), activeDecoder, dabOn),
    snrText, fmStereo,
    connected, signalActive, bus: meterBus, meterMode: meterUnit,
    signal: signalLevel, peak: peakLevel,
    stepLabel, onFreqTap, onModeTap,
    onStep: cycleStep, onChat, onMenu, onAudio, audioAsRecord, onShare: handleShare,
    /* ★★★ NOT ON BROADCAST FM — and computed HERE, once, not in each bar. Stuart, 2026-09-25:
     *  "the broadcast FM NB/NR dont need indicators in the control bar, the only ones that need it
     *  are the ones that make a much larger noticeable difference so the MW/HF etc NR/NB/AN."
     *  ★★ A BADGE EARNS ITS PLACE BY BEING SOMETIMES ABSENT. On WFM these treatments are on by
     *  default for everyone and do something subtle, so a permanently-lit badge carries no
     *  information and is noise at the end of a dense row. On MW and HF the same treatments are a
     *  large, audible choice the listener made — that is worth reporting. The earlier fix made the
     *  badges read the RIGHT controls; this one asks whether they should be drawn at all.
     *  ★ Narrow FM keeps them: a weak-signal mode like the rest, not a broadcast one.
     *  ★★★ IN THE PARENT BECAUSE THIS FILE HAS THE SCAR: sharedDial was handled in PortraitBar and
     *  not in its landscape twin, and landscape THREW and bounced the app back to the server list.
     *  One computation, spread to both, cannot drift. */
    /* ★★★ 12-12 …EXCEPT NR, which the SCREEN decides: on a VibeServer's broadcast FM the NR slider runs G — the listener's
     *  own large choice, badged on the web since c3531afdb (SDRScreen passes dspNr only where that is so). */
    dspNr, dspNb: dspNb && !bcastFm, dspAn: dspAn && !bcastFm,
    onVfoDelta, onBwDelta,
    clock, isRecording, recTime, chatUnread,
    csDisabled: chatShareDisabled,
    chatOff: chatShareDisabled || chatDisabled,
    singleDrum, menuAsBack, vfoNoInertia,
    vfoKeys, zoomKeys, onVfoStep, onZoomStep, onZoomSweep, vfoSweepRate, vfoMuxLabel, vfoHopStrip, vfoAB, onVfoSwap, vfoFine, onControlRects, onDrumAnchors,
    /* ★★★ FIVE PROPS THE BARS DESTRUCTURE AND NEVER RECEIVED (Stuart, 2026-09-20: "no shared dial notification
     *  above the frequency"). ControlsBar took them, the bars declared them, and NOTHING carried them across
     *  this object — so `sharedDial` was undefined in both bars and the shared-tuner banner could not draw on
     *  any phone, tablet or Mac. The web client showed it because it has its own code; the app's box has been
     *  dead since the day it was added, and in landscape it did not merely fail, it THREW (see LandscapeBar).
     *  ★★ The same silence covers the bar's session clock, the lightning badge, read-only and admin: the props
     *     exist, are typed `any`, and go nowhere. A prop list written twice is a fact stored twice. */
    readOnly, sharedDial, storms, adminMode,
    /** iPhone Duo front screen: the REACH key between the drums (PortraitBar only); undefined everywhere else. */
    reachToggle: band ? undefined : reachToggle,
    /** The plate's padding and corner, for the panels that run to its edge (black's gloss panel). */
    plateInset: { top: PAD_TOP, h: PAD_H, radius: RADIUS },
  };

  return (
    <Animated.View ref={deckRef as any} onLayout={onDeckLayout} collapsable={false} style={[
      { transform: [{ translateY: rot.slide }], opacity: rot.hidden ? 0 : 1 },
      root.bar,
      {
        paddingTop: PAD_TOP,
        paddingHorizontal: PAD_H,
        paddingBottom: Math.max(bottomInset, s.r(10)),
        borderRadius: RADIUS,
        maxWidth: MAX_BAR_W,
        // ★ Opaque from the first frame on a metal plate — the plate's base colour until the
        //   texture has decoded, never a see-through gap over the waterfall.
        ...(plate ? { backgroundColor: plate.base } : null),
        // ★★★ Transparency OFF: today's tint composited over black, alpha 1.0 EXACTLY, on THIS view
        //   rather than a fill child (one layer, not three). And no drop shadow on ANY chassis: a
        //   12 pt blurred shadow over the live spectrum is exactly the blend OFF exists to remove —
        //   and on the glass island, which has no background of its own, iOS could not even
        //   precompute its path (RN only does for an own background > 0.999 alpha,
        //   RCTViewComponentView "Stage 1. Shadow Path"), so it was drawn per pixel, offscreen.
        ...(solidDeck ? { backgroundColor: ct.deckSolid } : null),
        ...(fpTheme.opaque ? NO_DROP_SHADOW : null),
        alignSelf: 'center',
        width: '100%',
      },
    ]}>
      {/* ★★ THE TINT IS THE SAME ON BOTH PLATFORMS — only BlurView differs, so only BlurView is
          adjusted. On iOS it is a real UIVisualEffect and at 80 it stacked with the tint into a
          near-opaque slab; Android's is far weaker, which is why identical code showed the
          waterfall through the island on the Moto and blanked it on the iPhone.
          ★ ANDROID IS THE TARGET, NOT THE THING TO CHANGE (Stuart, 2026-07-28): "android cannot
          get any clearer… iOS just needs to get to android level". Hence iOS-only. */}
      {plate ? (
        /* ★★ SILVER / BLACK ARE OPAQUE METAL: no BlurView behind them (§3.4) — the blur was the
           expensive part of the glass deck on iOS. The plate is one cached Skia layer. */
        <ChassisPlate plate={plate} radius={RADIUS} />
      ) : solidDeck ? (
        /* Transparency OFF: the root's own background is the tint (above); only the ring stays, at
           its colour over black, so the island's edge reads exactly as it did on a dark band. */
        <View style={[root.border, { borderRadius: RADIUS, borderColor: ct.barBorderSolid }]}
              pointerEvents="none" />
      ) : (<>
        <BlurView intensity={Platform.OS === 'ios' ? 35 : 80} tint="dark" style={StyleSheet.absoluteFill} />
        {/* Tinted overlay — semi-transparent so blur shows; NOT fully opaque */}
        <View style={[StyleSheet.absoluteFill, root.tint, { backgroundColor: Platform.OS === 'android' ? androidGlass(ct.deckTint, 0.82) : ct.deckTint, borderRadius: RADIUS }]}
              pointerEvents="none" />
        {/* Border ring */}
        <View style={[root.border, { borderRadius: RADIUS, borderColor: ct.barBorder }]}
              pointerEvents="none" />
      </>)}
      {/* ★★★ APPLE TV USES THE PORTRAIT CLUSTER, on a 16:9 screen (Stuart, 2026-08-04).
          Not a cosmetic choice — it is the one that matches the remote. Portrait STACKS the
          sections, so the four buttons sit one swipe DOWN from the frequency, on the same
          vertical axis the highlight already travels to reach the servers chip. Landscape FLANKS
          the frequency left and right, which turns a single directional move into horizontal
          hunting. It also puts the clock and status rows where they already belong, so this is a
          row DELETION (see PortraitBar) rather than a hand-built hybrid of the two layouts.
          See briefs/BRIEF-tvos-app.md §2. */}
      <FreqReadoutContext.Provider value={readout}>
      <SupplementContext.Provider value={supplement}>
      {/* ★ Only while DAB is on: a verdict that outlived the mode would describe a multiplex nobody is on. */}
      {/* ★★ V12 …and DRM's, in the same slots (one context: every meter slot already knows how to draw it) */}
      <ZoomLampOffContext.Provider value={!!dabOn}>
      <DabMeterContext.Provider value={dabOn ? (dabMeter ?? DAB_SEARCHING) : drmOn ? (drmMeter ?? DRM_SEARCHING) : null}>
      <GpuMetersContext.Provider value={NATIVE_METERS && gpuMeters}>
      {band
        ? <UiScaleOverride.Provider value={bandScale}><LandscapeBar {...shared} /></UiScaleOverride.Provider>
        : <PortraitBar  {...shared} />
      }
      </GpuMetersContext.Provider>
      </DabMeterContext.Provider>
      </ZoomLampOffContext.Provider>
      </SupplementContext.Provider>
      </FreqReadoutContext.Provider>
    </Animated.View>
  );
}

const root = StyleSheet.create({
  bar: {
    overflow: 'hidden',
    shadowColor: '#000',
    shadowOffset: { width: 0, height: -4 },
    shadowOpacity: 0.85,
    shadowRadius: 12,
    elevation: 12,
  },
  // Semi-transparent tint: waterfall colours show through but content is legible
  tint: {
    // colour: ct.deckTint
    inset: 1,              // keeps tint inside the border ring visually             // keeps tint inside the border ring visually
  },
  border: {
    ...StyleSheet.absoluteFill,
    borderWidth: 1,
  },
});

// Memo wall — clock/meters live in internal state or the bus, so screen
// renders with stable props skip this whole subtree.
export default React.memo(ControlsBar);
