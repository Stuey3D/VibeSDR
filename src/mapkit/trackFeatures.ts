/**
 * trackFeatures.ts — ★★★ 12-15 THE NATIVE TRACK MAP's shared drawing for every track kind (src/mapkit/trackKinds.ts),
 * beside airSeaFeatures.ts (the items, shapes, trails, aircraft — those builders are shared as they are). What the page's
 * track layer did in the DOM and the Air & Sea map had no need of:
 *
 *   · declutterTrack — tracklayer declutter(): CLUSTERS (clusterPass: below clusterZoom, best first, an item within
 *     clusterPx of one standing joins it and the standing one carries the count; clusterAlways groups gather at every
 *     zoom where their icons overlap; the selected one always stands), an icon hidden below its _mz is no obstacle, the
 *     NAMES (right of the icon, else its left, else none), then the YIELDING items (opts.yieldGroups / _y: the weather
 *     pills) last — hidden wherever they would cover an icon, a placed name or another kept pill.
 *   · clusterBadgeFeatures — the count on the standing marker (.vtl-cl: a 15 pt amber pill on the icon's top-right corner).
 *   · meshRouteFeatures — MESH_ROUTE_JS (src/utils/meshRoute.ts): the joining lines (solid · dashed "likely" · dotted gap),
 *     the arrowheads at their middles, the hop badges, revealed a tick at a time.
 *
 * ★ Pure (no React Native): scripts/test_native_trackmaps.ts runs it in Node.
 */
/* eslint-disable @typescript-eslint/no-explicit-any */
import { project, cityBoxes, ITEM_LABEL_PX, type View, type CityName } from './airSeaFeatures';
import type { MeshRoute } from '../utils/meshRoute';

type F = GeoJSON.Feature;
type FC = GeoJSON.FeatureCollection;
const fc = (features: F[]): FC => ({ type: 'FeatureCollection', features });

export interface DeclutterIn {
  key: string; lat: number; lon: number; label: string; rank: number; w: number; h: number; hasIcon: boolean;
  /** the cluster group ('' = none) */
  group?: string;
  /** a yielding item (the group is in yieldGroups, or the item's own _y) */
  yields?: boolean;
  /** its icon is hidden at this zoom (_mz): no obstacle, no name */
  zhid?: boolean;
}
export interface DeclutterOpts {
  selected: string | null;
  rx: { lat: number; lon: number } | null;
  cities?: readonly CityName[];
  /** names drawn at all (zoom ≥ labelZoom) */
  labelsOn: boolean;
  clusters?: { zoomGL: number; px: number; always: readonly string[] } | null;
}
export interface DeclutterOut {
  /** key → which side its name is drawn */
  labels: Map<string, 'r' | 'l'>;
  /** gathered into another (clHid), or a yielding item that gave way (yhid): not drawn */
  hidden: Set<string>;
  /** the standing marker → the keys gathered into it */
  heads: Map<string, string[]>;
}

type R = { x0: number; x1: number; y0: number; y1: number };
const hit = (a: R, b: R) => a.x0 < b.x1 && a.x1 > b.x0 && a.y0 < b.y1 && a.y1 > b.y0;
const ITEM_CHAR = 0.6 * ITEM_LABEL_PX;

/** ★★ tracklayer declutter() — clusters, names, yielding items. With no groups and no yielding items the names are
 *  placeItemLabels' exactly (scripts/test_native_trackmaps.ts checks it). */
