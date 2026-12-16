import { cleanText, cleanMode } from '../../../src/utils/safeText';
/**
 * search.ts — station/bookmark/band search for the web client.
 *
 * Three sources, ordered the way the app orders them (server first, EiBi as
 * fallback, band plan ALWAYS included — that ordering is what fixed Kiwi search):
 *
 *   1. USER bookmarks — local to this browser, exportable. The app's own module
 *      does the work (userBookmarks.ts, aliased onto localStorage at bundle time)
 *      so the export is byte-compatible with the phone AND with desktop UberSDR.
 *   2. SERVER stations — GET /stations on the shim. That's the EiBi schedule the
 *      APP downloaded and cached, handed over when Server mode started. The
 *      browser can't fetch eibispace.de itself: it sends no CORS headers, and
 *      unlike React Native a browser enforces them.
 *   3. BAND PLAN — always searched, bundled, offline.
 *
 * A future "save to server" (shared list, gated behind the admin password once
 * public use lands) drops in as a fourth source — the shape here allows for it.
 */

import {
  loadUserBookmarks, saveUserBookmarks, exportBookmarksJSON,
  parseBookmarksAny, mergeBookmarks, type UserBookmark,
} from '../../../src/services/userBookmarks';
import {
  serverEditQuery, serverEditError, serverLeftOldRow, applyPersonalEdit, type BookmarkEditValue,
} from '../../../src/utils/bookmarkEdit';
import { portableReady, masterBookmarks, saveBookmarks, portableWasReset } from './portable';
import { BAND_PLAN } from '../../../src/constants/bandPlan';
import { collapseSchedule, onAirMarker, utcMinNow } from '../../../src/utils/scheduleCollapse';
import type { SDRMode } from './spectrum';
import { httpBase } from './origin';
import { adminTicketQuery } from './adminticket';
import { readAuthUrl } from './auth';

export type ResultSource = 'user' | 'server' | 'eibi' | 'band';

export interface SearchResult {
  name: string;
  frequency: number;         // Hz
  mode?: string;
  source: ResultSource;
  detail?: string;           // group / comment / band type
  flag?: string;             // EiBi transmitter country
  itu?: string;              // EiBi transmitter-country code — AUTHORITATIVE, no guessing
  bandwidthLow?: number | null;
  bandwidthHigh?: number | null;
  /** ★ A DAB service learnt from a multiplex: the service inside the block at `frequency`. */
  sid?: number;
  /** ★★ 12-16 a schedule (EiBi) row stands for every slot of its station on its frequency (scheduleCollapse.ts):
   *  on air now in any of them, and their times for the tooltip. Absent on every other row. */
  onAir?: boolean;
  times?: string[];
  /** Its marker: "ON AIR" / "off air (on @1400)" (onAirMarker). */
  air?: string;
}

/** A station as the shim serves it (src/services/stations.ts ServerBookmark). */
interface ServerStation {
  name: string;
  frequency: number;
  mode?: string;
  group?: string;
  comment?: string;
  flag?: string;
  itu?: string;
  source?: 'eibi' | 'server' | 'user';
  bandwidth_low?: number;
  bandwidth_high?: number;
  /** DAB identity for a learnt DAB service (mode "dab"). */
  sid?: number; eid?: number; ecc?: number;
  /** ★ VibeServer's GET /bookmarks: saved by the owner (true) or learnt from RDS (false); the PI heard; where a learnt
   *  name came from (src/services/stations.ts ServerBookmark) — read by the known-signal labels. */
  manual?: boolean; pi?: number; nameSrc?: number;
}

let stations: ServerStation[] = [];
let bookmarks: UserBookmark[] = [];

/**
 * SERVER bookmarks — the stations this receiver has actually HEARD.
 *
 * Learned by the shim from RDS and served at GET /bookmarks. Distinct from the EiBi
 * schedule (which lists everything that exists, whether or not you can receive it)
 * and from the browser's own bookmarks (which live only on this computer). These are
 * shared with every client, and they expire if the receiver stops hearing them.
 */
let serverBookmarks: ServerStation[] = [];
let bmHost = '';
/** The auth suffix, so writes carry the PIN. Empty on an open server. */
let bmAuth = '';

/** ★★★ A SERVER'S LIST IS UNTRUSTED (Stuart, 2026-10-03: "sandbox it all"). Every entry needs a real, finite
 *  frequency; every name and mode is cleaned on the way in (src/utils/safeText — the app does the same), and an
 *  entry whose name cleans to nothing is dropped. Nothing downstream ever sees raw server text. */
