/**
 * spotFeatures.ts — ★★★ 12-15 THE SPOTS MAPS ON MAPLIBRE NATIVE (the AMATEUR / DIGI MODES map, kind 'digi', and the CW
 * spots map, kind 'cw' — src/components/nativemap/NativeSpotMap.tsx). The page's own rules (MapOverlay buildHtml, the
 * `KIND==='digi'||KIND==='cw'` block, AMATEUR_JS, DIGI_STATS_JS, DIGI_FIT_JS), read into pure TypeScript so the native map
 * draws exactly what the page drew, and so node can test it (scripts/test_native_spotmaps.ts):
 *
 *   · a spot report → the map's spot (norm: a locator's centre, spread across its square by the callsign — placeIn);
 *   · ONE spot per call|band|MODE (the newest report replaces the older one — no count cap: the page's rule);
 *   · the filters (passes): SHOW, the scope (OTHER RADIOS, THIS SESSION), MODE family, the BAND / MODE chips, RADIO, BAND,
 *     the HEARD IN window;
 *   · the circle (style): digital spots coloured by MODE with its letter, CW by BAND; the size and glow by SNR;
 *   · the popup (popup): call / country / locator · km / mode · band · SNR / MHz / time / Heard N× / First / MESSAGES ›;
 *   · the LIST's rows (pageRows), the STATS (digiStats) and the KEY (digiStatsHtml's legend);
 *   · APRS (the APRS box's stations: symbol, callsign from zoom 8, trail), MESH (MeshCore / Meshtastic, their ROUTE),
 *     BEACONS (NCDXF, a dashed line from the receiver) and a caller's OVERLAY (a satellite pass);
 *   · what the auto fit frames (digiShownPoints).
 * ★ Data-driven: each spot is ONE GeoJSON point whose properties carry its circle (radius, colours, letter) — one circle
 *   layer and one symbol layer draw them all, and the source clusters them below the page's cluster zoom (MapLibre's own
 *   clustering: thousands of spots, never a view per spot).
 */
import { DIGI_MODE_STYLE, DIGI_MARKER_RIM } from '../utils/digiModes';
import { amKeep as amKeepOf } from '../utils/amateurMap';
import type { MeshRoute } from '../utils/meshRoute';
import { fmtSpotTime } from '../utils/spotTime';
import { CABBR } from '../assets/countryAbbr';
import type { LegendItem } from '../utils/mapLegend';

type F = GeoJSON.Feature;
type FC = GeoJSON.FeatureCollection;
const fc = (features: F[]): FC => ({ type: 'FeatureCollection', features });
const pt = (lon: number, lat: number, properties: Record<string, unknown>, id?: string | number): F =>
  ({ type: 'Feature', ...(id != null ? { id } : {}), properties, geometry: { type: 'Point', coordinates: [lon, lat] } });

export { amKeepOf };
export type SpotKind = 'digi' | 'cw';

// ── the page's tables ───────────────────────────────────────────────────────────────────────────────────────────────
/** skin BAND_COLOUR — CW's markers are coloured by band (the digital ones by mode). */
export const BAND_COLOUR: Record<string, string> = {
  '2200m': '#9b30d9', '630m': '#c71585', '160m': '#e8001e', '80m': '#ff5500', '60m': '#ff8c00', '40m': '#ffd700', '30m': '#aacc00',
  '20m': '#00cc44', '17m': '#00ccaa', '15m': '#00aaff', '12m': '#0055ff', '11m': '#6600ff', '10m': '#cc00cc',
};
export const BAND_RANGES: Record<string, [number, number]> = {
  '2200m': [135700, 137800], '630m': [472000, 479000], '160m': [1800000, 2000000], '80m': [3500000, 4000000], '60m': [5250000, 5450000],
  '40m': [7000000, 7300000], '30m': [10100000, 10150000], '20m': [14000000, 14350000], '17m': [18068000, 18168000], '15m': [21000000, 21450000],
  '12m': [24890000, 24990000], '11m': [26965000, 27405000], '10m': [28000000, 29700000], '6m': [50000000, 54000000], '4m': [70000000, 70500000],
  '2m': [144000000, 148000000], '70cm': [420000000, 450000000], '23cm': [1240000000, 1300000000],
};
export const BAND_ORDER = ['2200m', '630m', '160m', '80m', '60m', '40m', '30m', '20m', '17m', '15m', '12m', '11m', '10m', '6m', '4m', '2m', '70cm', '23cm'];
export const RIM = DIGI_MARKER_RIM;
/** The page's HEARD IN windows in ms (passes) — '7d' / '30d' are "today and the N days before" (8 / 31 days). */
const AGE_MS: Record<string, number> = { '2m': 120000, '5m': 300000, '15m': 900000, '30m': 1800000, '1h': 3600000, '3h': 10800000, '24h': 86400000, '7d': 8 * 86400000, '30d': 31 * 86400000 };

const numOr = (v: unknown, d: number): number => { const n = typeof v === 'number' ? v : parseFloat(String(v)); return Number.isFinite(n) ? n : d; };
export function spotHz(f: unknown): number { const x = numOr(f, 0); if (!x) return 0; return x < 1000 ? Math.round(x * 1e6) : Math.round(x); }
export function bandFromHz(hz: number): string | null { for (const b in BAND_RANGES) { const r = BAND_RANGES[b]; if (hz >= r[0] && hz <= r[1]) return b; } return null; }

/** One spot as the map draws it (the page's norm()). lat / lon = the locator square's CENTRE (distances, stats); plat /
 *  plon = where it is drawn (placeIn). t / first in ms. */
export interface MapSpot {
  lat: number; lon: number; plat: number; plon: number; grid: string; mode: string; band: string; call: string;
  snr?: number; wpm?: number; freq: unknown; country: string; distKm: number | null; t: number; first: number; radios: string[];
}
export function spotBand(s: { band?: string; freq?: unknown }): string | null { return s.band || bandFromHz(spotHz(s.freq)) || null; }
/** The page's key(s): call|band|MODE — a row, a STATS pick and the list find the spot by it. */
export function spotKeyOf(s: { call?: string; band?: string; mode?: string }): string { return (s.call || '?') + '|' + (s.band || '') + '|' + (s.mode || ''); }

