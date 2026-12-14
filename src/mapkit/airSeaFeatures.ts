/**
 * airSeaFeatures.ts — ★★★ THE NATIVE AIR & SEA MAP's FEATURES (src/components/nativemap/NativeAirSeaMap.tsx): what the
 * WebView page's two layers draw — web/mapkit/adsblayer.js (the aircraft, rings, range outline, trail) and
 * web/mapkit/tracklayer.js (every other item: ships, DSC, NAVTEX, VOR, NDB, sondes, airports' stations…) — as GeoJSON for
 * MapLibre Native's sources.
 *
 * ★★★ NO THIRD COPY. The aircraft's tones, glyphs, labels, altitude colours, trail gradient, rings and range outline are
 *     adsblayer.js's OWN functions (VibeAdsbLayer.maths / .shared / .acIconSvg), loaded from that very file; the items'
 *     icons, labels and cards are the HTML the screen already builds for the page (TrackItem _ic / _lb / _cd), read here.
 *     Only the drawing is new.
 * ★ Pure (no React Native): scripts/test_native_airsea.ts runs it in Node.
 */
/* eslint-disable @typescript-eslint/no-explicit-any */
import type { TrackItem } from '../services/tracks';
import { onMapWords } from './mapTier';

// ── adsblayer.js, the one copy ──────────────────────────────────────────────────────────────────────────────────────
let adsbLib: any = null;
/** VibeAdsbLayer — loaded once from web/mapkit/adsblayer.js (a plain IIFE that sets the global). */
export function adsb(): any {
  if (adsbLib) return adsbLib;
  const g: any = globalThis as any;
  if (!g.VibeAdsbLayer) require('../../web/mapkit/adsblayer.js');
  adsbLib = g.VibeAdsbLayer;
  return adsbLib;
}

type F = GeoJSON.Feature;
type FC = GeoJSON.FeatureCollection;
export const EMPTY_FC: FC = { type: 'FeatureCollection', features: [] };
const fc = (features: F[]): FC => ({ type: 'FeatureCollection', features });
const pt = (lon: number, lat: number, properties: Record<string, unknown>, id?: string): F =>
  ({ type: 'Feature', ...(id != null ? { id } : {}), properties, geometry: { type: 'Point', coordinates: [lon, lat] } });

/** The theme the page uses on the AIR & SEA map (MapOverlay: theme 'dark'). */
export const THEME = 'dark';
/** ★ The age tones (adsblayer TONES.dark — not exported by the file; scripts/test_native_airsea.ts reads the file's own
 *  line and fails if these part from it), each checked against the layer's own toneKey on a probe aircraft. */
export const TONES_DARK: Record<string, string> = { fresh: '80,255,120', aging: '180,255,80', stale: '255,190,40', ground: '150,160,170', alert: '255,80,60', military: '90,170,255' };
export function tones(): Record<string, string> { return TONES_DARK; }

// ── THE AIRCRAFT ────────────────────────────────────────────────────────────────────────────────────────────────────
export interface AcState {
  hex: string; key: string; a: any;
  /** the last position report: where, when (ms, already aged by seen_pos), how fast and which way */
  fix: { lat: number; lon: number; t: number; gs: number; track: number | null };
  kind: string; tr: Array<[number, number, number | null]>; seenAt: number;
}
export type AcStore = Map<string, AcState>;

const num = (v: unknown): number | null => (typeof v === 'number' && Number.isFinite(v) ? v : typeof v === 'string' && v.trim() !== '' && Number.isFinite(Number(v)) ? Number(v) : null);

/** ★ One report in: each aircraft's fix, kind and own trail (trailPush — the layer's rule); the ones gone are dropped. */
export function ingestAircraft(store: AcStore, items: readonly { key: string; _adsb?: unknown }[], nowMs: number, trailPts: number): void {
  const L = adsb(), seen = new Set<string>();
  for (const it of items) {
    const a: any = it._adsb;
    if (!a || typeof a.hex !== 'string') continue;
    const lat = num(a.lat), lon = num(a.lon);
    if (lat == null || lon == null || Math.abs(lat) > 90 || Math.abs(lon) > 180) continue;
    const hex = a.hex; seen.add(hex);
    const age = Math.max(0, num(a.seen_pos) ?? 0);
    let s = store.get(hex);
    const fix = { lat, lon, t: nowMs - age * 1000, gs: num(a.gs) ?? 0, track: num(a.track) };
    if (!s) { s = { hex, key: it.key, a, fix, kind: L.maths.iconClassOf(a), tr: [], seenAt: nowMs }; store.set(hex, s); }
    else { s.a = a; s.key = it.key; s.fix = fix; s.kind = L.maths.iconClassOf(a); s.seenAt = nowMs; }
    const alt = a.alt_baro === 'ground' ? 0 : num(a.alt_baro);
    L.maths.trailPush(s.tr, lat, lon, alt);
    if (s.tr.length > trailPts) s.tr.splice(0, s.tr.length - trailPts);
  }
  for (const h of [...store.keys()]) if (!seen.has(h)) store.delete(h);
}

