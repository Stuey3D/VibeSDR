/**
 * ★★ 12-10 THE GALLERY'S PSK REPORTER TAB — the rules (web: web/client/src/lazy/pskrTab.ts draws them; the app can reuse
 * this file). Stuart's design, modelled on his UberSDR badge: the overall places with trend, best in 24 h, how long held,
 * start / previous / current; a 24 h rank graph; every band — its place where it is listed, and where it is NOT, how far
 * this server is from PSK Reporter's No. 50 by its own sent figures; bands that dropped out; gaps in the history.
 *  ★ The idea of fetching receiver ranks is M9PSY's (he built it into UberSDR); this is our own code.
 *  ★★★ NO INVENTED RANKS. PSK Reporter lists the top 50 a band (and overall), never more. Outside it there is no place:
 *    the tab shows the No. 50 figure and our own count against it, never an estimated place.
 * Sources: /vibeserver/gallery/ranks.json (the latest, + "sent": this server's own 24 h by band) and ranks-history.json
 * (a snapshot per hourly fetch, 49 h; vibe_spot_report.h). The directory's answer: directory/src/ranks.js serveRanks.
 */
export type PskBand = { reports?: number; reportsN?: number; countries?: number; countriesN?: number };
export type WsprBand = { rank?: number; n?: number };
export type Bar = { reports?: number; countries?: number };
export interface RanksBody {
  call?: string;
  psk?: { fetched?: number; window?: string; source?: string; bands?: Record<string, PskBand>; all?: PskBand; top50?: Record<string, Bar> } | null;
  wspr?: { fetched?: number; window?: string; source?: string; bands?: Record<string, WsprBand> } | null;
}
export type SentFig = { reports?: number; countries?: number };
export interface RanksNow { on?: boolean; call?: string; fetched?: number; ranks?: RanksBody; sent?: { since?: number; bands?: Record<string, SentFig>; all?: SentFig };
  /** ★★ 12-10 the bands this server's background decoding reports to PSK Reporter, low → high (absent = an older server) */
  reportBands?: string[] }
export interface RanksHistory { on?: boolean; call?: string; snaps?: { t: number; r: RanksBody }[] }

export type Measure = 'reports' | 'countries';
export type Pt = { t: number; rank: number | null };
export const DAY = 24 * 3600;
export const TOP_LISTED = 50;

const okRank = (n: unknown): n is number => typeof n === 'number' && Number.isInteger(n) && n >= 1 && n <= 1000;
const okCount = (n: unknown): n is number => typeof n === 'number' && Number.isFinite(n) && n >= 0;
export const isBand = (b: string) => /^\d{1,4}(\.\d+)?c?m$/.test(b);
/** "40m" → "40 m". */
export const bandName = (b: string) => (b === 'all' ? 'All bands' : b.replace(/^(\d+(?:\.\d+)?)(c?m)$/, '$1 $2'));
/** Bands longest wavelength first (2200 m … 23 cm). */
export function bandOrder(a: string, b: string): number {
  const m = (x: string) => { const r = /^(\d+(?:\.\d+)?)(c?m)$/.exec(x); return r ? parseFloat(r[1]) / (r[2] === 'cm' ? 100 : 1) : 0; };
  return m(b) - m(a);
}

/** A snapshot's data time: the directory's own round (PSK Reporter's figures are that old), else our fetch. */
export const snapTime = (s: { t: number; r: RanksBody }, src: 'psk' | 'wspr' = 'psk') => {
  const f = s.r?.[src]?.fetched;
  return typeof f === 'number' && f > 0 ? f : s.t;
};

/** The history as one series of places: a band's (or "all") for a measure; null where not listed. One point per data time. */
export function series(h: RanksHistory | null | undefined, call: string, band: string, m: Measure): Pt[] {
  const out: Pt[] = [];
  for (const s of h?.snaps ?? []) {
    if (!s || !s.r || (s.r.call && call && s.r.call.toUpperCase() !== call.toUpperCase()) || !s.r.psk) continue;
    const t = snapTime(s);
    const x = band === 'all' ? s.r.psk.all : s.r.psk.bands?.[band];
    const r = x?.[m];
    const p: Pt = { t, rank: okRank(r) ? r : null };
    if (out.length && out[out.length - 1].t === t) out[out.length - 1] = p; else if (!out.length || t > out[out.length - 1].t) out.push(p);
  }
  return out;
}
export function wsprSeries(h: RanksHistory | null | undefined, call: string, band: string): Pt[] {
  const out: Pt[] = [];
  for (const s of h?.snaps ?? []) {
    if (!s || !s.r || (s.r.call && call && s.r.call.toUpperCase() !== call.toUpperCase()) || !s.r.wspr) continue;
    const t = snapTime(s, 'wspr');
    const r = s.r.wspr.bands?.[band]?.rank;
    const p: Pt = { t, rank: okRank(r) ? r : null };
    if (out.length && out[out.length - 1].t === t) out[out.length - 1] = p; else if (!out.length || t > out[out.length - 1].t) out.push(p);
  }
  return out;
}

