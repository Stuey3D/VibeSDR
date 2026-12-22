/**
 * ★★★ 12-17 THE LIVE READOUTS ON THE GPU — typed wrappers for the native views in
 * modules/vibe-spectrum/VibeGpuMeters.mm. They read the native meter core's board (meter_state.h) themselves, once per
 * display frame, and move with the same ballistics as LedVu / EdgeMeter / SignalCanvas / the mode box (meter_ballistics.h,
 * proven against the TS by scripts/test_meter_ballistics.ts). JS sets these props only when the user changes a look —
 * never per spectrum frame.
 *
 * iOS only (iPhone, iPad, the Mac app). Elsewhere — and in a binary built before the views existed — the components
 * render null and `GPU_METERS_OK` is false, so the caller keeps its JS meter.
 *
 * Colours are CSS strings ('#rrggbb', '#rgb', '#rrggbbaa', 'rgb()', 'rgba()'), straight from the faceplate tokens.
 */
import React from 'react';
import { useScreenCovered } from '../../hooks/useScreenCovered';
import { Platform, UIManager, requireNativeComponent, type NativeSyntheticEvent, type StyleProp, type ViewStyle } from 'react-native';

function hasView(name: string): boolean {
  // ★ 12-18 Android too: VibeGpuMeters.kt + cpp/spectrum/gles_meters.cpp (registered only where OpenGL ES 3.0 is)
  if (Platform.OS !== 'ios' && Platform.OS !== 'android') return false;
  try { return !!(UIManager as unknown as { hasViewManagerConfig?: (n: string) => boolean }).hasViewManagerConfig?.(name); }
  catch { return false; }
}

/** True when this binary has the GPU meter views (iOS, built after 12-17). */
export const GPU_METERS_OK = hasView('VibeGpuMeter') && hasView('VibeGpuReadout');

export type GpuMeterKind = 'bar' | 'vu' | 'edge';

export type GpuMeterProps = {
  /** 'bar' = SignalCanvas's gradient bar; 'vu' = LedVu's ten LEDs (the canvas only; the S1…+60 labels stay RN Text);
   *  'edge' = EdgeMeter's moving layer — needle, peak needle, squelch hand, glass, lamp dim — laid OVER its SVG card. */
  kind: GpuMeterKind;
  style?: StyleProp<ViewStyle>;
  /** bar: chassis.meterTrack — the unlit track. */
  meterTrack?: string;
  /** bar: chassis.meterZones — the five zone colours [red, orange, amber, green, overload] (sigBar.ts). */
  meterZones?: string[];
  /** bar: chassis.peakLine — the 2 pt peak-hold tick. */
  peakLine?: string;
  /** bar: chassis.sqlLine — the squelch threshold line. */
  sqlLine?: string;
  /** bar: chassis.sqlHalo — the 4 pt halo behind the squelch line. */
  sqlHalo?: string;
  /** vu: LedVu's horizontal padding (pt; default 7). */
  padX?: number;
  /** vu: space above the LEDs (pt; default 6). The view's height should be padTop + ledH + 7. */
  padTop?: number;
  /** vu: LED height (pt; default 13). */
  ledH?: number;
  /** vu: gap between LEDs (pt; default 4). */
  gap?: number;
  /** vu: the "Steady LEDs" setting (σ ignored: a crisp edge). */
  steadyLeds?: boolean;
  /** edge: Reduce Motion — the needle and the lamp dim jump instead of springing. */
  reduceMotion?: boolean;
  /** The FRAME RATE setting (Hz); 0 / absent = the panel's own rate. Clamps the shared display link. */
  capHz?: number;
  /** Corner radius (pt) — EdgeMeter's window is 3. */
  cornerRadius?: number;
  /** Stop stepping and drawing (hidden panels). */
  paused?: boolean;
};

export type GpuReadoutField = 'reading' | 'rate' | 'nr';
export type GpuReadoutFace = 'hyper' | 'nixie' | 'dot' | 'seg';