/** Where the aircraft is drawn now: dead-reckoned from its fix (the layer's deadReckon, capped as it caps it) or the fix. */
export function acWhere(s: AcState, nowMs: number, animate: boolean): { lat: number; lon: number } {
  if (!animate || s.fix.track == null) return { lat: s.fix.lat, lon: s.fix.lon };
  return adsb().maths.deadReckon(s.fix, nowMs);
}

/** The image id for one glyph × tone (× glow = the selected aircraft's). */
export function acImageId(kind: string, tone: string, glow: boolean): string { return `ac-${kind}-${tone}${glow ? '-g' : ''}`; }
/** ★ The glyph's SVG, adsblayer's own (acIconSvg), nose up, in the tone at the layer's alpha. */
export function acImageSvg(kind: string, tone: string): string {
  const rgb = tones()[tone] ?? tones().fresh;
  return adsb().acIconSvg(kind, `rgba(${rgb},${tone === 'ground' ? 0.8 : 0.92})`, 40, 0);
}

/** The label's two lines and the altitude colour — adsblayer's labelName / labelAlt / labelAltColour. */
export function acLabel(a: any): { name: string; alt: string; altColour: string } {
  const M = adsb().maths;
  const name = String(a.flight == null ? '' : a.flight).replace(/[^A-Za-z0-9 -]/g, '').trim().slice(0, 10) || String(a.hex || '').toUpperCase();
  const alt0 = M.altShort(a.alt_baro);
  const tr = alt0 ? M.trendOf(a) : '';
  const alt = alt0 ? (tr ? alt0 + ' ' + tr : alt0) : '';
  const altColour = a.alt_baro === 'ground' ? `rgb(${tones().ground})` : M.altColour(num(a.alt_baro) ?? num(a.alt_geom), THEME);
  return { name, alt, altColour };
}

export interface AcDrawn { key: string; hex: string; lat: number; lon: number; tone: string; kind: string; pri: number }

/** ★ The aircraft features (the layer's vsadsb-icons + vsadsb-labels props: img, rot, op, z, lbl, al, alc). */
export function aircraftFeatures(list: readonly AcState[], nowMs: number, o: { selected: string | null; animate: boolean; labelled: ReadonlySet<string> }):
    { fc: FC; drawn: AcDrawn[]; images: Set<string> } {
  const M = adsb().maths, NO_ROT = /^(balloon|parachute|obstacle)$/;
  const feats: F[] = [], drawn: AcDrawn[] = [], images = new Set<string>();
  for (const s of list) {
    const tone = M.toneKey(s.a), glow = s.key === o.selected;
    const p = acWhere(s, nowMs, o.animate);
    const img = acImageId(s.kind, tone, glow); images.add(img);
    const props: Record<string, unknown> = { k: s.key, img, rot: NO_ROT.test(s.kind) ? 0 : (s.fix.track ?? 0),
      z: glow ? 1000 : tone === 'alert' ? 900 : (s.a.alt_baro === 'ground' ? 0 : 1) };
    if (o.labelled.has(s.key) || glow) {
      const l = acLabel(s.a);
      props.lbl = l.name;
      if (l.alt) { props.al = '\n' + l.alt; props.alc = l.altColour; }
    }
    feats.push(pt(p.lon, p.lat, props, s.key));
    drawn.push({ key: s.key, hex: s.hex, lat: p.lat, lon: p.lon, tone, kind: s.kind, pri: glow || tone === 'alert' ? -1 : tone === 'ground' ? 3 : 1 });
  }
  return { fc: fc(feats), drawn, images };
}

/** ★ The selected aircraft's trail — the layer's gradient (trailGradient) over its points; null = none. */
export function acTrail(pts: Array<[number, number, number | null]>, now: { lat: number; lon: number } | null):
    { fc: FC; gradient: unknown } | null {
  const M = adsb().maths;
  const all = now ? [...pts, [now.lat, now.lon, pts.length ? pts[pts.length - 1][2] : null] as [number, number, number | null]] : pts;
  if (all.length < 2) return null;
  const g = M.trailGradient(all, THEME, 1, null);
  if (!g) return null;
  return { fc: fc([{ type: 'Feature', properties: {}, geometry: { type: 'LineString', coordinates: all.map((p) => [p[1], p[0]]) } }]), gradient: g };
}

