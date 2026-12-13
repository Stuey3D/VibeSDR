// dscCoast.ts — ★★ V12 2026-11-30 DSC COAST STATIONS on the AIR & SEA map (docs/v12/DSC-COAST.md; Stuart: "yes do the
// same as we do for the hfdl stations"). ONE RULE, TWO READERS: the web client (web/client/src/main.ts) and the app
// (SDRScreen / airSeaStandalone → MapOverlay). PURE — no DOM, no React Native, nothing fetched.
//
// The server's /vibeserver/gallery/dsc-coast.json (vibe_dsc_coast.h): every coast station named in a DSC call this server
// heard (any radio, from the gallery's day logs), placed from the published coast-station lists (the IMO GMDSS Master Plan,
// the ITU's List IV), with its last calls; and the SHIPS in those calls — WITHOUT a position (a test call carries none, and
// none is ever invented), each with the coast station it called or was called by.
//  · the map: a coast station HEARD is a mast (the HFDL STATIONS glyph's shape, in the DSC colour); its card says how it
//    was heard (as the SENDER — its own calls — and/or the ADDRESSEE — ships calling it), on which frequencies, and its
//    last calls; the ships it worked.
//  · a coast station the lists do not place is in the LIST only ("heard, not placed") — never on the map by guess.
//  · NO COUNT CAPS (feedback_no_map_count_caps): every station heard is drawn; the list rows are the map ceiling's.
import { esc, ago, rangeBearing, compass8, type LatLon } from './trackBasics';   // ★★ 12-13 not tracks.ts' code (the map's): trackBasics.ts
import type { TrackItem, TrackRow } from './tracks';
import { clientMapRows } from '../utils/mapCeiling';

export interface CoastCall { t: number; khz: number; sent: boolean; line: string }
export interface CoastShip { mmsi: string; t: number; n: number; by: boolean; country: string }
export interface CoastStation {
  mmsi: string; name: string; site: string; country: string; iso: string; lat: number | null; lon: number | null;
  n: number; sent: number; recv: number; first: number; last: number; khz: number[]; recent: CoastCall[]; ships: CoastShip[];
}
/** A ship in a coast-station call: no position, the coast station it called (by = false) or that called it (by = true). */
export interface CoastShipRow { mmsi: string; country: string; t: number; n: number; khz: number; coast: string; coastName: string; coastCountry: string; by: boolean; line: string }
export interface CoastReport { now: number; calls: number; stations: CoastStation[]; ships: CoastShipRow[]; shipsAll: number; off: boolean; source: string }

/** The DSC coast station colour (the DSC chips' teal family — not HFDL's orange, not the distress reds). */
export const COAST_COLOUR = '#4fd1c5';
export const COAST_EMPTY = 'No coast station heard yet — every DSC call to or from a coast station puts it here (most HF calls are test calls with one).';

const d9 = (v: unknown) => (typeof v === 'string' && /^\d{9}$/.test(v) ? v : '');
const s = (v: unknown, n: number) => (typeof v === 'string' ? v.slice(0, n) : '');
const num = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : 0);

/** ★ /vibeserver/gallery/dsc-coast.json, re-checked field by field. null = not an answer (an older server's 404 too). */
export function coastSanitise(j: any): CoastReport | null {
  if (!j || typeof j !== 'object' || !Array.isArray(j.stations)) return null;
  const stations: CoastStation[] = [];
  for (const x of j.stations.slice(0, clientMapRows())) {
    const mmsi = d9(x?.mmsi);
    if (!mmsi) continue;
    const la = Number(x.lat), lo = Number(x.lon);
    const placed = x.lat != null && x.lon != null && Number.isFinite(la) && Number.isFinite(lo) && Math.abs(la) <= 90 && Math.abs(lo) <= 180;
    stations.push({
      mmsi, name: s(x.name, 60), site: s(x.site, 60), country: s(x.country, 60), iso: /^[A-Z]{2}$/.test(x.iso) ? x.iso : '',
      lat: placed ? la : null, lon: placed ? lo : null,
      n: num(x.n), sent: num(x.sent), recv: num(x.recv), first: num(x.first), last: num(x.last),
      khz: Array.isArray(x.khz) ? x.khz.slice(0, 64).map(Number).filter((k: number) => k > 0 && k < 1e6) : [],
      recent: Array.isArray(x.recent) ? x.recent.slice(0, 12).filter((c: any) => c && typeof c.line === 'string')
        .map((c: any) => ({ t: num(c.t), khz: num(c.khz), sent: !!c.sent, line: s(c.line, 600) })) : [],
      ships: Array.isArray(x.ships) ? x.ships.slice(0, clientMapRows()).filter((c: any) => d9(c?.mmsi))
        .map((c: any) => ({ mmsi: c.mmsi, t: num(c.t), n: num(c.n), by: !!c.by, country: s(c.country, 60) })) : [],
    });
  }
  const ships: CoastShipRow[] = [];
  if (Array.isArray(j.ships)) for (const x of j.ships.slice(0, clientMapRows())) {
    const mmsi = d9(x?.mmsi), coast = d9(x?.coast);
    if (!mmsi || !coast) continue;
    ships.push({ mmsi, country: s(x.country, 60), t: num(x.t), n: num(x.n), khz: num(x.khz), coast, coastName: s(x.coastName, 60) || `coast station ${coast}`,
                 coastCountry: s(x.coastCountry, 60), by: !!x.by, line: s(x.line, 600) });
  }
  return { now: num(j.now), calls: num(j.calls), stations, ships, shipsAll: Math.max(num(j.shipsAll), ships.length), off: j.off === 1, source: s(j.source, 200) };
}

