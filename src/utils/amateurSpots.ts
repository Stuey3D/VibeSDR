/**
 * ★★ 12-10 THE GALLERY'S AMATEUR SPOTS TAB — the rules (the drawing: web/client/src/lazy/amateurTab.ts). Stuart 12-10: the
 * DIGITAL SPOTS key, renamed (it holds CW, PSK and RTTY spots too), shows what this server is DECODING NOW and one HOURLY
 * HISTORY in place of the per-dial summary cards. Pure functions, tested by scripts/test-amateur-spots.mjs.
 *  • LIVE — /vibeserver/gallery/spots-live.json (vibe_spot_history.h liveJson): spots a minute and countries by mode over
 *    the last 10 minutes, every radio's shared window. Asked every LIVE_EVERY_MS at most, only while the tab is open and
 *    the page is seen, straight to the server (never the directory).
 *  • HISTORY — /vibeserver/gallery/spots-history.json?since= (historyJson): rows of UTC hour × band × mode label, from the
 *    hourly summary cards' titles. Countries: per card, so an hour's total is a FLOOR ("≥ 23": the most on one band) —
 *    a country heard on two bands cannot be told apart from two countries in the titles, and we never add them up.
 *  • ★★ 12-11 THE BAND LEDGER (server: vibe_spot_ledger.h): every hour the server saved comes with its BAND LIST ("hours") —
 *    every band it was set to decode then, 2200m … 10m then VHF/UHF, zeros included — and each band-hour's per-mode
 *    counts ("ms"). The page draws that list (hourTable) and never makes one up; only an hour from before the ledger falls
 *    back to the bands in view (bandList). LIVE carries the same table ("bands", every band set to decode now).
 *  • THE GALLERY'S KEYS: the time range is the server's since= (the history's hours); the search narrows the rows by band
 *    and mode words ("20m", "FT8", "cw 40"), every word must match.
 */

export const LIVE_EVERY_MS = 10_000;   // ★ the readout's refresh, and its FLOOR

export interface LiveMode { perMin?: number; spots?: number; countries?: number }
/** ★★ 12-11 a band of the live readout: every band the server is set to decode, zeros included, in the hours' order */
export interface LiveBand { b?: string; perMin?: number; spots?: number; countries?: number }
export interface LiveAnswer { on?: boolean; windowMin?: number; total?: number; spots?: number; countries?: number; modes?: Record<string, LiveMode>; newest?: number;
  bands?: LiveBand[] }
export interface HistRow { h: number; b: string; m: string; s: number; c: number; n?: number; p?: boolean; f?: string; k?: string; o?: string; hz?: number; t?: number;
  /** ★★ 12-11 the band-hour's cards (newer servers): opened, their per-mode counts are read (modeCountsOf) */
  fs?: { f: string; k: string; s: number }[];
  /** ★★ 12-11 the band-hour's per-mode counts from the server's band ledger — opened with no card read */
  ms?: Record<string, number> }
/** ★★ 12-11 an hour the server's BAND LEDGER holds: every band it was set to decode then (zeros included), in order */
export interface HistHour { h: number; bands: string[] }
export interface HistAnswer { rows?: HistRow[]; hours?: HistHour[]; now?: number; since?: number; more?: boolean }

const fmt = (n: number) => Math.round(n).toLocaleString('en-GB');
/** 4.5 → "4.5/min"; 0 < v < 1 → "<1/min"; ≥ 10 → whole. */
export function perMinText(v: number): string {
  if (!(v > 0)) return '0/min';
  if (v < 1) return '<1/min';
  return v < 10 ? `${v.toFixed(1)}/min` : `${fmt(v)}/min`;
}
/* ★★ 12-11 (Stuart: "40m which is normally my strongest band is missing"): was {1,12} — a busy band decodes MANY modes
 *  ("FT8+FT4+WSPR+CW+JS8+PSK31"), so exactly the strongest bands were thrown away. Still a sanity check, just long enough. */
const MODE = /^[A-Z0-9+-]{1,120}$/i;

