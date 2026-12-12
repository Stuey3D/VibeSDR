import React, { useState, useMemo, useRef, useEffect } from 'react';
import { View, Text, StyleSheet, Platform, Pressable, type LayoutChangeEvent } from 'react-native';
import { Gesture, GestureDetector } from 'react-native-gesture-handler';
import Svg, { Defs, G, LinearGradient, Path, Rect, Stop, Circle, Line, Text as SvgText } from 'react-native-svg';
import type { ThemeTokens } from '../contexts/ThemeContext';
import { RDS_LOGO_PATHS } from './rdsLogoPaths';
import type { TefSrc } from '../utils/tefDial';
import { tefDialLayout, dialRowsFit, DIAL_MK, DIAL_GAP, DIAL_PITCH, type DialItem } from '../utils/tefDialLayout';
import { tefFootFit } from '../utils/tefBand';
import { barColour, barFloor, type TefBarMode, type TefDxShow } from '../utils/tefLook';

/* Vintage analogue tuning dial for the FM-DX tuner (v7, plan §2c) — and a VibeServer TEF's. Tap to tune, PINCH to zoom into
 * a clustered part of the band, PAN to scroll, double-tap for the whole band again.
 *
 * ★★★ 12-10 THE WEB'S TEF LAYOUT (tefband27 — feedback_tef_layout_canonical: THE layout for the TEF; Stuart 12-09: "APP TEF
 *     screen = the WEB layout"). Rule for rule the web's tefUi drawDial + lazy/tefDialLazy:
 *   • the MHz figures at the top, the scale line under them, the ticks hanging from it;
 *   • EVERY station name BELOW the scale from its frequency's marker, with a SOURCE icon (you · the server's · RDS · EiBi)
 *     and the DX Log's verdict on the same line — left half reading right, right half reading left, in rows by priority
 *     (saved → locals → names → bare PI → EiBi) that never overprint; what does not fit is counted in the footnote
 *     (tefDialLayout.ts, the pure placement);
 *   • a DX catch with no name is a POINTER on the scale in the DX colour, solid and glowing when fresh, fading to an
 *     outline with age; the TUNED station boxed in the needle colour, drawn over everything;
 *   • the VFO in the waterfall's acrylic: panels across the receiver's IF width easing toward the needle, a glowing needle;
 *   • on a VibeServer TEF with a DX Log, the BAND SNAPSHOT in its own framed strip at the foot, on the dial's axis — its
 *     boxed band label, the footnote, the LOCAL · DX · BOTH switch and the one-line key (with its two pointers) inside it,
 *     every line on a black halo. Without a strip (AM, FM-DX) the band label sits at the dial's foot.
 * ★ How it looks is the LISTENER's (tefLook.ts): dial / station / DX / bar colours and the bar mode come in as props.
 */

export interface DialStation {
  freqHz: number;
  name:   string;
  /** When this name was last confirmed by an RDS decode (ms).
   *  ★ Drives 30-day expiry: a Sporadic-E catch heard once and never again
   *  should give its slot back, because a dial cluttered with one-off openings
   *  claims the band is busier than it really is.
   *  Optional only for entries written before the field existed — the loader
   *  stamps those, so nothing in storage stays undated. */
  lastHeard?: number;
  /** RDS Programme Identification. A DIFFERENT broadcaster on a frequency is a
   *  replacement, not a rename, and only the PI can tell the two apart. */
  pi?:    string;
  /** ★ 12-10 the server's list only: the owner saved it (true) or the server learnt it from RDS (false) — the dial's icon */
  manual?: boolean;
  /** ★ 12-10 where the name came from, when the list knows (the dial's source icon) */
  src?: TefSrc;
}

/** A station unheard for this long gives up its slot. Matches the rule
 *  VibeServer's RDS bookmarks already use — one behaviour for "what this aerial
 *  can hear", however it was learned. */
