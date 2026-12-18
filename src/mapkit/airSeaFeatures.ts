/**
 * airSeaFeatures.ts — ★★★ THE NATIVE AIR & SEA MAP's FEATURES (src/components/nativemap/NativeTrackMap.tsx — every track kind): what the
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
  /** the last position offered to the live range outline (liveRangeFix's s.rg) — counted on the second consistent one */
  rg?: { lat: number; lon: number; t: number } | null;
}
/** ★★ THE LIVE RANGE OUTLINE (adsblayer liveRangeFix): what this map has heard since it opened, binned per degree around
 *  the receiver. The WebView grows its magenta outline from these between the server's 15-minute answers; so does this. */
export interface LiveRange { km: number[]; c: { lat: number; lon: number } | null; n: number }
export function newLiveRange(): LiveRange { return { km: new Array(adsb().maths.RANGE_BINS).fill(0), c: null, n: 0 }; }
/** One aircraft's new fix, the layer's rule: never a datalink or off-site position (and it clears the pair), counted only
 *  on the second consistent fix in a row; a receiver moved more than 5 km starts the bins again. → true when it grew. */
export function liveRangeFix(lr: LiveRange, s: AcState, fix: { lat: number; lon: number }, posT: number, sparse: boolean,
                             centre: { lat: number; lon: number } | null): boolean {
  const M = adsb().maths;
  if (sparse) { s.rg = null; return false; }
  const prev = s.rg ?? null;
  s.rg = { lat: fix.lat, lon: fix.lon, t: posT };
  if (!M.rangeConsistent(prev, s.rg) || !centre) return false;
  if (!lr.c || M.distNm(lr.c.lat, lr.c.lon, centre.lat, centre.lon) * 1852 > 5000) { lr.km = new Array(M.RANGE_BINS).fill(0); lr.n = 0; }
  lr.c = centre;
  if (!M.rangeOffer(lr.km, centre.lat, centre.lon, fix.lat, fix.lon)) return false;
  lr.n++;
  return true;
}
export type AcStore = Map<string, AcState>;

const num = (v: unknown): number | null => (typeof v === 'number' && Number.isFinite(v) ? v : typeof v === 'string' && v.trim() !== '' && Number.isFinite(Number(v)) ? Number(v) : null);

/** ★ One report in: each aircraft's fix, kind and own trail (trailPush — the layer's rule); the ones gone are dropped. */
export function ingestAircraft(store: AcStore, items: readonly { key: string; _adsb?: unknown }[], nowMs: number, trailPts: number,
                               live?: { lr: LiveRange; centre: { lat: number; lon: number } | null }): boolean {
  let grew = false;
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
    const same = !!s && Math.abs(s.fix.lat - lat) < 1e-7 && Math.abs(s.fix.lon - lon) < 1e-7;
    if (!s) { s = { hex, key: it.key, a, fix, kind: L.maths.iconClassOf(a), tr: [], seenAt: nowMs }; store.set(hex, s); }
    else { s.a = a; s.key = it.key; s.fix = fix; s.kind = L.maths.iconClassOf(a); s.seenAt = nowMs; }
    // ★ the outline grows live (the position's own time, seen_pos up to an hour — b96-rangefeed); the same fix again is not offered
    if (live && !same && liveRangeFix(live.lr, s, fix, nowMs - Math.min(3600, age) * 1000, !!a.sparse || a.offsite === true, live.centre)) grew = true;
    const alt = a.alt_baro === 'ground' ? 0 : num(a.alt_baro);
    L.maths.trailPush(s.tr, lat, lon, alt, fix.t);   // ★★★ 12-14 the time: a fix no aircraft could have flown to waits (adsblayer trailPush)
    if (s.tr.length > trailPts) s.tr.splice(0, s.tr.length - trailPts);
  }
  for (const h of [...store.keys()]) if (!seen.has(h)) store.delete(h);
  return grew;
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
/* ★★ 12-14 A STORED TRAIL's GAPS ARE DASHED, as the web draws them (Stuart: BA004Y London ⇄ Hamburg drawn as solid lines
 *  — the server's /adsb/trail points carry their time [lat, lon, alt, t]; the app dropped it, so check-ins hours apart
 *  were joined like a flown track). trailGaps / trailGapLines are the layer's own: the gap clear in the gradient, a
 *  dashed line in its place. */
