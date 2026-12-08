import React, { useState, useMemo, useRef } from 'react';
import { View, Text, StyleSheet, type LayoutChangeEvent } from 'react-native';
import { Gesture, GestureDetector } from 'react-native-gesture-handler';
import type { ThemeTokens } from '../contexts/ThemeContext';

// Vintage analogue tuning dial for the FM-DX tuner (v7, plan §2c). A horizontal
// FM-band scale with a moving needle at the current frequency and station-name
// labels at the frequencies where we've decoded RDS (client-learned map). Tap to
// tune, PINCH to zoom into a clustered part of the band, PAN to scroll, and
// double-tap to reset to the full band. No plugin required.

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
}

/** A station unheard for this long gives up its slot. Matches the rule
 *  VibeServer's RDS bookmarks already use — one behaviour for "what this aerial
 *  can hear", however it was learned. */
export const DIAL_EXPIRY_MS = 30 * 24 * 3600_000;
/** Keep the dial bounded: 300 entries ≈ 12 KB, which is what makes per-server
 *  iCloud sync fit inside the key-value store's 1 MB. */
export const DIAL_MAX = 300;

// Match the VFO drum's LED palette: green digits (hue 120), warm red needle
// (hue 4), on a near-black face.
const GREEN_DEF      = 'hsl(120,100%,45%)';
const GREEN_DIM_DEF  = 'hsla(120,100%,45%,0.28)';
const GREEN_SOFT_DEF = 'hsla(120,100%,55%,0.92)';
const RED        = 'hsl(4,95%,52%)';
const FACE       = '#070806';

interface Props {
  freqHz:  number;
  loHz:    number;
  hiHz:    number;
  stations: DialStation[];
  onTune:  (hz: number) => void;
  theme:   ThemeTokens;
  height?: number;
  /** Controlled zoom/pan window (so the zoom drum can drive it too). */
  view:         { lo: number; hi: number };
  onViewChange: (v: { lo: number; hi: number }) => void;
  /** ★ The faceplate's display colour as an rgb triplet ('70,150,255') — the scale, its ticks and the
   *  station names take it (Stuart, 2026-10-02: the FM-DX screen follows the colour scheme). Absent =
   *  today's phosphor green. The tuned station and the needle stay RED: the pointer of a real dial. */
  ink?: string;
  /** ★ Typography + geometry scale for a big window (fmdxLayout.ts — Stuart, 2026-10-04: the dial grows into
   *  the iPad/Mac's dead space). 1 = today's dial exactly; the gestures are untouched, only label sizes,
   *  tick lengths, row spacing and the label collision gap follow it. */
  scale?: number;
  /** ★★ MW / SW (GitHub discussion #80): the same dial on an AM band. The narrowest zoom (default 2 MHz, FM's);
   *  how near a name must be to count as the tuned station (default 60 kHz — on MW a channel is 9 kHz, so ~2.5 kHz);
   *  and the scale in kHz (the MW dial reads 600 · 900 · 1200, not 0.6 · 0.9 · 1.2). All default to the FM dial exactly. */
  minSpan?: number;
  matchHz?: number;
  khz?: boolean;
  /** ★★ 12-08 A VIBESERVER TEF's BAND SNAPSHOT (src/utils/tefBand.ts): a bar per FM channel from the DX Log's scan, drawn
   *  BEHIND the scale and names in its own colour (barRgb 'r,g,b'); the names then carry a dark shadow so the dial reads as
   *  a layer above the chart (Stuart 12-08). Absent = the dial exactly as before (FM-DX servers, AM, no DX Log). */
  bars?: Array<{ hz: number; frac: number; live: boolean; stale: boolean; edge?: number }>;   // ★ edge: tefBand.ts fade toward a cut-off end
  barRgb?: string;
}

const MIN_SPAN = 2_000_000;   // max zoom-in = 2 MHz visible

