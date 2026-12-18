// digiStations.ts — V12 beta90 THE DIGI MODES MAP's stored stations in the app (docs/v12/DIGI-MODES-MAP.md).
//
// ★★★ Stuart (2026-11-21): background decoding and every listener's live spots on ONE map. The server keeps every station
//     its decoders heard (vibe_station_store.h) and answers GET /vibeserver/stations.json?window=1h|24h|7d|30d|all
//     [&since=<UTC s>] — one entry per call. The app polls it while its spots map is open (every 15 s, only what changed
//     since the last answer) and hands the stations to the map as spot rows beside its own live ones: the page draws each
//     call once (its key is call|band|mode, the newest report wins).
// ★ A station heard without a locator (CW, PSK, RTTY) has no place on the map and is not drawn — never placed at a guess.
// ★ Every field came off the air: cut to allow-lists here, as the web's map window does (main.ts cleanStations).
import type { SpotRow } from './DecoderClient';
import { entryRadios, logRadioChoices, type LogRadio } from '../utils/logRadio';
import { clientMapRows } from '../utils/mapCeiling';   // ★★ beta98-2 the host's map ceiling (4 096 … 32 768), never a fixed count

export interface StoredStation {
  call: string; grid: string; mode: string; band: string; freq: number; count: number; snr: number; lastSnr: number;
  first: number; last: number; src: number; modes: string[]; bands: string[]; country: string; lat?: number; lon?: number; km?: number;
  /** ★ beta92 which radio(s) heard it (ids; [] = unknown — kept before beta92) */
  radios: string[];
}
/** `radios` (beta92): the radio filter's choices — null unless the window holds stations from 2+ radios (logRadio.ts). */
export interface StoredStations { now: number; total: number; truncated: boolean; off: boolean; stations: StoredStation[]; radios: LogRadio[] | null;
  /** ★ beta92 the server's own day counts (the web's TOTALS): absent from an older server */
  counts?: DigiStoreCounts }
/** ★★ beta92 the store's counts for the digi map's TOTALS (the web map window's decodesToday / notKeptToday / falseToday /
 *  spotsSent — main.ts fetchStations). decodesToday -1 = the server does not say. */
export interface DigiStoreCounts { decodesToday: number; notKeptToday: number; falseToday: number; spotsSent: number }
/** ★★ beta92 THE STORE'S COUNTS on the digi map's TOTALS, as the map page reads them (MapOverlay __digiTotals): the window's
 *  whole count and how many were drawn (the newest N of M), the day's counts, and the stations heard without a locator —
 *  by radio, so the radio filter's pick counts its own (a station with no radio counts under every radio, as on the map). */
export interface DigiTotals {
  srvOk: boolean; total: number; drawn: number; trunc: boolean;
  decodesToday: number; falseToday: number; notKeptToday: number; spotsSent: number;
  unplaced: { all: number; none: number; by: Record<string, number> };
}
export function digiTotalsOf(held: Map<string, StoredStation>, counts: DigiStoreCounts | undefined, whole: { total: number; trunc: boolean }): DigiTotals {
  const unplaced = { all: 0, none: 0, by: {} as Record<string, number> };
  for (const st of held.values()) {
    if (st.lat != null && st.lon != null) continue;   // ★ the web's rule: placed = the server gave it a position
    unplaced.all++;
    if (!st.radios.length) unplaced.none++;
    for (const r of st.radios) unplaced.by[r] = (unplaced.by[r] || 0) + 1;
  }
  return { srvOk: true, total: whole.total, drawn: held.size, trunc: whole.trunc,
           decodesToday: counts ? counts.decodesToday : -1, falseToday: counts?.falseToday ?? 0, notKeptToday: counts?.notKeptToday ?? 0,
           spotsSent: counts?.spotsSent ?? 0, unplaced };
}

export function digiWindowSec(w: string): number {
  return w === '1h' ? 3600 : w === '24h' ? 86400 : w === '7d' ? 8 * 86400 : w === '30d' ? 31 * 86400 : 0;
}

/** ★★★ 12-18 THE WINDOW WITH ITS DATE (Stuart: Mac Ha, in Vietnam, read the 24H filter beside a dateless UTC clock as "from
 *  that minute to that minute"): " · since Thu 17 Dec 04:20 UTC" — the window's start, always with its day; '' for ALL.
 *  The web map's winSinceWords (web/client/src/digiMapPage.ts) says the same. */
export function digiSinceWords(win: string, nowMs: number): string {
  const sec = digiWindowSec(win);
  if (!sec) return '';
  const d = new Date(nowMs - sec * 1000);
  const DAY = ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'], MON = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];
  return ` \u00b7 since ${DAY[d.getUTCDay()]} ${d.getUTCDate()} ${MON[d.getUTCMonth()]} ${d.toISOString().slice(11, 16)} UTC`;
}

const okStr = (v: unknown, re: RegExp, max: number) => String(v ?? '').replace(re, '').slice(0, max);
const okNum = (v: unknown): number => { const n = Number(v); return v == null || v === '' || !Number.isFinite(n) ? 0 : n; };