/** Maidenhead → the square's centre (the page's gridLL; RR73 is FT8's sign-off, not a square near the Pole). */
export function gridLL(g: unknown): { lat: number; lon: number } | null {
  if (!g) return null;
  const s = String(g).trim().toUpperCase();
  if (!/^[A-R]{2}[0-9]{2}([A-X]{2})?$/.test(s) || s === 'RR73') return null;
  let lon = (s.charCodeAt(0) - 65) * 20 - 180, lat = (s.charCodeAt(1) - 65) * 10 - 90;
  lon += (s.charCodeAt(2) - 48) * 2; lat += (s.charCodeAt(3) - 48);
  if (s.length === 6) { lon += (s.charCodeAt(4) - 65) * (2 / 24) + (1 / 24); lat += (s.charCodeAt(5) - 65) * (1 / 24) + (0.5 / 24); }
  else { lon += 1; lat += 0.5; }
  return { lat, lon };
}
/** ★★ SPREAD ACROSS THE SQUARE (the page's placeIn): a 4-character locator is 2° × 1°; each station is drawn at a point
 *  inside it fixed by its callsign (FNV-1a), never all stacked on the centre. 6 characters: drawn as given. */
export function placeIn(g: string, c: string, lat: number, lon: number): [number, number] {
  if (g.length !== 4) return [lat, lon];
  let h = 2166136261;
  for (let i = 0; i < c.length; i++) { h ^= c.charCodeAt(i); h = Math.imul(h, 16777619) >>> 0; }
  const u = (h & 0xffff) / 65536, v = (h >>> 16) / 65536;
  return [lat + (v - 0.5) * 0.9, lon + (u - 0.5) * 1.8];
}
/** The page's distKm (whole km; null without a receiver). */
export function distKmFrom(rx: { lat: number; lon: number } | null, lat: number, lon: number): number | null {
  if (!rx || (!rx.lat && !rx.lon)) return null;
  const R = 6371, r = Math.PI / 180, dLat = (lat - rx.lat) * r, dLon = (lon - rx.lon) * r;
  const a = Math.sin(dLat / 2) ** 2 + Math.cos(rx.lat * r) * Math.cos(lat * r) * Math.sin(dLon / 2) ** 2;
  return Math.round(R * 2 * Math.atan2(Math.sqrt(a), Math.sqrt(1 - a)));
}
/** A /ws/dxcluster `digital_spot` / `cw_spot` data (or the app's own pushed spot, the same shape) → the map's spot. */
export function normSpot(d: any, cw: boolean, rx: { lat: number; lon: number } | null, now = Date.now()): MapSpot | null {
  if (!d || typeof d !== 'object') return null;
  let lat = d.latitude, lon = d.longitude;
  if ((lat == null || lon == null) && d.grid) { const ll = gridLL(d.grid); if (ll) { lat = ll.lat; lon = ll.lon; } }
  if (lat == null || lon == null) return null;
  lat = Number(lat); lon = Number(lon);
  if (!Number.isFinite(lat) || !Number.isFinite(lon)) return null;
  const call = String(cw ? (d.dx_call || '') : (d.callsign || ''));
  const pp = placeIn(String(d.grid || ''), call, lat, lon);
  const dk = parseFloat(d.distance_km);
  const ts = new Date(cw ? d.time : d.timestamp).getTime();
  return {
    lat, lon, plat: pp[0], plon: pp[1], grid: String(d.grid || '').slice(0, 8),
    mode: cw ? 'CW' : String(d.mode || '').toUpperCase(), band: String(d.band || ''), call,
    snr: typeof d.snr === 'number' ? d.snr : undefined, wpm: typeof d.wpm === 'number' ? d.wpm : undefined,
    freq: d.frequency, country: String(d.country || ''),
    distKm: Number.isNaN(dk) ? distKmFrom(rx, lat, lon) : dk,
    t: Number.isNaN(ts) ? now : ts,
    first: typeof d.first === 'number' && Number.isFinite(d.first) ? d.first : 0,
    radios: Array.isArray(d.radios) ? d.radios.slice(0, 8).map(String).filter((x: string) => /^[0-9a-z]{1,16}$/.test(x)) : [],
  };
}

// ── THE STORE: one spot per call|band|MODE, the newest first (the page's spots / byKey) ─────────────────────────────
export class SpotStore {
  spots: MapSpot[] = [];
  byKey = new Map<string, MapSpot>();
  /** bumps on every change (the map rebuilds only when it moved) */
  v = 0;
  ingest(s: MapSpot | null): boolean {
    if (!s) return false;
    const k = spotKeyOf(s), old = this.byKey.get(k);
    if (old) { const i = this.spots.indexOf(old); if (i >= 0) this.spots.splice(i, 1); }
    this.byKey.set(k, s);
    this.spots.unshift(s);
    this.v++;
    return true;
  }
  /** the page's tally(call): how often, on which bands, first heard */
  tally(call: string): { n: number; first: number; bands: string[] } {
    let n = 0, first = 0; const bands: string[] = [];
    for (const o of this.spots) {
      if (o.call !== call) continue;
      n++; const t = +o.t || 0; if (t && (!first || t < first)) first = t;
      const b = spotBand(o); if (b && bands.indexOf(b) < 0) bands.push(b);
    }
    return { n, first, bands };
  }
}