// ── THE CAMERA's ARITHMETIC (Web Mercator, 512 px tiles — MapLibre's zoom) ──────────────────────────────────────────
export interface View { lat: number; lon: number; zoom: number; w: number; h: number }
/** Screen px of a point in a view (centre at w/2, h/2). */
export function project(v: View, lat: number, lon: number): { x: number; y: number } {
  const o = adsb().maths.screenOffset({ center: { lat: v.lat, lon: v.lon }, zoom: v.zoom }, lat, lon, 512);
  return { x: v.w / 2 + o.x, y: v.h / 2 + o.y };
}
/** Metres per screen point at the view's centre (MapChrome's scale bar). */
export function mppOf(v: View): number { return 40075016.686 * Math.cos((v.lat || 0) * Math.PI / 180) / (512 * Math.pow(2, v.zoom)); }

/** ★★ THE LABELS THAT DO NOT CLUTTER — adsblayer's placeLabels (sticky, by priority, clear of other icons), on the
 *  aircraft and the items together, capped at the tier's count. Returns the keys labelled. */
export function placeAllLabels(v: View, cand: Array<{ key: string; lat: number; lon: number; pri: number; text: string; lines?: number }>,
                               prev: ReadonlySet<string>, max: number): Set<string> {
  const items = cand.map((c) => { const p = project(v, c.lat, c.lon); return { id: c.key, x: p.x, y: p.y, w: Math.max(18, c.text.length * 6.2), h: (c.lines ?? 1) * 12, pri: c.pri }; })
    .filter((i) => i.x > -40 && i.y > -40 && i.x < v.w + 40 && i.y < v.h + 40);
  return adsb().maths.placeLabels(items, prev, v.w, v.h, max, null);
}

// ── RINGS, RANGE, RECEIVER ──────────────────────────────────────────────────────────────────────────────────────────
/** ★ The distance rings (adsblayer shared.ringsFor — its step, its four labels a ring) for this view. */
export function ringFeatures(rx: { lat: number; lon: number } | null, v: View | null): { lines: FC; labels: FC } {
  if (!rx || !v) return { lines: EMPTY_FC, labels: EMPTY_FC };
  const S = adsb().shared, c = project(v, rx.lat, rx.lon);
  const rings = S.ringsFor(rx, v.zoom, { w: v.w, h: v.h }, { x: c.x - v.w / 2, y: c.y - v.h / 2 }, 512) as Array<{ nm: number; pts: number[][]; lbls: Array<{ lat: number; lon: number; a: string }> }>;
  return {
    lines: fc(rings.map((r) => ({ type: 'Feature', properties: {}, geometry: { type: 'LineString', coordinates: r.pts } }))),
    labels: fc(rings.flatMap((r) => r.lbls.map((l) => pt(l.lon, l.lat, { t: r.nm + ' NM', a: l.a })))),
  };
}

export interface RangeData { lat: number | null; lon: number | null; km: number[]; allKm: number[]; window: number }
/** The server's /adsb/range answer, checked (adsblayer fetchRange's rule) — null when it is not one. */
export function parseRange(j: any): RangeData | null {
  if (!j || !j.ok || !Array.isArray(j.km)) return null;
  return { window: Number(j.window) || 0, lat: j.lat == null ? null : Number(j.lat), lon: j.lon == null ? null : Number(j.lon),
           km: j.km, allKm: Array.isArray(j.allKm) ? j.allKm : [] };
}
/** ★ The magenta ADS-B RANGE outline (the layer's rangeGeo + drawRange: k w = the outline, a = all-time, l = the label line). */
export function rangeFeatures(rx: { lat: number; lon: number } | null, r: RangeData | null, all: boolean): FC {
  const M = adsb().maths;
  const c = r && r.lat != null && r.lon != null && Number.isFinite(r.lat) && Number.isFinite(r.lon) && !(r.lat === 0 && r.lon === 0) ? { lat: r.lat, lon: r.lon } : rx;
  if (!c || !r) return EMPTY_FC;
  const w = M.rangeRing(c.lat, c.lon, M.rangeShape(M.rangeMerge(r.km, null)));
  const a = all && r.window !== 0 ? M.rangeRing(c.lat, c.lon, M.rangeShape(M.rangeMerge(r.allKm, null))) : null;
  const f: F[] = [];
  if (a) f.push({ type: 'Feature', properties: { k: 'a' }, geometry: { type: 'LineString', coordinates: a } });
  if (w) {
    f.push({ type: 'Feature', properties: { k: 'w' }, geometry: { type: 'Polygon', coordinates: [w] } });
    f.push({ type: 'Feature', properties: { k: 'l', t: M.RANGE_LABEL }, geometry: { type: 'LineString', coordinates: w } });
  }
  return fc(f);
}
export function rxFeature(rx: { lat: number; lon: number } | null): FC { return rx ? fc([pt(rx.lon, rx.lat, {})]) : EMPTY_FC; }
export function rxSvg(): string { return adsb().shared.RX_SVG; }