export function digiStationsSanitise(j: any): StoredStations | null {
  if (!j || typeof j !== 'object') return null;
  if (j.off) return { now: okNum(j.now), total: 0, truncated: false, off: true, stations: [], radios: null };
  if (!Array.isArray(j.stations)) return null;
  const stations: StoredStation[] = [];
  for (const s of j.stations.slice(0, clientMapRows())) {
    if (!s || typeof s !== 'object') continue;
    const call = okStr(s.call, /[^A-Za-z0-9/-]/g, 16);
    if (!call) continue;
    const placed = Number.isFinite(Number(s.lat)) && Number.isFinite(Number(s.lon)) && s.lat != null && s.lon != null;
    stations.push({
      call, grid: okStr(s.grid, /[^A-Za-z0-9]/g, 8), mode: okStr(s.mode, /[^A-Za-z0-9+-]/g, 12), band: okStr(s.band, /[^A-Za-z0-9]/g, 8),
      freq: okNum(s.freq), count: Math.max(0, Math.round(okNum(s.count))), snr: okNum(s.snr), lastSnr: okNum(s.lastSnr),
      first: okNum(s.first), last: okNum(s.last), src: okNum(s.src),
      modes: Array.isArray(s.modes) ? s.modes.slice(0, 8).map((m: unknown) => okStr(m, /[^A-Za-z0-9+-]/g, 12)) : [],
      bands: Array.isArray(s.bands) ? s.bands.slice(0, 8).map((m: unknown) => okStr(m, /[^A-Za-z0-9]/g, 8)) : [],
      country: okStr(s.country, /[<>&"'`\\]/g, 40),
      ...(placed ? { lat: Math.max(-90, Math.min(90, Number(s.lat))), lon: Math.max(-180, Math.min(180, Number(s.lon))) } : {}),
      ...(s.km != null && Number.isFinite(Number(s.km)) ? { km: Math.round(Number(s.km)) } : {}),
      radios: entryRadios(s.radios).slice(0, 8),
    });
  }
  return { now: okNum(j.now), total: Math.max(0, Math.round(okNum(j.total))), truncated: j.truncated === 1, off: false, stations,
           radios: logRadioChoices(j.radios),
           counts: { decodesToday: j.decodesToday != null && Number.isFinite(Number(j.decodesToday)) ? Math.max(0, Math.round(Number(j.decodesToday))) : -1,
                     notKeptToday: Math.max(0, Math.round(okNum(j.notKeptToday))), falseToday: Math.max(0, Math.round(okNum(j.falseToday))),
                     spotsSent: Math.max(0, Math.round(okNum(j.spotsSent))) } };
}

/** ★ A live poll (since=) merged into what is held: changed calls replace theirs; a sliding window drops the aged ones. */
export function digiStationsMerge(held: Map<string, StoredStation>, got: StoredStations, full: boolean, window: string): Map<string, StoredStation> {
  const m = full ? new Map<string, StoredStation>() : new Map(held);
  for (const s of got.stations) m.set(s.call, s);
  const w = digiWindowSec(window);
  if (w && got.now) for (const [k, s] of m) if (s.last < got.now - w) m.delete(k);
  return m;
}

/** The stored stations as the map's spot rows — only those with a locator (the map places nothing it cannot). */
/** ★★ 12-14 a stored station's row carries its store counts too (the AMATEUR map's merge — amateurMap.ts amSpotsIn: the
 *  reports kept, its bands and modes — the card's "heard N×", the popup's tally). */
export type DigiSpotRow = SpotRow & { count?: number; bands?: string[]; modes?: string[] };
/** ★★★ 12-18 THE STATIONS HEARD WITHOUT A LOCATOR (Stuart, after Mac Ha's first ever JTTY — a CQ with no locator, counted
 *  by the MODE chip, on no map and in no list): the same rows as digiStationRows, grid '', for the AMATEUR map's SPOTS LIST
 *  only (MapOverlay spotsNoLoc) — never drawn. */
export function digiNoLocRows(held: Map<string, StoredStation>): DigiSpotRow[] {
  const out: DigiSpotRow[] = [];
  for (const s of held.values()) {
    if (s.grid) continue;
    out.push({ kind: 'digi', time: s.last * 1000, mode: s.mode, band: s.band, call: s.call, snr: s.snr, freqHz: s.freq,
               grid: '', country: s.country, ...(s.radios.length ? { radios: s.radios } : {}),
               src: s.src, ...(s.first ? { first: s.first * 1000 } : {}),
               count: s.count, ...(s.bands.length ? { bands: s.bands } : {}), ...(s.modes.length ? { modes: s.modes } : {}) });
  }
  return out;
}
export function digiStationRows(held: Map<string, StoredStation>): DigiSpotRow[] {
  const out: DigiSpotRow[] = [];
  for (const s of held.values()) {
    if (!s.grid) continue;
    out.push({ kind: 'digi', time: s.last * 1000, mode: s.mode, band: s.band, call: s.call, snr: s.snr, freqHz: s.freq,
               grid: s.grid, country: s.country, ...(s.km != null ? { distKm: s.km } : {}), ...(s.radios.length ? { radios: s.radios } : {}),
               src: s.src, ...(s.first ? { first: s.first * 1000 } : {}),
               count: s.count, ...(s.bands.length ? { bands: s.bands } : {}), ...(s.modes.length ? { modes: s.modes } : {}) });   // ★ beta96 maps2 who heard it (the AMATEUR map's row); ★★★ first heard (THIS SESSION)
  }
  return out;
}