function FmdxDial({ freqHz, loHz, hiHz, stations, onTune, theme, height = 158, view, onViewChange, ink, scale = 1,
                   minSpan = MIN_SPAN, matchHz = 60_000, khz = false, bars, barRgb = '58,159,216' }: Props) {
  const k = scale > 0 ? scale : 1;
  const GREEN      = ink ? `rgba(${ink},1)`    : GREEN_DEF;
  const GREEN_DIM  = ink ? `rgba(${ink},0.28)` : GREEN_DIM_DEF;
  const GREEN_SOFT = ink ? `rgba(${ink},0.92)` : GREEN_SOFT_DEF;
  const [w, setW] = useState(0);
  const onLayout = (e: LayoutChangeEvent) => setW(e.nativeEvent.layout.width);
  const fullSpan = Math.max(1, hiHz - loHz);
  const t = theme;

  // Controlled zoom/pan window. viewRef mirrors the prop so gesture callbacks
  // read the live value without stale closures.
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

  // Scale sits at the TOP; station names cascade DOWN one side (vintage-radio
  // style). Rows step down below the MHz numbers.
  const SCALE_Y = Math.round(20 * k);
  const ROWS = useMemo(() => {
    const out: number[] = [];
    const step = Math.round(15 * k);
    for (let y = SCALE_Y + Math.round(24 * k); y <= height - Math.round(12 * k); y += step) out.push(y);
    return out;
  }, [height, k, SCALE_Y]);
  const LBL_W = Math.round(60 * k);       // station-name box (centred on its frequency)
  const MHZ_W = Math.round(32 * k);       // MHz label box

  // Which learned station are we tuned to (for the highlight)?
  const curKey = useMemo(() => {
    let best: number | null = null, bestD = matchHz;   // within ~60 kHz on FM (matchHz)
    for (const s of stations) { const d = Math.abs(s.freqHz - freqHz); if (d < bestD) { bestD = d; best = s.freqHz; } }
    return best != null ? `${best}` : null;
  }, [stations, freqHz, matchHz]);

  // Adaptive scale: pick the finest label step that keeps ≤ ~12 labels across
  // the visible span (2 MHz → 1 → 0.5 → 0.2 → 0.1 as you zoom in). Minor ticks
  // subdivide it. Integer Hz math avoids float drift.
  const ticks = useMemo(() => {
    if (!Number.isFinite(vLo) || !Number.isFinite(vHi) || vHi <= vLo) return { list: [] as { hz: number; major: boolean }[], labelStep: 1 };
    const span = vHi - vLo;
    // ★ The finer rungs only ever win on a span under ~1.2 MHz — an AM dial (MW / zoomed SW); FM's 2 MHz floor never reaches them.
    const ladder = [1_000, 2_000, 5_000, 10_000, 20_000, 50_000, 100_000, 200_000, 500_000, 1_000_000, 2_000_000];
    let labelStep = 2_000_000;
    for (const s of ladder) { if (span / s <= 12) { labelStep = s; break; } }
    const minorStep = labelStep >= 500_000 ? labelStep / 5 : labelStep / 2;
    const start = Math.ceil(vLo / minorStep) * minorStep;
    const out: { hz: number; major: boolean }[] = [];
    for (let f = start; f <= vHi; f += minorStep) {
      out.push({ hz: f, major: f % labelStep === 0 });
    }
    return { list: out, labelStep };
  }, [vLo, vHi]);

  // Every in-range station gets a tick (proof it was saved). NAME labels use
  // collision avoidance (two rows, min gap) so dense city bands stay readable —
  // the current station always wins a label; others fill remaining space.
  const { ticks: staTicks, labels } = useMemo(() => {
    const empty = { ticks: [] as { key: string; px: number }[], labels: [] as { key: string; px: number; name: string; top: number }[] };
    if (!w) return empty;
    const MIN_GAP = 46 * k;
    const inRange = [...stations].filter(s => s.freqHz >= vLo && s.freqHz <= vHi && s.name)
      .sort((a, b) => a.freqHz - b.freqHz);
    const ticks = inRange.map(s => ({ key: `${s.freqHz}`, px: x(s.freqHz) }));
    // Place the current station first so it's never dropped, then nearest-out.
    const ordered = [...inRange].sort((a, b) =>
      Math.abs(a.freqHz - freqHz) - Math.abs(b.freqHz - freqHz));
    const rowsX: number[][] = ROWS.map(() => []);
    const labels: { key: string; px: number; name: string; top: number }[] = [];
    for (const s of ordered) {
      const px = x(s.freqHz);
      let placed = -1;
      for (let r = 0; r < ROWS.length; r++) {
        if (rowsX[r].every(p => Math.abs(p - px) >= MIN_GAP)) { placed = r; break; }
      }
      if (placed < 0) continue;
      rowsX[placed].push(px);
      labels.push({ key: `${s.freqHz}`, px, name: s.name, top: ROWS[placed] });
    }
    return { ticks, labels };
  }, [stations, w, vLo, vHi, freqHz, ROWS, k]);

  const needleX = w ? x(freqHz) : 0;
  // ★ 12-08 with bars under it, the dial's text carries a dark shadow — it reads as the layer above the chart
  const shade = bars && bars.length ? styles.shade : null;

  return (
    <GestureDetector gesture={gesture}>
      <View
        onLayout={onLayout}
        style={[styles.wrap, { height, backgroundColor: FACE, borderColor: t.barBorder }]}
      >
        {/* ★★ 12-08 the band snapshot: FULL HEIGHT of the dial (Stuart: "a higher space to grow to really show the difference
            between say flex and heart"), from the bottom edge to the top — the layer UNDER the scale, names and needle */}
        {w > 0 && bars && bars.length > 0 && (() => {
          const top = Math.round(4 * k), room = Math.max(1, height - 2 - top);
          const bw = Math.max(1, Math.min(12, (100_000 / vSpan) * w * 0.6));
          return bars.map((b) => {
            const px = x(b.hz);
            if (px < -bw || px > w + bw) return null;
            const bh = Math.max(1, Math.round(b.frac * room));
            return <View key={`b${b.hz}`} pointerEvents="none" style={{ position: 'absolute', left: Math.round(px - bw / 2), width: Math.max(1, Math.round(bw)),
              top: height - 2 - bh, height: bh, backgroundColor: `rgba(${barRgb},${(b.live ? 0.95 : b.stale ? 0.22 : 0.6) * (b.edge ?? 1)})` }} />;
          });
        })()}

        {/* Baseline (near the top) */}
        <View style={[styles.baseline, { top: SCALE_Y, backgroundColor: GREEN_DIM }]} />

        {/* Ticks (point down from the scale) + MHz labels beneath */}
        {w > 0 && ticks.list.map(({ hz, major }) => {
          if (!Number.isFinite(hz)) return null;
          const px = x(hz);
          if (px < -18 || px > w + 18) return null;
          const mhz = hz / 1e6;
          // ★ FM exactly as before (whole MHz bare, else one place); kHz on the MW dial; a zoomed SW dial to its step.
          const dp = ticks.labelStep >= 100_000 ? 1 : ticks.labelStep >= 10_000 ? 2 : 3;
          const lbl = khz ? String(Math.round(hz / 1000)) : Number.isInteger(mhz) ? String(mhz) : mhz.toFixed(dp);
          return (
            <React.Fragment key={`m${hz}`}>
              <View style={{ position: 'absolute', left: px - 0.5, top: SCALE_Y, width: 1, height: Math.round((major ? 12 : 6) * k), backgroundColor: GREEN_DIM }} />
              {major && (
                <Text style={[styles.tickLbl, { left: px - MHZ_W / 2, width: MHZ_W, top: SCALE_Y + Math.round(13 * k), color: GREEN, fontFamily: t.font },
                  k !== 1 && { fontSize: Math.round(10 * k) }, shade]}>{lbl}</Text>
              )}
            </React.Fragment>
          );
        })}

        {/* A tick for every saved station, hanging off the scale */}
        {staTicks.map(({ key, px }) => (
          <View key={`t${key}`} style={{ position: 'absolute', left: px - 0.5, top: SCALE_Y - Math.round(6 * k), width: 1, height: Math.round(12 * k), backgroundColor: key === curKey ? RED : GREEN_SOFT }} />
        ))}

        {/* Station name labels — cascading down one side; tuned station in red */}
        {labels.map(({ key, px, name, top }) => (
          <Text
            key={`l${key}`}
            numberOfLines={1}
            style={[styles.staLbl, {
              left: px - LBL_W / 2, width: LBL_W, fontFamily: t.font, top, textAlign: 'center',
              ...(k !== 1 ? { fontSize: Math.round(9 * k) } : null),
              color: key === curKey ? RED : GREEN_SOFT,
              fontWeight: key === curKey ? 'bold' : 'normal',
            }, shade]}
          >{name}</Text>
        ))}

        {/* Current-frequency needle (warm red, matches the drum) */}
        {w > 0 && needleX >= 0 && needleX <= w && (
          <>
            {/* ★ Centred on needleX, like the arrow above it (it ran from needleX, so it sat 1 pt right of the arrow's tip). */}
            <View style={{ position: 'absolute', left: needleX - 1, top: 2, width: 2, height: height - 4, backgroundColor: RED }} />
            <View style={{ position: 'absolute', left: needleX - 5, top: 0, width: 0, height: 0, borderLeftWidth: 5, borderRightWidth: 5, borderTopWidth: 7, borderLeftColor: 'transparent', borderRightColor: 'transparent', borderTopColor: RED }} />
          </>
        )}
      </View>
    </GestureDetector>
  );
}

const styles = StyleSheet.create({
  wrap: { borderRadius: 14, borderWidth: 1, overflow: 'hidden' },
  baseline: { position: 'absolute', left: 0, right: 0, height: 1 },
  tickLbl: { position: 'absolute', width: 20, textAlign: 'center', fontSize: 10, fontWeight: 'bold' },
  staLbl: { position: 'absolute', fontSize: 9 },
  shade: { textShadowColor: 'rgba(0,0,0,0.95)', textShadowOffset: { width: 1, height: 1 }, textShadowRadius: 3 },
});

export default React.memo(FmdxDial);
