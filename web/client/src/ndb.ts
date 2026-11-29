/**
 * ndb.ts — the web client's NDB mode (V12, docs/v12/NDB-SKIMMER.md): the map view of every aeronautical beacon the
 * server's skimmer is decoding at once.
 *
 * ★★ THE PAGE'S HALF ONLY. The server decodes (vibe_ndb_service.h): it finds every carrier, reads each ident, confirms it
 *    only when several repeats agree, matches it against the published list (OurAirports + FAA, public domain;
 *    OpenStreetMap, ODbL — scripts/gen-ndb-navaids.mjs) and sends a report a second. This file draws it: the map (NdbMap + web/mapkit/ndblayer.js), the live list with its tiles
 *    (CARRIERS · IDENTIFIED · FURTHEST · COVERAGE), the beacon card, the heard log, Find NDB and the stats (NdbView).
 * ★★ THE IDENT COLUMN TELLS THE TRUTH ABOUT ITSELF: ✓ = the ident read by consensus matches the published beacon;
 *    ≈ = read by consensus, one letter off the published one; plain = read by consensus, not in the list; italic + "?"
 *    = NOT READ YET — the published beacon nearest the receiver on that frequency, a guess and labelled as one.
 * ★ Everything in a report came off the air or over the network: every string is escaped where it meets HTML.
 * ★★ MAP-FIRST, ADS-B'S PATTERN (Stuart, 2026-10-27): the beacons at their published positions on our map, each with a
 *    3-bar signal meter; the live list streams the readings like the CW skimmer's; the waterfall is throttled behind the
 *    map (the server's 1 fps) and the whole band is skimmed at once. ★★★ beta96: on the AIR & SEA map (see THE VIEW).
 */
import { mapRows } from './memBudget';   // ★ beta98-2 this browser's map ceiling, not a fixed 200 / 300 / 400

export interface NdbDb { k: 'match' | 'near' | 'cand'; ident: string; name: string; cc: string; hz: number; lat: number; lon: number; km: number; brg: number; own?: boolean }
/** ★★ V12 2026-11-04 — the server's "Suspected …" clue for a beacon heard but not in the published list (vibe_ndb_suspect.h):
 *  the best airfield, the evidence in plain words, up to two runners-up. Never the station — always labelled a suspicion. */
export interface NdbSus { icao: string; iata: string; name: string; cc: string; lat: number; lon: number; km: number; brg: number; why: string; alt?: { icao: string; name: string; km: number; why: string }[] }
export interface NdbBeacon {
  id: number; hz: number; snr: number; lvl: number; tone: number; tsnr: number; a1a: boolean; wpm: number;
  ident: string; votes: number; ballots: number; read: string; active: boolean; first: number; last: number; idAt: number; lastId: number;
  db?: NdbDb; alt?: { ident: string; name: string; cc: string; km: number }[]; also?: string[];
  harm?: { id: number; ident: string; hz: number }; copy: string;
  /** ★ not listed: the suspected airfield · listed but probably wrong (far, yet heard by day): why */
  sus?: NdbSus; unlikely?: string;
}
export interface NdbLog { ident: string; hz: number; name: string; cc: string; km: number; brg: number; lat: number; lon: number; best: number; first: number; last: number; sus?: NdbSus; unlikely?: string }
export type NdbQ = 'high' | 'medium' | 'low' | 'poor';
export interface NdbCopy { s: number; t: number; hz: number; id: number; text: string; q: NdbQ }
export interface NdbReport {
  type: 'ndb'; centre: number; lo: number; hi: number; rate?: number; now?: number; carriers: number; identified: number;
  published?: number; heardIn?: number; pos?: boolean; far?: { ident: string; km: number }; bin?: number; source?: string;
  starting?: boolean; beacons: NdbBeacon[]; log: NdbLog[]; copy: NdbCopy[];
}
export interface NdbFound { ident: string; hz: number; name: string; cc: string; lat: number; lon: number; km: number; brg: number; heard: boolean }

const num = (v: unknown, d = 0) => (typeof v === 'number' && Number.isFinite(v) ? v : d);
const str = (v: unknown, n: number) => (typeof v === 'string' ? v.slice(0, n) : '');
const ident = (v: unknown) => str(v, 8).replace(/[^A-Z0-9?]/g, '');