function safeList(arr: any[]): any[] {
  return arr
    .filter((s: any) => s && typeof s.frequency === 'number' && isFinite(s.frequency) && s.frequency > 0)
    .map((s: any) => ({ ...s, name: cleanText(s.name), ...(s.mode !== undefined ? { mode: cleanMode(s.mode) || undefined } : {}) }))
    .filter((s: any) => !!s.name);
}

export async function loadServerBookmarks(host: string, authSuffix = ''): Promise<number> {
  bmHost = host;
  bmAuth = authSuffix;
  try {
    // ★ PIN-gated when set (audit 2026-10-03). ★★ `no-cache`, NOT no-store (2026-10-10): the browser keeps the body and
    //   revalidates with the server's ETag on its own, so an unchanged list is a 304 of a few hundred bytes instead of the
    //   whole list (307 KB on a receiver holding the UK ATC import). Its own revalidation — a header we added ourselves
    //   would make this cross-origin request (page on vibesdr.net, socket on the tunnel host) pre-flight.
    const r = await fetch(readAuthUrl(`${httpBase(host)}/bookmarks`), { cache: 'no-cache' });
    if (!r.ok) return 0;
    const arr = await r.json();
    serverBookmarks = Array.isArray(arr)
      ? safeList(arr)
           .map((s: any) => ({ ...s, source: 'server' as const }))
      : [];
  } catch {
    serverBookmarks = [];      // older shim, or not reachable
  }
  return serverBookmarks.length;
}

export function getServerBookmarks(): ServerStation[] { return serverBookmarks; }

/** Query string carrying the PIN, so the shim's write gate accepts us. */
function authQs(): string {
  // bmAuth is "&vs_nonce=...&vs_auth=..." — as the first param it needs a '?'.
  return bmAuth ? '?' + bmAuth.replace(/^&/, '') : '';
}

/** ★★★ ADMIN CREDENTIALS FOR THE WRITE PATH. Saving a bookmark changes the receiver for
 *  everybody who connects after you, so the server gates it on the ADMIN password, not the PIN —
 *  the PIN is "may you listen", which is a different question (see vsAdminHttpOk in the shim).
 *  ★ Supplied by main.ts, which is where the password is held for the session. Returns '' when
 *    we are not admin: the request then goes without credentials and the server refuses it, which
 *    is correct — the buttons are hidden in that state anyway. */
let adminAuthProvider: (() => Promise<string>) | null = null;
export function setBookmarkAdminAuth(fn: (() => Promise<string>) | null) { adminAuthProvider = fn; }
async function adminQs(existing: string): Promise<string> {
  let q = adminAuthProvider ? await adminAuthProvider().catch(() => '') : '';
  // ★★★ THERE ARE TWO WAYS TO BE ADMIN AND THIS KNEW ONLY ONE. The password typed on THIS page
  //     produces the nonce+HMAC above — but signing in at the FRONT DOOR and walking into a radio
  //     carries an admin TICKET instead, and that path never calls setBookmarkAdminAuth at all.
  //     So the whole admin UI appeared, the buttons worked, and every write went out with no
  //     credential: "Nothing imported (is the PIN right?)" while signed in as admin (Stuart,
  //     2026-08-11). The ticket exists precisely so a proof made once is accepted by every radio
  //     on the machine — a write is exactly what it is for.
  if (!q) q = adminTicketQuery();
  if (!q) return existing;
  return existing ? existing + '&' + q : '?' + q;
}

/** Save to the RECEIVER, shared with every client. Returns the new list.
 *
 *  The MODE has to go with it. Without one the shim can only assume, and an imported
 *  list is mostly AM, USB, CW and fax — every one of them arrived as WFM and was
 *  unlistenable. */
/** ★ `bwLow`/`bwHigh` — the passband, in UberSDR's own field names (bandwidth_low/high), so a bookmark
 *  saved on the receiver comes back at the width it was saved with. Optional: an older server ignores
 *  the extra query fields, and a bookmark without them keeps the mode default. */