export function declutterTrack(v: View, items: readonly DeclutterIn[], o: DeclutterOpts): DeclutterOut {
  const hidden = new Set<string>(), heads = new Map<string, string[]>(), labels = new Map<string, 'r' | 'l'>();
  const rankOf = (it: DeclutterIn) => (it.key === o.selected ? Infinity : it.rank);
  // ── the clusters (screen space; best first; the selected one always stands) ──
  const cl = o.clusters;
  if (cl) {
    const zoomedOut = v.zoom < cl.zoomGL;
    const arr = items.filter((it) => !!it.group).map((it) => ({ it, g: it.group as string, rank: rankOf(it), pt: null as { x: number; y: number } | null }))
      .sort((a, b) => b.rank - a.rank);
    const standing: typeof arr = [];
    for (const a of arr) {
      const always = cl.always.includes(a.g);
      let joined: (typeof arr)[number] | null = null;
      if (zoomedOut || always) {
        a.pt = project(v, a.it.lat, a.it.lon);
        for (const h of standing) {
          if (h.g !== a.g || !h.pt) continue;
          const nx = always ? ((h.it.w || 20) + (a.it.w || 20)) / 2 : cl.px, ny = always ? ((h.it.h || 20) + (a.it.h || 20)) / 2 : cl.px;
          if (Math.abs(h.pt.x - a.pt.x) < nx && Math.abs(h.pt.y - a.pt.y) < ny) { joined = h; break; }
        }
        if (joined && a.rank === Infinity) joined = null;
      }
      if (joined) { hidden.add(a.it.key); const m = heads.get(joined.it.key) ?? []; m.push(a.it.key); heads.set(joined.it.key, m); }
      else standing.push(a);
    }
  }
  // ── the obstacles and the names ──
  const icons: Array<{ k: string; r: R }> = [], arr: Array<{ k: string; x: number; y: number; w: number; tw: number; rank: number }> = [];
  const yl: Array<{ k: string; r: R; rank: number }> = [];
  for (const it of items) {
    if (hidden.has(it.key) || it.zhid) continue;
    const p = project(v, it.lat, it.lon);
    if (p.x < -60 || p.y < -60 || p.x > v.w + 60 || p.y > v.h + 60) continue;
    const box = { x0: p.x - it.w / 2, x1: p.x + it.w / 2, y0: p.y - it.h / 2, y1: p.y + it.h / 2 };
    if (it.yields) { if (it.hasIcon) yl.push({ k: it.key, r: box, rank: rankOf(it) }); continue; }
    if (it.hasIcon) icons.push({ k: it.key, r: box });
    if (it.label && o.labelsOn) arr.push({ k: it.key, x: p.x, y: p.y, w: it.hasIcon ? it.w : 0, tw: it.label.length * ITEM_CHAR, rank: rankOf(it) });
  }
  if (o.rx) { const p = project(v, o.rx.lat, o.rx.lon); icons.push({ k: '', r: { x0: p.x - 11, x1: p.x + 11, y0: p.y - 22, y1: p.y } }); }
  arr.sort((a, b) => b.rank - a.rank);
  const placed: R[] = cityBoxes(v, o.cities ?? []), LH = ITEM_LABEL_PX * 1.2;
  const clash = (k: string, r: R) => placed.some((q) => hit(r, q)) || icons.some((i) => i.k !== k && hit(r, i.r));
  for (const a of arr) {
    const y0 = a.y - LH / 2, y1 = a.y + LH / 2;
    const right = { x0: a.x + a.w / 2 + 3, x1: a.x + a.w / 2 + 3 + a.tw, y0, y1 };
    if (!clash(a.k, right)) { placed.push(right); labels.set(a.k, 'r'); continue; }
    const left = { x0: a.x - a.w / 2 - 3 - a.tw, x1: a.x - a.w / 2 - 3, y0, y1 };
    if (!clash(a.k, left) || a.rank === Infinity) { placed.push(left); labels.set(a.k, 'l'); }
  }
  // ── the yielding items last: hidden over any icon, any placed name (cities too) or a pill already kept ──
  yl.sort((a, b) => b.rank - a.rank);
  const kept: R[] = [];
  for (const y of yl) {
    const bad = y.rank !== Infinity && (icons.some((i) => hit(y.r, i.r)) || placed.some((q) => hit(y.r, q)) || kept.some((q) => hit(y.r, q)));
    if (bad) hidden.add(y.k); else kept.push(y.r);
  }
  return { labels, hidden, heads };
}

