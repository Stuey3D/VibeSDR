/**
 * amCards.ts — ★★★ beta97 THE AMATEUR (DIGI MODES / SPOTS) MAP ON THE MAP CARDS in the app (the web's b97-maps-port): the
 * pure parts — the page's statistics (digiMapStats.ts digiStats, posted by the page) checked and turned into the STATS
 * card's sections (summary, range, modes, bands, countries), and the LIST's one sort key (latest ⇄ nearest). Pure —
 * scripts/test_am_cards.ts.
 */
import { amSpotKey, AM_LAYER_COLOUR, AM_TAB_LABEL, type AmLayer } from './amateurMap';
import { clientMapRows } from './mapCeiling';   // ★★ 12-14 the device's RAM-scaled ceiling — never a fixed count
import { rateUnit, rateUnitWord } from './mapCards';
import type { RateRow } from './mapChrome';
import type { DigiStats, DigiStatItem } from './digiMapStats';
import type { DigiTotals } from '../services/digiStations';

interface StatItem { call: string; band: string; mode: string; km: number | null; country: string; t: number }
export interface AmStatsIn {
  n: number; nCountries: number; nBands: number;
  closest: StatItem | null; farthest: StatItem | null; latest: StatItem | null; rarest: [string, number] | null;
  modes: Array<[string, number]>; bands: Array<[string, number]>; countries: Array<[string, number]>;
  bearing: Array<{ d: string; n: number; pct: number }> | null;
  aprs: { call: string; km: number } | null; aprsN: number;
}
const num = (v: unknown, d = 0) => (typeof v === 'number' && Number.isFinite(v) ? v : d);
const str = (v: unknown, n = 40) => (typeof v === 'string' ? v.replace(/[\u0000-\u001f\u007f]/g, '').slice(0, n) : '');
const pairs = (v: unknown, max: number): Array<[string, number]> => (Array.isArray(v) ? v : []).slice(0, max)
  .filter((x) => Array.isArray(x) && typeof x[0] === 'string').map((x) => [str(x[0], 40), Math.max(0, num(x[1]))] as [string, number]);