/** The last 24 hours, plus the one point just before (the start anchor) — as Stuart's badge reads its period. */
export function last24(pts: Pt[], now: number): Pt[] {
  const i = pts.findIndex((p) => p.t >= now - DAY);
  if (i < 0) return pts.length ? [pts[pts.length - 1]] : [];
  return pts.slice(Math.max(0, i - 1));
}

export type Dir = 'up' | 'down' | 'same';
/** Previous → current place (a smaller number is better): +n = up n places. Null without two listed points in a row. */
export function stepTrend(pts: Pt[]): { dir: Dir; delta: number; prev: number } | null {
  const n = pts.length;
  if (n < 2) return null;
  const cur = pts[n - 1].rank, prev = pts[n - 2].rank;
  if (cur == null || prev == null) return null;
  const d = prev - cur;
  return { dir: d > 0 ? 'up' : d < 0 ? 'down' : 'same', delta: d, prev };
}
/** The day's direction, start of the period → now: a move of one place either way is Stable (hourly noise). */
export function dayTrend(pts: Pt[]): { word: 'Improving' | 'Stable' | 'Declining'; start: number; delta: number } | null {
  const listed = pts.filter((p) => p.rank != null);
  if (listed.length < 2) return null;
  const start = listed[0].rank!, cur = listed[listed.length - 1].rank!;
  const d = start - cur;
  return { word: d > 1 ? 'Improving' : d < -1 ? 'Declining' : 'Stable', start, delta: d };
}
/** The best place within the last 24 hours (the anchor before the window never wins), the earliest time it was reached. */
export function best24(pts: Pt[], now: number): { rank: number; t: number } | null {
  let b: { rank: number; t: number } | null = null;
  for (const p of pts) if (p.t >= now - DAY && p.rank != null && (!b || p.rank < b.rank)) b = { rank: p.rank, t: p.t };
  return b;
}
/** How long the current place has been held: back from the newest point while the place is the same, to now (seconds). */
export function heldFor(pts: Pt[], now: number): number {
  const n = pts.length;
  if (!n || pts[n - 1].rank == null) return 0;
  const cur = pts[n - 1].rank;
  let i = n - 1;
  while (i > 0 && pts[i - 1].rank === cur) i--;
  return Math.max(0, now - pts[i].t);
}
/** A band listed in the last 24 h but not now: when it left (the first snapshot without it), its last place. */
export function droppedOut(pts: Pt[], now: number): { at: number; was: number } | null {
  const n = pts.length;
  if (!n || pts[n - 1].rank != null) return null;
  for (let i = n - 1; i >= 0; i--) {
    if (pts[i].rank != null) return pts[i].t >= now - DAY ? { at: pts[i + 1].t, was: pts[i].rank! } : null;
  }
  return null;
}

/** Gaps in the snapshot times within the last 24 h: longer than 2.5× the usual spacing (hourly by default), and a
 *  history that stopped (the newest snapshot that old). `covers` = hours of history the window actually holds. */
export function gaps(times: number[], now: number): { gaps: { from: number; to: number }[]; covers: number } {
  const t = [...new Set(times)].sort((a, b) => a - b);
  const d: number[] = [];
  for (let i = 1; i < t.length; i++) d.push(t[i] - t[i - 1]);
  const med = d.length ? [...d].sort((a, b) => a - b)[Math.floor(d.length / 2)] : 3600;
  const lim = Math.max(3600, med) * 2.5;
  const out: { from: number; to: number }[] = [];
  for (let i = 1; i < t.length; i++) if (t[i] - t[i - 1] > lim && t[i] >= now - DAY) out.push({ from: t[i - 1], to: t[i] });
  if (t.length && now - t[t.length - 1] > lim) out.push({ from: t[t.length - 1], to: now });
  const first = t.find((x) => x >= now - DAY - 3600);
  const covers = first == null ? 0 : Math.min(24, Math.round((now - first) / 3600));
  return { gaps: out, covers };
}

/** Our own sent figure against PSK Reporter's No. 50 — never a place. null = no bar known (the list was not full). */
export function shortOf(bar: number | undefined, you: number | undefined): { bar: number; you: number; short: number } | null {
  if (!okCount(bar)) return null;
  const y = okCount(you) ? you : 0;
  return { bar, you: y, short: Math.max(0, bar - y) };
}

export const fmtN = (n: number) => Math.round(n).toLocaleString('en-GB');
export function fmtDur(sec: number): string {
  const m = Math.round(sec / 60);
  if (m < 1) return 'under a minute';
  if (m < 60) return `${m} min`;
  const h = Math.floor(m / 60), r = m % 60;
  return r ? `${h} h ${r} min` : `${h} h`;
}
export function ago(t: number | undefined, now: number): string {
  if (!t || !Number.isFinite(t)) return '';
  const m = Math.max(0, Math.round((now - t) / 60));
  return m < 1 ? 'just now' : m < 90 ? `${m} min ago` : `${Math.round(m / 60)} h ago`;
}