/** A coast station's name as people say it: the list's name, else "Coast station 002349480 (United Kingdom)". */
export function coastName(c: { name: string; mmsi: string; country: string }): string {
  return c.name || `Coast station ${c.mmsi}${c.country ? ` (${c.country})` : ''}`;
}
/** "12 s", "4 min", "3 h 2 min", "2 d" — a coast station is heard over days. */
export function coastAge(sec: number): string { return sec >= 86400 ? `${Math.floor(sec / 86400)} d` : ago(sec); }
function utcText(t: number): string { return new Date(t * 1000).toISOString().slice(0, 16).replace('T', ' '); }
function khzText(k: number): string { return k >= 30000 ? `${(k / 1000).toFixed(3)} MHz` : `${k.toFixed(1)} kHz`; }
/** How it was heard: "sender 3 · addressee 12" in words. */
export function coastHow(c: CoastStation): string {
  const p: string[] = [];
  if (c.sent) p.push(`calling ${c.sent}×`);
  if (c.recv) p.push(`called ${c.recv}×`);
  return p.join(' · ');
}

/** ★ The coast station glyph: the HFDL STATIONS mast, in the DSC colour, with a wave — a station that is heard. */
export function coastIcon(faded = false): { html: string; w: number; h: number } {
  const op = faded ? ' opacity=".5"' : '';
  return { w: 20, h: 20, html: `<svg width="20" height="20" viewBox="0 0 20 20" aria-hidden="true"${op}><path d="M10 4 L14 18 L12.6 18 L10 9.5 L7.4 18 L6 18 Z" fill="${COAST_COLOUR}" stroke="#000" stroke-width=".8"/>`
    + `<circle cx="10" cy="4.5" r="2" fill="${COAST_COLOUR}" stroke="#000" stroke-width=".8"/><path d="M4.2 2.2 A6 6 0 0 0 4.2 6.8 M15.8 2.2 A6 6 0 0 1 15.8 6.8" fill="none" stroke="${COAST_COLOUR}" stroke-width="1.3" stroke-linecap="round"/></svg>` };
}
/** ★ Faded once a day has passed without a call (the stored layers' rule: heard, not hearing). */
export function coastFaded(c: CoastStation, now: number): boolean { return now - c.last > 86400; }