/** The readout, busiest mode first; null = nothing to say (off, or an older server). Modes with no spots are left out. */
export function liveLines(j: LiveAnswer | null | undefined): { on: boolean; total: string; countries: number; windowMin: number;
                                                             modes: { mode: string; rate: string; countries: number; spots: number }[];
                                                             bands: { band: string; rate: string; spots: number; countries: number }[] } | null {
  if (!j || typeof j.total !== 'number' || !Number.isFinite(j.total)) return null;
  const modes = Object.entries(j.modes ?? {})
    .filter(([m, v]) => MODE.test(m) && v && Number(v.spots) > 0)
    .map(([m, v]) => ({ mode: m.toUpperCase(), rate: perMinText(Number(v.perMin) || 0), countries: Math.max(0, Number(v.countries) || 0), spots: Number(v.spots) || 0 }))
    .sort((a, b) => b.spots - a.spots || (a.mode < b.mode ? -1 : 1));
  // ★★ 12-11 the band table, as the server sends it (its order: 2200m … 10m, then VHF/UHF); none from an older server
  const bands = (Array.isArray(j.bands) ? j.bands : [])
    .filter((x) => x && typeof x.b === 'string' && BAND.test(x.b))
    .map((x) => { const spots = Math.max(0, Number(x.spots) || 0);
                  return { band: x.b as string, rate: perMinText(Number(x.perMin) || 0), spots, countries: spots ? Math.max(0, Number(x.countries) || 0) : 0 }; });
  return { on: j.on === true, total: perMinText(j.total), countries: Math.max(0, Number(j.countries) || 0),
           windowMin: Math.max(1, Number(j.windowMin) || 10), modes, bands };
}
const BAND = /^[a-z0-9]{1,8}$/i;

/** Clean rows (bad ones dropped). */
export function histRows(j: HistAnswer | null | undefined): HistRow[] {
  if (!j || !Array.isArray(j.rows)) return [];
  return j.rows.filter((r) => r && Number.isFinite(r.h) && r.h > 0 && typeof r.b === 'string' && typeof r.m === 'string' && (r.m === '' || MODE.test(r.m))
                              && Number.isFinite(r.s) && r.s >= 0 && Number.isFinite(r.c) && r.c >= 0)
    .map((r) => ({ ...r, b: r.b.slice(0, 8), m: r.m.toUpperCase() }));
}
/** ★★ 12-11 the hours the server's band ledger holds → their band lists (junk names dropped). An older server: none. */
export function hourBands(j: HistAnswer | null | undefined): Map<number, string[]> {
  const m = new Map<number, string[]>();
  if (!j || !Array.isArray(j.hours)) return m;
  for (const x of j.hours) {
    if (!x || !Number.isFinite(x.h) || x.h <= 0 || !Array.isArray(x.bands)) continue;
    m.set(x.h, x.bands.filter((b) => typeof b === 'string' && BAND.test(b)).slice(0, 40));
  }
  return m;
}

/** "20m" → "20 m"; "other" → "other". */
export const bandWords = (b: string) => (/^\d+c?m$/.test(b) ? b.replace(/(c?m)$/, ' $1') : b);
/** The search: lower-case words; every one must be in the row's band ("20m" / "20 m") or mode ("ft8+ft4" — a word may be
 *  one mode of it). */
export function findWords(q: string): string[] { return q.toLowerCase().replace(/(\d+)\s+(c?m)\b/g, '$1$2').split(/[\s,]+/).filter(Boolean).slice(0, 8); }
export function rowMatches(r: HistRow, words: string[]): boolean {
  if (!words.length) return true;
  const hay = [r.b.toLowerCase(), bandWords(r.b).toLowerCase().replace(' ', ''), ...r.m.toLowerCase().split('+'), r.m.toLowerCase()];
  return words.every((w) => {
    const num = /^\d+$/.test(w);   // ★ a bare number is a band ("20" = 20 m), never a prefix ("16" is not 160 m)
    return hay.some((h) => h === w || (num ? h === `${w}m` || h === `${w}cm` : w.length >= 2 && h.startsWith(w)));
  });
}

export interface Hour { h: number; spots: number; countriesFloor: number; partial: boolean; rows: HistRow[];
  /** ★★ 12-11 the server's band list for this hour (its band ledger); absent = an hour before the ledger */
  bands?: string[] }
