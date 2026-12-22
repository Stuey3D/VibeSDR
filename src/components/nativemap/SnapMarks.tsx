/**
 * SnapMarks.tsx — ★★★ 12-15 SNAP's marks on the native track map (Air & Sea, the DSC map): the latest position's GLOW (the
 * UberSDR HFDL map's 1.2 s breath) with its ground station's, the RINGS on arrival (×3, 1.4 s — adsblayer's RING_MS × RING_REPEATS,
 * the same rings the HFDL map draws), and the latest PILL at the foot. src/mapkit/mapSnap.ts decides; this draws.
 *
 * ★★ OWN COMPONENTS, OWN CLOCKS: the breath (a MapLibre fade flipped every 0.6 s) and the rings (15 Hz) re-render only these little sources — never the
 *    track map with its sources (which would hand MapLibre nothing new, but still re-render the whole tree each tick). The
 *    breath and the rings hold still while SNAP's camera flies (`flying()`): nothing changes on the map during a flight.
 */
import { useEffect, useMemo, useRef, useState } from 'react';
import { Platform, Pressable, StyleSheet, Text, View, UIManager, requireNativeComponent } from 'react-native';
import { Marker } from '@maplibre/maplibre-react-native';
import { Src, Lyr, useMapFps } from './mlSource';
import { SNAP_FOCUS_MS, snapAge, snapVia, SNAP_RING_MS, SNAP_RING_REPEATS, SNAP_HFDL_RGB, type SnapCand } from '../../mapkit/mapSnap';

const EMPTY: GeoJSON.FeatureCollection = { type: 'FeatureCollection', features: [] };
const MONO = Platform.select({ ios: 'Menlo', android: 'monospace', default: 'monospace' });

function pointsOf(c: SnapCand | null, a: number): GeoJSON.FeatureCollection {
  if (!c) return EMPTY;
  const rgb = c.rgb || SNAP_HFDL_RGB, f: GeoJSON.Feature[] = [
    { type: 'Feature', properties: { c: `rgba(${rgb},${a})` }, geometry: { type: 'Point', coordinates: [c.lon, c.lat] } }];
  if (c.kind === 'hfdl' && c.gs) f.push({ type: 'Feature', properties: { c: `rgba(${rgb},${a})`, gs: 1 }, geometry: { type: 'Point', coordinates: [c.gs.lon, c.gs.lat] } });
  return { type: 'FeatureCollection', features: f };
}

/** ★★★ 12-17 (night) THE GLOW AND RINGS ARE CORE ANIMATION (VibePulse.mm), WHERE THE APP HAS IT. Stuart's still map sat
 *  at 30–50 % CPU, +200 MB: a MapLibre paint transition makes MapLibre redraw the WHOLE map at the display rate, and the
 *  breath flipped one every 0.6 s for as long as a glow lived. The web's glow is an element over the map that the
 *  compositor fades; this is that, natively — a Marker (an annotation view the map places) holding a view whose layer the
 *  system animates on the GPU. Same look: radius 26 (30 on a station), blur 0.8, 0.35 ↔ 0.85 over 0.6 s each way; rings
 *  13 → 39 px, 0.8 → 0, SNAP_RING_MS − 34 ms, SNAP_RING_REPEATS times. No VibePulse (an older binary) →
 *  the MapLibre paint path below, as before. */
const hasView = (n: string) => { try { return !!(UIManager as unknown as { hasViewManagerConfig?: (x: string) => boolean }).hasViewManagerConfig?.(n); } catch { return false; } };
export const PULSE_OK = (Platform.OS === 'ios' || Platform.OS === 'android') && hasView('VibePulse');   // ★ 12-18 Android: VibePulse.kt
type PulseProps = { rgb: string; mode: 'glow' | 'rings'; radius?: number; seq?: number; ringMs?: number; repeats?: number; halfMs?: number; animate: boolean; fps?: number;
                    pointerEvents?: 'none'; style?: unknown };
