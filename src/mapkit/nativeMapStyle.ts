/**
 * nativeMapStyle.ts — the vibemap style prepared for MAPLIBRE NATIVE (the app's native AIR & SEA map,
 * src/components/nativemap). The same steps as web/mapkit/vibemapgl.js prepareStyle / applyProfileToStyle /
 * applyTextScale / majorFor / liftPoi (same inputs, same output), with the two GL-JS-only parts swapped for what
 * native reads:
 *  - glyphs: `vs://fonts/{fontstack}/{range}.pbf` (a GL JS addProtocol) → a file:// template on disk;
 *  - pmtiles: the `pmtiles://basic` protocol instances → MapLibre Native's own `pmtiles://file://…` (iOS bundle) or
 *    `pmtiles://asset://…` (Android APK, native >= 13.7.1).
 * ★ ONE RULE, TWO READERS: scripts/test_native_airsea.ts checks this file's output against vibemapgl.js's on the
 *   shipped style for every profile, so the two cannot drift apart.
 */
/* eslint-disable @typescript-eslint/no-explicit-any */

export interface NativeStyleInputs {
  basicUrl: string;
  reliefUrl: string | null;
  runwaysUrl: string | null;
  detailUrl?: string | null;
  glyphs: string;
  profile: string;
}

export function prepareNativeStyle(src: any, o: NativeStyleInputs): any {
  const st = JSON.parse(JSON.stringify(src));
  /* ★★★ 12-21 NO FADES (Stuart: "yes do it"). MapLibre fades every label and icon in over 300 ms each time a layer's data
   *  is replaced — and the aircraft layer is replaced once a second, others as their data changes — drawing at the full
   *  refresh rate for each fade. On the Moto G35 with the Air & Sea map up the map's renderer ran in bursts at 60 fps,
   *  41 % of a core. The style's root transition sets BOTH the placement fade and paint transitions: 0 = drawn at once,
   *  only when something changed. Shared by every native map (Android + iOS: the same MapLibre core). */
  st.transition = { duration: 0, delay: 0 };
  const hasDetail = !!o.detailUrl;
  st.glyphs = o.glyphs;
  st.sources.basic = { ...st.sources.basic, url: o.basicUrl };
  if (o.reliefUrl) st.sources.relief = { ...st.sources.relief, url: o.reliefUrl };
  else { delete st.sources.relief; st.layers = st.layers.filter((l: any) => l.source !== 'relief'); }
  if (st.sources.runways) {
    if (o.runwaysUrl) st.sources.runways = { ...st.sources.runways, url: o.runwaysUrl };
    else { delete st.sources.runways; st.layers = st.layers.filter((l: any) => l.source !== 'runways'); }
  }
  const md = st.metadata || {};
  if (hasDetail) {
    st.sources.detail = { ...st.sources.detail, url: o.detailUrl };
    const only = new Set(md['vibesdr:basicOnlyLayers'] || []);
    st.layers = st.layers.filter((l: any) => !only.has(l.id));
  } else {
    delete st.sources.detail;
    st.layers = st.layers.filter((l: any) => l.source !== 'detail');
    const extend = new Set(md['vibesdr:basicOnlyExtend'] || []);
    for (const l of st.layers) if (extend.has(l.id)) delete l.maxzoom;
    const z5 = new Set(md['vibesdr:basicOnlyZ5'] || []);
    if (z5.size && st.sources.basic) {
      st.sources['vs-basic-z5'] = { ...st.sources.basic, maxzoom: 5 };
      for (const l of st.layers) if (z5.has(l.id) && l.source === 'basic') l.source = 'vs-basic-z5';
    }
  }
  const rivers = new Set(md['vibesdr:basicRivers'] || []);
  if (rivers.size && st.sources.basic) {
    st.sources['vs-basic-rivers'] = { ...st.sources.basic, minzoom: 5, maxzoom: 8 };
    const dRiv = hasDetail && st.layers.find((l: any) => l.id === 'riverareas-d');
    for (const l of st.layers) {
      if (!rivers.has(l.id) || l.source !== 'basic') continue;
      l.source = 'vs-basic-rivers';
      if (dRiv && dRiv.minzoom != null) l.maxzoom = dRiv.minzoom;
    }
  }
  applyProfileToStyle(st, o.profile);
  applyTextScale(st);
  return st;
}