// ── THE ITEMS (tracklayer's markers) ────────────────────────────────────────────────────────────────────────────────
/** ★ An item's icon HTML read back into what native draws: the SVG (or a text box), and the wrappers the page applies as
 *  CSS — a rotation (rotate(Xdeg) → icon-rotate, so 360 headings are ONE image), an opacity (the faded wrappers) and the
 *  DX halo's drop-shadow colour. `key` names the image: identical markup = one image, however many items use it. */
export interface IconSpec { key: string; svg: string | null; box: string | null; w: number; h: number; rot: number; op: number; halo: string | null }
export function iconSpec(ic: { html: string; w: number; h: number } | undefined): IconSpec | null {
  if (!ic || !ic.html || !(ic.w > 1) || !(ic.h > 1)) return null;
  let html = ic.html.trim(), rot = 0, op = 1, halo: string | null = null;
  for (let guard = 0; guard < 4; guard++) {
    const m = html.match(/^<(div|span)\s+style="([^"]*)">([\s\S]*)<\/\1>$/);
    if (!m || !/^<(svg|div)/.test(m[3].trim())) break;
    const style = m[2];
    if (/width:|height:|border|background|font:/.test(style)) break;   // a box of its own, not a wrapper
    const o = style.match(/(?:^|;)\s*opacity:\s*([0-9.]+)/); if (o) op *= Math.max(0, Math.min(1, Number(o[1])));
    const d = style.match(/drop-shadow\(0 0 \d+px ([^)]+)\)/); if (d) halo = d[1].trim();
    html = m[3].trim();
  }
  const r = html.match(/^<svg([^>]*?)\sstyle="transform:rotate\((-?[0-9.]+)deg\)"/);
  if (r) { rot = Number(r[2]) || 0; html = html.replace(/\sstyle="transform:rotate\(-?[0-9.]+deg\)"/, ''); }
  const isSvg = /^<svg[\s>]/.test(html);
  const svg = isSvg ? (/xmlns=/.test(html) ? html : html.replace('<svg', '<svg xmlns="http://www.w3.org/2000/svg"')) : null;
  const box = isSvg ? null : html;
  const key = 'it-' + hash(`${ic.w}x${ic.h}|${halo ?? ''}|${html}`);
  return { key, svg, box, w: ic.w, h: ic.h, rot, op, halo };
}
/** FNV-1a, base 36 — a short stable name for a picture. */
export function hash(s: string): string {
  let h = 0x811c9dc5;
  for (let i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 0x01000193); }
  return (h >>> 0).toString(36);
}

/** tracklayer's zooms are Leaflet's (256 px tiles); MapLibre's are one less. AIR & SEA: labels from 3, focus 6. */
export const LABEL_ZOOM_GL = 2;
export const FOCUS_ZOOM_GL = 5;

export interface ItemDrawn { key: string; lat: number; lon: number; label: string; pri: number }
/** ★ The item features: icon (by spec key), its rotation and opacity, its label, its rank. Items whose box is out of view
 *  (_vb) are skipped as the page skips them; _mz hides the icon below that zoom (Leaflet → GL). */
export function itemFeatures(items: readonly TrackItem[], o: { selected: string | null; zoom: number; view: [number, number, number, number] | null }):
    { fc: FC; specs: Map<string, IconSpec>; drawn: ItemDrawn[] } {
  const feats: F[] = [], specs = new Map<string, IconSpec>(), drawn: ItemDrawn[] = [];
  for (const it of items) {
    if (!Number.isFinite(it.lat) || !Number.isFinite(it.lon)) continue;
    const ext = it as TrackItem & { _vb?: [number, number, number, number]; _mz?: number };
    if (ext._vb && o.view && it.key !== o.selected && !boxesMeet(ext._vb, o.view)) continue;
    const sp = iconSpec(it._ic);
    const hidden = ext._mz != null && o.zoom < ext._mz - 1 && it.key !== o.selected;
    const props: Record<string, unknown> = { k: it.key, sel: it.key === o.selected ? 1 : 0, rk: -(it._rk ?? 0) };
    if (sp && !hidden) { specs.set(sp.key, sp); props.img = sp.key; props.rot = sp.rot; props.op = sp.op; }
    if (it._lb) props.lb = it._lb;
    feats.push(pt(it.lon, it.lat, props, it.key));
    if (it._lb) drawn.push({ key: it.key, lat: it.lat, lon: it.lon, label: it._lb, pri: it.key === o.selected ? -1 : 5 - Math.min(4, (it._rk ?? 0) / 1e3) });
  }
  return { fc: fc(feats), specs, drawn };
}
function boxesMeet(a: [number, number, number, number], b: [number, number, number, number]): boolean {
  return !(a[0] > b[2] || a[2] < b[0] || a[1] > b[3] || a[3] < b[1]);
}