export const DIAL_EXPIRY_MS = 30 * 24 * 3600_000;
/** Keep the dial bounded: 300 entries ≈ 12 KB, which is what makes per-server
 *  iCloud sync fit inside the key-value store's 1 MB. */
export const DIAL_MAX = 300;

// Match the VFO drum's LED palette: green digits (hue 120), warm red needle (hue 4), on a near-black face.
const GREEN_DEF  = '0,230,0';
const RED_RGB    = '245,50,30';
const FACE       = '#070806';
/** The dial's foot line (band label · footnote · key) — the web's FOOT. */
const FOOT = 26;
const NUM_Y = 26, SCALE_Y = 34;
/** The names' face: narrow, so more fit (the web's 'Avenir Next Condensed', …). ★ 12-11 THINNER: DemiBold + fontWeight '600'
 *  on top read heavy and blurred on the Mac at 2–3 ft (Stuart: "the web client reads a lot clearer") — Medium names,
 *  Regular tags, and no synthetic weight over a named face. */
const FACE_FONT = Platform.select({ ios: 'AvenirNextCondensed-Medium', android: 'sans-serif-condensed', default: undefined });
const TAG_FONT = Platform.select({ ios: 'AvenirNextCondensed-Regular', android: 'sans-serif-condensed', default: undefined });
/** RN cannot measure text before it is drawn: a slightly generous per-character width for the condensed face, so the
 *  rows never overprint (a little extra room is the safe side). */
const measureName = (t: string) => t.length * 6.6 + 2;
const measureTag = (t: string) => t.length * 5.4 + 2;
const measureSmall = (t: string) => t.length * 6.7;

interface Props {
  freqHz:  number;
  loHz:    number;
  hiHz:    number;
  /** The names to draw (tefDial.ts / TunerScreen) — name, DX Log tag, source. */
  items:   DialItem[];
  onTune:  (hz: number) => void;
  theme:   ThemeTokens;
  height?: number;
  /** Controlled zoom/pan window (so the zoom drum can drive it too). */
  view:         { lo: number; hi: number };
  onViewChange: (v: { lo: number; hi: number }) => void;
  /** ★ The faceplate's display colour ('r,g,b') — the scale and names take it when the listener has chosen none. */
  ink?: string;
  /** Kept for the callers' big-window path (fmdxLayout); the web's fixed sizes are drawn at every size. */
  scale?: number;
  /** ★★ MW / SW (GitHub discussion #80): the narrowest zoom (default 2 MHz, FM's) and the scale in kHz on MW. */
  minSpan?: number;
  matchHz?: number;
  khz?: boolean;
  /** ★★ the band snapshot (src/utils/tefBand.ts): a bar per channel, drawn in its own strip at the foot. */
  bars?: Array<{ hz: number; dbf: number; frac: number; live: boolean; stale: boolean; edge?: number }>;
  /** the channel step the bars stand on (their width) */
  barStepHz?: number;
  barRgb?: string;
  barMode?: TefBarMode;
  /** the palette LUT for barMode 'pal' (256 × RGBA) */
  barLut?: Uint8Array | null;
  /** the snapshot's footnote ("Spectrum snapshot from the DX scan 12 min ago") */
  foot?: string | null;
  /** the DX Log's word for the corner: the key "(L) local · …" once ready, "DX Log learning · ready in 21 h" before */
  dxStatus?: string;
  dxShow?: TefDxShow;
  onDxShow?: (v: TefDxShow) => void;
  /** ★ the listener's colours ('r,g,b'); absent = the ink */
  dialRgb?: string;
  stnRgb?: string;
  dxRgb?: string;
  /** ★★ 12-12 the VFO — needle, IF panels, the tuned station's box ('r,g,b'); absent = the dial's own red */
  needleRgb?: string;
  /** the band's name for the boxed label: FM · OIRT · MW · SW · LW */
  bandLabel?: string;
  /** the receiver's IF width (kHz) — the VFO's panels; absent = the needle alone */
  bwKhz?: number;
  /** the rows the names want (the screen grows the dial to them — never shrinks it) */
  onWantRows?: (rows: number) => void;
}

