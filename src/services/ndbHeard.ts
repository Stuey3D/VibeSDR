/**
 * ndbHeard.ts — ★★ V12 2026-12-12 THE NDB BEACONS THIS SERVER HAS HEARD, ON THE AIR & SEA MAP (Stuart: "I'd like to see the
 * NDB performance on the map too"). Background decoding ("DECODE EVERYTHING") and listeners in NDB mode write each UTC
 * day's heard log to the gallery; the server folds those cards per beacon (vibeserver vibe_ndb_heard.h,
 * GET /vibeserver/gallery/ndb-heard.json?since=<seconds back>). This is what both clients draw from it while NDB mode is
 * NOT running — the stored VOR stations' pattern (storedLayers.ts): faded by age, never live. With NDB mode running the
 * live layer (ndblayer.js) wins and this one is not drawn, so a beacon is never on the map twice.
 *
 * ★★ ONE READER, TWO CLIENTS: the web's asRender and the app's Air & Sea map (SDRScreen) use these functions (no DOM, no
 *    React Native). ★ Everything from the server is checked again here and escaped where it is drawn.
 * ★★ The look is the live layer's (ndblayer.js markerImage): the amber beacon dot with its 3-bar meter — here from the
 *    BEST SNR heard (the live layer's bars rule, ndb.ts ndbBars), fainter as it ages.
 */
import { compass8, rangeBearing, type LatLon } from './trackBasics';   // ★★ 12-13 not tracks.ts' code (the map's): trackBasics.ts
import type { TrackItem, TrackRow } from './tracks';
import { fadeOf } from './liveMaps';
import { flagEmoji } from './adsbInfo';
import { storedAgo } from './storedLayers';
import { groupNum } from '../utils/groupNum';   // ★★ 12-21 not toLocaleString: 12.7 % of the Air & Sea map's JS on the Moto

export interface NdbHeard { id: string; name: string; cc: string; khz: number; lat: number; lon: number; best: number; km: number | null; first: number; last: number }
export interface NdbHeardReport {
  now: number; since: number;
  /** placed beacons in the window; `beacons` holds `shown` of them (newest first) — "shown of total" when trimmed */
  total: number; shown: number;
  /** heard but not placed: not in the published list / a match the server itself doubts */
  unplaced: number; doubted: number;
  beacons: NdbHeard[];
  /** the owner switched NDB off on this server */
  off?: boolean;
}
const NDB_COLOUR = '#ffb000';
const okTxt = (v: unknown, n: number) => String(v ?? '').replace(/[<>&"'`\\\u0000-\u001f]/g, '').trim().slice(0, n);
const num = (v: unknown, lo: number, hi: number): number | null => { const x = Number(v); return typeof v === 'number' && Number.isFinite(x) && x >= lo && x <= hi ? x : null; };
/** ★ The server's answer, re-checked field by field. Null = not an answer (an older server's 404 too). */
export function ndbHeardSanitise(j: any): NdbHeardReport | null {
  if (!j || typeof j !== 'object' || !Array.isArray(j.beacons)) return null;
  const beacons: NdbHeard[] = [];
  for (const b of j.beacons) {
    if (!b || typeof b !== 'object') continue;
    const id = okTxt(b.id, 8).toUpperCase(), lat = num(b.lat, -90, 90), lon = num(b.lon, -180, 180), khz = num(b.khz, 1, 30000);
    const last = num(b.last, 0, 1e11), first = num(b.first, 0, 1e11);
    if (!id || lat == null || lon == null || khz == null || last == null || (lat === 0 && lon === 0)) continue;
    beacons.push({ id, name: okTxt(b.name, 60), cc: /^[A-Z]{2}$/.test(String(b.cc)) ? String(b.cc) : '', khz, lat, lon,
      best: num(b.best, -99, 200) ?? -99, km: num(b.km, 0, 40000), first: Math.min(first ?? last, last), last });
  }
  const n = (v: unknown) => num(v, 0, 1e9) ?? 0;
  return { now: num(j.now, 0, 1e11) ?? Math.floor(Date.now() / 1000), since: n(j.since), total: Math.max(n(j.total), beacons.length), shown: beacons.length,
    unplaced: n(j.unplaced), doubted: n(j.doubted), beacons, ...(j.off ? { off: true } : {}) };
}
/** How many the map can draw (0 = no layer: no dead key). */
export function ndbHeardCount(r: NdbHeardReport | null | undefined): number { return r && !r.off ? r.beacons.length : 0; }

/** The live layer's bars from an SNR (ndb.ts ndbBars / ndblayer.js barsFor): < 10 dB one, < 20 dB two, else three. */
export function ndbHeardBars(db: number): number { return db <= -99 ? 0 : db < 10 ? 1 : db < 20 ? 2 : 3; }
const BAR_ON: Record<number, string> = { 1: '#e04040', 2: '#e0b020', 3: '#33cc44' };
/** ★ The live layer's marker (ndblayer.js markerImage) as SVG: the amber dot, three ascending bars — 34 × 18. */
export function ndbHeardIcon(bars: number, op = 1): { html: string; w: number; h: number } {
  const bar = (i: number) => { const h = [6, 10, 14][i], x = 18 + i * 5;
    return `<rect x="${x - 0.75}" y="${15.75 - h - 0.75}" width="4.5" height="${h + 1.5}" fill="rgba(0,0,0,0.65)"/><rect x="${x}" y="${15 - h}" width="3" height="${h}" fill="${i < bars ? BAR_ON[bars] : 'rgba(255,184,51,0.22)'}"/>`; };
  const svg = `<svg width="34" height="18" viewBox="0 0 34 18" aria-hidden="true"><circle cx="9" cy="9" r="5.5" fill="rgba(0,0,0,0.6)"/><circle cx="9" cy="9" r="4.2" fill="${NDB_COLOUR}"/>`
    + `<circle cx="9" cy="9" r="1.5" fill="rgba(0,0,0,0.7)"/>${bar(0)}${bar(1)}${bar(2)}</svg>`;
  return { html: op >= 1 ? svg : `<div style="opacity:${op}">${svg}</div>`, w: 34, h: 18 };
}
const esc = (s: unknown) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string));
const hm = (t: number) => { const d = new Date(t * 1000); return `${String(d.getUTCHours()).padStart(2, '0')}:${String(d.getUTCMinutes()).padStart(2, '0')}`; };
const day = (t: number) => new Date(t * 1000).toISOString().slice(0, 10);
const when = (t: number, nowSec: number) => `${day(t) === day(nowSec) ? '' : day(t) + ' '}${hm(t)} UTC`;
const nmTxt = (v: number) => `${v < 10 ? v.toFixed(1) : groupNum(v)} NM`;
const khzTxt = (k: number) => k.toFixed(1);
/** The distance words: from the receiver when it is known, else the card's own (km → NM). */
function distOf(b: NdbHeard, rx: LatLon | null): { nm: number; brg: number | null } | null {
  if (rx) { const rb = rangeBearing(rx, b.lat, b.lon); return { nm: rb.nm, brg: rb.brg }; }
  return b.km != null ? { nm: b.km / 1.852, brg: null } : null;
}
/** The key shared by a beacon's marker and its LIST row. */
export const ndbHeardKey = (b: NdbHeard) => `ndbh:${b.id}@${khzTxt(b.khz)}`;