const item = (v: unknown): StatItem | null => {
  if (!v || typeof v !== 'object') return null;
  const o = v as Record<string, unknown>;
  const call = str(o.call, 16); if (!call) return null;
  return { call, band: str(o.band, 8), mode: str(o.mode, 12), km: o.km == null ? null : num(o.km, NaN), country: str(o.country, 40), t: num(o.t) };
};
/** The page's message, trusted for nothing: numbers are numbers, strings bounded, lists capped. null = not stats. */
export function amStatsClean(m: unknown): AmStatsIn | null {
  if (!m || typeof m !== 'object' || (m as { t?: unknown }).t !== 'amStats') return null;
  const o = m as Record<string, unknown>;
  const r = Array.isArray(o.rarest) && typeof o.rarest[0] === 'string' ? [str(o.rarest[0]), num(o.rarest[1])] as [string, number] : null;
  const a = o.aprs && typeof o.aprs === 'object' && str((o.aprs as Record<string, unknown>).call, 16) ? { call: str((o.aprs as Record<string, unknown>).call, 16), km: num((o.aprs as Record<string, unknown>).km) } : null;
  return { n: Math.max(0, num(o.n)), nCountries: Math.max(0, num(o.nCountries)), nBands: Math.max(0, num(o.nBands)),
           closest: item(o.closest), farthest: item(o.farthest), latest: item(o.latest), rarest: r,
           modes: pairs(o.modes, 8), bands: pairs(o.bands, 10), countries: pairs(o.countries, 8),
           bearing: Array.isArray(o.bearing) ? (o.bearing as unknown[]).slice(0, 8).map((x) => ({ d: str((x as { d?: unknown }).d, 3), n: num((x as { n?: unknown }).n), pct: num((x as { pct?: unknown }).pct) })) : null,
           aprs: a, aprsN: Math.max(0, num(o.aprsN)) };
}
const nf = (n: number) => Math.round(n).toLocaleString('en-GB');
/** The STATS card: one section per subject (its tabs); a station's row finds it on the map (its spot key). */
export function amStatsSections(st: AmStatsIn | null): Array<{ mode: string; rows: Array<{ key: string; label: string; value: string; name: string }> }> {
  if (!st || !st.n) return [];
  const sk = (x: StatItem | null) => (x ? amSpotKey(x.call, x.band, x.mode) : '');
  const who = (x: StatItem) => [x.call, x.mode, x.band, x.country].filter(Boolean).join(' · ');
  const summary = [{ key: '', label: 'STATIONS', value: nf(st.n), name: `${nf(st.nCountries)} countries · ${nf(st.nBands)} bands` }];
  if (st.latest) summary.push({ key: sk(st.latest), label: 'LATEST', value: st.latest.mode, name: who(st.latest) });
  if (st.rarest) summary.push({ key: '', label: 'RAREST COUNTRY', value: `${st.rarest[1]}`, name: st.rarest[0] });
  const range: Array<{ key: string; label: string; value: string; name: string }> = [];
  if (st.farthest) range.push({ key: sk(st.farthest), label: 'FURTHEST', value: st.farthest.km != null && Number.isFinite(st.farthest.km) ? `${nf(st.farthest.km)} km` : '', name: who(st.farthest) });
  if (st.closest) range.push({ key: sk(st.closest), label: 'CLOSEST', value: st.closest.km != null && Number.isFinite(st.closest.km) ? `${nf(st.closest.km)} km` : '', name: who(st.closest) });
  if (st.aprs) range.push({ key: '', label: 'APRS FURTHEST', value: `${nf(st.aprs.km)} km`, name: st.aprs.call });
  for (const b of st.bearing ?? []) if (b.n) range.push({ key: '', label: `BEARING ${b.d}`, value: `${b.pct}%`, name: `${nf(b.n)} stations` });
  const list = (rows: Array<[string, number]>) => rows.map(([k, n]) => ({ key: '', label: k, value: nf(n), name: `${Math.round((n / st.n) * 100)}% of the stations` }));
  const out = [{ mode: 'SUMMARY', rows: summary }];
  if (range.length) out.push({ mode: 'RANGE', rows: range });
  if (st.modes.length) out.push({ mode: 'MODES', rows: list(st.modes) });
  if (st.bands.length) out.push({ mode: 'BANDS', rows: list(st.bands) });
  if (st.countries.length) out.push({ mode: 'COUNTRIES', rows: list(st.countries) });
  return out;
}
/** The LIST's one sort key: latest (the rows' own order — newest first) ⇄ nearest (by the row's distance; none last). */
export function amSortRows<T extends { range: string }>(rows: T[], sort: 'latest' | 'nearest' | string): T[] {
  if (sort !== 'nearest') return rows;
  const d = (r: T) => { const m = /([\d.,]+)\s*(km|mi|NM)?/i.exec(r.range || ''); return m ? parseFloat(m[1].replace(/,/g, '')) : Infinity; };
  return rows.map((r, i) => ({ r, i, k: d(r) })).sort((a, b) => a.k - b.k || a.i - b.i).map((x) => x.r);
}

/** ★★★ beta97 THE LIST of the maps off the track host (the on-device FT8 map, an UberSDR's spots / CW / HFDL maps): the page's own
 *  rows (pageRowsTell), trusted for nothing, and drawn as the cards' LIST rows. */
export interface PageRow { key: string; name: string; second: string; t: number; km: number | null; mode?: string }
export function pageRowsClean(v: unknown): PageRow[] {
  return (Array.isArray(v) ? v : []).slice(0, clientMapRows()).flatMap((x) => {   // ★★ 12-14 the ceiling, not 300 (no fixed caps)
    if (!x || typeof x !== 'object') return [];
    const o = x as Record<string, unknown>;
    const key = str(o.key, 120); if (!key) return [];
    const km = o.km == null ? null : num(o.km, NaN);
    return [{ key, name: str(o.name, 20) || key.slice(0, 16), second: str(o.second, 80), t: Math.max(0, num(o.t)), km: km != null && Number.isFinite(km) && km >= 0 ? km : null,
              ...(typeof o.mode === 'string' ? { mode: str(o.mode, 12) } : {}) }];
  });
}
/** "3 min" / "2 h" / "now" — a row's age. */
export function ageShort(ms: number, now = Date.now()): string {
  const s = Math.max(0, Math.round((now - ms) / 1000));
  return s < 45 ? 'now' : s < 3600 ? `${Math.round(s / 60)} min` : s < 86400 ? `${Math.round(s / 3600)} h` : `${Math.round(s / 86400)} d`;
}
export function pageRowsAsTrack(rows: PageRow[], now = Date.now(), colourOf: (mode?: string) => string = () => '#ffb000') {
  return rows.map((r) => ({ key: r.key, colour: colourOf(r.mode), flag: '', name: r.name, second: r.second, sp: '', trend: 0 as const,
                            range: r.km != null ? `${Math.round(r.km).toLocaleString('en-GB')} km` : '', brg: '', noPos: false, age: r.t ? ageShort(r.t, now) : '', em: false }));
}