/** Rows → hours, newest first; inside an hour by band low → high frequency, then the busiest mode. `ledger` (hourBands):
 *  the hours the server saved with their bands — an hour that heard NOTHING is still an hour (every band 0). */
export function byHour(rows: HistRow[], ledger?: Map<number, string[]>): Hour[] {
  const m = new Map<number, Hour>();
  for (const r of rows) {
    let x = m.get(r.h);
    if (!x) { x = { h: r.h, spots: 0, countriesFloor: 0, partial: false, rows: [] }; m.set(r.h, x); }
    x.spots += r.s; x.countriesFloor = Math.max(x.countriesFloor, r.c); x.partial = x.partial || !!r.p; x.rows.push(r);
  }
  if (ledger) for (const [h, bands] of ledger) {
    let x = m.get(h);
    if (!x) { x = { h, spots: 0, countriesFloor: 0, partial: false, rows: [] }; m.set(h, x); }
    x.bands = bands;
  }
  for (const x of m.values()) x.rows = mergeBands(x.rows);
  const order = (b: string) => { const i = BANDS.indexOf(b); return i < 0 ? 99 : i; };
  const out = Array.from(m.values()).sort((a, b) => b.h - a.h);
  for (const x of out) x.rows.sort((a, b) => order(a.b) - order(b.b) || b.s - a.s || (a.m < b.m ? -1 : 1));
  return out;
}
/** ★★ 12-11 ONE ROW A BAND in an hour (Stuart: "it shows multiple of the same band"). A restart, or a second run, starts a
 *  new card — each with its own mode mix — so a band came back once per card. Merged: spots added, modes joined (busiest
 *  card's first), countries the most any one card heard (a floor, as the hour's own "≥" is), n = the cards, and the row
 *  opens the BUSIEST card. */
export function mergeBands(rows: HistRow[]): HistRow[] {
  const by = new Map<string, HistRow[]>();
  for (const r of rows) { const l = by.get(r.b); if (l) l.push(r); else by.set(r.b, [r]); }
  const out: HistRow[] = [];
  for (const l of by.values()) {
    if (l.length === 1) { out.push(l[0]); continue; }
    l.sort((a, b) => b.s - a.s);
    const modes: string[] = [];
    for (const r of l) for (const md of r.m.split('+')) if (md && !modes.includes(md)) modes.push(md);
    out.push({ ...l[0], m: modes.join('+'), s: l.reduce((t, r) => t + r.s, 0), c: Math.max(...l.map((r) => r.c)),
               n: l.reduce((t, r) => t + (r.n ?? 1), 0), p: l.some((r) => !!r.p) });
  }
  return out;
}
/** ★★ 12-11 THE SAME BANDS EVERY HOUR (Stuart: "all rows are the same so even overnight when 10m isnt decoding anything you
 *  just see 10m 0 spots 0 countries"): every band any hour in view has, low → high. */
export function bandList(hours: Hour[]): string[] {
  const set = new Set<string>();
  for (const x of hours) for (const r of x.rows) set.add(r.b);
  const order = (b: string) => { const i = BANDS.indexOf(b); return i < 0 ? 99 : i; };
  return Array.from(set).sort((a, b) => order(a) - order(b) || (a < b ? -1 : 1));
}
/** ★★ 12-11 ONE HOUR'S BAND TABLE — what the page draws, line for line (tested without a page). The bands: the server's
 *  list for the hour (its ledger: every band it was set to decode, zeros included) — or, for an hour before the ledger,
 *  `fallback` (bandList of those hours). A zero band says "0 spots 0 ctry" and opens nothing. `prev`: the hour just
 *  before (null when it is not in view — then no arrow). `words`: the search — only the bands it matches. */