/** A standing marker's count gathers and zooms in when chosen (tracklayer activate): below clusterZoom, or an
 *  always-group, and not past zoom 13 (Leaflet; 12 here). */
export function clusterZoomsIn(v: View, key: string, heads: ReadonlyMap<string, string[]>, group: string, zoomGL: number, always: readonly string[]): boolean {
  const m = heads.get(key);
  return !!m && m.length > 0 && (v.zoom < zoomGL || always.includes(group)) && v.zoom < 12;
}

/** The count pill's width (pt): min-width 15, padding 0 3, the 10 pt monospace advance (0.6 em). */
export const clusterPillW = (n: number): number => Math.max(15, 6 + String(n).length * 6);
/** ★ .vtl-cl — the count on the standing marker, its pill's centre off the icon's centre (right −7, top −7 of the box). */
export function clusterBadgeFeatures(heads: ReadonlyMap<string, string[]>, at: ReadonlyMap<string, { lat: number; lon: number; w: number; h: number }>):
    { fc: FC; widths: Set<number> } {
  const out: F[] = [], widths = new Set<number>();
  for (const [k, m] of heads) {
    const a = at.get(k);
    if (!a || !m.length) continue;
    const n = m.length + 1, bw = clusterPillW(n);
    widths.add(bw);
    const off = [Math.round((a.w / 2 + 7 - bw / 2) * 10) / 10, Math.round((-a.h / 2 - 7 + 7.5) * 10) / 10];
    out.push({ type: 'Feature', id: 'cl:' + k, properties: { k, t: String(n), img: 'cl-pill-' + bw, off, toff: [off[0] / 10, off[1] / 10] }, geometry: { type: 'Point', coordinates: [a.lon, a.lat] } });
  }
  return { fc: fc(out), widths };
}
/** The count pill (#ffd34d, a 1.5 pt #0b1420 ring) — text drawn over it by MapLibre. */
export function clusterPillSvg(w: number): string {
  return `<svg xmlns="http://www.w3.org/2000/svg" width="${w + 3}" height="18" viewBox="0 0 ${w + 3} 18"><rect x="0" y="0" width="${w + 3}" height="18" rx="9" fill="#0b1420"/>`
    + `<rect x="1.5" y="1.5" width="${w}" height="15" rx="7.5" fill="#ffd34d"/></svg>`;
}