/** ★ The map's items, faded by age (fadeOf — never drawn as live). */
export function ndbHeardItems(r: NdbHeardReport | null | undefined, rx: LatLon | null, nowSec: number): TrackItem[] {
  if (!r || r.off) return [];
  return r.beacons.map((b) => {
    const age = Math.max(0, nowSec - b.last), d = distOf(b, rx), fl = b.cc ? `<span class="flag">${flagEmoji(b.cc)}</span> ` : '';
    return { key: ndbHeardKey(b), lat: b.lat, lon: b.lon, _ic: ndbHeardIcon(ndbHeardBars(b.best), fadeOf(age, false)), _lb: b.id,
      _cd: `<b>${esc(b.id)}${b.name ? ' · ' + esc(b.name) : ''}</b><br>${fl}NDB · ${esc(khzTxt(b.khz))} kHz${b.cc ? ' · ' + esc(b.cc) : ''}`
        + `${d ? `<br>${esc(nmTxt(d.nm))}${d.brg != null ? ' · ' + esc(compass8(d.brg)) : ''}` : ''}`
        + `${b.best > -99 ? `<br>Best SNR ${Math.round(b.best)} dB` : ''}`
        + `<br>First heard ${esc(when(b.first, nowSec))} · last ${esc(when(b.last, nowSec))} (${esc(storedAgo(age))} ago)`
        + `<br><small>Heard by this server (the gallery's NDB logs) — NDB mode shows them live.</small>`,
      _aria: `NDB ${b.id}${b.name ? ' ' + b.name : ''}, ${khzTxt(b.khz)} kHz, heard by this server, last heard ${storedAgo(age)} ago`, _rk: 0 };
  });
}
/** ★ The LIST's rows (NAVAIDS): newest first. */
export function ndbHeardRows(r: NdbHeardReport | null | undefined, rx: LatLon | null, nowSec: number): TrackRow[] {
  if (!r || r.off) return [];
  return r.beacons.map((b) => {
    const d = distOf(b, rx);
    return { key: ndbHeardKey(b), colour: NDB_COLOUR, flag: b.cc ? flagEmoji(b.cc) : '', name: b.id,
      second: [`${khzTxt(b.khz)} kHz NDB`, b.name, b.best > -99 ? `best ${Math.round(b.best)} dB` : '', 'heard'].filter(Boolean).join(' · '),
      sp: '', trend: 0, range: d ? nmTxt(d.nm) : '', brg: d && d.brg != null ? compass8(d.brg) : '', noPos: false, age: storedAgo(nowSec - b.last), em: false };
  });
}
/** The status line: "42 NDB beacons heard" · "1 000 of 1 210 …" when trimmed · how many are heard but not on the map. */
export function ndbHeardStatus(r: NdbHeardReport | null | undefined): string {
  if (!r || r.off || !r.beacons.length) return '';
  const n = r.beacons.length, of = r.total > n ? `${n.toLocaleString('en-GB')} of ${r.total.toLocaleString('en-GB')}` : n.toLocaleString('en-GB');
  const off = r.unplaced + r.doubted;
  return `${of} NDB ${r.total === 1 ? 'beacon' : 'beacons'} heard${off ? ` (${off} more not placed)` : ''}`;
}
/** ★ The KEY's row (shown only where the layer is present). */
export const NDB_HEARD_LEGEND = `<div>${ndbHeardIcon(3).html.replace('width="34" height="18"', 'width="26" height="14"')} NDB beacon heard by this server (the gallery) — bars: its best signal; fainter as it ages</div>`;
/** ★ THIS SESSION (mapScope.ts t0): only the beacons heard since it began. The day cards are the whole server's (every
 *  radio merged), so OTHER RADIOS cannot be told apart here — the layer is the server's, as the community map's is. */
export function ndbHeardScoped(r: NdbHeardReport | null, t0: number): NdbHeardReport | null {
  if (!r || !(t0 > 0)) return r;
  const beacons = r.beacons.filter((b) => b.last >= t0);
  return { ...r, beacons, shown: beacons.length, total: beacons.length };
}