export async function saveToServer(
  frequency: number, name: string, mode?: string, bwLow?: number | null, bwHigh?: number | null,
): Promise<boolean> {
  if (!bmHost) return false;
  try {
    const qs = await adminQs(authQs());
    const sep = qs ? '&' : '?';
    const r = await fetch(
      `${httpBase(bmHost)}/bookmarks${qs}${sep}frequency=${Math.round(frequency)}` +
      `&name=${encodeURIComponent(name)}` +
      (mode ? `&mode=${encodeURIComponent(mode)}` : '') +
      (typeof bwLow === 'number' && typeof bwHigh === 'number' && isFinite(bwLow) && isFinite(bwHigh) && bwHigh > bwLow
        ? `&bandwidth_low=${Math.round(bwLow)}&bandwidth_high=${Math.round(bwHigh)}` : ''),
      { method: 'POST' });
    if (!r.ok) return false;
    const arr = await r.json();
    if (Array.isArray(arr)) {
      serverBookmarks = safeList(arr)
                           .map((s: any) => ({ ...s, source: 'server' as const }));
    }
    return true;
  } catch { return false; }
}

export async function removeFromServer(frequency: number, sid?: number): Promise<boolean> {
  if (!bmHost) return false;
  try {
    const qs = await adminQs(authQs());   // ★ DELETE is a write too
    const sep = qs ? '&' : '?';
    const r = await fetch(
      `${httpBase(bmHost)}/bookmarks${qs}${sep}frequency=${Math.round(frequency)}`
      + (sid !== undefined && sid >= 0 ? `&sid=${sid}` : ''),   // ★ a DAB service is keyed by block + sid
      { method: 'DELETE' });
    if (!r.ok) return false;
    const arr = await r.json();
    if (Array.isArray(arr)) {
      serverBookmarks = safeList(arr)
                           .map((s: any) => ({ ...s, source: 'server' as const }));
    }
    return true;
  } catch { return false; }
}

/** ★★ EDIT one of the RECEIVER's bookmarks (V12, discussion #59) — POST /bookmarks?was=…, admin-gated like add/delete.
 *  `old` is the row as listed (its frequency, and its sid for a DAB service). Answers the server's refusal in its own
 *  words. ★ An OLDER server ignores `was` and ADDS the new row beside the old one; when its answer still holds the old
 *  row after a move, the old one is deleted here, so the edit lands either way. */
export async function editOnServer(old: { frequency: number; sid?: number }, v: BookmarkEditValue): Promise<{ ok: boolean; error?: string }> {
  if (!bmHost) return { ok: false, error: 'Not connected to a receiver.' };
  try {
    const qs = await adminQs(authQs());
    const sep = qs ? '&' : '?';
    const r = await fetch(`${httpBase(bmHost)}/bookmarks${qs}${sep}${serverEditQuery(old, v)}`, { method: 'POST' });
    const text = await r.text();
    if (!r.ok) return { ok: false, error: serverEditError(r.status, text) };
    let arr: any = null;
    try { arr = JSON.parse(text); } catch { /* keep the list we have */ }
    if (Array.isArray(arr)) {
      serverBookmarks = safeList(arr).map((s: any) => ({ ...s, source: 'server' as const }));
      if (serverLeftOldRow(arr, old, v)) await removeFromServer(old.frequency, old.sid);
    }
    return { ok: true };
  } catch { return { ok: false, error: 'Could not reach the receiver.' }; }
}

/** ★ EDIT one of YOUR bookmarks (this browser's list), everything else on it kept — and the portable copy follows. */
export async function editBookmark(old: { name: string; frequency: number }, v: BookmarkEditValue): Promise<void> {
  const row = bookmarks.find((b) => b.name === old.name && b.frequency === old.frequency);
  if (!row) return;
  bookmarks = applyPersonalEdit(bookmarks, row, v);
  await saveUserBookmarks(bookmarks);
  void saveBookmarks(bookmarks);
}

/** Pull the server's station list. Absent/offline is fine — we degrade. */
export async function loadStations(host: string): Promise<number> {
  try {
    const r = await fetch(readAuthUrl(`${httpBase(host)}/stations`), { cache: 'no-store' });   // ★ PIN-gated when set (audit 2026-10-03)
    if (!r.ok) return 0;
    const arr = await r.json();
    stations = Array.isArray(arr) ? safeList(arr) : [];
  } catch {
    stations = [];   // no internet on the phone, or an older shim
  }
  return stations.length;
}