// ── THE MESH ROUTE (MESH_ROUTE_JS) ─────────────────────────────────────────────────────────────────────────────────────
const ROUTE_COL = '#ffd34d';
const colOf = (c: unknown) => (typeof c === 'string' && /^#[0-9a-f]{6}$/i.test(c) ? c : ROUTE_COL);
const llOf = (p: unknown): [number, number] | null => (Array.isArray(p) && p.length === 2 && Number.isFinite(Number(p[0])) && Number.isFinite(Number(p[1])) ? [Number(p[0]), Number(p[1])] : null);
const mercY = (lat: number) => Math.log(Math.tan(Math.PI / 4 + Math.max(-1.5, Math.min(1.5, lat * Math.PI / 180)) / 2));
/** The badge's words: its hop number, or its own text (HEARD BY "×14"), " likely" for a best guess. */
export function meshBadgeText(m: { i: number; x?: string; g: boolean }): string {
  let tx = m.x != null ? String(m.x).replace(/[^0-9a-z ×?]/gi, '').slice(0, 12) : String(Math.round(Number(m.i) || 0));
  if (m.g) tx += ' likely';
  return tx;
}
export const meshBadgeW = (tx: string): number => Math.max(18, Math.round(8 + tx.length * 6.2));
export interface MeshImage { id: string; svg: string; w: number; h: number }
/** ★★ The route drawn up to `tick` (1…rt.ticks): lines (d 0 solid · 1 dashed · 2 dotted gap), arrows, badges, and the
 *  pictures they use (one per colour × dim / pill shape). */
export function meshRouteFeatures(rt: MeshRoute | null, tick: number): { lines: FC; arrows: FC; badges: FC; images: MeshImage[] } {
  const lines: F[] = [], arrows: F[] = [], badges: F[] = [], images = new Map<string, MeshImage>();
  if (!rt) return { lines: fc(lines), arrows: fc(arrows), badges: fc(badges), images: [] };
  const segs = (rt.seg || []).slice(0, 600), marks = (rt.marks || []).slice(0, 400);
  for (const s of segs) {
    if (!(s.t <= tick)) continue;
    const a = llOf(s.a), b = llOf(s.b);
    if (!a || !b) continue;
    const c = colOf(s.col), dim = !!s.gap;
    lines.push({ type: 'Feature', properties: { c, w: s.gap ? 2 : 3, o: s.gap ? 0.6 : 0.95, d: s.gap ? 2 : s.dash ? 1 : 0 }, geometry: { type: 'LineString', coordinates: [[a[1], a[0]], [b[1], b[0]]] } });
    const ang = Math.atan2(-(mercY(b[0]) - mercY(a[0])), (b[1] - a[1]) * Math.PI / 180) * 180 / Math.PI;
    const id = `mr-ar-${c.slice(1)}`;
    if (!images.has(id)) images.set(id, { id, w: 12, h: 12, svg: `<svg xmlns="http://www.w3.org/2000/svg" width="12" height="12" viewBox="0 0 12 12"><path d="M2 2 L10 6 L2 10 Z" fill="${c}" stroke="#1a1200" stroke-width="1"/></svg>` });
    arrows.push({ type: 'Feature', properties: { img: id, rot: Math.round(ang * 10) / 10, op: dim ? 0.5 : 1 }, geometry: { type: 'Point', coordinates: [(a[1] + b[1]) / 2, (a[0] + b[0]) / 2] } });
  }
  for (const m of marks) {
    if (!(m.t <= tick)) continue;
    const p = llOf(m.p);
    if (!p) continue;
    const c = colOf(m.col), tx = meshBadgeText(m), w = meshBadgeW(tx);
    const id = `mr-bd-${w}-${c.slice(1)}-${m.g ? 'g' : 'p'}`;
    if (!images.has(id)) {
      const inner = m.g
        ? `<rect x="2.25" y="2.25" width="${w - 1.5}" height="14.5" rx="7.25" fill="#1a1200" stroke="${c}" stroke-width="1.5" stroke-dasharray="3 2"/>`
        : `<rect x="1.5" y="1.5" width="${w}" height="16" rx="8" fill="${c}"/>`;
      images.set(id, { id, w: w + 3, h: 19, svg: `<svg xmlns="http://www.w3.org/2000/svg" width="${w + 3}" height="19" viewBox="0 0 ${w + 3} 19"><rect x="0" y="0" width="${w + 3}" height="19" rx="9.5" fill="#0b1420"/>${inner}</svg>` });
    }
    // ★ iconAnchor [w/2, dn ? −8 : 24] on a 16 pt badge: its centre 16 pt below the point (dn) or above it
    const oy = m.dn ? 16 : -16;
    badges.push({ type: 'Feature', properties: { img: id, t: tx, tc: m.g ? c : '#111111', off: [0, oy], toff: [0, oy / 10] }, geometry: { type: 'Point', coordinates: [p[1], p[0]] } });
  }
  return { lines: fc(lines), arrows: fc(arrows), badges: fc(badges), images: [...images.values()] };
}
/** The route's ticks (MESH_ROUTE_JS: 1…70) and its fit points ([lat, lon], at most 200). */
export function meshRouteTicks(rt: MeshRoute | null): number { return rt ? Math.min(70, Math.max(1, Math.round(Number(rt.ticks) || 0))) : 0; }
export function meshRouteFitPts(rt: MeshRoute | null): Array<{ lat: number; lon: number }> {
  const out: Array<{ lat: number; lon: number }> = [];
  for (const q of (rt?.fit || []).slice(0, 200)) { const p = llOf(q); if (p) out.push({ lat: p[0], lon: p[1] }); }
  return out;
}