/** ★ The shapes under the items (tracklayer shape(): area / route / points), in the layer's colours and weights. */
export function shapeFeatures(items: readonly TrackItem[], selected: string | null, zoom: number): { fills: FC; lines: FC; points: FC } {
  const fills: F[] = [], lines: F[] = [], points: F[] = [];
  for (const it of items) {
    const sh: any = it._sh;
    if (!sh || typeof sh !== 'object') continue;
    if (sh.minZoom != null && zoom < Number(sh.minZoom) - 1) continue;
    const sel = it.key === selected, faded = !!sh.faded;
    const col = typeof sh.colour === 'string' ? sh.colour : '#ffd34d';
    const w = sel ? 2.6 : Number(sh.weight) || 1.6;
    const op = faded ? 0.45 : sh.opacity != null ? Number(sh.opacity) : 0.9;
    const fo = faded ? 0.05 : sh.fillOpacity != null ? Number(sh.fillOpacity) : 0.14;
    const ll = (p: number[]) => [p[1], p[0]];
    const props = { k: it.key, c: col, w, o: op, fo, d: faded ? 1 : 0 };
    if (sh.kind === 'area') {
      const rings: number[][][] = Array.isArray(sh.rings) ? sh.rings : Array.isArray(sh.pts) ? [sh.pts] : [];
      for (const r of rings) {
        if (!Array.isArray(r) || r.length < 3) continue;
        const ring = r.map(ll); ring.push(ring[0]);
        fills.push({ type: 'Feature', properties: props, geometry: { type: 'Polygon', coordinates: [ring] } });
        lines.push({ type: 'Feature', properties: props, geometry: { type: 'LineString', coordinates: ring } });
      }
    } else if (sh.kind === 'route' && Array.isArray(sh.pts) && sh.pts.length >= 2) {
      lines.push({ type: 'Feature', properties: props, geometry: { type: 'LineString', coordinates: sh.pts.map(ll) } });
    } else if (sh.kind === 'points' && Array.isArray(sh.pts)) {
      for (const p of sh.pts) if (Array.isArray(p)) points.push(pt(p[1], p[0], props));
    }
  }
  return { fills: fc(fills), lines: fc(lines), points: fc(points) };
}

/** ★ Every sonde's whole track (tracklayer allTrails: a black casing, then a segment per colour) — the altitude colours. */
export function allTrailFeatures(items: readonly TrackItem[], selected: string | null, maxPts: number): FC {
  const f: F[] = [];
  for (const it of items) {
    const t = it._trk;
    if (!t || !Array.isArray(t.pts) || t.pts.length < 2) continue;
    const pts = t.pts.length > maxPts ? t.pts.slice(-maxPts) : t.pts, off = t.pts.length - pts.length;
    for (let i = 1; i < pts.length; i++) {
      f.push({ type: 'Feature', properties: { k: it.key, c: t.cols[i - 1 + off] || t.cols[t.cols.length - 1] || '#ffd34d', s: it.key === selected ? 1 : 0 },
               geometry: { type: 'LineString', coordinates: [[pts[i - 1][1], pts[i - 1][0]], [pts[i][1], pts[i][0]]] } });
    }
  }
  return fc(f);
}

/** ★ The faint great circles from the receiver (_arc — tracklayer arc()). */
export function arcFeatures(items: readonly TrackItem[], rx: { lat: number; lon: number } | null): FC {
  if (!rx) return EMPTY_FC;
  const M = adsb().maths, f: F[] = [];
  for (const it of items) {
    if (!it._arc) continue;
    const d = M.distNm(rx.lat, rx.lon, it.lat, it.lon), b = M.bearingDeg(rx.lat, rx.lon, it.lat, it.lon), n = Math.max(2, Math.min(64, Math.ceil(d / 50)));
    const c: number[][] = [];
    for (let i = 0; i <= n; i++) { const p = M.destination(rx.lat, rx.lon, b, d * i / n); c.push([p.lon, p.lat]); }
    f.push({ type: 'Feature', properties: {}, geometry: { type: 'LineString', coordinates: c } });
  }
  return fc(f);
}