export async function loadBookmarks(): Promise<UserBookmark[]> {
  bookmarks = await loadUserBookmarks();
  /* ★ PORTABLE BOOKMARKS (portable.ts): on a *.vibeserver.vibesdr.net server, the list that follows you
   *  is merged in — the app's own merge, so a bookmark already here is not doubled — and the merged list
   *  goes back, so one saved on another server shows up here and the reverse. */
  if (await portableReady()) {
    // ★ A reset on the directory page clears the portable bookmarks; this server's copy goes too, or it would
    //   be pushed straight back into the store below and the reset would undo itself.
    if (portableWasReset() && bookmarks.length) { bookmarks = []; await saveUserBookmarks(bookmarks); }
    const m = masterBookmarks();
    if (Array.isArray(m) && m.length) {
      const merged = mergeBookmarks(bookmarks, m as UserBookmark[]);
      if (merged.length !== bookmarks.length) { bookmarks = merged; await saveUserBookmarks(bookmarks); }
    }
    void saveBookmarks(bookmarks);
  }
  return bookmarks;
}

export function getBookmarks(): UserBookmark[] { return bookmarks; }

/** The server's station list — used by the VTS steward as well as search. */
export function getStations(): ServerStation[] { return stations; }

export async function addBookmark(b: Omit<UserBookmark, 'scope'>): Promise<void> {
  bookmarks = mergeBookmarks(bookmarks, [{ ...b, scope: '' }]);
  await saveUserBookmarks(bookmarks);
  void saveBookmarks(bookmarks);   // ★ and to the portable list — portable.ts
}

export async function removeBookmark(name: string, frequency: number): Promise<void> {
  bookmarks = bookmarks.filter(b => !(b.name === name && b.frequency === frequency));
  await saveUserBookmarks(bookmarks);
  void saveBookmarks(bookmarks);
}

/** UberSDR-importable JSON — the same file the phone app exports. */
export function exportBookmarks(): string { return exportBookmarksJSON(bookmarks); }

/** Import JSON or YAML (auto-detected), merged into the existing list. */
export async function importBookmarks(text: string): Promise<number> {
  const incoming = parseBookmarksAny(text, '');
  if (!incoming.length) throw new Error('No bookmarks found in that file');
  bookmarks = mergeBookmarks(bookmarks, incoming);
  await saveUserBookmarks(bookmarks);
  void saveBookmarks(bookmarks);
  return incoming.length;
}

/** "100.7", "100.7M", "7150k", "14.074 MHz" -> Hz. Null if not a frequency. */
function parseFreq(q: string): number | null {
  const m = q.trim().match(/^([\d.]+)\s*(k|khz|m|mhz|hz)?$/i);
  if (!m) return null;
  const n = parseFloat(m[1]);
  if (!isFinite(n) || n <= 0) return null;
  const unit = (m[2] || '').toLowerCase();
  if (unit.startsWith('k')) return Math.round(n * 1e3);
  if (unit.startsWith('m')) return Math.round(n * 1e6);
  if (unit === 'hz') return Math.round(n);
  // Bare number: guess by magnitude, the way a ham would read it.
  if (n < 30) return Math.round(n * 1e6);        // 14.074 -> 14.074 MHz
  if (n < 30_000) return Math.round(n * 1e3);    // 7150 -> 7150 kHz
  return Math.round(n);
}

/** The window this receiver can actually reach, or null when it can reach anything.
 *  ★★★ WHY SEARCH CARES. On a locked receiver most of EiBi is unreachable — a 2.5-10.5 MHz
 *  window cannot hear a single VHF entry — and offering results you cannot tune to is the same
 *  lie as a readout showing a frequency you are not on: the user picks one, nothing happens where
 *  they expected, and they conclude the receiver is broken rather than out of range. OWRX filters
 *  its bookmarks to the profile for exactly this reason (Stuart, 2026-08-05).
 *  ★ Null on a personal receiver, where the dongle follows the dial and everything IS reachable —
 *    the filter must never narrow a radio that is not locked. */
let tunableWindow: [number, number] | null = null;
export function setTunableWindow(w: [number, number] | null) { tunableWindow = w; }

/* ★ Default raised 40 → 200 to match the app's searchStations(), which has always used 200. The
 *  browser and the phone searching the same receiver must not disagree about how much there is. */