/** The headline's basis: PSK Reporter's overall row when the directory sends it (absent there = not in the overall top 50),
 *  else (the directory has not fetched it yet) no place at all — never a band's. */
export function overall(r: RanksBody | undefined, m: Measure): { rank: number | null; n: number | null; band: string | null; fromAll: boolean } {
  const psk = r?.psk;
  // ★ a directory that sends the No. 50 bars (12-10) also sends the overall row whenever we are in it: its absence then
  //   means NOT in the overall top 50 (the tab shows the bar), never "use a band instead"
  /* ★★ 12-10 an EMPTY top50 ({}: the directory's code is new but its last fetch from PSK Reporter was older) is not the
   *  overall row — it read as "Not in the top 50" while Stuart was No. 38 by countries */
  if (psk?.all || (psk?.top50 && Object.keys(psk.top50).length)) {
    const x = psk.all?.[m], n = psk.all?.[m === 'reports' ? 'reportsN' : 'countriesN'];
    return { rank: okRank(x) ? x : null, n: okCount(n) ? n : null, band: null, fromAll: true };
  }
  /* ★★ 12-10 NEVER A BAND'S PLACE AS THE OVERALL ONE (Stuart: "its lying" — the box said Countries No. 9, his 40 m place,
   *  while PSK Reporter's overall No. 12 has 169 countries to his 139). Without the overall row there is no overall place. */
  return { rank: null, n: null, band: null, fromAll: false };
}

/** ★★ 12-10 the bands this server reports (ranks.json reportBands), or null from an older server that does not say. */
export function reportBands(now: RanksNow | null | undefined): string[] | null {
  const rb = now?.reportBands;
  return Array.isArray(rb) ? [...new Set(rb.filter((b) => typeof b === 'string' && isBand(b)))].sort(bandOrder) : null;
}
/** "This server reports 2200 / 630 / 160 / 80 m" (one unit at the end when all are metres). */
export function reportBandsLine(bands: string[]): string {
  if (!bands.length) return 'This server’s background decoding reports no bands to PSK Reporter.';
  const allM = bands.every((b) => /\dm$/.test(b));
  return `This server reports ${allM ? `${bands.map((b) => b.slice(0, -1)).join(' / ')} m` : bands.map(bandName).join(' / ')}`;
}
/** The bands the grid shows. ★★ 12-10 a server that says which bands it reports: EXACTLY those (Stuart — a band decoded but
 *  rarely spotted still gets its card; a band never decoded never does, even where PSK Reporter lists the call). An older
 *  server: listed now, listed in the last 24 h (dropped out), or sent from by this server. */
export function gridBands(now: RanksNow | null | undefined, h: RanksHistory | null | undefined, nowSec: number): string[] {
  const rb = reportBands(now);
  if (rb) return rb;
  const s = new Set<string>();
  for (const b of Object.keys(now?.ranks?.psk?.bands ?? {})) if (isBand(b)) s.add(b);
  for (const [b, x] of Object.entries(now?.sent?.bands ?? {})) if (isBand(b) && ((x.reports ?? 0) > 0)) s.add(b);
  for (const snap of h?.snaps ?? []) {
    if (snapTime(snap) < nowSec - DAY) continue;
    for (const b of Object.keys(snap.r?.psk?.bands ?? {})) if (isBand(b)) s.add(b);
  }
  return [...s].sort(bandOrder);
}

/** ★★ 12-10 "CURRENTLY SENDING" (pskr-rate.json): the total and each mode above 0, busiest first, as words —
 *  "10,543/min". Under one a minute (a quiet hour) reads "<1/min", never a rounded 0 beside a mode that did send. */
export interface RateAnswer { on?: boolean; total?: number; modes?: Record<string, number>; windowMin?: number }
export const RATE_EVERY_MS = 10_000;   // ★ the tab's refresh, and its FLOOR: never asked more often than this
export const perMin = (v: number) => (v > 0 && v < 1 ? '<1/min' : `${fmtN(v)}/min`);
export function rateLines(j: RateAnswer | null | undefined): { total: string; modes: [string, string][] } | null {
  if (!j || j.on !== true || typeof j.total !== 'number' || !Number.isFinite(j.total)) return null;
  const modes = Object.entries(j.modes ?? {})
    .filter(([m, v]) => typeof v === 'number' && Number.isFinite(v) && v > 0 && /^[A-Z0-9-]{1,12}$/i.test(m))
    .sort((a, b) => b[1] - a[1])
    .map(([m, v]) => [m, perMin(v)] as [string, string]);
  return { total: perMin(Math.max(0, j.total)), modes };
}