/** The selected item's track (trk.trail(key)): [lat, lon] oldest first → the dashed gold line. */
export function selTrailFeature(pts: readonly [number, number][]): FC {
  return pts.length >= 2 ? fc([{ type: 'Feature', properties: {}, geometry: { type: 'LineString', coordinates: pts.map((p) => [p[1], p[0]]) } }]) : EMPTY_FC;
}

// ── THE TIER's CEILING: "N of M on the map" ─────────────────────────────────────────────────────────────────────────
/** ★★ The most markers this tier draws. Kept first: the selected one, emergencies, then the aircraft nearest the
 *  receiver, then the items in the screen's own order. Never silent: `words` says "N of M on the map" when it cut, and the
 *  lists are not touched (they draw every row). */
export function budget<T extends { key: string }>(ac: readonly AcState[], items: readonly T[], max: number,
                                                  o: { selected: string | null; rx: { lat: number; lon: number } | null }):
    { ac: AcState[]; items: T[]; shown: number; total: number; words: string } {
  const total = ac.length + items.length;
  if (total <= max) return { ac: ac.slice(), items: items.slice(), shown: total, total, words: '' };
  const M = adsb().maths;
  const rank = (s: AcState) => (s.key === o.selected ? -2 : M.emergencyOf(s.a) ? -1 : 0);
  const d = (s: AcState) => (o.rx ? M.distNm(o.rx.lat, o.rx.lon, s.fix.lat, s.fix.lon) : 0);
  const acs = ac.slice().sort((x, y) => rank(x) - rank(y) || d(x) - d(y));
  const sel = items.filter((i) => i.key === o.selected), rest = items.filter((i) => i.key !== o.selected);
  // ★ a fair share: the aircraft and the items each keep their share of the ceiling, the unused part goes to the other
  const acShare = Math.round(max * ac.length / total);
  const nAc = Math.min(acs.length, Math.max(acShare, max - items.length));
  const nIt = Math.min(items.length, max - nAc);
  const keptItems = [...sel, ...rest].slice(0, nIt);
  const shown = nAc + keptItems.length;
  return { ac: acs.slice(0, nAc), items: keptItems, shown, total, words: onMapWords(shown, total) };
}

// ── THE AUTO FIT (the shared one's numbers: mapAutoFit.ts = adsblayer AutoZoom) ─────────────────────────────────────
/** ★ FIT TO's points, the furthest 5 % trimmed (the page's trkTrim), and the receiver. */
export function fitPoints(items: readonly TrackItem[], group: string, rx: { lat: number; lon: number } | null): Array<{ lat: number; lon: number }> {
  const M = adsb().maths;
  let pts = items.filter((i) => !(i as { _nofit?: boolean })._nofit && (!group || (i as { _fg?: string })._fg === group))
    .map((i) => ({ lat: i.lat, lon: i.lon })).filter((p) => Number.isFinite(p.lat) && Number.isFinite(p.lon));
  if (rx && pts.length >= 20) {
    const byD = pts.map((p) => ({ p, d: M.distNm(rx.lat, rx.lon, p.lat, p.lon) })).sort((a, b) => a.d - b.d);
    pts = byD.slice(0, Math.ceil(byD.length * 0.95)).map((x) => x.p);
  }
  return pts;
}
/** The camera that frames them (adsblayer cameraFor, fit mode — the receiver inside, the box centred). GL zoom ≤ 10. */
export function fitCamera(pts: Array<{ lat: number; lon: number }>, rx: { lat: number; lon: number } | null, w: number, h: number,
                          inset: { l: number; r: number; t: number; b: number }): { center: { lat: number; lon: number }; zoom: number } | null {
  if (!pts.length) return null;
  const M = adsb().maths;
  const cw = Math.max(80, w - inset.l - inset.r), ch = Math.max(80, h - inset.t - inset.b);
  return M.cameraFor({ points: pts, rx, fit: true, w: cw, h: ch, pad: 48, tileSize: 512, minZoom: 1.5, maxZoom: 10 });
}