const NativePulse = PULSE_OK ? requireNativeComponent<PulseProps>('VibePulse') : null;
const PULSE_BOX = 84;   // 2 × (39 + stroke) — the rings' reach
/** "rgba(r,g,b,a)" / "rgb(r,g,b)" → "r,g,b" */
function rgbOf(c: unknown): string {
  const m = /rgba?\(\s*([\d.]+)\s*,\s*([\d.]+)\s*,\s*([\d.]+)/.exec(String(c ?? ''));
  return m ? `${m[1]},${m[2]},${m[3]}` : SNAP_HFDL_RGB;
}
/** The glows over `fc`'s points (a `gs` point is a station: radius 30). */
export function PulseGlows(p: { fc: GeoJSON.FeatureCollection; animate: boolean; idp: string }) {
  const fps = useMapFps();   // ★★★ 12-21 the FRAME RATE setting is the limiter (mlSource.ts)
  if (!NativePulse) return null;
  return (<>{p.fc.features.map((f, i) => {
    const c = (f.geometry as GeoJSON.Point).coordinates, pr = (f.properties ?? {}) as { c?: string; gs?: number };
    return (<Marker key={`${p.idp}g${i}`} id={`${p.idp}g${i}`} lngLat={[c[0], c[1]]} anchor="center">
      <NativePulse pointerEvents="none" mode="glow" rgb={rgbOf(pr.c)} radius={pr.gs ? 30 : 26} halfMs={GLOW_HALF_MS} animate={p.animate} fps={fps} style={{ width: PULSE_BOX, height: PULSE_BOX }} />
    </Marker>);
  })}</>);
}
/** The rings over `fc`'s points — a new `seq` rings again (×repeats). */
export function PulseRings(p: { fc: GeoJSON.FeatureCollection | null; seq: number; animate: boolean; idp: string }) {
  const fps = useMapFps();   // ★★★ 12-21 the FRAME RATE setting is the limiter (mlSource.ts)
  if (!NativePulse || !p.fc) return null;
  return (<>{p.fc.features.map((f, i) => {
    const c = (f.geometry as GeoJSON.Point).coordinates, pr = (f.properties ?? {}) as { c?: string };
    return (<Marker key={`${p.idp}r${i}`} id={`${p.idp}r${i}`} lngLat={[c[0], c[1]]} anchor="center">
      <NativePulse pointerEvents="none" mode="rings" rgb={rgbOf(pr.c)} seq={p.seq} ringMs={SNAP_RING_MS - 34} repeats={SNAP_RING_REPEATS} animate={p.animate} fps={fps} style={{ width: PULSE_BOX, height: PULSE_BOX }} />
    </Marker>);
  })}</>);
}

/** ★★★ 12-17 THE BREATH IS MAPLIBRE'S FADE, NOT A JS CLOCK. It was a 10 Hz setInterval → a new circle-opacity every 100 ms
 *  through MapLibre RN (a React render + a style sent across the bridge each tick) — the prime suspect for the Mac app's
 *  Air & Sea heap growth (~100 MB/min with SNAP on, 688's Hermes OOM). Now the opacity flips between its two ends every
 *  600 ms and MapLibre's own paint transition draws the fade natively: the same 1.2 s pulse, ~1.7 updates/s instead of 10.
 *  `hold` (SNAP's camera flight) freezes it where it is, as before. Off → 0.5, the old resting glow. */
const GLOW_HALF_MS = 600;
export const GLOW_FADE = { duration: GLOW_HALF_MS, delay: 0 };
export function useGlowBreath(on: boolean, hold?: () => boolean, rest = 0.5): number {
  const [b, setB] = useState(rest);
  const holdRef = useRef(hold); holdRef.current = hold;
  useEffect(() => {
    if (!on) { setB(rest); return; }
    let up = true;
    setB(1);
    const iv = setInterval(() => { if (holdRef.current?.()) return; up = !up; setB(up ? 1 : 0); }, GLOW_HALF_MS);
    return () => clearInterval(iv);
  }, [on, rest]);
  return b;
}

/** ★★★ 12-17 THE MARKS TIME OUT (Stuart: "they need to time out after a few seconds" — the DSC glow near Suez breathed for
 *  as long as it was the latest, and every breath redrew the map). Lit for SNAP_FOCUS_MS (6 s — the same "few seconds"
 *  SNAP waits before going home) after each NEW latest (`sig` changes), then the glow and its target ring leave the map.
 *  The pill stays; a tap on it flies there again and lights them again (`sig` gains the tap's count). */
export function useSnapLit(sig: string): boolean {
  const [lit, setLit] = useState(false);
  useEffect(() => {
    if (!sig) { setLit(false); return; }
    setLit(true);
    const t = setTimeout(() => setLit(false), SNAP_FOCUS_MS);
    return () => clearTimeout(t);
  }, [sig]);
  return lit;
}

/** Inside the map: the glow under the latest (and its station), the rings over them. `ring` changes = ring once more. */
export function SnapGlow(p: { latest: SnapCand | null; ring: { seq: number; c: SnapCand } | null; animate: boolean; flying: () => boolean }) {
  const lit = useSnapLit(p.latest ? `${p.latest.key}|${p.latest.t}|${p.ring?.seq ?? 0}` : '');
  const glowFc = useMemo(() => (lit ? pointsOf(p.latest, 1) : EMPTY), [lit, p.latest?.key, p.latest?.lat, p.latest?.lon, p.latest?.gs?.lat, p.latest?.gs?.lon, p.latest?.rgb]);   // eslint-disable-line react-hooks/exhaustive-deps
  const breath = useGlowBreath(!PULSE_OK && p.animate && glowFc.features.length > 0, p.flying);   // ★ the paint path only without VibePulse
  /* ★★★ 12-17 THE RINGS ARE MAPLIBRE'S TRANSITION TOO (7018, map + SNAP: the heap still crept ~30–50 MB/min — the glow's
   *  twin). They were a 66 ms setInterval → a new radius + opacity every 15th of a second through MapLibre RN, each a
   *  React render and a style across the bridge. Now each pulse is TWO updates: 'a' = small and bright with no transition
   *  (a snap back), then 'b' = large and clear with MapLibre drawing the 1.4 s grow-and-fade natively — the same
   *  13 → 39 px, 0.8 → 0, SNAP_RING_REPEATS times. MapLibre's ease is its own (ease-in-out) where ours was cubic ease-out. */
  const [ring, setRing] = useState<'a' | 'b' | null>(null);
  const ringFc = useMemo(() => pointsOf(p.ring?.c ?? null, 0.85), [p.ring]);
  useEffect(() => {
    if (!p.ring || !p.animate || PULSE_OK) { setRing(null); return; }   // ★ VibePulse rings itself (no JS clock)
    const ts: ReturnType<typeof setTimeout>[] = [];
    for (let i = 0; i < SNAP_RING_REPEATS; i++) {
      ts.push(setTimeout(() => setRing('a'), i * SNAP_RING_MS));
      ts.push(setTimeout(() => setRing('b'), i * SNAP_RING_MS + 34));   // a frame later, so 'a' lands first
    }
    ts.push(setTimeout(() => setRing(null), SNAP_RING_REPEATS * SNAP_RING_MS));
    return () => ts.forEach(clearTimeout);
  }, [p.ring, p.animate]);
  const k = ring === 'b' ? 1 : 0;
  const ringT = ring === 'b' ? { duration: SNAP_RING_MS - 34, delay: 0 } : { duration: 0, delay: 0 };
  return (
    <>
      {/* ★★ 12-16 Stuart: "on a crowded section of the map its very difficult to see what the zoom is trying to highlight" —
           the glow bigger and brighter, and a TARGET RING (solid, a dark edge under it so it reads on land, sea and a crowd of
           aircraft alike) that holds still, drawn on every tier. The same marks as the web (mapSnapWeb .snapGlow / .snapRing). */}
      {PULSE_OK && <PulseGlows fc={p.animate ? glowFc : EMPTY} animate={p.animate} idp="snap" />}
      {PULSE_OK && <PulseRings fc={p.ring && p.animate ? ringFc : null} seq={p.ring?.seq ?? 0} animate={p.animate} idp="snap" />}
      <Src id="nm-snap-glow" data={p.animate && !PULSE_OK ? glowFc : EMPTY}>
        <Lyr id="nm-snap-glow" type="circle" paint={{ 'circle-radius': ['case', ['has', 'gs'], 30, 26] as any, 'circle-color': ['get', 'c'], 'circle-blur': 0.8,   // eslint-disable-line @typescript-eslint/no-explicit-any
                                                         'circle-opacity': 0.35 + 0.5 * breath,
                                                         'circle-opacity-transition': GLOW_FADE }} />
      </Src>
      <Src id="nm-snap-target" data={glowFc}>
        <Lyr id="nm-snap-target-edge" type="circle" paint={{ 'circle-radius': ['case', ['has', 'gs'], 25, 22] as any, 'circle-color': 'rgba(0,0,0,0)',   // eslint-disable-line @typescript-eslint/no-explicit-any
                                                                'circle-stroke-color': 'rgba(0,0,0,0.7)', 'circle-stroke-width': 6 }} />
        <Lyr id="nm-snap-target" type="circle" paint={{ 'circle-radius': ['case', ['has', 'gs'], 25, 22] as any, 'circle-color': 'rgba(0,0,0,0)',   // eslint-disable-line @typescript-eslint/no-explicit-any
                                                           'circle-stroke-color': '#ffffff', 'circle-stroke-width': 3 }} />
      </Src>
      <Src id="nm-snap-rings" data={ring == null ? EMPTY : ringFc}>
        <Lyr id="nm-snap-rings" type="circle" paint={{ 'circle-radius': 13 + 26 * k, 'circle-radius-transition': ringT, 'circle-color': 'rgba(0,0,0,0)',
                                                          'circle-stroke-color': ['get', 'c'], 'circle-stroke-width': 2,
                                                          'circle-stroke-opacity': 0.8 * (1 - k), 'circle-stroke-opacity-transition': ringT }} />
      </Src>
    </>
  );
}

/** Over the map: "ETH758 via Riverhead · 7s ago" at the foot — a tap flies there again and opens its card. */
export function SnapPill(p: { latest: SnapCand; place: { bottom: number; left: number; right: number }; mapW: number; onPress: () => void }) {
  const [, setTick] = useState(0);
  useEffect(() => { const t = setInterval(() => setTick((x) => x + 1), 15_000); return () => clearInterval(t); }, []);
  const c = p.latest, via = snapVia(c.via, p.mapW), age = snapAge(c.t, Date.now()), ink = '255,180,60';
  return (
    <View pointerEvents="box-none" style={[st.pill, { bottom: p.place.bottom, left: p.place.left, right: p.place.right }]}>
      <Pressable onPress={p.onPress} accessibilityRole="button" accessibilityLabel={`Latest ${c.kind === 'hfdl' ? 'flight' : 'DSC position'} ${c.cs}${via ? ' via ' + via : ''}, ${age}. Show it`}
        style={[st.pillIn, { borderColor: `rgba(${ink},0.30)` }]}>
        <Text style={[st.tf, { color: `rgb(${ink})` }]}>{c.cs}</Text>
        {!!via && <Text style={[st.tg, { color: `rgba(${ink},0.70)` }]} numberOfLines={1}>{'via ' + via}</Text>}
        <Text style={[st.ta, { color: `rgba(${ink},0.60)` }]}>{age}</Text>
      </Pressable>
    </View>
  );
}

// ★ the UberSDR HFDL map's pill (NativeHfdlMap st.pill …), the same type and frame
const st = StyleSheet.create({
  pill: { position: 'absolute', alignItems: 'center' },
  pillIn: { flexDirection: 'row', alignItems: 'baseline', maxWidth: '100%', backgroundColor: 'rgba(9,6,2,0.93)', borderWidth: 1,
            borderRadius: 20, paddingVertical: 6, paddingHorizontal: 14, overflow: 'hidden' },
  tf: { fontFamily: MONO, fontSize: 14, letterSpacing: 1, marginRight: 8 },
  tg: { fontFamily: MONO, fontSize: 13, letterSpacing: 1, flexShrink: 1, marginRight: 8 },
  ta: { fontFamily: MONO, fontSize: 12, letterSpacing: 1 },
});