const MIN_SPAN = 2_000_000;   // max zoom-in = 2 MHz visible

function FmdxDial({ freqHz, loHz, hiHz, items, onTune, theme, height = 158, view, onViewChange, ink,
                   minSpan = MIN_SPAN, khz = false, bars, barStepHz = 100_000, barRgb = '58,159,216', barMode = '', barLut = null,
                   foot, dxStatus = '', dxShow = 'both', onDxShow, dialRgb, stnRgb, dxRgb, needleRgb, bandLabel = 'FM', bwKhz, onWantRows }: Props) {
  const [w, setW] = useState(0);
  const onLayout = (e: LayoutChangeEvent) => setW(e.nativeEvent.layout.width);
  const fullSpan = Math.max(1, hiHz - loHz);
  const t = theme;
  const inkRgb = dialRgb ?? ink ?? GREEN_DEF;
  const stn = stnRgb ?? ink ?? GREEN_DEF;
  const dx = dxRgb ?? stn;
  const vfoRgb = needleRgb ?? RED_RGB;
  const NEEDLE = `rgb(${vfoRgb})`;
  const INK = `rgb(${inkRgb})`, DIM = `rgba(${inkRgb},0.35)`;

  // Controlled zoom/pan window. viewRef mirrors the prop so gesture callbacks read the live value without stale closures.
  const viewRef = useRef(view);
  viewRef.current = view;
  const startView = useRef(view);
  const vLo = view.lo, vHi = view.hi, vSpan = Math.max(1, vHi - vLo);
  const x = (hz: number) => ((hz - vLo) / vSpan) * w;

  const gesture = useMemo(() => {
    const clampWin = (lo: number, sp: number) => {
      let l = lo, h = lo + sp;
      if (l < loHz) { l = loHz; h = l + sp; }
      if (h > hiHz) { h = hiHz; l = h - sp; }
      return { lo: l, hi: h };
    };
    const pan = Gesture.Pan().runOnJS(true).activeOffsetX([-8, 8]).failOffsetY([-12, 12])
      .onBegin(() => { startView.current = viewRef.current; })
      .onUpdate((e) => {
        if (!w) return;
        const s = startView.current; const sp = s.hi - s.lo;
        onViewChange(clampWin(s.lo - (e.translationX / w) * sp, sp));
      });
    const pinch = Gesture.Pinch().runOnJS(true)
      .onBegin(() => { startView.current = viewRef.current; })
      .onUpdate((e) => {
        if (!w) return;
        const s = startView.current; const sp0 = s.hi - s.lo;
        const sp = Math.max(Math.min(minSpan, fullSpan), Math.min(fullSpan, sp0 / e.scale));
        const focalHz = s.lo + (Math.max(0, Math.min(w, e.focalX)) / w) * sp0;
        onViewChange(clampWin(focalHz - (e.focalX / w) * sp, sp));
      });
    const tap = Gesture.Tap().runOnJS(true).maxDistance(10).onEnd((e) => {
      if (!w) return;
      const v = viewRef.current;
      onTune(v.lo + (Math.max(0, Math.min(w, e.x)) / w) * (v.hi - v.lo));
    });
    const doubleTap = Gesture.Tap().runOnJS(true).numberOfTaps(2).onEnd(() => onViewChange({ lo: loHz, hi: hiHz }));
    return Gesture.Exclusive(doubleTap, Gesture.Race(tap, Gesture.Simultaneous(pan, pinch)));
  }, [w, loHz, hiHz, fullSpan, minSpan, onTune, onViewChange]);

  // ── the scale: label step so ≤ ~12 figures fit (2 MHz → … → 1 kHz on a zoomed AM dial) ──
  const ticks = useMemo(() => {
    if (!Number.isFinite(vLo) || !Number.isFinite(vHi) || vHi <= vLo) return { list: [] as { hz: number; major: boolean }[], labelStep: 1 };
    const span = vHi - vLo;
    const ladder = [1_000, 2_000, 5_000, 10_000, 20_000, 50_000, 100_000, 200_000, 500_000, 1_000_000, 2_000_000];
    let labelStep = 2_000_000;
    for (const s of ladder) { if (span / s <= Math.max(4, w / 90)) { labelStep = s; break; } }
    const minorStep = labelStep / 5;
    const start = Math.ceil(vLo / minorStep) * minorStep;
    const out: { hz: number; major: boolean }[] = [];
    for (let f = start; f <= vHi; f += minorStep) out.push({ hz: f, major: Math.abs(f / labelStep - Math.round(f / labelStep)) < 1e-6 });
    return { list: out, labelStep };
  }, [vLo, vHi, w]);

  // ── the strip (bars) and the names' room ──
  const strip = !!bars && bars.length > 0;
  const specTop = strip ? height - (height < 260 ? 80 : 100) : height;
  const namesBottom = strip ? specTop - 6 - 4 + 26 : height - 4;
  const fit = dialRowsFit(SCALE_Y, namesBottom, FOOT);
  const tunedKey = freqHz >= 30e6 ? Math.round(freqHz / 1e4) * 1e4 : Math.round(freqHz / 1e3) * 1e3;
  const keyShown = strip && dxStatus.startsWith('(L)');
  const layout = useMemo(() => (w ? tefDialLayout({
    items: items.filter((s) => s.hz >= vLo && s.hz <= vHi).sort((a, b) => a.hz - b.hz), x, w, tunedHz: tunedKey, fit, measureName, measureTag, dxShow, keyShown,
  }) : null), [items, w, vLo, vHi, tunedKey, fit, dxShow, keyShown]);   // eslint-disable-line react-hooks/exhaustive-deps
  const wantRows = layout?.wantRows ?? 0;
  useEffect(() => { if (wantRows > 0) onWantRows?.(wantRows); }, [wantRows]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── the VFO's acrylic: the drawn half-width eases toward the receiver's over ~1.5 s (AUTO moves it every reading) ──
  const vfoHalf = useRef({ hz: -1, at: 0 });
  const halfHz = bwKhz && bwKhz > 0 ? (bwKhz * 1e3) / 2 : 0;
  {
    const now = Date.now(), v = vfoHalf.current;
    v.hz = v.hz < 0 ? halfHz : v.hz + (halfHz - v.hz) * (1 - Math.exp(-Math.max(0, now - v.at) / 1500));
    v.at = now;
  }
  const needleX = w ? Math.round(x(freqHz)) + 0.5 : -1;

  // ── the bars' colours ──
  const barRgbArr = barRgb.split(',').map(Number) as [number, number, number];
  const floor = strip && barMode === 'snr' ? barFloor(bars!.map((b) => b.dbf)) : 0;
  const barW = Math.max(1, Math.min(14, (barStepHz / vSpan) * w * 0.6));

  // ── the foot: band label box · footnote (fitted) · switch + key ──
  const footY = strip ? specTop + 15 + 6 : height - 11;
  const labelW = Math.round(bandLabel.length * 12.4 + 12);
  const SW_W = 128;   // the LOCAL · DX · BOTH switch's width
  const kx = w - 8 - (keyShown ? SW_W + 10 : 0);
  const fx = 8 + labelW + 10;
  const footText = strip && foot ? tefFootFit(foot, layout?.hidden ?? 0, kx - 10 - fx, measureSmall) : '';
  const usedL = footText ? fx + measureSmall(footText) : 8 + labelW;
  const dxCorner = dxStatus && !keyShown && usedL + measureSmall(dxStatus) + 24 <= kx ? dxStatus : '';

  const halo = styles.halo;
  return (
    <View style={{ height }}>
    <GestureDetector gesture={gesture}>
      <View onLayout={onLayout} style={[styles.wrap, { height, backgroundColor: FACE, borderColor: t.barBorder }]}>
        {w > 0 && (
          <Svg width={w} height={height} style={StyleSheet.absoluteFill} pointerEvents="none">
            <Defs>
              <LinearGradient id="vfoL" x1="0" y1="0" x2="1" y2="0">
                <Stop offset="0" stopColor={NEEDLE} stopOpacity={0.03} /><Stop offset="0.15" stopColor={NEEDLE} stopOpacity={0.06} />
                <Stop offset="0.55" stopColor={NEEDLE} stopOpacity={0.14} /><Stop offset="1" stopColor={NEEDLE} stopOpacity={0.28} />
              </LinearGradient>
              <LinearGradient id="vfoR" x1="0" y1="0" x2="1" y2="0">
                <Stop offset="0" stopColor={NEEDLE} stopOpacity={0.28} /><Stop offset="0.45" stopColor={NEEDLE} stopOpacity={0.14} />
                <Stop offset="0.85" stopColor={NEEDLE} stopOpacity={0.06} /><Stop offset="1" stopColor={NEEDLE} stopOpacity={0.03} />
              </LinearGradient>
            </Defs>
            {/* the band snapshot's own framed strip */}
            {strip && (
              <G>
                <Rect x={1} y={specTop} width={w - 2} height={height - specTop - 1} fill="rgba(0,0,0,0.35)" />
                <Rect x={1.5} y={specTop + 0.5} width={w - 3} height={height - specTop - 2} fill="none" stroke="rgba(255,255,255,0.12)" strokeWidth={1} />
                {bars!.map((b) => {
                  const px = x(b.hz);
                  if (px < -barW || px > w + barW) return null;
                  const top = specTop + 22, base = height - 3, room = Math.max(1, base - top);
                  const bh = Math.max(1, b.frac * room);
                  const [r, g, bb] = barColour(barMode, b.dbf, b.frac, floor, barRgbArr, barLut);
                  const a = (b.live ? 1 : b.stale ? 0.3 : 0.8) * (b.edge ?? 1);
                  return <Rect key={`b${b.hz}`} x={Math.round(px - barW / 2)} y={base - bh} width={Math.max(1, Math.round(barW))} height={bh} fill={`rgba(${r},${g},${bb},${a})`} />;
                })}
              </G>
            )}
            {/* ticks hang from the scale line */}
            <Line x1={0} y1={SCALE_Y + 0.5} x2={w} y2={SCALE_Y + 0.5} stroke={DIM} strokeWidth={1} />
            {ticks.list.map(({ hz, major }) => {
              const px = Math.round(x(hz)) + 0.5;
              if (px < -2 || px > w + 2) return null;
              return <Line key={`t${hz}`} x1={px} y1={SCALE_Y} x2={px} y2={SCALE_Y + (major ? 14 : 7)} stroke={major ? INK : DIM} strokeWidth={1} />;
            })}
            {/* the VFO: panels across the IF width, then a glowing needle */}
            {needleX >= 0 && needleX <= w && (() => {
              const hpx = Math.max(4, vfoHalf.current.hz * (w / vSpan));
              const loX = needleX - hpx, hiX = needleX + hpx;
              const loC = Math.max(0, loX), hiC = Math.min(w, hiX);
              return (
                <G>
                  {halfHz > 0 && needleX > loC && <Rect x={loC} y={0} width={needleX - loC} height={height} fill="url(#vfoL)" />}
                  {halfHz > 0 && hiC > needleX && <Rect x={needleX} y={0} width={hiC - needleX} height={height} fill="url(#vfoR)" />}
                  {halfHz > 0 && [loX, hiX].filter((e) => e > 0 && e < w).map((e) => (
                    <Line key={`e${e}`} x1={Math.round(e) + 0.5} y1={0} x2={Math.round(e) + 0.5} y2={height} stroke={`rgba(${vfoRgb},0.35)`} strokeWidth={0.75} />
                  ))}
                  <Line x1={needleX} y1={0} x2={needleX} y2={height} stroke={`rgba(${vfoRgb},0.16)`} strokeWidth={7} />
                  <Line x1={needleX} y1={0} x2={needleX} y2={height} stroke={`rgba(${vfoRgb},0.35)`} strokeWidth={3.5} />
                  <Line x1={needleX} y1={0} x2={needleX} y2={height} stroke={NEEDLE} strokeWidth={1.25} />
                </G>
              );
            })()}
            {/* DX pointers: solid + glowing when fresh, the fill fading, then an outline that dims with age */}
            {layout?.pointers.map((p) => {
              const c = `rgb(${dx})`, y = SCALE_Y;
              const tri = `M${p.x - 4},${y - 8.5} L${p.x + 4},${y - 8.5} L${p.x},${y - 0.5} Z`;
              return (
                <G key={`p${p.hz}`}>
                  {p.glow && <Path d={tri} fill={c} opacity={0.35} stroke={c} strokeWidth={4} strokeLinejoin="round" />}
                  {p.fillA > 0 && <Path d={tri} fill={c} opacity={p.fillA} />}
                  <Path d={tri} fill="none" stroke={c} strokeWidth={1} opacity={p.lineA} />
                  <Rect x={p.x - 0.5} y={y} width={1} height={5} fill={c} opacity={p.lineA} />
                </G>
              );
            })}
            {/* markers, source icons and the tuned box (the names themselves are Text, below) */}
            {layout?.blocks.map((b) => {
              const y0 = SCALE_Y + 24 + b.row * DIAL_PITCH;
              const bh = b.lines.length * DIAL_PITCH + 1;
              return (
                <G key={`m${b.hz}`}>
                  {b.tuned && <Rect x={b.a - 2} y={y0 - 15} width={b.b - b.a + 4} height={bh + 4} fill="rgba(0,0,0,0.92)" />}
                  {b.tuned && <Rect x={b.a + 0.5} y={y0 - 12.5} width={b.b - b.a - 1} height={bh - 1} fill="none" stroke={NEEDLE} strokeWidth={1} />}
                  <Rect x={b.x - DIAL_MK / 2} y={y0 - 8} width={DIAL_MK} height={5} fill={b.tuned ? NEEDLE : `rgba(${inkRgb},0.75)`} />
                  {b.lines.map((l, j) => {
                    const cx = b.flip ? b.x - DIAL_MK / 2 - DIAL_GAP - 6 : b.x + DIAL_MK / 2 + DIAL_GAP + 5.5;
                    const col = b.tuned ? NEEDLE : `rgba(${l.dx ? dx : stn},0.8)`;
                    return <SrcIcon key={j} src={l.src} cx={cx} cy={y0 + j * DIAL_PITCH - 4.5} fill={col} />;
                  })}
                </G>
              );
            })}
            {/* the foot's band label, boxed */}
            <Rect x={8.5} y={footY - 18.5} width={labelW} height={24} rx={4} fill="rgba(0,0,0,0.55)" stroke={`rgba(${inkRgb},0.75)`} strokeWidth={1.5} />
            {keyShown && (() => {
              const ty = footY + 11, tx = kx + SW_W + 10 - measureSmall(KEY_LINE) - 8;
              const tri = (cx: number) => `M${cx - 4},${ty - 8.5} L${cx + 4},${ty - 8.5} L${cx},${ty - 0.5} Z`;
              return (
                <G>
                  <Path d={tri(tx - 12)} fill={`rgb(${dx})`} />
                  <Path d={tri(tx)} fill="none" stroke={`rgb(${dx})`} strokeWidth={1} opacity={0.45} />
                </G>
              );
            })()}
          </Svg>
        )}
        {/* the MHz / kHz figures, above the scale */}
        {w > 0 && ticks.list.map(({ hz, major }) => {
          if (!major) return null;
          const px = x(hz);
          if (px < -24 || px > w + 24) return null;
          const lab = khz || hz < 30e6 ? String(Math.round(hz / 1e3)) : (hz / 1e6).toFixed(ticks.labelStep < 1e6 ? (ticks.labelStep < 1e5 ? 2 : 1) : 0);
          return <Text key={`f${hz}`} style={[styles.fig, { left: px - 30, top: NUM_Y - 17, color: INK }, halo]}>{lab}</Text>;
        })}
        {/* the names: marker · icon · name (tag), mirrored in the right half.
            ★★ 12-11 the TUNED station's names are drawn LAST, on their own black, as the web's canvas does — before, its box
            was SVG under every Text, so a neighbour's name printed straight over it (Stuart: "the current station in the
            dial isn't clear like it is on the web browser"). */}
        {layout && [...layout.blocks.filter((b) => !b.tuned), ...layout.blocks.filter((b) => b.tuned)].map((b) => b.lines.map((l, j) => {
          const y0 = SCALE_Y + 24 + b.row * DIAL_PITCH + j * DIAL_PITCH;
          const col = b.tuned ? NEEDLE : `rgba(${l.dx ? dx : stn},0.92)`;
          const tagCol = b.tuned ? NEEDLE : `rgba(${l.dx ? dx : stn},0.6)`;
          const pos = b.flip ? { right: w - (b.x - DIAL_MK / 2 - DIAL_GAP - 12) } : { left: b.x + DIAL_MK / 2 + DIAL_GAP + 12 };
          return (
            <Text key={`n${b.hz}-${j}`} numberOfLines={1} pointerEvents="none"
                  style={[styles.name, { top: y0 - 13, color: col, textAlign: b.flip ? 'right' : 'left' }, pos, halo,
                          b.tuned && { backgroundColor: 'rgba(0,0,0,0.92)' }]}>
              {l.name}{!!l.tag && <Text style={[styles.tag, { color: tagCol }]}>{l.tag}</Text>}
            </Text>
          );
        }))}
        {/* the foot: band · footnote · DX Log state */}
        <Text style={[styles.band, { top: footY - 17, left: 8, width: labelW, color: `rgba(${inkRgb},0.95)` }, halo]}>{bandLabel}</Text>
        {!!footText && <Text numberOfLines={1} style={[styles.small, { top: footY - 14, left: fx, color: `rgba(${inkRgb},0.85)` }, halo]}>{footText}</Text>}
        {!!dxCorner && <Text numberOfLines={1} style={[styles.small, { top: footY - 14, right: w - kx, color: `rgba(${inkRgb},0.85)` }, halo]}>{dxCorner}</Text>}
        {keyShown && <Text numberOfLines={1} style={[styles.small, { top: footY + 0, right: 8, color: `rgba(${inkRgb},0.85)` }, halo]}>{KEY_LINE}</Text>}
      </View>
    </GestureDetector>
    {/* ★ the LOCAL · DX · BOTH switch — OUTSIDE the dial's gestures, so a press never tunes */}
    {keyShown && !!onDxShow && w > 0 && (
      <View style={[styles.sw, { top: footY - 14, left: w - 8 - SW_W, width: SW_W }]}>
        {(['local', 'dx', 'both'] as const).map((k) => (
          <Pressable key={k} onPress={() => onDxShow(k)} hitSlop={{ top: 8, bottom: 8 }}
                     accessibilityRole="button" accessibilityState={{ selected: dxShow === k }}
                     accessibilityLabel={`Station names on the dial: ${k === 'local' ? 'locals only' : k === 'dx' ? 'DX catches only' : 'both'}`}
                     style={[styles.swKey, { borderColor: INK, opacity: dxShow === k ? 1 : 0.45 }, dxShow === k && styles.swOn]}>
            <Text style={[styles.swTxt, { color: INK }]}>{k === 'local' ? 'LOCAL' : k === 'dx' ? 'DX' : 'BOTH'}</Text>
          </Pressable>
        ))}
      </View>
    )}
    </View>
  );
}
const KEY_LINE = 'DX: No RDS, fades with age, Log only after 24 h';

/** ★ 12-08 the name's SOURCE as a 9 pt mark (the web's srcIcon): YOU (head and shoulders), the SERVER's (the VibeServer
 *  node V), RDS (the RDS mark's loop — heard on air), EiBi (a circled E). */
const LOOP = RDS_LOGO_PATHS[0][0];
const LOOP_K = 7 / 260.34;
function SrcIcon({ src, cx, cy, fill }: { src?: string; cx: number; cy: number; fill: string }) {
  if (src === 'user') return (
    <G>
      <Circle cx={cx} cy={cy - 2.2} r={2} fill={fill} />
      <Path d={`M${cx - 4},${cy + 4.3} Q${cx - 4},${cy + 0.6} ${cx},${cy + 0.6} Q${cx + 4},${cy + 0.6} ${cx + 4},${cy + 4.3} Z`} fill={fill} />
    </G>
  );
  if (src === 'server') {
    const p = [[cx - 3.6, cy - 2.8], [cx + 3.6, cy - 2.8], [cx, cy + 3.6]];
    return (
      <G>
        <Path d={`M${p[0][0]},${p[0][1]} L${p[1][0]},${p[1][1]} L${p[2][0]},${p[2][1]} Z`} fill="none" stroke={fill} strokeWidth={1} />
        {p.map(([a, b], i) => <Circle key={i} cx={a} cy={b} r={1.6} fill={fill} />)}
      </G>
    );
  }
  if (src === 'rds') return (
    <G transform={`translate(${cx - (415.47 * LOOP_K) / 2},${cy - 3.5}) scale(${LOOP_K}) translate(-102.66,-149.84)`}>
      <Path d={LOOP} fill={fill} />
    </G>
  );
  if (src === 'eibi') return (
    <G>
      <Circle cx={cx} cy={cy} r={4.3} fill="none" stroke={fill} strokeWidth={1.1} />
      <SvgText x={cx} y={cy + 2.6} fontSize={7} fontWeight="800" fill={fill} textAnchor="middle">E</SvgText>
    </G>
  );
  return <Rect x={cx - 2.5} y={cy - 3} width={5} height={5} fill={fill} />;
}

const styles = StyleSheet.create({
  wrap: { borderRadius: 14, borderWidth: 1, overflow: 'hidden' },
  fig: { position: 'absolute', width: 60, textAlign: 'center', fontSize: 17, fontWeight: '700', fontVariant: ['tabular-nums'] },
  name: { position: 'absolute', fontSize: 13, fontFamily: FACE_FONT, fontWeight: Platform.OS === 'ios' ? 'normal' : '500' },
  tag: { fontSize: 11, fontFamily: TAG_FONT, fontWeight: Platform.OS === 'ios' ? 'normal' : '400' },
  band: { position: 'absolute', textAlign: 'center', fontSize: 20, fontWeight: '700', lineHeight: 24 },
  small: { position: 'absolute', fontSize: 11 },
  // ★ the web's halo: every line of small print on solid black, legible over the brightest bar
  halo: { textShadowColor: 'rgba(0,0,0,0.95)', textShadowOffset: { width: 1, height: 1 }, textShadowRadius: 3 },
  sw: { position: 'absolute', flexDirection: 'row', gap: 2, justifyContent: 'flex-end' },
  swKey: { borderWidth: 1, borderRadius: 3, paddingHorizontal: 6, paddingVertical: 1 },
  swOn: { backgroundColor: 'rgba(255,255,255,0.08)' },
  swTxt: { fontSize: 10, fontWeight: '600', letterSpacing: 0.6 },
});

export default React.memo(FmdxDial);