export function coastCard(c: CoastStation, rx: LatLon | null, now: number, wrap: 'web' | 'app' = 'web'): string {
  const rows: string[] = [];
  const add = (k: string, v: string) => { if (v) rows.push(`<div class="r"><span class="k">${esc(k)}</span><span class="v">${esc(v)}</span></div>`); };
  add('MMSI', c.mmsi);
  if (c.country) add('Country', c.country);
  if (c.site) add('Site', c.site);
  if (rx && c.lat != null && c.lon != null) { const rb = rangeBearing(rx, c.lat, c.lon); add('From here', `${rb.nm < 10 ? rb.nm.toFixed(1) : Math.round(rb.nm)} NM ${compass8(rb.brg)}`); }
  add('Heard', `${c.n} ${c.n === 1 ? 'call' : 'calls'} — ${coastHow(c)}`);
  add('On', c.khz.map(khzText).join(', '));
  add('Last', `${utcText(c.last)} UTC (${coastAge(Math.max(0, now - c.last))} ago)`);
  if (c.lat == null) add('Position', 'not on the published coast-station lists — listed, not placed');
  const calls = c.recent.map((x) => `<div class="raw" style="white-space:pre-wrap">${esc(`${utcText(x.t).slice(11)}z ${khzText(x.khz)} ${x.sent ? '←' : '→'} ${x.line}`)}</div>`).join('');
  const ships = c.ships.slice(0, 12).map((x) => `${x.mmsi}${x.country ? ` (${x.country})` : ''} — ${x.by ? 'called by it' : 'called it'}${x.n > 1 ? ` ×${x.n}` : ''}`);
  const more = c.ships.length > 12 ? ` · and ${c.ships.length - 12} more` : '';
  const body = `<div class="t"><b>${esc(coastName(c))}</b> <small>DSC coast station</small></div>${rows.join('')}`
    + (calls ? `<div class="r"><span class="k">Last calls</span></div>${calls}` : '')
    + (ships.length ? `<div class="r"><span class="k">Ships</span><span class="v">${esc(ships.join(' · ') + more)}</span></div>` : '');
  return wrap === 'app' ? `<div class="trkCard"><div style="white-space:normal;max-width:340px">${body}</div></div>` : `<div class="trkCard">${body}</div>`;
}
/** The map's items: every coast station heard that the lists place (no count cap). */
export function coastItems(r: CoastReport | null, rx: LatLon | null, now: number, wrap: 'web' | 'app' = 'web'): TrackItem[] {
  if (!r) return [];
  return r.stations.filter((c) => c.lat != null && c.lon != null).map((c) => ({
    key: `cs:${c.mmsi}`, lat: c.lat as number, lon: c.lon as number, _ic: coastIcon(coastFaded(c, now)), _lb: coastName(c),
    _cd: coastCard(c, rx, now, wrap), _rk: 1e11 + Math.min(c.n, 1e6), _aria: `DSC coast station ${coastName(c)}, ${coastHow(c)}. Press Enter for the card.`,
  } as TrackItem));
}
function flagOf(iso: string): string {
  return /^[A-Z]{2}$/.test(iso) ? String.fromCodePoint(0x1F1E6 + iso.charCodeAt(0) - 65, 0x1F1E6 + iso.charCodeAt(1) - 65) : '';
}
/** The list: the coast stations heard (newest first; the unplaced ones too, "not placed"). */
export function coastRows(r: CoastReport | null, rx: LatLon | null, now: number): TrackRow[] {
  if (!r) return [];
  return r.stations.slice(0, clientMapRows()).map((c) => {
    const rb = rx && c.lat != null && c.lon != null ? rangeBearing(rx, c.lat, c.lon) : null;
    return {
      key: `cs:${c.mmsi}`, colour: COAST_COLOUR, flag: flagOf(c.iso), name: coastName(c),
      second: [`${c.n} ${c.n === 1 ? 'call' : 'calls'}`, coastHow(c), c.khz.map((k) => k.toFixed(1)).join(' / ') + (c.khz.length ? ' kHz' : '')].filter(Boolean).join(' · '),
      sp: '', trend: 0, range: rb ? `${rb.nm < 10 ? rb.nm.toFixed(1) : Math.round(rb.nm)} NM` : c.lat == null ? 'not placed' : '', brg: rb ? compass8(rb.brg) : '',
      noPos: c.lat == null, age: coastAge(Math.max(0, now - c.last)), em: false,
    } as TrackRow;
  });
}
/** ★ The SHIPS in coast-station calls — no position, "called Lyngby Radio" / "called by La Coruña CCR". The key is the
 *  coast station's, so a tap finds the station on the map. */
export function coastShipWords(x: CoastShipRow): string { return `${x.by ? 'called by' : 'called'} ${x.coastName}`; }
export function coastShipRows(r: CoastReport | null, now: number): TrackRow[] {
  if (!r) return [];
  return r.ships.slice(0, clientMapRows()).map((x) => ({
    key: `cs:${x.coast}`, colour: COAST_COLOUR, flag: '', name: `MMSI ${x.mmsi}`,
    second: [x.country, coastShipWords(x), x.khz ? khzText(x.khz) : '', x.n > 1 ? `${x.n} calls` : ''].filter(Boolean).join(' · '),
    sp: '', trend: 0, range: 'no position', brg: '', noPos: true, age: coastAge(Math.max(0, now - x.t)), em: false,
  } as TrackRow));
}
/** "5 coast stations (4 on the map) · 23 ships" — '' when none. */
export function coastStatus(r: CoastReport | null): string {
  if (!r || !r.stations.length) return '';
  const placed = r.stations.filter((c) => c.lat != null).length;
  return `${r.stations.length} DSC coast ${r.stations.length === 1 ? 'station' : 'stations'}${placed < r.stations.length ? ` (${placed} on the map)` : ''}`
    + (r.shipsAll ? ` · ${r.shipsAll} ${r.shipsAll === 1 ? 'ship' : 'ships'} in their calls${r.ships.length < r.shipsAll ? ` (showing ${r.ships.length})` : ''}` : '');
}
/** The KEY rows [glyph html, words]. */
export function coastLegendRows(): Array<[string, string]> {
  return [[coastIcon().html, 'DSC coast station heard (in a call, as sender or addressee)'], [coastIcon(true).html, 'Faded: no call heard from or to it for a day']];
}
/** The ship store's ship (an AIS MMSI) → its latest coast-station call, for the SHIPS list's second line. */
export function coastShipIndex(r: CoastReport | null): Map<string, CoastShipRow> {
  const m = new Map<string, CoastShipRow>();
  if (r) for (const x of r.ships) m.set(x.mmsi, x);
  return m;
}