/* ════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════
 * ★★★ 12-14 THE AMATEUR MAP's CONTENT AT THE WEB's PARITY, IN SHARED TS (Stuart: the app is the premier client; the native
 * map reuses these): the STATS card's sections (web/client/src/digiMapPage.ts statsSync), the TOTALS, the LIST's status,
 * RATE (rateSync), LAYERS (paintChrome), MAP CONTROLS' notes and the empty map's words. Pure — scripts/test_am_parity.ts.
 * ════════════════════════════════════════════════════════════════════════════════════════════════════════════════════ */

/** ★ digiStats (src/utils/digiMapStats.ts DIGI_STATS_JS — the pages' text) in TS, number for number: the test runs both on
 *  the same stations and asks for the same answer. */
export function amStatsOf(items: readonly DigiStatItem[], me: { lat: number; lon: number } | null): DigiStats {
  const list = items.filter((s) => s && typeof s === 'object');
  const st: DigiStats = { n: list.length, withKm: 0, dist: [], bearing: null, closest: null, farthest: null, countries: [], modes: [], bands: [], modeN: {},
                          nCountries: 0, nBands: 0, latest: null, rarest: null };
  const byName = (a: string, b: string) => (a < b ? -1 : a > b ? 1 : 0);
  const sorted = (o: Record<string, number>, asc: boolean): Array<[string, number]> =>
    Object.keys(o).map((k) => [k, o[k]] as [string, number]).sort((a, b) => (asc ? a[1] - b[1] : b[1] - a[1]) || byName(a[0], b[0]));
  const wk = list.filter((s) => s.km != null && Number.isFinite(Number(s.km))).sort((a, b) => (a.km as number) - (b.km as number) || byName(a.call, b.call));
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
      const c = [0, 0, 0, 0, 0, 0, 0, 0], r = Math.PI / 180;
      for (const s of list) {
        if (!Number.isFinite(Number(s.lat)) || !Number.isFinite(Number(s.lon))) continue;
        const dLon = (s.lon - me.lon) * r, y = Math.sin(dLon) * Math.cos(s.lat * r);
        const x = Math.cos(me.lat * r) * Math.sin(s.lat * r) - Math.sin(me.lat * r) * Math.cos(s.lat * r) * Math.cos(dLon);
        c[Math.round(((Math.atan2(y, x) / r + 360) % 360) / 45) % 8]++;
      }
      const tot = c.reduce((a, b) => a + b, 0) || 1;
      st.bearing = ['N', 'NE', 'E', 'SE', 'S', 'SW', 'W', 'NW'].map((d, i) => ({ d, n: c[i], pct: Math.round(c[i] / tot * 100) }));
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

/** A station as the stats read it, from a merged spot (amSpotsIn): lat / lon = its locator square's CENTRE. */
export function amStatItem(s: { call: string; grid?: string; country?: string; band: string; mode: string; snr?: number; distKm?: number; time: number },
                           famOf: (mode: string) => string, llOf: (grid: string) => { lat: number; lon: number } | null): DigiStatItem {
  const ll = s.grid ? llOf(s.grid) : null;
  return { call: s.call, grid: s.grid || '', country: s.country || '', band: s.band || '', mode: String(s.mode || '').toUpperCase(), fam: famOf(s.mode),
           snr: s.snr != null && Number.isFinite(s.snr) ? s.snr : null, km: s.distKm != null && Number.isFinite(s.distKm) ? Math.round(s.distKm) : null,
           lat: ll ? ll.lat : NaN, lon: ll ? ll.lon : NaN, t: s.time };
}

/** The stations heard without a locator under the RADIO pick (digiTotalsOf's counts; one with no radio counts under every radio). */
export function amUnplaced(tot: DigiTotals | null | undefined, pick: string): number {
  if (!tot) return 0;
  const u = tot.unplaced;
  return pick ? (u.by[pick] || 0) + (u.none || 0) : (u.all || 0);
}

export interface AmStatRow { key: string; label: string; value: string; name: string }
export interface AmStatSection { mode: string; rows: AmStatRow[] }
/** An APRS station as the STATS card reads it (DigiAprsPoint). */
export interface AmStatAprs { key: string; call: string; symName?: string; km: number | null; age: number }
/** ★★★ THE STATS CARD, the web's (digiMapPage.ts statsSync): SUMMARY (latest, furthest, closest, rarest, ON THE MAP and the
 *  TOTALS — SENT, NO LOCATOR, TODAY, FALSE, NOT KEPT, DRAWN n / M), each MODE's newest / furthest / stations, BANDS (the
 *  furthest on each), RANGE (distance bands and bearings), COUNTRIES (top 12), APRS. A station's row key is 'spot:' + its call
 *  (a pick opens its card), an APRS row's 'aprs:' + its key. */
export function amStatsSectionsWeb(st: DigiStats, items: readonly DigiStatItem[], o: {
  totals?: DigiTotals | null; unplaced?: number; radioPick?: string; aprs?: readonly AmStatAprs[] | null } = {}): AmStatSection[] {
  const km = (v: number) => `${Math.round(v).toLocaleString('en-GB')} km`;
  const who = (x: DigiStatItem) => [x.grid, x.country, x.band, x.mode].filter(Boolean).join(' · ');
  const row = (label: string, value: string | number, name = '', key = ''): AmStatRow => ({ key, label, value: String(value), name });
  const sk = (x: DigiStatItem) => `spot:${x.call}`;
  const t = o.totals ?? null, un = o.unplaced ?? 0;
  const sum: AmStatRow[] = [];
  if (st.latest) sum.push(row('LATEST', st.latest.call, who(st.latest), sk(st.latest)));
  if (st.farthest && st.farthest.km != null) sum.push(row('FURTHEST', km(st.farthest.km), `${st.farthest.call} · ${who(st.farthest)}`, sk(st.farthest)));
  if (st.closest && st.closest.km != null) sum.push(row('CLOSEST', km(st.closest.km), `${st.closest.call} · ${who(st.closest)}`, sk(st.closest)));
  if (st.rarest) sum.push(row('RAREST', st.rarest[0], `${st.rarest[1]} station${st.rarest[1] === 1 ? '' : 's'}`));
  sum.push(row('ON THE MAP', st.n, `transmitters with a locator · ${st.nCountries} countries · ${st.nBands} bands`));
  if (t && t.spotsSent > 0) sum.push(row('SENT', t.spotsSent.toLocaleString('en-GB'), `spots to PSK Reporter${o.radioPick ? ' (every radio on this server)' : ''}`));
  if (un) sum.push(row('NO LOCATOR', un, 'heard, not drawn: nothing to place them by'));
  if (t && t.srvOk && t.decodesToday >= 0) sum.push(row('TODAY', t.decodesToday.toLocaleString('en-GB'), 'decodes (UTC)'));
  if (t && t.srvOk && t.falseToday > 0) sum.push(row('FALSE', t.falseToday, 'decodes set aside today: no country holds the call'));
  if (t && t.srvOk && t.notKeptToday > 0) sum.push(row('NOT KEPT', t.notKeptToday, 'today: the day’s list was full'));
  if (t && t.srvOk && t.trunc && t.total > t.drawn) sum.push(row('DRAWN', `${t.drawn} / ${t.total}`, 'the newest in this window'));
  const secs: AmStatSection[] = [{ mode: 'SUMMARY', rows: sum }];
  if (st.n) {
    const fams = [...new Set(items.map((s) => s.fam || s.mode))].sort((a, b) => (st.modeN[b] || 0) - (st.modeN[a] || 0));
    for (const f of fams.slice(0, 8)) {
      const its = items.filter((s) => (s.fam || s.mode) === f);
      if (!its.length) continue;
      const nw = its.reduce((a, b) => (b.t > a.t ? b : a));
      const far = its.filter((s) => s.km != null).reduce<DigiStatItem | null>((a, b) => (!a || (b.km as number) > (a.km as number) ? b : a), null);
      secs.push({ mode: f, rows: [row('NEWEST', nw.call, who(nw), sk(nw)), ...(far ? [row('FURTHEST', km(far.km as number), `${far.call} · ${who(far)}`, sk(far))] : []),
        row('STATIONS', its.length)] });
    }
    const bands = [...new Set(items.map((s) => s.band).filter(Boolean))];
    const fb = bands.map((b) => items.filter((s) => s.band === b && s.km != null).reduce<DigiStatItem | null>((a, x) => (!a || (x.km as number) > (a.km as number) ? x : a), null))
      .filter((x): x is DigiStatItem => !!x).sort((a, b) => (b.km as number) - (a.km as number));
    if (fb.length) secs.push({ mode: 'BANDS', rows: fb.map((s) => row(s.band, km(s.km as number), `${s.call} · ${[s.mode, s.country].filter(Boolean).join(' · ')}`, sk(s))) });
    const rg = st.dist.map((d) => row(`${d.lo}–${d.hi} km`, `${d.n} (${d.pct}%)`)).concat((st.bearing ?? []).map((b) => row(`BEARING ${b.d}`, `${b.n} (${b.pct}%)`)));
    if (rg.length) secs.push({ mode: 'RANGE', rows: rg });
    if (st.countries.length) secs.push({ mode: 'COUNTRIES', rows: st.countries.slice(0, 12).map((c) => row(c[0], c[1])) });
  }
  const aw = [...(o.aprs ?? [])].sort((a, b) => a.age - b.age);
  if (aw.length) {
    const ak = aw.filter((a) => a.km != null && Number.isFinite(a.km)).sort((a, b) => (b.km as number) - (a.km as number));
    secs.push({ mode: 'APRS', rows: [row('STATIONS', aw.length), row('NEWEST', aw[0].call, aw[0].symName || '', `aprs:${aw[0].key}`),
      ...(ak.length ? [row('FURTHEST', km(ak[0].km as number), ak[0].call, `aprs:${ak[0].key}`)] : [])] });
  }
  return secs.filter((x) => x.rows.length);
}

/** ★ The LIST's status (the web's): "N stations on the map · M heard without a locator", then the rest (window, scope …). */
export function amListStatus(shown: number, unplaced: number, rest: readonly string[]): string {
  return [`${shown.toLocaleString('en-GB')} station${shown === 1 ? '' : 's'} on the map`, unplaced ? `${unplaced.toLocaleString('en-GB')} heard without a locator` : '',
          ...rest].filter(Boolean).join(' · ');
}

/** A spot as RATE reads it (the app's SpotRow: live = no `src`; a stored row carries it). */
export interface AmRateSpot { call: string; mode: string; time: number; src?: number; radios?: string[] }
/** ★★★ RATE (the web's rateSync): THIS radio's live spots by mode over the last 5 minutes, each in its own unit; then the
 *  others — the store's stations last heard in the last 5 minutes that this radio did not hear live — by the other radio
 *  that heard them, else background decoding / this server. Nothing recent: no rows (no chip). */
export function amRateRows(spots: readonly AmRateSpot[], o: { nowMs: number; mine: string; radios?: ReadonlyArray<{ id: string; name: string }> | null;
                                                                famOf: (mode: string) => string }): RateRow[] {
  const W = 300_000, mine = new Map<string, number>(), liveCalls = new Set<string>();
  for (const s of spots) {
    if (s.src != null) continue;
    liveCalls.add(s.call);
    if (s.time && o.nowMs - s.time <= W && o.nowMs - s.time >= -60_000) { const f = o.famOf(s.mode) || '?'; mine.set(f, (mine.get(f) || 0) + 1); }
  }
  const rows: RateRow[] = [...mine].sort((a, b) => b[1] - a[1] || (a[0] < b[0] ? -1 : 1)).map(([f, c]) => ({ name: f, rate: rateUnit(c / 300), live: true, mine: true,
    words: `${f}: stations this radio decoded a ${rateUnitWord(c / 300)} (the last 5 minutes)` }));
  const oth = new Map<string, Set<string>>();
  for (const s of spots) {
    if (s.src == null || !s.time || o.nowMs - s.time > W || liveCalls.has(s.call)) continue;
    const ids = (s.radios ?? []).filter((r) => r !== o.mine);
    // ★★ 12-14 a radio not in the list (a background-only radio, one since removed) is never shown as its bare id
    //   ("cf90608c 1.6/s", Stuart's Mac) — it is named as the spot says it was heard
    const named = ids.map((id) => (o.radios ?? []).find((r) => r.id === id)?.name).find(Boolean);
    const name = named || (s.src & 1 ? 'Background decoding' : ids.length ? 'Another radio' : 'This server');
    const set = oth.get(name) ?? new Set<string>(); set.add(s.call); oth.set(name, set);
  }
  for (const [name, set] of [...oth].sort((a, b) => b[1].size - a[1].size)) {
    rows.push({ name, rate: rateUnit(set.size / 300), live: true, words: `${name}: stations heard a ${rateUnitWord(set.size / 300)} (the last 5 minutes)` });
  }
  return rows;
}

/** ★★★ LAYERS (the web's paintChrome): a layer has a row while it holds something, is the live one or the map was opened on it
 *  (SPOTS too wherever the server keeps stations); the live one first; each with its words. The chip shows with 2+ rows, or
 *  with one that is not SPOTS — never a dead key. `n` = the counts as drawn (SPOTS through BAND / MODE / RADIO). */
export const AM_LAYER_WORDS: Record<AmLayer, string> = {
  spots: 'Digital spots: stations heard with a locator (FT8, FT4, WSPR, JS8 …)', aprs: 'APRS stations with a position',
  mesh: 'MeshCore and Meshtastic nodes', beacons: 'NCDXF beacons heard' };
export function amLayerRows(n: Record<AmLayer, number>, o: { live: AmLayer | ''; opened: AmLayer | ''; store: boolean }):
  { rows: Array<{ id: AmLayer; label: string; words: string; n: number; colour: string; live: boolean }>; chip: boolean } {
  const ids = (['spots', 'aprs', 'mesh', 'beacons'] as AmLayer[]).filter((id) => n[id] > 0 || o.live === id || o.opened === id || (id === 'spots' && o.store));
  const ord = ids.filter((id) => id === o.live).concat(ids.filter((id) => id !== o.live));
  const rows = ord.map((id) => ({ id, label: AM_TAB_LABEL[id], words: AM_LAYER_WORDS[id], n: n[id] || 0, colour: AM_LAYER_COLOUR[id], live: o.live === id }));
  return { rows, chip: rows.length >= 2 || (rows.length === 1 && rows[0].id !== 'spots') };
}

/** ★ MAP CONTROLS' notes (the web's amNote): only this radio's own; THIS SESSION since when. */
export function amMapNotes(o: { othersOff: boolean; sessionT0: number }): string {
  const n: string[] = [];
  if (o.othersOff) n.push('Only this radio’s own decodes');
  if (o.sessionT0) n.push(`Only what was first heard since ${new Date(o.sessionT0 * 1000).toISOString().slice(11, 16)} UTC (this session)`);
  return n.join(' · ');
}
/** ★ The clock under them (the web's amClock): "UTC 18 Dec hh:mm:ss · <local hh:mm:ss>". ★★★ 12-18 with the UTC DATE (Stuart:
 *  a 24H window read against a dateless UTC clock looked like "from that minute to that minute" — Mac Ha, UTC+7). */
export function amClockText(nowMs: number, local: (d: Date) => string = (d) => d.toLocaleTimeString()): string {
  const d = new Date(nowMs);
  const MON = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];
  return `UTC ${d.getUTCDate()} ${MON[d.getUTCMonth()]} ${d.toISOString().slice(11, 19)} · ${local(d)}`;
}
/** ★ The empty map's words (the web's render): nothing shown in the window. '' = something is on the map. */
export function amEmptyMapWords(shown: number, o: { windowWords: string; srvOk: boolean; aprsOnly: boolean }): string {
  if (shown) return '';
  const w = o.windowWords || 'this window';
  return o.aprsOnly ? `No APRS station with a position in ${w} — leave the APRS decoder running.`
    : `No stations with a locator in ${w}${o.srvOk ? '' : ' yet'} — leave DIGITAL SPOTS running.`;
}