/** Trust nothing: numbers are numbers, strings are bounded, idents are A–Z / 0–9. */
export function ndbSanitise(m: any): NdbReport | null {
  if (!m || m.type !== 'ndb') return null;
  const db = (d: any): NdbDb | undefined => d && typeof d === 'object' && (d.k === 'match' || d.k === 'near' || d.k === 'cand')
    ? { k: d.k, ident: ident(d.ident), name: str(d.name, 60), cc: str(d.cc, 2).replace(/[^A-Z]/g, ''), hz: num(d.hz), lat: num(d.lat), lon: num(d.lon), km: num(d.km, -1), brg: num(d.brg), ...(d.own === true ? { own: true } : {}) }
    : undefined;
  const code = (v: unknown, n: number) => str(v, n).replace(/[^A-Z0-9]/g, '');
  const sus = (x: any): NdbSus | undefined => x && typeof x === 'object' && code(x.icao, 4).length === 4
    ? { icao: code(x.icao, 4), iata: code(x.iata, 3), name: str(x.name, 60), cc: str(x.cc, 2).replace(/[^A-Z]/g, ''), lat: num(x.lat), lon: num(x.lon), km: num(x.km, -1), brg: num(x.brg), why: str(x.why, 200),
        ...(Array.isArray(x.alt) ? { alt: x.alt.slice(0, 2).map((a: any) => ({ icao: code(a?.icao, 4), name: str(a?.name, 60), km: num(a?.km, -1), why: str(a?.why, 200) })) } : {}) }
    : undefined;
  const extra = (o: any) => ({ ...(sus(o.sus) ? { sus: sus(o.sus) } : {}), ...(typeof o.unlikely === 'string' && o.unlikely ? { unlikely: str(o.unlikely, 200) } : {}) });
  const beacons: NdbBeacon[] = (Array.isArray(m.beacons) ? m.beacons : []).slice(0, mapRows()).map((b: any) => ({
    id: num(b.id), hz: num(b.hz), snr: num(b.snr), lvl: num(b.lvl), tone: num(b.tone), tsnr: num(b.tsnr), a1a: b.a1a === true, wpm: num(b.wpm),
    ident: ident(b.ident), votes: num(b.votes), ballots: num(b.ballots), read: ident(b.read), active: b.active === true,
    first: num(b.first), last: num(b.last), idAt: num(b.idAt), lastId: num(b.lastId), db: db(b.db),
    alt: Array.isArray(b.alt) ? b.alt.slice(0, 6).map((a: any) => ({ ident: ident(a.ident), name: str(a.name, 60), cc: str(a.cc, 2), km: num(a.km, -1) })) : undefined,
    also: Array.isArray(b.also) ? b.also.slice(0, 4).map(ident) : undefined,
    harm: b.harm && typeof b.harm === 'object' ? { id: num(b.harm.id), ident: ident(b.harm.ident), hz: num(b.harm.hz) } : undefined,
    copy: str(b.copy, 80).replace(/[^A-Z0-9? ]/g, ''), ...extra(b),
  }));
  const log: NdbLog[] = (Array.isArray(m.log) ? m.log : []).slice(0, mapRows()).map((e: any) => ({
    ident: ident(e.ident), hz: num(e.hz), name: str(e.name, 60), cc: str(e.cc, 2), km: num(e.km, -1), brg: num(e.brg),
    lat: num(e.lat), lon: num(e.lon), best: num(e.best), first: num(e.first), last: num(e.last), ...extra(e),
  }));
  const copy: NdbCopy[] = (Array.isArray(m.copy) ? m.copy : []).slice(-200).map((c: any) => ({ s: num(c.s), t: num(c.t), hz: num(c.hz), id: num(c.id), text: str(c.text, 12).replace(/[^A-Z0-9? ]/g, ''),
    q: (c.q === 'high' || c.q === 'medium' || c.q === 'poor' ? c.q : 'low') as NdbQ }));
  return {
    type: 'ndb', centre: num(m.centre), lo: num(m.lo), hi: num(m.hi), rate: num(m.rate), now: num(m.now), carriers: num(m.carriers), identified: num(m.identified),
    published: num(m.published), heardIn: num(m.heardIn), pos: m.pos === true ? true : m.pos === false ? false : undefined, far: m.far && typeof m.far === 'object' ? { ident: ident(m.far.ident), km: num(m.far.km) } : undefined,
    bin: num(m.bin), source: str(m.source, 160), starting: m.starting === 1 || m.starting === true, beacons, log, copy,
  };
}