export interface BandLine { b: string; s: number; c: number; trend: '▲' | '▼' | '=' | ''; before: number | null; zero: boolean; row: HistRow | null }
export function hourTable(hr: Hour, prev: Hour | null, fallback: string[], words: string[] = []): BandLine[] {
  const list = hr.bands ?? fallback;
  const seen = new Set(list);
  const bands = list.concat(hr.rows.map((r) => r.b).filter((b) => !seen.has(b) && (seen.add(b), true)));   // ★ a band with spots is never hidden
  const out: BandLine[] = [];
  for (const b of bands) {
    const r = hr.rows.find((x) => x.b === b) ?? null;
    if (words.length && !rowMatches(r ?? { h: hr.h, b, m: '', s: 0, c: 0 }, words)) continue;
    const s = r ? r.s : 0;
    const before = prev ? (prev.rows.find((x) => x.b === b)?.s ?? 0) : null;
    out.push({ b, s, c: r && s ? r.c : 0, trend: trendOf(s, before), before, zero: !r || !s, row: r && s ? r : null });
  }
  return out;
}
/** ★★ 12-11 a band-hour's per-mode counts from the server (its "ms"), busiest first; null = not sent (read the cards). */
export function rowModeCounts(r: HistRow): [string, number][] | null {
  if (!r.ms || typeof r.ms !== 'object') return null;
  const l = Object.entries(r.ms).filter(([m, n]) => MODE.test(m) && Number.isFinite(n) && n > 0).map(([m, n]) => [m.toUpperCase(), Math.round(n)] as [string, number]);
  return l.length ? sumModeCounts([l]) : null;
}
/** ▲ / ▼ / '' — a band's spots against the hour before (only when that hour is the one just before; no hour = no arrow). */
export function trendOf(now: number, before: number | null): '▲' | '▼' | '=' | '' {
  if (before === null) return '';
  return now > before ? '▲' : now < before ? '▼' : '=';
}
/** A card's per-mode counts — "Spots heard:  6597 (FT8 4922, FT4 1329, WSPR 151)" → [['FT8',4922],…]; [] when it has none. */
export function modeCountsOf(text: string): [string, number][] {
  const m = /Spots heard:\s*\d+\s*\(([^)]*)\)/.exec(text);
  if (!m) return [];
  const out: [string, number][] = [];
  for (const part of m[1].split(',')) {
    const x = /^\s*([A-Za-z0-9+-]{1,20})\s+(\d+)\s*$/.exec(part);
    if (x) out.push([x[1].toUpperCase(), +x[2]]);
  }
  return out;
}
/** Several cards' counts added, busiest first. */
export function sumModeCounts(lists: [string, number][][]): [string, number][] {
  const t = new Map<string, number>();
  for (const l of lists) for (const [m, n] of l) t.set(m, (t.get(m) ?? 0) + n);
  return Array.from(t.entries()).sort((a, b) => b[1] - a[1] || (a[0] < b[0] ? -1 : 1));
}
const BANDS = ['2200m', '630m', '160m', '80m', '60m', '40m', '30m', '20m', '17m', '15m', '12m', '10m', '6m', '4m', '2m', '70cm', '23cm'];

/** The modes in these rows, busiest first ("FT8+FT4" counts for its label as written). */
export function modeTotals(rows: HistRow[]): [string, number][] {
  const t = new Map<string, number>();
  for (const r of rows) t.set(r.m, (t.get(r.m) ?? 0) + r.s);
  return Array.from(t.entries()).sort((a, b) => b[1] - a[1] || (a[0] < b[0] ? -1 : 1));
}

const p2 = (n: number) => String(n).padStart(2, '0');
/** "14:00–15:00 UTC" */
export function hourText(h: number): string { const d = new Date(h * 1000); const e = new Date(h * 1000 + 3600_000); return `${p2(d.getUTCHours())}:00–${p2(e.getUTCHours())}:00 UTC`; }
/** "Today" · "Yesterday" · "Mon 8 Dec" (UTC days). */
export function dayText(h: number, nowSec: number): string {
  const day = Math.floor(h / 86400), today = Math.floor(nowSec / 86400);
  if (day === today) return 'Today (UTC)';
  if (day === today - 1) return 'Yesterday (UTC)';
  const d = new Date(h * 1000);
  return `${['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'][d.getUTCDay()]} ${d.getUTCDate()} ${['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'][d.getUTCMonth()]}`;
}
/** The title a band-hour's card gets when opened from the history. */
export function rowTitle(r: HistRow): string {
  return `${r.m} ${hourText(r.h).replace(' UTC', '')} UTC · ${fmt(r.s)} spot${r.s === 1 ? '' : 's'} · ${fmt(r.c)} countr${r.c === 1 ? 'y' : 'ies'}`;
}
export { fmt as fmtN };