export type GpuReadoutProps = {
  /** 'reading' = the mode box's level (S9+20 / 24dB / -73dBFS, SQL, OVER); 'rate' = the status row's "kb/s · fps";
   *  'nr' = the NR tag (from the board's nrBadge). */
  field: GpuReadoutField;
  /** The Display setting: Hyperlegible, Nixie, dot matrix (Doto cells) or 14-segment (DSEG14). */
  face: GpuReadoutFace;
  style?: StyleProp<ViewStyle>;
  /** reading: the mode box's rf (pt); rate / nr: the status display's size (sd.size). */
  fontSize?: number;
  /** reading (hyper / nixie): RN Text's lineHeight (rl). */
  lineHeight?: number;
  /** The text colour — deck.reading for the reading, sd.color / ct.linkRate for the rate. */
  color?: string;
  /** reading: SQL / OVER colour (deck.sqlClosed). */
  sqlColor?: string;
  /** The face's glow (deck.modeGlow / sd.glow); absent = none. */
  glow?: string;
  /** reading: the SQL / OVER glow (deck.sqlGlow); absent = none. */
  sqlGlow?: string;
  /** dot / seg: the unlit cells' colour — rgba(deck rgb, .10). */
  ghostColor?: string;
  /** reading: what the number is — 'snr' | 'smeter' | 'dbfs' | 'dbf' — picks the lit dB / F / S legends (seg) and the
   *  cell layout (dot). */
  unit?: 'snr' | 'smeter' | 'dbfs' | 'dbf';
  /** reading: no signal bar on this deck — the ADC overload shows as OVER here instead. */
  noBar?: boolean;
  /** rate: the default deck (9 pt system face, "23k/s · 10fps"); nr: the plain pm.dspTag pill. */
  statusDefault?: boolean;
  /** reading: a fixed text instead of the live reading (DAB's own text, set by JS when it changes). */
  staticText?: string;
  /** reading: shown when the board has no live meter (`active` false) — the SNR text the mode box falls back to. */
  fallbackText?: string;
  /** nr (plain pill): ct.dspTagText / dspTagBorder / dspTagBg. */
  tagText?: string;
  tagBorder?: string;
  tagBg?: string;
  capHz?: number;
  paused?: boolean;
  /** The drawn content's width (pt) — fires only when it changes, so the status row can size its slot. */
  onContentWidth?: (e: NativeSyntheticEvent<{ width: number }>) => void;
};

const NativeMeter = GPU_METERS_OK ? requireNativeComponent<GpuMeterProps & { pointerEvents?: 'none' }>('VibeGpuMeter') : null;
const NativeReadout = GPU_METERS_OK ? requireNativeComponent<GpuReadoutProps & { pointerEvents?: 'none' }>('VibeGpuReadout') : null;

/** A GPU meter — null off iOS / in an older binary (check GPU_METERS_OK and keep the JS meter then). */
/* ★★★ 12-21 COVERED = PAUSED. An opaque full-screen overlay (the map, recordings, About) hides every meter; nothing told the
 *  GPU meters, so they stepped and drew on under it — and on Android a meter is a TextureView, so each of its frames redrew
 *  the whole hidden radio screen (Moto G35, Air & Sea map open: the window under it 26 fps). The radio screen idles as if
 *  minimised (Stuart 12-21). The hook is called before the null check so the hook order never changes. */
export function GpuMeter(props: GpuMeterProps): React.ReactElement | null {
  const covered = useScreenCovered();
  if (!NativeMeter) return null;
  return <NativeMeter pointerEvents="none" {...props} paused={!!props.paused || covered} />;
}

/** A GPU readout — null off iOS / in an older binary. */
export function GpuReadout(props: GpuReadoutProps): React.ReactElement | null {
  const covered = useScreenCovered();
  if (!NativeReadout) return null;
  return <NativeReadout pointerEvents="none" {...props} paused={!!props.paused || covered} />;
}