export function esc(s: string): string { return s.replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string)); }

const COMPASS = ['N', 'NNE', 'NE', 'ENE', 'E', 'ESE', 'SE', 'SSE', 'S', 'SSW', 'SW', 'WSW', 'W', 'WNW', 'NW', 'NNW'];
export function compass(deg: number): string { return COMPASS[Math.round(((deg % 360) + 360) % 360 / 22.5) % 16]; }
export function flag(cc: string): string {
  if (!/^[A-Z]{2}$/.test(cc)) return '';
  return String.fromCodePoint(0x1f1e6 + cc.charCodeAt(0) - 65, 0x1f1e6 + cc.charCodeAt(1) - 65);
}
export function khz(hz: number): string { return (hz / 1e3).toFixed(1); }
/** ★ Distances in NAUTICAL MILES, as on the ADS-B map (its rings are these rings): "94 NM S". */
export function nmText(km: number, brg?: number): string {
  if (!(km >= 0)) return '';
  const nm = km / 1.852;
  return `${nm < 10 ? nm.toFixed(1) : Math.round(nm)} NM${brg !== undefined ? ` ${compass(brg)}` : ''}`;
}
/** ★ The 3-bar meter from the live SNR (the carrier over the noise in the skimmer's ≈ 23 Hz bin): < 10 dB one, < 20 dB
 *  two, else three; 0 = not heard in the last minute. ONE RULE, TWO READERS: web/mapkit/ndblayer.js barsFor. */
export function ndbBars(snr: number, live: boolean): number { if (!live) return 0; return snr < 10 ? 1 : snr < 20 ? 2 : 3; }
export function barsHtml(n: number): string {
  return `<span class="sig l${n}" title="${n ? `Signal ${n} of 3` : 'Not heard in the last minute'}">${[1, 2, 3].map((k) => `<i class="${k <= n ? 'on' : ''}"></i>`).join('')}</span>`;
}

/** ★ The ident cell: what it says, how it is drawn, and why (the title). See the file's header. */
export function ndbIdentCell(b: NdbBeacon): { text: string; cls: string; title: string } {
  if (b.harm) return { text: b.ident || b.harm.ident || '—', cls: 'harm', title: `2nd harmonic of ${b.harm.ident || 'the carrier'} on ${khz(b.harm.hz)} kHz` };
  if (b.ident) {
    if (b.db?.k === 'match' && b.unlikely) return { text: b.ident, cls: 'unlikely', title: `${b.ident} matches ${b.db.name || b.db.ident} in the published list — but unlikely: ${b.unlikely}` };
    if (b.db?.k === 'match') return { text: `✓ ${b.ident}`, cls: 'conf', title: `${b.ident} read by ${b.votes || 'folded'} agreeing repeats — matches the published beacon` };
    if (b.db?.k === 'near') return { text: `≈ ${b.ident}`, cls: 'near', title: `${b.ident} read by consensus — the published beacon here is ${b.db.ident}` };
    if (b.sus) return { text: b.ident, cls: 'sus', title: `${b.ident} read by consensus — not in the published list; suspected ${b.sus.name}: ${b.sus.why}` };
    return { text: b.ident, cls: 'unl', title: `${b.ident} read by consensus — not in the published list` };
  }
  if (b.db?.k === 'cand') return { text: `${b.db.ident}?`, cls: 'cand', title: 'Not read yet — the published beacon nearest you on this frequency (a guess)' };
  return { text: '—', cls: 'none', title: b.read ? `Reading so far: ${b.read} (not yet confirmed)` : 'Carrier — no ident read yet' };
}
/** Station · distance + bearing, from the published match (or the candidate's). */
export function ndbStation(b: NdbBeacon): { name: string; dist: string } {
  const d = b.db;
  if (!d && b.sus && !b.harm) return { name: `Suspected ${b.sus.name}`, dist: nmText(b.sus.km, b.sus.brg) };
  if (!d) return { name: b.harm ? 'harmonic' : '', dist: '' };
  const fl = flag(d.cc);
  return { name: `${fl ? fl + ' ' : ''}${d.name}${d.k === 'cand' ? '?' : ''}${b.unlikely ? ' (unlikely)' : ''}`, dist: nmText(d.km, d.brg) };
}
/** ★★ Stuart's words for a suspected beacon (2026-11-04): "Suspected RAF Mildenhall (not on list — confirm?)". The
 *  "confirm?" is the OWNER's invitation (only they can confirm); a listener reads "unconfirmed". */