export function applyTextScale(st: any): void {
  const k = st.metadata && st.metadata['vibesdr:textScale'];
  if (!k || k === 1) return;
  const scale = (v: any) => (typeof v === 'number' ? Math.round(v * k * 10) / 10 : ['*', k, v]);
  for (const l of st.layers) {
    const t = l.layout && l.layout['text-size'];
    if (t === undefined) continue;
    if (Array.isArray(t) && (t[0] === 'interpolate' || t[0] === 'step') && JSON.stringify(t[t[0] === 'step' ? 1 : 2]) === '["zoom"]') {
      const out = t.slice();
      for (let i = t[0] === 'step' ? 2 : 4; i < out.length; i += 2) out[i] = scale(out[i]);
      l.layout['text-size'] = out;
    } else {
      l.layout['text-size'] = scale(t);
    }
  }
}

export function applyProfileToStyle(st: any, name: string): void {
  const P = (st.metadata && st.metadata['vibesdr:profiles']) || {};
  const p = P[name] || P.directory || { hide: [] };
  const hide = new Set(p.hide || []);
  for (const l of st.layers) l.layout = { ...l.layout, visibility: hide.has(l.id) ? 'none' : 'visible' };
  if (p.places === 'major' && P._majorFilter) {
    for (const id of P._placeLayers || []) {
      const l = st.layers.find((x: any) => x.id === id);
      if (l) l.filter = majorFor(l, P);
    }
  }
  if (p.poiOverPlaces) liftPoi(st.layers, P);
}

function majorFor(l: any, P: any): any {
  const c = l && l.metadata && l.metadata['vibesdr:tierClause'];
  return c ? ['all', P._majorFilter, c] : P._majorFilter;
}

function liftPoi(layers: any[], P: any): void {
  const poi = new Set(P._poiLayers || []), places: string[] = P._placeLayers || [];
  const moved = layers.filter((l) => poi.has(l.id));
  if (!moved.length || !places.length) return;
  for (const l of moved) layers.splice(layers.indexOf(l), 1);
  let at = -1;
  for (const id of places) if (!/-top$/.test(id)) at = Math.max(at, layers.findIndex((l) => l.id === id));
  if (at < 0) { layers.push(...moved); return; }
  layers.splice(at + 1, 0, ...moved);
}

/** The greyline night polygon — vibemapgl.js nightRing, unchanged. */
export function nightRing(date: Date): [number, number][] {
  const rad = Math.PI / 180, jd = date.getTime() / 86400000 + 2440587.5, n = jd - 2451545;
  const gmst = (18.697374558 + 24.06570982441908 * n) % 24;
  const Lm = (280.46 + 0.9856474 * n) % 360, g = (357.528 + 0.9856003 * n) % 360;
  const lambda = (Lm + 1.915 * Math.sin(g * rad) + 0.02 * Math.sin(2 * g * rad)) * rad;
  const eps = (23.4393 - 0.0000004 * n) * rad;
  const alpha = Math.atan2(Math.cos(eps) * Math.sin(lambda), Math.cos(lambda)) / rad;
  const delta = Math.asin(Math.sin(eps) * Math.sin(lambda));
  const ring: [number, number][] = [];
  for (let lng = -180; lng <= 180; lng += 1) {
    const ha = (gmst * 15 + lng - alpha) * rad;
    const lat = Math.atan(-Math.cos(ha) / Math.tan(delta)) / rad;
    ring.push([lng, Math.max(-85, Math.min(85, lat))]);
  }
  const pole = delta < 0 ? 85 : -85;
  ring.unshift([-180, pole]); ring.push([180, pole]); ring.push([-180, pole]);
  return ring;
}