// ── THE AIRCRAFT CARD (adsblayer cardHtml's rows, as .trkCard HTML for the shared card renderer) ───────────────────
const esc = (s: unknown) => String(s ?? '').replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c] as string));
export function acCardHtml(a: any, rx: { lat: number; lon: number } | null, where: { lat: number; lon: number } | null): string {
  const M = adsb().maths;
  const name = String(a.flight ?? '').replace(/[^A-Za-z0-9 -]/g, '').trim() || String(a.r || '') || String(a.hex || '').toUpperCase();
  const rows: string[] = [];
  const row = (k: string, v: unknown) => { if (v) rows.push(`<div class="r"><span class="k">${esc(k)}</span><span class="v">${esc(v)}</span></div>`); };
  const lines: string[] = [];
  const line = (t: string) => { if (t) lines.push(`<div class="l">${esc(t)}</div>`); };
  line([a.t, a.desc, a.r].filter(Boolean).join(' · '));
  line([a.opName || '', a.countryName || a.country ? `${M.flagEmoji ? M.flagEmoji(a.country) || '' : ''} ${a.countryName || a.country}`.trim() : ''].filter(Boolean).join(' · '));
  line([M.isMilitary(a) ? 'MILITARY' : '', M.WAKE[a.wtc] ? M.WAKE[a.wtc] + ' wake' : '', M.engText(a.eng)].filter(Boolean).join(' · '));
  const rt = a.route && typeof a.route === 'object' ? a.route : null;
  if (rt && rt.from && rt.to) {
    const end = (code: string, iata: string, nm: string, place: string) => { const n = M.shortAirport(nm) || place || ''; return (iata || code) + (n ? ' ' + n : ''); };
    line((rt.plausible === false ? '' : '✈ ') + end(rt.from, rt.fromIata, rt.fromName, rt.fromPlace) + ' → ' + end(rt.to, rt.toIata, rt.toName, rt.toPlace));
  }
  const g = num(a.alt_geom);
  row('Altitude', M.altText(a.alt_baro) + (g != null && a.alt_baro !== 'ground' ? `  (GNSS ${Math.round(g).toLocaleString('en-GB')} ft)` : ''));
  row(M.vsLabel(a.baro_rate), M.vsCardText(a.baro_rate, a.alt_baro === 'ground' ? null : a.alt_baro));
  row('Speed', num(a.gs) != null ? Math.round(num(a.gs) as number) + ' kt' : '');
  const tk = num(a.track);
  row('Track', tk != null ? `${Math.round(tk)}° ${M.cardinal(tk)}${a.trkSrc === 'derived' ? ' (from its last two positions)' : ''}` : '');
  row('Squawk', a.squawk ? String(a.squawk).replace(/[^0-7]/g, '').slice(0, 4) : '');
  if (rx && where) {
    const d = M.distNm(rx.lat, rx.lon, where.lat, where.lon), b = M.bearingDeg(rx.lat, rx.lon, where.lat, where.lon);
    row('From you', `${d < 10 ? d.toFixed(1) : Math.round(d)} NM · ${Math.round(b)}° ${M.cardinal(b)}`);
  }
  row('Tracked', num(a.tracked_nm) != null && (num(a.tracked_nm) as number) >= 1 ? Math.round(num(a.tracked_nm) as number) + ' NM' : '');
  if (Array.isArray(a.rowsExtra)) for (const x of a.rowsExtra.slice(0, 10)) if (Array.isArray(x)) row(String(x[0] || '').slice(0, 24), String(x[1] == null ? '' : x[1]).slice(0, 200));
  const seen = num(a.seen);
  row('Heard', seen == null ? '' : seen < 2 ? 'just now' : Math.round(seen) + ' s ago');
  row('Signal', num(a.rssi) != null ? `${(num(a.rssi) as number).toFixed(1)} dBFS${num(a.messages) != null ? ' · ' + a.messages + ' msgs' : ''}` : '');
  row('SNR', num(a.snr) != null ? Math.round(num(a.snr) as number) + ' dB' : '');
  const em = M.emergencyOf(a);
  return `<div class="trkCard"><div class="t"><b>${esc(name)}</b>${em ? ` <span style="color:#ff5040">${esc(typeof em === 'string' ? em : 'EMERGENCY')}</span>` : ''}</div>${lines.join('')}${rows.join('')}</div>`;
}

// ── NDB BEACONS (ndblayer.js's marker and labels, on the AIR & SEA map while NDB is live) ───────────────────────────
let ndbLib: any = null;
function ndbL(): any {
  if (ndbLib) return ndbLib;
  const g: any = globalThis as any;
  adsb();   // ★ ndblayer.js refuses without the ADS-B layer's rings
  if (!g.VibeNdbLayer) require('../../web/mapkit/ndblayer.js');
  ndbLib = g.VibeNdbLayer;
  return ndbLib;
}
export interface NdbFeedBeacon { key: string; ident: string; label: string; lat: number; lon: number; bars: number; stale: boolean; kind: string }
/** ★ ndblayer markerImage as SVG (34 × 18: the beacon dot in its kind's colour, three ascending bars in BAR_ON's) —
 *  the colours from ndblayer.js itself. */