export function ndbSusLabel(s: NdbSus, owner: boolean): string { return `Suspected ${s.name} (not on list — ${owner ? 'confirm?' : 'unconfirmed'})`; }
/** The suspected beacons' map entries: a HOLLOW ring at the airfield, labelled "IDENT?" — never a solid dot. */
export function ndbSusFeed(r: NdbReport): { key: string; ident: string; label: string; lat: number; lon: number; bars: number; stale: boolean; kind: 'sus' }[] {
  const nowMs = (r.now || Date.now() / 1000) * 1000;
  return ndbRows(r).filter((b) => !b.db && !!b.sus && !b.harm && !(b.sus.lat === 0 && b.sus.lon === 0)).map((b) => {
    const live = b.active && nowMs - b.last < 60000;
    return { key: String(b.id), ident: b.ident, label: `${b.ident}?`, lat: b.sus!.lat, lon: b.sus!.lon, bars: ndbBars(b.snr, live), stale: !live, kind: 'sus' as const };
  });
}
/** The four tiles. */
export function ndbTiles(r: NdbReport): { carriers: string; identified: string; furthest: string; coverage: string } {
  return {
    carriers: String(r.carriers),
    identified: String(r.identified),
    furthest: r.far ? `${r.far.ident} ${nmText(r.far.km)}` : '—',
    coverage: r.published && r.published > 0 ? `${Math.round(100 * (r.heardIn ?? 0) / r.published)} %` : '—',
  };
}
export function ndbAgo(nowS: number, tS: number): string {
  const d = Math.max(0, Math.round(nowS - tS));
  return d < 60 ? `${d} s` : d < 3600 ? `${Math.round(d / 60)} min` : `${(d / 3600).toFixed(1)} h`;
}
export function utc(tS: number): string { const d = new Date(tS * 1000); return d.toISOString().slice(11, 19); }
/** CSV from rows (quoted where needed). */
export function csv(head: string[], rows: (string | number)[][]): string {
  const q = (v: string | number) => { const s = String(v); return /[",\n]/.test(s) ? `"${s.replace(/"/g, '""')}"` : s; };
  return [head.map(q).join(','), ...rows.map((r) => r.map(q).join(','))].join('\n') + '\n';
}
/** ★ The list's rows, LOWEST FREQUENCY FIRST (the CW skimmer's order — a row keeps its place while it updates):
 *  every carrier being skimmed, and the identified ones that have gone quiet (dimmed). */
export function ndbRows(r: NdbReport): NdbBeacon[] {
  return r.beacons.filter((b) => b.active || b.ident).sort((a, b) => a.hz - b.hz);
}
/** Is this beacon on the map? Only where the published list puts it (✓, ≈, or the candidate). */
export function ndbOnMap(b: NdbBeacon): boolean { return !!b.db && !b.unlikely && Number.isFinite(b.db.lat) && Number.isFinite(b.db.lon) && !(b.db.lat === 0 && b.db.lon === 0); }

// ★★ b100 main.ts split: THE VIEW (NdbMap, NdbView, the dialogs' styles) is ndbView.ts — fetched when NDB first goes live;
//    this file keeps what the report's parse (spectrum.ts) and the rules shared with the app need.
/** The report's field cleaners, for ndbView.ts's dialogs (the same rules as the report's own). */
export { num as ndbNum, str as ndbStr, ident as ndbIdent };