// ── MODE family and style (the page's famOf / modeStyle / snrStyle / style) ───────────────────────────────────────────
export function famOf(m: unknown, list: readonly string[]): string {
  let s = String(m || '').toUpperCase();
  if (/^QPSK[0-9]+$/.test(s) && list.indexOf('PSK') >= 0) s = s.slice(1);
  if (list.indexOf(s) >= 0) return s;
  for (const k of list) if (s.indexOf(k + '-') === 0 || (s.indexOf(k) === 0 && /^[0-9]+$/.test(s.slice(k.length)))) return k;
  return s;
}
const STYLE_KEYS = Object.keys(DIGI_MODE_STYLE);
export function modeStyleOf(m: unknown): { colour: string; ink: string; letter: string } {
  const s = String(m || '').toUpperCase();
  if (DIGI_MODE_STYLE[s]) return DIGI_MODE_STYLE[s];
  const f = famOf(s, STYLE_KEYS);
  if (DIGI_MODE_STYLE[f]) return DIGI_MODE_STYLE[f];
  return { colour: '#9E9E9E', ink: '#000000', letter: (s.match(/[A-Z0-9]/) || ['?'])[0] };
}
export function snrStyle(snr: unknown): { r: number; op: number; glow: boolean } {
  const v = snr === undefined || snr === null || Number.isNaN(parseFloat(String(snr))) ? -99 : parseFloat(String(snr));
  if (v >= 0) return { r: 8, op: 0.92, glow: true };
  if (v >= -20) return { r: 6, op: 0.80, glow: false };
  return { r: 4, op: 0.55, glow: false };
}
export interface SpotStyle { radius: number; fill: string; stroke: string; weight: number; opacity: number; fillOpacity: number; letter?: string; ink?: string; size?: number }
export function spotStyle(s: Pick<MapSpot, 'snr' | 'mode' | 'band' | 'freq'>, cw: boolean): SpotStyle {
  const ss = snrStyle(s.snr);
  if (!cw) {
    const ms = modeStyleOf(s.mode);
    return { radius: ss.r + 2, fill: ms.colour, stroke: ss.glow ? ms.colour : RIM, weight: ss.glow ? 2 : 1.2, opacity: 0.9, fillOpacity: Math.max(0.8, ss.op),
             letter: ms.letter, ink: /^#[0-9a-fA-F]{3,8}$/.test(ms.ink) ? ms.ink : '#000000', size: ss.r >= 8 ? 11 : 9 };
  }
  const col = BAND_COLOUR[spotBand(s) || ''] || '#aaaaaa';
  return { radius: ss.r, fill: col, stroke: ss.glow ? col : 'rgba(0,0,0,0.4)', weight: ss.glow ? 2 : 1, opacity: ss.glow ? 0.9 : 0.5, fillOpacity: ss.op };
}

// ── THE FILTERS (the page's passes) ──────────────────────────────────────────────────────────────────────────────────
export interface SpotScope { mine: string; others: boolean; t0: number }
export interface SpotShow { spots: boolean; aprs: boolean; mesh: boolean; beacons: boolean }
export interface SpotFilter {
  cw: boolean;
  /** the families the MODE filter / chips go by (the page's FAMS: this server's spotModes, upper case) */
  fams: readonly string[];
  mode: string; band: string; radio: string; age: string;
  bOff: ReadonlySet<string>; mOff: ReadonlySet<string>;
  scope: SpotScope; show: SpotShow;
}
export const SHOW_ALL: SpotShow = { spots: true, aprs: true, mesh: true, beacons: true };
export function scopeRadiosOk(sc: SpotScope, r: readonly string[] | null | undefined): boolean {
  return sc.others || !sc.mine || !r || !r.length || r.indexOf(sc.mine) >= 0;
}
export const sessionOk = (sc: SpotScope, f: number | null): boolean => !sc.t0 || (f != null && f >= sc.t0 - 2);
/** ★ The page's amFirstAt: a server time when given, else when THIS map first saw it (s) — the THIS SESSION rule. */
export class FirstSeenMap {
  private m = new Map<string, number>();
  at(k: string, f: number | null, nowS = Math.round(Date.now() / 1000)): number {
    if (f != null && Number.isFinite(f) && f > 0) return f;
    let v = this.m.get(k);
    if (v == null) { if (this.m.size > 6000) this.m.clear(); v = nowS; this.m.set(k, v); }
    return v;
  }
}
export function spotPasses(s: MapSpot, f: SpotFilter, seen: FirstSeenMap, now = Date.now()): boolean {
  const sf = seen.at('spot:' + s.call, s.first ? s.first / 1000 : null);   // ★ observed always
  if (!f.show.spots || !scopeRadiosOk(f.scope, s.radios) || (f.scope.t0 && !sessionOk(f.scope, sf))) return false;
  if (!f.cw && f.mode !== 'ALL' && famOf(s.mode, f.fams) !== String(f.mode).toUpperCase()) return false;
  if (f.bOff.has(spotBand(s) || '?')) return false;
  if (!f.cw && f.mOff.has(famOf(s.mode, f.fams) || '?')) return false;
  if (f.radio && s.radios && s.radios.length && s.radios.indexOf(f.radio) < 0) return false;
  if (f.band !== 'ALL' && spotBand(s) !== f.band) return false;
  if (f.age !== 'ALL' && !f.scope.t0) { const ms = AGE_MS[f.age] ?? Infinity; if (now - s.t > ms) return false; }
  return true;
}

// ── THE CIRCLES: one point per spot, its circle in its properties ────────────────────────────────────────────────────
/** ★ The spot budget per device tier: MapLibre clusters the spots on the GPU side, so a spot costs far less than an
 *  aircraft (the tier's maxMarkers is sized for those, rebuilt 5 times a second). The strongest tier draws every spot
 *  (Stuart: strong days display everything); the others a generous multiple — and the map SAYS "N of M on the map"
 *  whenever it draws fewer than it holds (never a silent cut). */
export function spotBudget(maxMarkers: number): number { return maxMarkers >= 4000 ? Infinity : Math.max(1000, maxMarkers * 8); }
export function spotFeatures(shown: readonly MapSpot[], cw: boolean, sel: string | null): FC {
  return fc(shown.map((s) => {
    const st = spotStyle(s, cw), k = spotKeyOf(s);
    const p: Record<string, unknown> = { k, r: st.radius, c: st.fill, s: st.stroke, sw: st.weight, so: st.opacity, fo: st.fillOpacity, t: s.t };
    if (st.letter) { p.l = st.letter; p.lc = st.ink; p.ls = st.size; }
    if (k === sel) p.sel = 1;
    return pt(s.plon, s.plat, p);
  }));
}
/** The page's cluster badge (digiClusterStyle): the radius by count, its count ("1k" from 1000). */
export const CLUSTER_ZOOM_GL = 6;   // DIGI_CLUSTER_ZOOM 7 (Leaflet) − 1: clustered while the GL zoom is below 6
export const CLUSTER_PX = 18;       // DIGI_CLUSTER_PX
export function clusterRadiusOf(n: number): number { return Math.min(17, 8 + Math.log(n) / Math.LN2 * 1.2); }
export function clusterLabelOf(n: number): string { return n >= 1000 ? Math.floor(n / 1000) + 'k' : String(n); }

// ── THE POPUP (the web's digiMapPage card) ───────────────────────────────────────────────────────────────────────────
/** One card as the native map draws it: a title, lines (each its own size / alpha), a key / value table, and keys. */
export interface PopCard {
  key: string; title: string; titleColour: string; titleSize?: number; sub?: string;
  lines: Array<{ t: string; size?: number; a?: number; colour?: string }>;
  table?: Array<[string, string, string?]>;
  keys?: Array<{ id: string; label: string; on?: boolean }>;
  /** the card's tint (the page's popup text colour) */
  ink: string;
}
export function utcFull(t: number): string {
  if (!t) return '';
  const ms = t > 1e12 ? t : t * 1000, d = new Date(ms).toISOString();
  return d.slice(0, 10) + ' ' + d.slice(11, 16) + ' UTC';
}
/** the page's age(): "just now" · "42s ago" · "12m ago" · "3h ago" */
export function ageWords(ms: number, now = Date.now()): string {
  const s = Math.floor((now - ms) / 1000);
  if (s < 5) return 'just now'; if (s < 60) return s + 's ago';
  const m = Math.floor(s / 60); return m < 60 ? m + 'm ago' : Math.floor(m / 60) + 'h ago';
}
export function spotCard(s: MapSpot, tl: { n: number; first: number; bands: string[] }, msgsOk: boolean, now = Date.now()): PopCard {
  const hz = spotHz(s.freq), band = spotBand(s);
  const G = (a: number) => `rgba(110,225,110,${a})`;
  const where: string[] = []; if (s.grid) where.push(String(s.grid).slice(0, 6)); if (s.distKm) where.push(Math.round(s.distKm) + ' km');
  const what: string[] = []; if (s.mode) what.push(s.mode); if (band) what.push(band); if (s.snr !== undefined) what.push((s.snr > 0 ? '+' : '') + s.snr + ' dB');
  if (s.wpm) what.push(Math.round(s.wpm) + ' wpm');
  const lines: PopCard['lines'] = [];
  if (s.country) lines.push({ t: s.country, size: 14, colour: G(0.92) });
  if (where.length) lines.push({ t: where.join(' · '), size: 14, colour: G(0.9) });
  if (what.length) lines.push({ t: what.join(' · '), size: 14, colour: G(0.9) });
  if (hz) lines.push({ t: (hz / 1e6).toFixed(4) + ' MHz', size: 14, colour: G(0.9) });
  lines.push({ t: fmtSpotTime(s.t) + ' UTC • ' + ageWords(s.t, now), size: 13, colour: G(0.78) });
  if (tl.n > 1) lines.push({ t: 'Heard ' + tl.n + '×' + (tl.bands.length ? ' · ' + tl.bands.join(' ') : ''), size: 13, colour: G(0.78) });
  if (tl.first) lines.push({ t: 'First ' + utcFull(tl.first), size: 13, colour: G(0.72) });
  return { key: 'spot:' + spotKeyOf(s), title: s.call, titleColour: 'rgba(130,245,130,1)', titleSize: 17, lines, ink: G(0.9),
           // ★★ 12-14 the web popup's MESSAGES link — only while the app says the station card exists (never a dead key)
           keys: msgsOk ? [{ id: 'msgs', label: 'MESSAGES ›' }] : [] };
}

// ── THE LIST's rows (pageRowsTell) ──────────────────────────────────────────────────────────────────────────────────
export interface SpotRowOut { key: string; name: string; second: string; t: number; km: number | null; mode?: string }
export function spotRows(shown: readonly MapSpot[], ceiling: number): { rows: SpotRowOut[]; n: number } {
  const all = shown.slice().sort((a, b) => (b.t || 0) - (a.t || 0));
  return { n: all.length, rows: all.slice(0, Math.max(1, ceiling)).map((s) => ({
    key: spotKeyOf(s), name: String(s.call || '').slice(0, 16),
    second: [s.mode, spotBand(s), s.country, typeof s.snr === 'number' && Number.isFinite(s.snr) ? s.snr + ' dB' : ''].filter(Boolean).join(' · ').slice(0, 60),
    t: s.t || 0, km: s.distKm == null || !Number.isFinite(s.distKm) ? null : Math.round(s.distKm), mode: s.mode,
  })) };
}

// ── THE STATISTICS (digiMapStats.ts DIGI_STATS_JS digiStats — the same numbers, ported; the test runs both) ───────────
export interface StatItem { call: string; grid: string; country: string; band: string; mode: string; fam: string; snr: number | null; km: number | null; lat: number; lon: number; t: number }
const DIRS = ['N', 'NE', 'E', 'SE', 'S', 'SW', 'W', 'NW'];
function bearingOf(a: { lat: number; lon: number }, b: { lat: number; lon: number }): number {
  const r = Math.PI / 180, dLon = (b.lon - a.lon) * r;
  const y = Math.sin(dLon) * Math.cos(b.lat * r), x = Math.cos(a.lat * r) * Math.sin(b.lat * r) - Math.sin(a.lat * r) * Math.cos(b.lat * r) * Math.cos(dLon);
  return (Math.atan2(y, x) / r + 360) % 360;
}
function sorted(o: Record<string, number>, asc: boolean): Array<[string, number]> {
  return Object.keys(o).map((k) => [k, o[k]] as [string, number]).sort((a, b) => { const d = asc ? a[1] - b[1] : b[1] - a[1]; return d || (a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0); });
}
export interface SpotStats {
  n: number; withKm: number; dist: Array<{ lo: number; hi: number; n: number; pct: number }>; bearing: Array<{ d: string; n: number; pct: number }> | null;
  closest: StatItem | null; farthest: StatItem | null; countries: Array<[string, number]>; modes: Array<[string, number]>; bands: Array<[string, number]>;
  modeN: Record<string, number>; nCountries: number; nBands: number; latest: StatItem | null; rarest: [string, number] | null;
}
export function spotStats(items: readonly StatItem[], me: { lat: number; lon: number } | null): SpotStats {
  const list = items.filter((s) => s && typeof s === 'object');
  const st: SpotStats = { n: list.length, withKm: 0, dist: [], bearing: null, closest: null, farthest: null, countries: [], modes: [], bands: [], modeN: {}, nCountries: 0, nBands: 0, latest: null, rarest: null };
  const wk = list.filter((s) => s.km != null && Number.isFinite(Number(s.km))).sort((a, b) => (a.km as number) - (b.km as number) || (a.call < b.call ? -1 : a.call > b.call ? 1 : 0));
  st.withKm = wk.length;
  if (wk.length) {
    const min = wk[0].km as number, max = wk[wk.length - 1].km as number, step = Math.max(1, (max - min) / 4);
    for (let i = 0; i < 4; i++) {
      const lo = min + i * step, hi = min + (i + 1) * step;
      const n = wk.filter((s) => (s.km as number) >= lo && (i === 3 ? (s.km as number) <= hi : (s.km as number) < hi)).length;
      st.dist.push({ lo: Math.round(lo), hi: Math.round(hi), n, pct: Math.round(n / wk.length * 100) });
    }
    st.closest = wk[0]; st.farthest = wk[wk.length - 1];
    if (me && Number.isFinite(Number(me.lat)) && Number.isFinite(Number(me.lon))) {
      const c = [0, 0, 0, 0, 0, 0, 0, 0];
      for (const s of list) if (Number.isFinite(Number(s.lat)) && Number.isFinite(Number(s.lon))) c[Math.round(bearingOf(me, s) / 45) % 8]++;
      const tot = c.reduce((a, b) => a + b, 0) || 1;
      st.bearing = DIRS.map((d, i) => ({ d, n: c[i], pct: Math.round(c[i] / tot * 100) }));
    }
  }
  const co: Record<string, number> = {}, mo: Record<string, number> = {}, bo: Record<string, number> = {};
  for (const s of list) {
    if (s.country) co[s.country] = (co[s.country] || 0) + 1;
    const f = s.fam || s.mode; if (f) mo[f] = (mo[f] || 0) + 1;
    if (s.band) bo[s.band] = (bo[s.band] || 0) + 1;
  }
  st.countries = sorted(co, false); st.modes = sorted(mo, false); st.bands = sorted(bo, false);
  for (const x of st.modes) st.modeN[x[0]] = x[1];
  st.nCountries = st.countries.length; st.nBands = st.bands.length;
  st.rarest = st.countries.length ? sorted(co, true)[0] : null;
  for (const s of list) { const l = st.latest; if (!l || (s.t || 0) > (l.t || 0) || ((s.t || 0) === (l.t || 0) && s.call < l.call)) st.latest = s; }
  return st;
}
export function statItemsOf(shown: readonly MapSpot[], famAll: readonly string[]): StatItem[] {
  return shown.map((s) => ({ call: s.call, grid: s.grid || '', country: s.country, band: spotBand(s) || '', mode: s.mode, fam: famOf(s.mode, famAll),
    snr: typeof s.snr === 'number' && Number.isFinite(s.snr) ? s.snr : null, km: s.distKm == null || !Number.isFinite(s.distKm) ? null : Math.round(s.distKm),
    lat: s.lat, lon: s.lon, t: s.t }));
}
/** The page's amStatsTell message ({t:'amStats', …}) — MapOverlay's STATS card reads it (amStatsClean). */
export function amStatsMsg(st: SpotStats, aprsFar: { call: string; km: number } | null, aprsN: number): Record<string, unknown> {
  const it = (x: StatItem | null) => (x ? { call: x.call, band: x.band, mode: x.mode, km: x.km, country: x.country, t: x.t } : null);
  return { t: 'amStats', n: st.n, nCountries: st.nCountries, nBands: st.nBands, closest: it(st.closest), farthest: it(st.farthest), latest: it(st.latest), rarest: st.rarest,
    modes: st.modes.slice(0, 8), bands: st.bands.slice(0, 10), countries: st.countries.slice(0, 8), bearing: st.bearing, aprs: aprsFar ? { call: aprsFar.call, km: Math.round(aprsFar.km) } : null, aprsN };
}

// ── THE KEY (digiStatsHtml's legend, the page's #dleg — read into the MAP card's rows by legendFromHtml) ──────────────
const hCol = (v: unknown) => (/^#[0-9a-fA-F]{3,8}$/.test(String(v)) ? String(v) : '#aaaaaa');
const hNum = (n: unknown) => Number(n || 0).toLocaleString('en-GB');
/** ★ The AMATEUR map's KEY rows (digiStatsHtml's legend, the page's #dleg as the page's legTell reads it — the receiver, a row
 *  per mode with its letter and count, APRS and its symbols, a caller's overlay, the foot). Built as rows directly (the page's
 *  reader takes each row's .lc as its count — the same thing). */
export function digiLegendItems(modeN: Record<string, number>, o: {
  modes: Array<{ m: string; colour: string; ink: string; letter: string }>; rxSvg: string | null;
  aprs: { n: number; on: boolean; leg: Array<{ svg: string; words: string }> }; overlay: { label: string; colour: string } | null;
}): LegendItem[] {
  const out: LegendItem[] = [];
  if (o.rxSvg) out.push({ k: 'row', text: 'Receiver', svg: o.rxSvg });
  const rows = o.modes.slice();
  for (const m of Object.keys(modeN).sort()) if (!rows.some((x) => x.m === m)) rows.push({ m, colour: '#9E9E9E', ink: '#000000', letter: m.charAt(0) });
  for (const x of rows) out.push({ k: 'row', text: x.m, n: hNum(modeN[x.m] || 0), dot: hCol(x.colour), ink: hCol(x.ink), letter: x.letter.slice(0, 2), sq: true });
  if (o.aprs.n || o.aprs.on) {
    out.push({ k: 'row', text: 'APRS (its symbol where it sends one)', n: hNum(o.aprs.n), dot: '#88CCEE', ink: '#000', letter: 'A', sq: true });
    if (o.aprs.on) for (const r of o.aprs.leg) { const svg = aprsSvgOk(r.svg); out.push(svg ? { k: 'row', text: r.words, svg } : { k: 'row', text: r.words }); }
  }
  if (o.overlay) out.push({ k: 'row', text: o.overlay.label, dot: hCol(o.overlay.colour), sq: true });
  out.push({ k: 'row', text: 'Colour + letter = mode \u00b7 size = SNR' });
  return out;
}
/** ★ The CW map's KEY (the page's #legbody for 'cw' — one copy, the page draws it too). */
export function cwLegendHtml(): string {
  const dot = (c: string, b: string) => `<div class="lg-row"><span class="lg-dot" style="background:${c};"></span><span>${b}</span></div>`;
  return `
      <div class="lg-sec">BAND COLOUR</div>
      ${['2200m', '630m', '160m', '80m', '60m', '40m', '30m', '20m', '17m', '15m', '12m', '11m', '10m'].map((b) => dot(BAND_COLOUR[b], b)).join('\n      ')}
      ${snrLegendHtml()}`;
}
export function snrLegendHtml(): string {
  return `<div class="lg-sec">SNR / SIZE</div>
      <div class="lg-row"><span class="lg-dot" style="width:14px;height:14px;background:rgba(255,255,255,0.5);box-shadow:0 0 6px 3px rgba(255,255,255,0.4);"></span><span>Strong (&ge;0 dB)</span></div>
      <div class="lg-row"><span class="lg-dot" style="width:9px;height:9px;background:rgba(255,255,255,0.5);"></span><span>Medium (-20 to 0)</span></div>
      <div class="lg-row"><span class="lg-dot" style="width:6px;height:6px;background:rgba(255,255,255,0.3);"></span><span>Weak (&lt; -20 dB)</span></div>`;
}

// ── APRS ON THE AMATEUR MAP (the page's __aprsPush / aprsDraw) ────────────────────────────────────────────────────────
export interface AprsPt { key: string; call: string; lat: number; lon: number; symName: string; comment: string; wx: string; km: number | null; svg: string;
  band: string; heard: string; stored: boolean; age: number; count: number; trail: Array<[number, number]> }
/** ★ Our own SVG symbol only (the page's aprsSvgOk — checked again here, whatever React Native sent). */
export function aprsSvgOk(v: unknown): string {
  const s = String(v || '');
  return s.length < 4000 && /^<svg [^]*<\/svg>$/.test(s) && !/<script|<foreignObject|\son\w+\s*=|javascript:|href\s*=/i.test(s) ? s : '';
}
export function aprsClean(a: unknown, ceiling: number): AprsPt[] {
  if (!Array.isArray(a)) return [];
  return a.filter((x) => x && Number.isFinite(Number(x.lat)) && Number.isFinite(Number(x.lon))).slice(0, Math.max(1, ceiling)).map((x) => ({
    key: String(x.key || '').slice(0, 40), call: String(x.call || '').slice(0, 40), lat: Math.max(-90, Math.min(90, Number(x.lat))), lon: Math.max(-180, Math.min(180, Number(x.lon))),
    symName: String(x.symName || '').slice(0, 40), comment: String(x.comment || '').slice(0, 120), wx: String(x.wx || '').slice(0, 120),
    km: x.km == null ? null : Number(x.km), svg: aprsSvgOk(x.svg), band: String(x.band || '').slice(0, 24), heard: String(x.heard || '').slice(0, 80), stored: x.stored === true,
    age: Number.isFinite(Number(x.age)) ? Number(x.age) : 1e9, count: Math.max(0, Number(x.count) || 0),
    trail: Array.isArray(x.trail) ? x.trail.filter((p: unknown) => Array.isArray(p) && Number.isFinite(Number(p[0])) && Number.isFinite(Number(p[1])))
      .slice(-200).map((p: unknown[]) => [Number(p[0]), Number(p[1])] as [number, number]) : [],
  }));
}
/** A short stable id for an SVG (its picture's name in the map's images). */
export function svgId(svg: string): string {
  let h = 2166136261;
  for (let i = 0; i < svg.length; i++) { h ^= svg.charCodeAt(i); h = Math.imul(h, 16777619) >>> 0; }
  return 'ap-' + h.toString(36) + '-' + svg.length.toString(36);
}
export function aprsFeatures(pts: readonly AprsPt[], sel: string | null): { points: FC; trails: FC; svgs: Map<string, string> } {
  const svgs = new Map<string, string>(), points: F[] = [], trails: F[] = [];
  for (const a of pts) {
    if (a.trail.length >= 2) trails.push({ type: 'Feature', properties: {}, geometry: { type: 'LineString', coordinates: a.trail.map((p) => [p[1], p[0]]) } });
    const k = 'aprs:' + a.key, p: Record<string, unknown> = { k, lb: a.call };
    if (a.svg) { const id = svgId(a.svg); svgs.set(id, a.svg); p.img = id; } else { p.l = 'A'; }
    if (k === sel) p.sel = 1;
    points.push(pt(a.lon, a.lat, p));
  }
  return { points: fc(points), trails: fc(trails), svgs };
}
export function aprsCard(a: AprsPt): PopCard {
  const B = (al: number) => `rgba(136,204,238,${al})`;
  const lines: PopCard['lines'] = [{ t: (a.symName || 'APRS') + (a.km != null ? ' • ' + Math.round(a.km) + ' km' : ''), size: 12, colour: B(0.75) }];
  if (a.wx) lines.push({ t: 'Weather: ' + a.wx, size: 12, colour: B(0.75) });
  if (a.comment) lines.push({ t: a.comment, size: 12, colour: B(0.6) });
  if (a.heard) lines.push({ t: a.heard + (a.stored ? ' • remembered' : ''), size: 12, colour: B(0.75) });
  return { key: 'aprs:' + a.key, title: a.call, titleColour: '#88CCEE', titleSize: 14, lines, ink: B(0.75) };
}

// ── MESH and BEACONS (AMATEUR_JS amDrawMesh / amDrawBeacons / amMeshCard / amBeaconCard) ──────────────────────────────
export const AM_MESH_COL: Record<string, string> = { MeshCore: '#ff9f43', Meshtastic: '#67ea94' };
export interface MeshPt { key: string; name: string; net: string; lat: number; lon: number; age: number; approx: boolean; what: string; live: boolean;
  dist: string; rt: MeshRoute | null; rw: string[]; radios?: string[]; fa: number | null }
export interface BcnPt { key: string; call: string; where: string; lat: number; lon: number; age: number; bands: string[]; best: number }
const clampLat = (v: unknown) => Math.max(-90, Math.min(90, Number(v))), clampLon = (v: unknown) => Math.max(-180, Math.min(180, Number(v)));
/** The page's __amPush, cleaned as it cleans it (amMeshExtra included). */
export function amClean(o: any): { mesh: MeshPt[]; beacons: BcnPt[]; live: string } {
  if (!o || typeof o !== 'object') return { mesh: [], beacons: [], live: '' };
  const okp = (x: any) => x && Number.isFinite(Number(x.lat)) && Number.isFinite(Number(x.lon));
  const mesh = (Array.isArray(o.mesh) ? o.mesh : []).filter(okp).slice(0, 1000).map((x: any): MeshPt => ({
    key: String(x.key || '').slice(0, 48), name: String(x.name || '?').slice(0, 40), net: x.net === 'MeshCore' ? 'MeshCore' : 'Meshtastic',
    lat: clampLat(x.lat), lon: clampLon(x.lon), age: Math.max(0, Number(x.age) || 0), approx: !!x.approx, what: String(x.what || '').slice(0, 40), live: !!x.live,
    radios: Array.isArray(x.radios) ? x.radios.slice(0, 8).map(String) : undefined, fa: x.fa == null || !Number.isFinite(Number(x.fa)) ? null : Number(x.fa),
    dist: String(x.dist || '').slice(0, 16), rt: x.rt && typeof x.rt === 'object' && Array.isArray(x.rt.seg) ? x.rt as MeshRoute : null,
    rw: Array.isArray(x.rw) ? x.rw.slice(0, 70).map((w: unknown) => String(w).slice(0, 300)) : [],
  }));
  const beacons = (Array.isArray(o.beacons) ? o.beacons : []).filter(okp).slice(0, 18).map((x: any): BcnPt => ({
    key: String(x.key || '').slice(0, 20), call: String(x.call || '').slice(0, 12), where: String(x.where || '').slice(0, 60),
    lat: clampLat(x.lat), lon: clampLon(x.lon), age: Math.max(0, Number(x.age) || 0),
    bands: Array.isArray(x.bands) ? x.bands.slice(0, 5).map((b: unknown) => String(b).slice(0, 8)) : [], best: Math.max(0, Math.min(4, Math.round(Number(x.best) || 0))),
  }));
  return { mesh, beacons, live: ['spots', 'aprs', 'mesh', 'beacons'].indexOf(o.live) >= 0 ? o.live : '' };
}
/** the page's amAgo */
export function amAgo(sec: number): string {
  const s = Math.max(0, Math.round(sec));
  return s < 90 ? s + ' s ago' : s < 5400 ? Math.round(s / 60) + ' min ago' : s < 172800 ? Math.round(s / 3600) + ' h ago' : Math.round(s / 86400) + ' days ago';
}
export function meshFeatures(nodes: readonly MeshPt[], layerLive: boolean, sel: string | null): FC {
  return fc(nodes.map((n) => pt(n.lon, n.lat, { k: n.key, r: layerLive ? 7 : 6, c: AM_MESH_COL[n.net] || '#67ea94', fo: n.live ? 0.95 : 0.55, l: 'M', ...(n.key === sel ? { sel: 1 } : {}) })));
}
export function meshCard(n: MeshPt, routeOn: boolean, ink: string): PopCard {
  const lines: PopCard['lines'] = [{ t: [n.net, n.what, n.dist].filter(Boolean).join(' · ') }];
  if (n.approx) lines.push({ t: 'Position rounded to about 1 km' });
  lines.push({ t: (n.live ? 'Heard now on ISM' : 'Remembered by this server') + ' · ' + amAgo(n.age) });
  for (const w of n.rw.slice(0, 70)) lines.push({ t: w });
  const lb = n.rt && n.rt.label === 'HEARD BY' ? 'HEARD BY' : 'ROUTE';
  return { key: n.key, title: n.name, titleColour: ink, titleSize: 14, lines, ink, keys: n.rt ? [{ id: 'route', label: routeOn ? 'HIDE ' + lb : lb, on: routeOn }] : [] };
}
export function beaconFeatures(list: readonly BcnPt[], layerLive: boolean, rx: { lat: number; lon: number } | null, sel: string | null): { points: FC; lines: FC } {
  return {
    points: fc(list.map((b) => pt(b.lon, b.lat, { k: b.key, r: layerLive ? 8 : 7, c: '#d2a8ff', fo: 0.95, l: 'B', ...(b.key === sel ? { sel: 1 } : {}) }))),
    lines: fc(rx ? list.map((b) => ({ type: 'Feature', properties: {}, geometry: { type: 'LineString', coordinates: [[rx.lon, rx.lat], [b.lon, b.lat]] } }) as F) : []),
  };
}
export function beaconCard(b: BcnPt, ink: string): PopCard {
  return { key: b.key, title: b.call, sub: b.where, titleColour: ink, titleSize: 14, ink,
           lines: [{ t: 'NCDXF / IARU beacon · heard on ' + b.bands.join(', ') }, { t: 'Down to ' + (['', '100 W', '10 W', '1 W', '0.1 W'][b.best] || '') + ' · ' + amAgo(b.age) }] };
}

// ── A CALLER's OVERLAY (the page's __digiOverlay: a satellite pass — lines, footprint circles, points) ─────────────────
export interface OverlayOut { label: string; colour: string; lines: FC; fills: FC; points: FC }
/** a circle of `km` round a point, as a ring of 72 points (Leaflet's L.circle, on the sphere) */
export function circleRing(lat: number, lon: number, km: number, n = 72): Array<[number, number]> {
  const R = 6371, d = km / R, la = lat * Math.PI / 180, lo = lon * Math.PI / 180, out: Array<[number, number]> = [];
  for (let i = 0; i <= n; i++) {
    const b = (i / n) * 2 * Math.PI;
    const la2 = Math.asin(Math.sin(la) * Math.cos(d) + Math.cos(la) * Math.sin(d) * Math.cos(b));
    const lo2 = lo + Math.atan2(Math.sin(b) * Math.sin(d) * Math.cos(la), Math.cos(d) - Math.sin(la) * Math.sin(la2));
    out.push([((lo2 * 180 / Math.PI + 540) % 360) - 180, la2 * 180 / Math.PI]);
  }
  return out;
}
export function overlayClean(o: any, ceiling: number): OverlayOut | null {
  if (!o || typeof o !== 'object') return null;
  const c = /^#[0-9a-fA-F]{3}([0-9a-fA-F]{3})?$/.test(String(o.colour || '')) ? String(o.colour) : '#88CCEE';
  const ok = (p: unknown) => Array.isArray(p) && Number.isFinite(Number(p[0])) && Number.isFinite(Number(p[1]));
  const lines: F[] = [], fills: F[] = [], points: F[] = [];
  for (const l of (Array.isArray(o.lines) ? o.lines : []).slice(0, 16)) {
    const p = (Array.isArray(l) ? l : []).filter(ok).slice(0, 2000);
    if (p.length >= 2) lines.push({ type: 'Feature', properties: {}, geometry: { type: 'LineString', coordinates: p.map((q: unknown[]) => [Number(q[1]), Number(q[0])]) } });
  }
  for (const k of (Array.isArray(o.circles) ? o.circles : []).slice(0, 16)) {
    if (k && Number.isFinite(Number(k.lat)) && Number.isFinite(Number(k.lon)) && Number.isFinite(Number(k.km))) {
      const ring = circleRing(Number(k.lat), Number(k.lon), Math.max(0, Math.min(20000, Number(k.km))));
      fills.push({ type: 'Feature', properties: {}, geometry: { type: 'Polygon', coordinates: [ring] } });
    }
  }
  let i = 0;
  for (const p of (Array.isArray(o.points) ? o.points : []).slice(0, Math.max(1, ceiling))) {
    if (p && Number.isFinite(Number(p.lat)) && Number.isFinite(Number(p.lon))) points.push(pt(Number(p.lon), Number(p.lat), { k: 'ov:' + (i++), lb: String(p.label || '').slice(0, 32) }));
  }
  return { label: String(o.label || 'OVERLAY').slice(0, 24), colour: c, lines: fc(lines), fills: fc(fills), points: fc(points) };
}

// ── THE AUTO FIT's points (DIGI_FIT_JS digiShownPoints + the mesh and beacons in the window) ──────────────────────────
export const SPOT_FIT_MAX_ZOOM_GL = 8;   // DIGI_FIT_MAX_ZOOM 9 (Leaflet) − 1
export function spotFitPoints(shown: readonly MapSpot[], aprs: readonly AprsPt[], mesh: readonly MeshPt[], bcn: readonly BcnPt[], show: SpotShow, win: string): Array<{ lat: number; lon: number }> {
  const out: Array<{ lat: number; lon: number }> = shown.map((s) => ({ lat: Number(s.plat), lon: Number(s.plon) }));
  if (show.aprs) for (const a of aprs) if (amKeepOf(a.age, win)) out.push({ lat: a.lat, lon: a.lon });
  if (show.mesh) for (const x of mesh) if (amKeepOf(x.age, win)) out.push({ lat: x.lat, lon: x.lon });
  if (show.beacons) for (const x of bcn) if (amKeepOf(x.age, win)) out.push({ lat: x.lat, lon: x.lon });
  return out;
}
/** the country's short name for the CW stats (the page's abbr) */
export function abbr(c: unknown): string { if (!c) return ''; const s = String(c).trim(); if ((CABBR as Record<string, string>)[s]) return (CABBR as Record<string, string>)[s]; return s.length > 10 ? s.substring(0, 9) + '…' : s; }

/** The app's own spot (DecoderClient SpotRow) as the page's __digiPush took it (one shape with the server's digital_spot). */
export function spotRowToData(s: { grid?: string; mode: string; band: string; call: string; snr?: number; freqHz: number; distKm?: number; time: number; first?: number; country: string; radios?: string[] }) {
  return {
    grid: s.grid, mode: s.mode, band: s.band, callsign: s.call,
    snr: s.snr, frequency: s.freqHz, distance_km: s.distKm, timestamp: s.time, ...(s.first ? { first: s.first } : {}),
    country: s.country, ...(s.radios?.length ? { radios: s.radios } : {}),
  };
}