export function ndbMarkerSvg(bars: number, kind: string, stale: boolean): string {
  const ON: Record<number, string> = ndbL().BAR_ON;
  const dot = kind === 'cand' ? 'rgba(255,184,51,0.55)' : kind === 'near' ? '#ffe066' : '#ffb000';
  const parts = [`<circle cx="9" cy="9" r="5.5" fill="rgba(0,0,0,0.6)"/>`];
  if (kind === 'sus') parts.push('<circle cx="9" cy="9" r="4.2" fill="none" stroke="#8fc3ff" stroke-width="1.6" stroke-dasharray="2 1.5"/>');
  else parts.push(`<circle cx="9" cy="9" r="4.2" fill="${dot}"/><circle cx="9" cy="9" r="1.5" fill="rgba(0,0,0,0.7)"/>`);
  const hs = [6, 10, 14];
  for (let i = 0; i < 3; i++) {
    const bx = 18 + i * 5, bh = hs[i];
    parts.push(`<rect x="${bx - 0.75}" y="${15.75 - bh - 0.75}" width="4.5" height="${bh + 1.5}" fill="rgba(0,0,0,0.65)"/>`);
    parts.push(`<rect x="${bx}" y="${15 - bh}" width="3" height="${bh}" fill="${i < bars ? ON[bars] : 'rgba(255,184,51,0.22)'}"/>`);
  }
  return `<svg xmlns="http://www.w3.org/2000/svg" width="34" height="18" viewBox="0 0 34 18"><g opacity="${stale ? 0.45 : 1}">${parts.join('')}</g></svg>`;
}
export function ndbImageId(b: NdbFeedBeacon): string { return `ndb-${b.kind}-${b.bars}-${b.stale ? 's' : 'l'}`; }
export function ndbFeatures(beacons: readonly NdbFeedBeacon[], unheard: ReadonlyArray<{ lat: number; lon: number; ident: string }>, showUnheard: boolean):
    { b: FC; u: FC; images: Map<string, string> } {
  const images = new Map<string, string>();
  const b = fc(beacons.filter((x) => Number.isFinite(x.lat) && Number.isFinite(x.lon)).map((x) => {
    const img = ndbImageId(x); if (!images.has(img)) images.set(img, ndbMarkerSvg(x.bars, x.kind, x.stale));
    return pt(x.lon, x.lat, { k: x.key, img, l: x.label, st: x.stale, z: x.stale ? 0 : x.bars }, 'ndb:' + x.key);
  }));
  const u = showUnheard ? fc(unheard.filter((x) => Number.isFinite(x.lat) && Number.isFinite(x.lon)).map((x) => pt(x.lon, x.lat, { i: x.ident }))) : EMPTY_FC;
  return { b, u, images };
}

// ── THE KEY (the MAP card's fold — mapLegend.ts LegendItem rows; the page's own legend read back on the WebView map) ──
export function airSeaLegend(rangeAll: boolean, rangeShown: boolean): Array<Record<string, unknown>> {
  const T = tones(), M = adsb().maths;
  const out: Array<Record<string, unknown>> = [{ k: 'h', text: 'AIRCRAFT' },
    { k: 'row', text: 'Heard in the last 10 s', dot: `rgb(${T.fresh})` }, { k: 'row', text: '10 – 30 s ago', dot: `rgb(${T.aging})` },
    { k: 'row', text: 'Over 30 s ago', dot: `rgb(${T.stale})` }, { k: 'row', text: 'On the ground', dot: `rgb(${T.ground})` },
    { k: 'row', text: 'Military', dot: `rgb(${T.military})` }, { k: 'row', text: 'Emergency', dot: `rgb(${T.alert})` },
    { k: 'h', text: 'ALTITUDE ▲ climbing ▼ descending ● level' },
    { k: 'bar', stops: (M.ALT_HUES as Array<[number, number]>).map(([ft]) => M.altColour(ft, THEME)) },
    { k: 'axis', labels: ['0', '10k', '20k', '30k', '40k ft'] }];
  if (rangeShown) out.push({ k: 'row', text: 'ADS-B RANGE — furthest heard per bearing', dot: 'rgb(255,56,210)', sq: true },
                          { k: 'check', text: 'All-time outline', on: rangeAll, i: 0 });
  return out;
}
