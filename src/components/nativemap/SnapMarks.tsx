/**
 * SnapMarks.tsx — ★★★ 12-15 SNAP's marks on the native track map (Air & Sea, the DSC map): the latest position's GLOW (the
 * UberSDR HFDL map's 1.2 s breath) with its ground station's, the RINGS on arrival (×3, 1.4 s — adsblayer's RING_MS × RING_REPEATS,
 * the same rings the HFDL map draws), and the latest PILL at the foot. src/mapkit/mapSnap.ts decides; this draws.
 *
 * ★★ OWN COMPONENTS, OWN CLOCKS: the breath (10 Hz) and the rings (15 Hz) re-render only these little sources — never the
 *    track map with its sources (which would hand MapLibre nothing new, but still re-render the whole tree each tick). The
 *    breath and the rings hold still while SNAP's camera flies (`flying()`): nothing changes on the map during a flight.
 */
import { useEffect, useMemo, useRef, useState } from 'react';
import { Platform, Pressable, StyleSheet, Text, View } from 'react-native';
import { Src, Lyr } from './mlSource';
import { snapAge, snapVia, SNAP_RING_MS, SNAP_RING_REPEATS, SNAP_HFDL_RGB, type SnapCand } from '../../mapkit/mapSnap';

const EMPTY: GeoJSON.FeatureCollection = { type: 'FeatureCollection', features: [] };
const MONO = Platform.select({ ios: 'Menlo', android: 'monospace', default: 'monospace' });

function pointsOf(c: SnapCand | null, a: number): GeoJSON.FeatureCollection {
  if (!c) return EMPTY;
  const rgb = c.rgb || SNAP_HFDL_RGB, f: GeoJSON.Feature[] = [
    { type: 'Feature', properties: { c: `rgba(${rgb},${a})` }, geometry: { type: 'Point', coordinates: [c.lon, c.lat] } }];
  if (c.kind === 'hfdl' && c.gs) f.push({ type: 'Feature', properties: { c: `rgba(${rgb},${a})`, gs: 1 }, geometry: { type: 'Point', coordinates: [c.gs.lon, c.gs.lat] } });
  return { type: 'FeatureCollection', features: f };
}

/** Inside the map: the glow under the latest (and its station), the rings over them. `ring` changes = ring once more. */
export function SnapGlow(p: { latest: SnapCand | null; ring: { seq: number; c: SnapCand } | null; animate: boolean; flying: () => boolean }) {
  const glowFc = useMemo(() => pointsOf(p.latest, 1), [p.latest?.key, p.latest?.lat, p.latest?.lon, p.latest?.gs?.lat, p.latest?.gs?.lon, p.latest?.rgb]);   // eslint-disable-line react-hooks/exhaustive-deps
  const [breath, setBreath] = useState(0.5);
  const fly = useRef(p.flying); fly.current = p.flying;
  useEffect(() => {
    if (!p.animate || !glowFc.features.length) { setBreath(0.5); return; }
    const t0 = Date.now();
    const iv = setInterval(() => { if (!fly.current()) setBreath(0.5 - 0.5 * Math.cos(((Date.now() - t0) / 1200) * 2 * Math.PI)); }, 100);
    return () => clearInterval(iv);
  }, [p.animate, glowFc]);
  const [ph, setPh] = useState<number | null>(null);
  const ringFc = useMemo(() => pointsOf(p.ring?.c ?? null, 0.85), [p.ring]);
  useEffect(() => {
    if (!p.ring || !p.animate) { setPh(null); return; }
    const t0 = Date.now();
    setPh(0);
    const iv = setInterval(() => {
      const e = (Date.now() - t0) / SNAP_RING_MS;
      if (e >= SNAP_RING_REPEATS) { clearInterval(iv); setPh(null); return; }
      setPh(e % 1);
    }, 66);
    return () => clearInterval(iv);
  }, [p.ring, p.animate]);
  // ★ adsblayer ringProps: radius 13 → 39, opacity 0.8 → 0, eased out
  const k = ph == null ? 0 : 1 - Math.pow(1 - ph, 3);
  return (
    <>
      {/* ★★ 12-16 Stuart: "on a crowded section of the map its very difficult to see what the zoom is trying to highlight" —
           the glow bigger and brighter, and a TARGET RING (solid, a dark edge under it so it reads on land, sea and a crowd of
           aircraft alike) that holds still, drawn on every tier. The same marks as the web (mapSnapWeb .snapGlow / .snapRing). */}
      <Src id="nm-snap-glow" data={p.animate ? glowFc : EMPTY}>
        <Lyr id="nm-snap-glow" type="circle" paint={{ 'circle-radius': ['case', ['has', 'gs'], 30, 26] as any, 'circle-color': ['get', 'c'], 'circle-blur': 0.8,   // eslint-disable-line @typescript-eslint/no-explicit-any
                                                         'circle-opacity': 0.35 + 0.5 * breath }} />
      </Src>
      <Src id="nm-snap-target" data={glowFc}>
        <Lyr id="nm-snap-target-edge" type="circle" paint={{ 'circle-radius': ['case', ['has', 'gs'], 25, 22] as any, 'circle-color': 'rgba(0,0,0,0)',   // eslint-disable-line @typescript-eslint/no-explicit-any
                                                                'circle-stroke-color': 'rgba(0,0,0,0.7)', 'circle-stroke-width': 6 }} />
        <Lyr id="nm-snap-target" type="circle" paint={{ 'circle-radius': ['case', ['has', 'gs'], 25, 22] as any, 'circle-color': 'rgba(0,0,0,0)',   // eslint-disable-line @typescript-eslint/no-explicit-any
                                                           'circle-stroke-color': '#ffffff', 'circle-stroke-width': 3 }} />
      </Src>
      <Src id="nm-snap-rings" data={ph == null ? EMPTY : ringFc}>
        <Lyr id="nm-snap-rings" type="circle" paint={{ 'circle-radius': 13 + 26 * k, 'circle-color': 'rgba(0,0,0,0)', 'circle-stroke-color': ['get', 'c'],
                                                          'circle-stroke-width': 2, 'circle-stroke-opacity': 0.8 * (1 - k) }} />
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
