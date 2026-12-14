/**
 * ★★ 12-10 THE GALLERY'S PSK REPORTER TAB — the rules (web: web/client/src/lazy/pskrTab.ts draws them; the app can reuse
 * this file). Stuart's design, modelled on his UberSDR badge: the overall places with trend, best in 24 h, how long held,
 * start / previous / current; a 24 h rank graph; every band — its place where it is listed, and where it is NOT, how far
 * No. 50's figure (and overall, with the opt-in own-totals setting, PSK Reporter's own 24 h total for this server against
 * it — never our own sent count); bands that dropped out; gaps in the history.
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
/** ★★ 12-10 PSK REPORTER'S OWN 24 h TOTALS (ranks.json "own", opt-in — vibe_spot_report.h ownJsonLocked_): the figures
 *  PSK Reporter's map shows for this receiver, fetched hourly. The server sends the figures only when they are fresh
 *  (< 2 h) and the last try worked; else `error` or `staleSince` says why. Absent = the setting is off. */
export interface OwnTotals { fetched?: number; reports24?: number; countries24?: number; reportsWeek?: number; countriesWeek?: number;
  error?: string; staleSince?: number; attemptAt?: number }
export interface RanksNow { on?: boolean; call?: string; fetched?: number; ranks?: RanksBody; sent?: { since?: number; bands?: Record<string, SentFig>; all?: SentFig };
  own?: OwnTotals;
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

/** ★★ 12-14 TODAY AGAINST YESTERDAY'S CLOSE (Stuart: "cache the positions at 2359 and then after 0000 it then can confidently
 *  say improving today or holding or declining"; "UTC for all"; positions only — the totals stay rolling). The close is the
 *  last snapshot before 00:00 UTC (the 23:30 fetch: PSK Reporter updates at :17, the directory at :30); today's place is
 *  the latest snapshot, which must be FROM today — just after midnight, before today's first fetch, there is no verdict
 *  yet. Either side not listed (outside the top 50) → null. A smaller number is a better place. */
export function dayClose(pts: Pt[]): { word: 'Improving' | 'Holding' | 'Declining'; close: number; closeT: number; cur: number } | null {
  if (pts.length < 2) return null;
  const last = pts[pts.length - 1];
  const midnight = Math.floor(last.t / DAY) * DAY;   // today's 00:00 UTC, by the latest data time
  let close: Pt | null = null;
  for (const p of pts) if (p.t < midnight) close = p;
  if (!close || close.rank == null || last.rank == null) return null;
  const d = close.rank - last.rank;
  return { word: d > 0 ? 'Improving' : d < 0 ? 'Declining' : 'Holding', close: close.rank, closeT: close.t, cur: last.rank };
}
/** "12/12/26" — the UTC date of a time in seconds (DD/MM/YY, as Stuart writes it). */
export function utcDate(t: number): string {
  const d = new Date(t * 1000), z = (n: number) => String(n).padStart(2, '0');
  return `${z(d.getUTCDate())}/${z(d.getUTCMonth() + 1)}/${z(d.getUTCFullYear() % 100)}`;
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

/* ══ ★★ 12-10 PSK REPORTER'S OWN 24 h TOTALS in the overall boxes ══════════════════════════════════════════════════════
 * Stuart: "It needs to get the actual rolling 24h figure from PSKR" / "I'd rather it said nothing than lie". Both this
 * figure and No. 50's are PSK Reporter's own, so "short by" is allowed between them — never against our own sent count. */
export const OWN_STALE_SEC = 2 * 3600;
export type Own =
  | { state: 'off' }
  | { state: 'unavailable'; why: string }
  | { state: 'ok'; fetched: number; reports: number; countries: number; reportsWeek: number | null; countriesWeek: number | null };
/** The figures to show, or why there are none. Older than 2 h, or a failed fetch: none (the client checks too). */
export function ownTotals(now: RanksNow | null | undefined, nowSec: number): Own {
  const o = now?.own;
  if (!o || typeof o !== 'object') return { state: 'off' };
  if (typeof o.error === 'string' && o.error) return { state: 'unavailable', why: `the last fetch failed (${o.error.slice(0, 120)})` };
  const f = o.fetched;
  if (!okCount(f) || !f || !okCount(o.reports24) || !okCount(o.countries24)) {
    return { state: 'unavailable', why: okCount(o.staleSince) && o.staleSince ? 'the last good fetch is over 2 h old' : 'not fetched yet — the first comes a few minutes after the setting is switched on, then hourly' };
  }
  if (nowSec - f > OWN_STALE_SEC || f > nowSec + 300) return { state: 'unavailable', why: 'the last good fetch is over 2 h old' };
  return { state: 'ok', fetched: f, reports: o.reports24, countries: o.countries24,
    reportsWeek: okCount(o.reportsWeek) ? o.reportsWeek : null, countriesWeek: okCount(o.countriesWeek) ? o.countriesWeek : null };
}
const word = (n: number, m: Measure) => `${fmtN(n)} ${m === 'reports' ? (n === 1 ? 'report' : 'reports') : (n === 1 ? 'country' : 'countries')}`;
/** An overall box NOT in the top 50: "Not in the top 50 · you: 58,551 reports · No. 50 has 61,158 · 2,607 short".
 *  Without our figure: "Not in the top 50 · No. 50 has 61,158 reports" (as before). No "short" at 0 (never a place). */
export function notListedLine(m: Measure, bar: number | undefined, you: number | null,
                              tbl?: { at: string; inMin: number } | null): string {
  const b = okCount(bar) ? bar : null;
  if (you == null || !okCount(you)) return b != null ? `Not in the top ${TOP_LISTED} · No. ${TOP_LISTED} has ${word(b, m)}` : `Not in the top ${TOP_LISTED}`;
  /* ★★ 12-12 PAST No. 50 BEFORE THE NEXT RANKING (Stuart 12-12: "I have more spots than the top 50 but we havent refreshed
   *  the top 50 so currently it says not in the top 50"): our total is fresher than PSK Reporter's table — say we are
   *  ahead of its No. 50, and that the place comes with the next fetch of the top 50. */
  /* ★ `tbl`: when this server last fetched PSK Reporter's top 50 ("14:41") and minutes to the next hourly fetch (Stuart 12-12:
   *  "when PSKR updates in 5 minutes this figure will be confirmed") */
  if (b != null && you > b) {
    const nxt = !tbl ? `your place is confirmed when PSK Reporter's top ${TOP_LISTED} next updates`
      : tbl.inMin > 1 ? `your place is confirmed when PSK Reporter's top ${TOP_LISTED} updates, in about ${tbl.inMin} min`
      : `your place is confirmed when PSK Reporter's top ${TOP_LISTED} updates, any minute now`;
    return `Ahead of No. ${TOP_LISTED} · you: ${word(you, m)} · No. ${TOP_LISTED} had ${fmtN(b)}${tbl ? ` at ${tbl.at}` : ''} · ${nxt}`;
  }
  const parts = [`Not in the top ${TOP_LISTED}`, `you: ${word(you, m)}`];
  if (b != null) {
    parts.push(`No. ${TOP_LISTED} has ${fmtN(b)}`);
    if (b - you > 0) parts.push(`${fmtN(b - you)} short`);
  }
  return parts.join(' · ');
}
/** Without PSK Reporter's all-bands row (no place known either way): our figure only, never a top-50 claim. */
export const ownOnlyLine = (m: Measure, you: number) => `You: ${word(you, m)} in the last 24 h`;
/** The source under the overall boxes: "PSK Reporter, last 24 h, fetched 22:58" (+ the week, when it came). */
export function ownSourceLines(o: Own, hm: (t: number) => string): string[] {
  if (o.state === 'off') return [];
  if (o.state === 'unavailable') return [`This server’s own 24 h totals from PSK Reporter are unavailable: ${o.why}.`];
  const out = [`Your totals: PSK Reporter, last 24 h, fetched ${hm(o.fetched)}.`];
  if (o.reportsWeek != null && o.countriesWeek != null) out.push(`Last week (PSK Reporter): ${word(o.reportsWeek, 'reports')}, ${word(o.countriesWeek, 'countries')}.`);
  return out;
}