export function search(query: string, limit = 200): SearchResult[] {
  const q = query.trim().toLowerCase();
  if (!q) return [];
  const out: SearchResult[] = [];

  // A typed frequency is a result in its own right — the fastest way to tune.
  const hz = parseFreq(q);
  if (hz) {
    out.push({
      name: `Tune ${(hz / 1e6).toFixed(3)} MHz`,
      frequency: hz,
      source: 'band',
      detail: 'Direct entry',
    });
  }

  const hit = (s: string | undefined | null) => !!s && s.toLowerCase().includes(q);

  // 1. User bookmarks first — the user's own list outranks everything.
  for (const b of bookmarks) {
    if (hit(b.name) || hit(b.group) || hit(b.comment)) {
      out.push({
        name: b.name, frequency: b.frequency, mode: b.mode, source: 'user',
        detail: b.group || b.comment || undefined,
        bandwidthLow: b.bandwidth_low, bandwidthHigh: b.bandwidth_high,
      });
    }
  }

  // 2. SERVER bookmarks — stations this receiver has actually heard. Ranked above
  //    EiBi deliberately: EiBi lists what EXISTS, this lists what you can RECEIVE,
  //    and the latter is nearly always the more useful answer.
  for (const b of serverBookmarks) {
    if (hit(b.name)) {
      out.push({
        name: b.name, frequency: b.frequency, mode: b.mode ?? 'wfm', source: 'server', sid: b.sid,
        detail: (b as any).manual ? 'Saved on the receiver' : 'Heard by this receiver',
        bandwidthLow: b.bandwidth_low, bandwidthHigh: b.bandwidth_high,
      });
    }
  }

  // 3. Server stations (the app's cached EiBi).
  for (const s of stations) {
    if (hit(s.name) || hit(s.group) || hit(s.comment)) {
      out.push({
        name: s.name, frequency: s.frequency, mode: s.mode,
        source: s.source === 'server' ? 'server' : 'eibi',
        detail: s.group || s.comment || undefined,
        flag: s.flag,
        itu: (s as any).itu,
        bandwidthLow: s.bandwidth_low, bandwidthHigh: s.bandwidth_high,
      });
      if (out.length > limit * 4) break;   // bound the scan; EiBi is ~10k rows
    }
  }

  // 4. Band plan — ALWAYS searched, never filtered out by the sources above.
  for (const b of BAND_PLAN) {
    if (hit(b.name) || hit(b.type) || hit(b.bandLabel)) {
      out.push({
        name: b.name,
        // Tuning to a BAND means parking in the middle of it.
        frequency: Math.round((b.lo + b.hi) / 2),
        mode: b.mode,
        source: 'band',
        detail: `${b.type} · ${(b.lo / 1e6).toFixed(3)}–${(b.hi / 1e6).toFixed(3)} MHz`,
      });
    }
  }

  // Closest-frequency-first within the same relevance is more useful than
  // alphabetical, but keep source order as the primary key.
  const rank: Record<ResultSource, number> = { user: 0, server: 1, eibi: 2, band: 3 };
  out.sort((a, b) => rank[a.source] - rank[b.source]);
  // ★★ 12-16 ONE ROW A STATION A FREQUENCY (Stuart: "show all the frequencies once and put a On Air, Off Air marker") —
  //    EiBi's slots (Voice of Korea on 12015 kHz: 14 rows, an hour and a language each) become one row with ON AIR /
  //    off air. Before the limit, so 200 means 200 stations. The slot's own time and language are not the row's any more.
  const now = utcMinNow();
  const merged = collapseSchedule(out, (r) => ({ hz: r.frequency, name: r.name, comment: r.detail, eibi: r.source === 'eibi' }), now)
    .map(({ row, name, onAir, times, slots }) => (onAir === null ? row
      : { ...row, name: name || row.name, detail: undefined, onAir, times, air: onAirMarker(onAir, slots, now) }));
  out.length = 0; out.push(...merged);

  // ★★ Filter LAST, so every source is narrowed by the same rule and none can be forgotten when
  //    a fourth is added. A band that merely OVERLAPS the window is kept and re-pointed at a
  //    frequency inside it — "40m" is a reasonable thing to ask for on a receiver that covers half
  //    of it, whereas a single station outside the window is simply not available here.
  const win = tunableWindow;
  if (!win) return out.slice(0, limit);
  const [lo, hi] = win;
  const kept: SearchResult[] = [];
  for (const r of out) {
    if (r.frequency >= lo && r.frequency <= hi) { kept.push(r); continue; }
    if (r.source === 'band') {
      const m = /([\d.]+)–([\d.]+) MHz/.exec(r.detail ?? '');
      if (m) {
        const bLo = parseFloat(m[1]) * 1e6, bHi = parseFloat(m[2]) * 1e6;
        if (bHi >= lo && bLo <= hi) {
          const mid = Math.round((Math.max(bLo, lo) + Math.min(bHi, hi)) / 2);
          kept.push({ ...r, frequency: mid });
        }
      }
    }
  }
  return kept.slice(0, limit);
}

export type { UserBookmark, SDRMode };