export function acTrail(pts: Array<[number, number, number | null] | [number, number, number | null, number]>, now: { lat: number; lon: number } | null):
    { fc: FC; gradient: unknown; gaps: FC } | null {
  const M = adsb().maths;
  const all: any[] = now ? [...pts, [now.lat, now.lon, pts.length ? pts[pts.length - 1][2] : null]] : pts.slice();
  if (all.length < 2) return null;
  const gaps = M.trailGaps(all);
  const g = M.trailGradient(all, THEME, 1, gaps);
  if (!g) return null;
  return { fc: fc([{ type: 'Feature', properties: {}, geometry: { type: 'LineString', coordinates: all.map((p) => [p[1], p[0]]) } }]), gradient: g,
           gaps: fc(M.trailGapLines(all, THEME, 1, gaps)) };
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

/** ★ beta98 THE CITY NAMES WIN (adsblayer cityBoxes / tracklayer cityRects): the basemap's capitals and cities over
 *  100k that MapLibre has placed — a capital (kind 1) or a population band of 3 or less — boxed above their dot by their
 *  text size and the monospace advance (0.62 em + 4). No label may cover one (but the selected's / an emergency's). */
export const PLACE_LAYERS = ['places-a', 'places-b', 'places-c', 'places-d', 'places-a-top', 'places-b-top', 'places-c-top', 'places-d-top'];
export interface CityName { lat: number; lon: number; name: string; size: number }
export function isMajorCity(props: Record<string, unknown> | null | undefined): boolean {
  const pr = props || {};
  const band = pr.pr != null ? Number(pr.pr) : pr.rank != null ? Number(pr.rank) : 9;
  return Number(pr.kind) === 1 || band <= 3;
}
export function cityBoxes(v: View, cities: readonly CityName[]): Array<{ x0: number; x1: number; y0: number; y1: number }> {
  return cities.map((c) => {
    const p = project(v, c.lat, c.lon), w = c.name.length * c.size * 0.62 + 4, by = p.y - c.size * 0.8;
    return { x0: p.x - w / 2, x1: p.x + w / 2, y0: by - c.size * 1.2, y1: by + 2 };
  });
}

/** ★★ THE AIRCRAFT'S LABELS — adsblayer decideLabels + placeLabels: a label sits right of its icon and is kept only if it
 *  overlaps no kept label and no OTHER aircraft; the ones shown stay (sticky), then the selected, an emergency, then the
 *  nearest to the receiver; its box is the layer's ((longest line + 2) × 6.1 + 4 by lines × 11.5 + 2). Aircraft only —
 *  the items' names are the tracklayer's own pass (placeItemLabels), as on the WebView. Returns the keys labelled. */
export function placeAcLabels(v: View, ac: Array<{ key: string; lat: number; lon: number; lines: string[]; sel: boolean; em: boolean }>,
                              rx: { lat: number; lon: number } | null, prev: ReadonlySet<string>, max: number, cities: readonly CityName[] = []): Set<string> {
  const M = adsb().maths, items: Array<{ id: string; x: number; y: number; w: number; h: number; pri: number }> = [];
  for (const a of ac) {
    const p = project(v, a.lat, a.lon);
    if (p.x < -20 || p.y < -20 || p.x > v.w + 20 || p.y > v.h + 20) continue;
    const lines = a.lines.filter((l) => l !== '');
    const w = (Math.max(0, ...lines.map((l) => l.length)) + 2) * 6.1 + 4, h = lines.length * 11.5 + 2;
    items.push({ id: a.key, x: p.x, y: p.y, w, h, pri: a.sel ? -2 : a.em ? -1 : rx ? M.distNm(rx.lat, rx.lon, a.lat, a.lon) : 0 });
  }
  return M.placeLabels(items, prev, v.w, v.h, max, cityBoxes(v, cities));
}

/** ★★ THE ITEMS' NAMES — tracklayer declutter(): best first (the selected, then the host's labelRank — _rk), a name sits
 *  3 px right of its icon; if that covers a placed name or another item's icon (or the receiver), it tries the icon's
 *  left, else it is not drawn (the icon always is). The font is .vtl-lb's: 600 10.5 px monospace, 1.2 line.
 *  Returns key → 'r' | 'l' for the names drawn. */
export const ITEM_LABEL_PX = 10.5;
const ITEM_CHAR = 0.6 * ITEM_LABEL_PX;
export function placeItemLabels(v: View, items: Array<{ key: string; lat: number; lon: number; label: string; rank: number; w: number; h: number; hasIcon: boolean }>,
                                selected: string | null, rxAt: { lat: number; lon: number } | null, cities: readonly CityName[] = []): Map<string, 'r' | 'l'> {
  type R = { x0: number; x1: number; y0: number; y1: number };
  const hit = (a: R, b: R) => a.x0 < b.x1 && a.x1 > b.x0 && a.y0 < b.y1 && a.y1 > b.y0;
  const icons: Array<{ k: string; r: R }> = [], arr: Array<{ k: string; x: number; y: number; w: number; tw: number; rank: number }> = [];
  for (const it of items) {
    const p = project(v, it.lat, it.lon);
    if (p.x < -60 || p.y < -60 || p.x > v.w + 60 || p.y > v.h + 60) continue;
    if (it.hasIcon) icons.push({ k: it.key, r: { x0: p.x - it.w / 2, x1: p.x + it.w / 2, y0: p.y - it.h / 2, y1: p.y + it.h / 2 } });
    if (it.label) arr.push({ k: it.key, x: p.x, y: p.y, w: it.hasIcon ? it.w : 0, tw: it.label.length * ITEM_CHAR, rank: it.key === selected ? Infinity : it.rank });
  }
  if (rxAt) { const p = project(v, rxAt.lat, rxAt.lon); icons.push({ k: '', r: { x0: p.x - 11, x1: p.x + 11, y0: p.y - 22, y1: p.y } }); }
  arr.sort((a, b) => b.rank - a.rank);
  const placed: R[] = cityBoxes(v, cities), out = new Map<string, 'r' | 'l'>(), LH = ITEM_LABEL_PX * 1.2;
  const clash = (k: string, r: R) => placed.some((q) => hit(r, q)) || icons.some((i) => i.k !== k && hit(r, i.r));
  for (const a of arr) {
    const y0 = a.y - LH / 2, y1 = a.y + LH / 2;
    const right = { x0: a.x + a.w / 2 + 3, x1: a.x + a.w / 2 + 3 + a.tw, y0, y1 };
    if (!clash(a.k, right)) { placed.push(right); out.set(a.k, 'r'); continue; }
    const left = { x0: a.x - a.w / 2 - 3 - a.tw, x1: a.x - a.w / 2 - 3, y0, y1 };
    if (!clash(a.k, left) || a.rank === Infinity) { placed.push(left); out.set(a.k, 'l'); }
  }
  return out;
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
export function rangeFeatures(rx: { lat: number; lon: number } | null, r: RangeData | null, all: boolean, lr?: LiveRange | null): FC {
  const M = adsb().maths;
  const c = rangeCentre(rx, r);
  const liveHas = !!lr && lr.km.some((v) => v > 0);
  if (!c || (!r && !liveHas)) return EMPTY_FC;
  // ★ the live bins only count around (within 5 km of) the centre they were collected on (the layer's rangeGeo)
  const live = liveHas && lr!.c && M.distNm(lr!.c.lat, lr!.c.lon, c.lat, c.lon) * 1852 <= 5000 ? lr!.km : null;
  const w = M.rangeRing(c.lat, c.lon, M.rangeShape(M.rangeMerge(r ? r.km : null, live)));
  const a = all && r && r.window !== 0 ? M.rangeRing(c.lat, c.lon, M.rangeShape(M.rangeMerge(r.allKm, live))) : null;
  const f: F[] = [];
  if (a) f.push({ type: 'Feature', properties: { k: 'a' }, geometry: { type: 'LineString', coordinates: a } });
  if (w) {
    f.push({ type: 'Feature', properties: { k: 'w' }, geometry: { type: 'Polygon', coordinates: [w] } });
    f.push({ type: 'Feature', properties: { k: 'l', t: M.RANGE_LABEL }, geometry: { type: 'LineString', coordinates: w } });
  }
  return fc(f);
}
/** The outline's centre: the server's own (once its range answer has one), else the receiver (the layer's drawCentre). */
export function rangeCentre(rx: { lat: number; lon: number } | null, r: RangeData | null): { lat: number; lon: number } | null {
  return r && r.lat != null && r.lon != null && Number.isFinite(r.lat) && Number.isFinite(r.lon) && !(r.lat === 0 && r.lon === 0) ? { lat: r.lat, lon: r.lon } : rx;
}
/** The centre the live bins are collected around: the receiver, else the server's centre (the layer's liveCentre). */
export function liveCentreOf(rx: { lat: number; lon: number } | null, r: RangeData | null): { lat: number; lon: number } | null {
  return rx ?? (r && r.lat != null && r.lon != null && !(r.lat === 0 && r.lon === 0) ? { lat: r.lat, lon: r.lon } : null);
}
export function rxFeature(rx: { lat: number; lon: number } | null): FC { return rx ? fc([pt(rx.lon, rx.lat, {})]) : EMPTY_FC; }
export function rxSvg(): string { return adsb().shared.RX_SVG; }

// ── THE ITEMS (tracklayer's markers) ────────────────────────────────────────────────────────────────────────────────
/** ★ An item's icon HTML read back into what native draws: the SVG (or a text box), and the wrappers the page applies as
 *  CSS — a rotation (rotate(Xdeg) → icon-rotate, so 360 headings are ONE image), an opacity (the faded wrappers) and the
 *  DX halo's drop-shadow colour. `key` names the image: identical markup = one image, however many items use it. */
export interface IconSpec { key: string; svg: string | null; box: string | null; w: number; h: number; rot: number; op: number; halo: string | null }
/* ★★★ 12-17 READ ONCE PER ICON (dev/alloc, the Air & Sea map open: every item's icon HTML was matched, rewritten and hashed
 * on every build — the map's build made ~7 MB a time). By the icon object first (an item kept as it was), else by its
 * markup (the same icon on a remade item); the markup cache is bounded. IconSpec is never changed by its readers. */
const iconByObj = new WeakMap<object, IconSpec | null>();
const iconByHtml = new Map<string, IconSpec | null>();
export function iconSpec(ic: { html: string; w: number; h: number } | undefined): IconSpec | null {
  if (!ic) return null;
  const o = iconByObj.get(ic);
  if (o !== undefined) return o;
  const k = `${ic.w}x${ic.h}|${ic.html}`;
  let sp = iconByHtml.get(k);
  if (sp === undefined) {
    sp = iconSpecMake(ic);
    if (iconByHtml.size >= 4000) iconByHtml.clear();
    iconByHtml.set(k, sp);
  }
  iconByObj.set(ic, sp);
  return sp;
}
function iconSpecMake(ic: { html: string; w: number; h: number }): IconSpec | null {
  if (!ic.html || !(ic.w > 1) || !(ic.h > 1)) return null;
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

export interface ItemDrawn { key: string; lat: number; lon: number; label: string; pri: number; rank: number; w: number; h: number; hasIcon: boolean }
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
    // ★ every drawn item is an obstacle to the others' names (its icon box), whether or not it has a name of its own
    drawn.push({ key: it.key, lat: it.lat, lon: it.lon, label: it._lb || '', pri: it.key === o.selected ? -1 : 5 - Math.min(4, (it._rk ?? 0) / 1e3),
                 rank: Number(it._rk) || 0, w: sp ? sp.w : 0, h: sp ? sp.h : 0, hasIcon: !!sp && !hidden });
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
/* ══ THE AIRCRAFT CARD — adsblayer's own popup (cardHtml), as data the native map draws in the same amber card ══════════
 *  The same lines, rows, links and credits in the same order, from the layer's own helpers (maths.*): the native card
 *  says what the WebView's says. Only the photo is not carried (photoFor is the page's: Planespotters' API, per card). */
export interface AcCardRow { k: string; v: string; sec?: boolean; ra?: boolean; dim?: string; snr?: { text: string; bg: string } }
export interface AcCardModel {
  name: string; sub: string; em: string;
  /** the identity block's lines: plain (l), dim (d), the route (rt), a route it is nowhere near (off) */
  ids: Array<{ t: string; cls: 'l' | 'd' | 'rt' | 'off' }>;
  rows: AcCardRow[];
  links: Array<{ label: string; url: string }>;
  credit: boolean;
  logo: string | null; badge: string; sil: string | null;
}
export const AC_CREDIT = {
  mictronics: 'https://github.com/Mictronics/aircraft-database',
  odc: 'https://opendatacommons.org/licenses/by/1-0/',
  vrs: 'https://github.com/vradarserver/standing-data',
};
const stripTags = (h: string) => h.replace(/<[^>]*>/g, '').replace(/&amp;/g, '&').replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"').replace(/&#39;/g, "'").trim();
/** adsblayer cardHtml(s), its content as data. a = the aircraft's report, hex its address, where its fix. */
export function acCardModel(a: any, hex: string, rx: { lat: number; lon: number } | null, where: { lat: number; lon: number } | null,
                            imageBase: string | null): AcCardModel {
  const M = adsb().maths;
  const name = M.cleanFlight(a.flight) || String(a.r || '') || hex.toUpperCase();
  const rows: AcCardRow[] = [];
  const row = (k: string, v: unknown) => { if (v) rows.push({ k, v: String(v) }); };
  const known = !!(a.r || a.t || a.opName || a.country || a.route);
  const ids: AcCardModel['ids'] = [];
  const line = (t: string, cls: 'l' | 'd' | 'rt' | 'off' = 'l') => { if (t) ids.push({ t, cls }); };
  line([a.t, a.desc, a.r].filter(Boolean).join(' \u00b7 ') + (M.SPECIES[a.species] ? ' (' + M.SPECIES[a.species] + ')' : ''));
  const fl = M.flagOrCode(a.country);
  line([a.opName ? String(a.opName) : '', a.countryName || a.country ? (fl ? fl + ' ' : '') + String(a.countryName || a.country) : ''].filter(Boolean).join(' \u00b7 '));
  line([M.isMilitary(a) ? 'MILITARY' : '', M.WAKE[a.wtc] ? M.WAKE[a.wtc] + ' wake' : '', M.engText(a.eng)].filter(Boolean).join(' \u00b7 '), 'd');
  const rt = a.route && typeof a.route === 'object' ? a.route : null;
  if (rt && rt.from && rt.to) {
    const end = (code: string, iata: string, nm: string, place: string) => { const n = M.shortAirport(nm) || place || ''; return (iata || code) + (n ? ' ' + n : ''); };
    let txt = end(rt.from, rt.fromIata, rt.fromName, rt.fromPlace) + ' \u2192 ' + end(rt.to, rt.toIata, rt.toName, rt.toPlace);
    if (Array.isArray(rt.stops) && rt.stops.length > 2) txt += ' (' + rt.stops.join(' \u2013 ') + ')';
    line(rt.plausible === false ? txt : '\u2708 ' + txt, rt.plausible === false ? 'off' : 'rt');
  }
  const g = num(a.alt_geom);
  row('Altitude', M.altText(a.alt_baro) + (g != null && a.alt_baro !== 'ground' ? '  (GNSS ' + Math.round(g).toLocaleString('en-GB') + ' ft)' : ''));
  row(M.vsLabel(a.baro_rate), M.vsCardText(a.baro_rate, a.alt_baro === 'ground' ? null : a.alt_baro));
  row('Speed', num(a.gs) != null ? Math.round(num(a.gs) as number) + ' kt' : '');
  const tk = num(a.track);
  row('Track', tk != null ? Math.round(tk) + '\u00b0 ' + M.cardinal(tk) + (a.trkSrc === 'derived' ? ' (from its last two positions)' : '') : '');
  row('Squawk', a.squawk ? String(a.squawk).replace(/[^0-7]/g, '').slice(0, 4) : '');
  // ★ the Mode S rows: the layer's own HTML rows, read back into cells (its section line, a TCAS advisory in red)
  for (const tr of M.commbRows(a.commb) as string[]) {
    const tds = [...tr.matchAll(/<td([^>]*)>([\s\S]*?)<\/td>/g)];
    if (tds.length === 1) { rows.push({ k: stripTags(tds[0][2]), v: '', sec: true }); continue; }
    if (tds.length < 2) continue;
    const v = tds[1][2], ra = /class="ra"/.test(v), d = v.match(/<span class="d">([\s\S]*?)<\/span>/);
    rows.push({ k: stripTags(tds[0][2]), v: stripTags(d ? v.replace(d[0], '') : v), ra, dim: d ? stripTags(d[1]) : undefined });
  }
  if (rx && where) {
    const d = M.distNm(rx.lat, rx.lon, where.lat, where.lon), b = M.bearingDeg(rx.lat, rx.lon, where.lat, where.lon);
    row('From you', (d < 10 ? d.toFixed(1) : Math.round(d)) + ' NM \u00b7 ' + Math.round(b) + '\u00b0 ' + M.cardinal(b));
  }
  row('Tracked', num(a.tracked_nm) != null && (num(a.tracked_nm) as number) >= 1 ? Math.round(num(a.tracked_nm) as number) + ' NM' : '');
  if (!a.t) row('Type', M.CAT_NAME[String(a.category || '').toUpperCase()] || '');
  if (Array.isArray(a.rowsExtra)) for (const x of a.rowsExtra.slice(0, 10)) if (Array.isArray(x)) row(String(x[0] || '').slice(0, 24), String(x[1] == null ? '' : x[1]).slice(0, 200));
  const seen = num(a.seen);
  row('Heard', seen == null ? '' : seen < 2 ? 'just now' : Math.round(seen) + ' s ago');
  row('Signal', num(a.rssi) != null ? (num(a.rssi) as number).toFixed(1) + ' dBFS' + (num(a.messages) != null ? ' \u00b7 ' + a.messages + ' msgs' : '') : '');
  const snr = num(a.snr);
  if (snr != null) {
    const S = M.SNR_ADSB, m = snr - S.thr;
    rows.push({ k: 'SNR', v: 'last few replies', snr: { text: Math.round(snr) + ' dB', bg: m < 3 ? S.red : m < 6 ? S.amber : S.green } });
  }
  const lk = M.imgKey(a.logo), sk = M.imgKey(a.sil);
  const logo = imageBase != null && lk ? imageBase + 'logo/' + lk : null;
  const badge = !logo && M.opBadge(a) ? String(M.opBadge(a)) : '';
  const sil = imageBase != null && sk ? imageBase + 'silhouette/' + sk : null;
  const icao = /^[0-9a-f]{6}$/.test(hex) ? hex : '';
  const reg = String(a.r || '').trim();
  const links: AcCardModel['links'] = [];
  if (icao) links.push({ label: 'ADS-B Exchange', url: 'https://globe.adsbexchange.com/?icao=' + icao });
  if (icao) links.push({ label: 'FlightAware', url: 'https://www.flightaware.com/live/modes/' + icao + '/redirect' });
  if (reg) links.push({ label: 'Flightradar24', url: 'https://www.flightradar24.com/data/aircraft/' + encodeURIComponent(reg.toLowerCase()) });
  if (icao) links.push({ label: 'Planespotters', url: 'https://www.planespotters.net/hex/' + icao.toUpperCase() });
  const sub = M.cleanFlight(a.flight) || a.r ? hex.toUpperCase() : '';
  const em = M.emergencyOf(a);
  return { name, sub, em: em ? String(em) : '', ids, rows, links, credit: known, logo, badge, sil };
}

/** ★ WHERE THE CARD SITS: MapLibre GL's Popup rule (its _update), so the native card lands where the WebView's does —
 *  above the aircraft, flipped below it near the top, pushed to a side near an edge; the tip points at the aircraft.
 *  pt = the aircraft on screen, w × h = the card with its 10 px tip, W × H = the map, offset = the layer's 16 px. */
export type PopAnchor = 'top' | 'bottom' | 'left' | 'right' | 'top-left' | 'top-right' | 'bottom-left' | 'bottom-right';
export function popupPlace(pt: { x: number; y: number }, w: number, h: number, W: number, H: number, offset = 16): { x: number; y: number; anchor: PopAnchor } {
  const parts: string[] = [];
  if (pt.y - offset < h) parts.push('top');
  else if (pt.y > H - h) parts.push('bottom');
  if (pt.x < w / 2) parts.push('left');
  else if (pt.x > W - w / 2) parts.push('right');
  const anchor = (parts.length ? parts.join('-') : 'bottom') as PopAnchor;
  const c = Math.round(Math.sqrt(0.5 * offset * offset));
  const off: Record<PopAnchor, [number, number]> = { top: [0, offset], bottom: [0, -offset], left: [offset, 0], right: [-offset, 0],
    'top-left': [c, c], 'top-right': [-c, c], 'bottom-left': [c, -c], 'bottom-right': [-c, -c] };
  const tr: Record<PopAnchor, [number, number]> = { top: [-0.5, 0], bottom: [-0.5, -1], left: [0, -0.5], right: [-1, -0.5],
    'top-left': [0, 0], 'top-right': [-1, 0], 'bottom-left': [0, -1], 'bottom-right': [-1, -1] };
  return { x: Math.round(pt.x + off[anchor][0] + tr[anchor][0] * w), y: Math.round(pt.y + off[anchor][1] + tr[anchor][1] * h), anchor };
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

/** ★★★ 12-17 A SHAPE'S FINGERPRINT AS NUMBERS, NOT TEXT (Stuart's Mac, 7021, Air & Sea + SNAP: the app grew to 2.8 GB;
 *  Hermes ALLOCATED 2.85 GB in 68 s — 42 MB/s — and ran ~35 collections a second). fcSig wrote every non-point geometry
 *  out whole with JSON.stringify — ~900 sea-area outlines, trails and arcs on every data batch — megabyte strings that
 *  Hermes keeps outside its heap and frees only on a full sweep. Now: two 32-bit hashes over every coordinate (to 1e-7°,
 *  finer than any pixel) plus the count — no string per point, and the same verdict: equal shapes, equal fingerprint.
 *  Walked every time (no memo by object: a trail's coordinates may grow in place). */
export function geomSig(g: unknown): string {
  if (g == null || typeof g !== 'object') return String(g);
  let h1 = 0x811c9dc5 | 0, h2 = 0x01000193 | 0, n = 0;
  const walk = (v: unknown): void => {
    if (Array.isArray(v)) { h1 = Math.imul(h1 ^ 0x5b, 16777619); for (let i = 0; i < v.length; i++) walk(v[i]); h2 = Math.imul(h2 ^ 0x5d, 2246822519); return; }
    if (typeof v === 'number') {
      const x = Math.round(v * 1e7) | 0, y = Math.floor(v * 1e7 / 4294967296) | 0;
      h1 = Math.imul(h1 ^ x, 16777619); h1 = Math.imul(h1 ^ y, 16777619);
      h2 = Math.imul(h2 ^ (x >>> 16 | x << 16), 2246822519) + y | 0; h2 = h2 ^ (h2 >>> 13);
      n++; return;
    }
    if (v && typeof v === 'object') { for (const k in v as Record<string, unknown>) { const t = k.length ? k.charCodeAt(0) * 31 + k.length : 0; h1 = Math.imul(h1 ^ t, 16777619); walk((v as Record<string, unknown>)[k]); } return; }
    if (typeof v === 'string') { for (let i = 0; i < v.length; i++) h1 = Math.imul(h1 ^ v.charCodeAt(i), 16777619); return; }
    h1 = Math.imul(h1 ^ (v ? 1 : 2), 16777619);
  };
  walk(g);
  return (h1 >>> 0).toString(36) + '.' + (h2 >>> 0).toString(36) + '.' + n;
}

/** ★★★ 12-14 a layer's drawing as a string: each feature's id, place (Points to the quantum q degrees — half a pixel at the
 *  zoom; other geometry whole) and every property (numbers to 0.1). Equal strings = MapLibre would draw the same. */
export function fcSig(fc: { features: Array<{ id?: unknown; geometry: any; properties: any }> }, q: number): string {
  /* ★★★ 12-17 THE SAME VERDICT, NO TEXT (7027 dev/alloc: the items' fingerprint made 2.1 MB of strings per build, 19 builds
   *  in 30 s). Every part that went into the string now goes into two 32-bit hashes, character by character and number by
   *  number — the id, a point's place to the quantum, every property (numbers to 0.1, arrays joined, the rest as text), in
   *  order — plus the feature count. Equal drawings give equal results, as before; a change anywhere changes them. */
  let h1 = 0x811c9dc5 | 0, h2 = 0x01000193 | 0;
  const ch = (c: number) => { h1 = Math.imul(h1 ^ c, 16777619); h2 = Math.imul(h2 ^ c, 2246822519) + 0x9e37 | 0; };
  const str = (x: string) => { for (let i = 0; i < x.length; i++) ch(x.charCodeAt(i)); ch(0xfffe); };
  const num = (x: number) => { const a = x | 0, b = Math.floor(x / 4294967296) | 0; ch(a); ch(b); ch(Number.isFinite(x) ? 1 : 2); };
  for (const f of fc.features) {
    const g = f.geometry;
    str(String(f.id ?? ''));
    if (g && g.type === 'Point') { num(Math.round(g.coordinates[0] / q)); num(Math.round(g.coordinates[1] / q)); }
    else str(geomSig(g));
    const p = f.properties;
    if (p) for (const k in p) {
      str(k); const v = p[k];
      if (typeof v === 'number') num(Math.round(v * 10));
      else if (Array.isArray(v)) { for (const e of v) str(String(e)); ch(0xfffd); }
      else str(String(v));
    }
    ch(0xfffc);
  }
  return (h1 >>> 0).toString(36) + '.' + (h2 >>> 0).toString(36) + '.' + fc.features.length;
}
