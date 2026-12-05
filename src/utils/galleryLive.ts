/**
 * galleryLive.ts — ★★ b101 LIVE NOW: the gallery's items WHILE they are being received (Stuart, 2026-12-04). One copy of
 * the rules for the web gallery (web/client/src/galleryLive.ts draws them) and the app's (GalleryOverlay / GalleryLiveView).
 * The server half is android/app/src/main/cpp/vibe_gallery_live.h — its header says what is sent and why.
 *
 *  ★ GATED BY THE SERVER: a LIVE NOW row only where gallery.json says "live":true (an older server says nothing and shows
 *    nothing new — no dead control). The list is GET /vibeserver/gallery/live.json; a viewer is ONE WebSocket
 *    (/vibeserver/gallery/live/ws?id=…) to the radio process that holds the item ("via" = /r/<id> behind a front door).
 *  ★★★ NO TIGHT POLLING (the 11-24 Workers incident): the list is read when the gallery draws its first page, and again at
 *    most every LIVE_LIST_REFRESH_MS while the gallery is open and the page visible — floored, with backoff on failure. The
 *    viewer's socket closes when the item closes or the page hides, and reopens (snapshot again) when it shows.
 *  ★ The landing's "· N live now" rides gallery.json's "liveNow", which the landing already asks (galleryOffer) — no new poll.
 */

/** The owner's limit by default (ServerConfig::galleryLiveViewers). */
export const GALLERY_LIVE_VIEWERS_DEFAULT = 10;
export function galleryLiveViewersOf(v: string | number | null | undefined): number {
  const n = parseInt(String(v ?? ''), 10);
  return Number.isFinite(n) ? Math.max(0, Math.min(1000, n)) : GALLERY_LIVE_VIEWERS_DEFAULT;
}
/** The Setup card's hint, the same words as the Setup page's. */
export const GALLERY_LIVE_VIEWERS_HINT = 'How many may watch an item being received at once, across the whole server. 0 = no limit. '
  + 'The next one is told “Live view full — try again shortly” and can still look through everything saved. You, signed in as the '
  + 'owner, are never turned away. Viewers are not listeners: the radios’ listener counts and the directory never include them. '
  + 'Each viewer of a WEFAX chart uses about 1–2 KB/s while it draws, plus what has already been drawn when they join.';

/** The list is asked again at most this often while the gallery is open (and visible); failures back off to the cap. */
export const LIVE_LIST_REFRESH_MS = 45_000;
export const LIVE_LIST_MAX_BACKOFF_MS = 10 * 60_000;
export function liveListDelay(failures: number): number {
  const f = Math.max(0, Math.min(8, Math.floor(failures)));
  return Math.min(LIVE_LIST_MAX_BACKOFF_MS, LIVE_LIST_REFRESH_MS * 2 ** f);
}
/** A viewer's socket that dropped is reopened after this (doubling to the cap) — never a tight reconnect loop. */
export function liveReconnectDelay(attempt: number): number {
  const a = Math.max(0, Math.min(6, Math.floor(attempt)));
  return Math.min(60_000, 2_000 * 2 ** a);
}

/** One LIVE NOW row (live.json "items"). */
export interface LiveRow {
  id: string;
  kind: string;          // 'wefax' | 'sstv' | 'navtex'
  title: string;         // "WEFAX · Northwood GYA 4610.0 kHz"
  progress: string;      // "drawing, line 412" · "Scottie 1 · line 120 of 256" · "receiving · 312 characters"
  o: string;             // 'background' | 'live'
  p: string;             // the background profile ('' for a listener's)
  hz: number;
  started: number;       // UTC seconds
  idle: number;          // seconds since something new
  via: string;           // '' or '/r/<id>' — the radio process that holds it
}
export interface LiveList { live: boolean; items: LiveRow[]; max: number; watching?: number }

const str = (v: unknown, cap = 200) => (typeof v === 'string' ? v.replace(/[\u0000-\u001f\u007f]/g, ' ').slice(0, cap) : '');
const num = (v: unknown) => (typeof v === 'number' && isFinite(v) ? v : 0);

// ★ the three the landing needs live in galleryLiveNow.ts — the landing's own graph stays as small as it was
export { galleryKnowsLive, galleryLiveNow, withLiveNow } from './galleryLiveNow';

/** live.json → the rows (sanitised: text from the air is shown as text; ids and routes checked). */
export function parseLiveList(j: unknown): LiveList | null {
  if (!j || typeof j !== 'object' || (j as any).live !== true) return null;
  const raw = Array.isArray((j as any).items) ? (j as any).items : [];
  const items: LiveRow[] = [];
  for (const r of raw.slice(0, 64)) {
    if (!r || typeof r !== 'object') continue;
    const id = str(r.id, 16);
    if (!/^[0-9a-f]{12}$/.test(id)) continue;
    const via = str(r.via, 64);
    if (via && !/^\/r\/[A-Za-z0-9_-]{1,40}$/.test(via)) continue;
    items.push({ id, kind: str(r.kind, 16), title: str(r.title), progress: str(r.progress, 80), o: str(r.o, 16), p: str(r.p, 40),
                 hz: num(r.hz), started: num(r.started), idle: num(r.idle), via });
  }
  const out: LiveList = { live: true, items, max: num((j as any).max) };
  if (typeof (j as any).watching === 'number') out.watching = (j as any).watching;
  return out;
}

/** "LIVE NOW · 2" — the row's heading. */
export function liveHeading(n: number): string { return n > 0 ? `LIVE NOW · ${n}` : 'LIVE NOW'; }
/** The owner's line under it: "3 watching now of 10" ('' for anyone else — the server only sends it to the owner). */
export function liveWatchingLine(l: LiveList | null): string {
  if (!l || typeof l.watching !== 'number') return '';
  return `${l.watching} watching now${l.max ? ` of ${l.max}` : ''}`;
}
/** A row's second line: "drawing, line 412 · background decoding (Profile 1)" */
export function liveRowLine(r: LiveRow): string {
  const who = r.o === 'background' ? `background decoding${r.p ? ` (${r.p})` : ''}` : 'a listener’s decoder';
  return [r.progress, who].filter((x) => !!x).join(' · ');
}

/** The viewer's socket URL. `root` = the server's root (no /r/<id>), http(s)://host[:port] or '' for this page's own origin.
 *  The row's own route is used (the item lives in that radio's process). */
export function liveSocketPath(row: Pick<LiveRow, 'id' | 'via'>): string {
  return `${row.via || ''}/vibeserver/gallery/live/ws?id=${encodeURIComponent(row.id)}`;
}
/** http(s)://host[:port]/r/abc → http(s)://host[:port] — a radio's base back to its server's root. */
export function serverRoot(base: string): string { return String(base || '').replace(/\/+$/, '').replace(/\/r\/[^/?#]+$/, ''); }
/** http → ws, https → wss. */
export function toWs(url: string): string { return url.replace(/^http(s?):\/\//i, (_m, s) => `ws${s}://`); }

/* ── The stream (vibe_gallery_live.h): text frames are JSON; binary [0x01][u32 row0][u32 rows][PNG] ── */
export type LiveMsg =
  | { t: 'hello'; id: string; kind: string; title: string; o: string; image: boolean; w: number; ch: number; rows: number; h: number; strip: number; hz: number; started: number }
  | { t: 'text'; at: number; s: string }
  | { t: 'status'; phase: string; mode: string; lines: number; snr?: number; cleanup?: { on: boolean; active: boolean; note: string } }
  | { t: 'done'; name: string; title: string }
  | { t: 'ended' }
  | { t: 'full'; n: number; max: number }
  | { t: 'gone' };

export function parseLiveMsg(text: string): LiveMsg | null {
  let o: any;
  try { o = JSON.parse(text); } catch { return null; }
  if (!o || typeof o !== 'object' || typeof o.t !== 'string') return null;
  switch (o.t) {
    case 'hello':
      return { t: 'hello', id: str(o.id, 16), kind: str(o.kind, 16), title: str(o.title), o: str(o.o, 16), image: o.image === true,
               w: Math.min(4096, num(o.w)), ch: num(o.ch) === 3 ? 3 : 1, rows: num(o.rows), h: Math.min(4000, num(o.h)), strip: num(o.strip), hz: num(o.hz), started: num(o.started) };
    case 'text': return typeof o.s === 'string' ? { t: 'text', at: Math.max(0, Math.floor(num(o.at))), s: o.s.slice(0, 40000) } : null;
    case 'status': {
      const m: LiveMsg = { t: 'status', phase: str(o.phase, 60), mode: str(o.mode, 40), lines: num(o.lines) };
      if (typeof o.snr === 'number' && isFinite(o.snr)) m.snr = o.snr;
      if (o.cleanup && typeof o.cleanup === 'object') m.cleanup = { on: o.cleanup.on !== false, active: o.cleanup.active === true, note: str(o.cleanup.note, 80).trim() };
      return m;
    }
    case 'done': return { t: 'done', name: str(o.name, 128), title: str(o.title) };
    case 'ended': return { t: 'ended' };
    case 'full': return { t: 'full', n: num(o.n), max: num(o.max) };
    case 'gone': return { t: 'gone' };
    default: return null;
  }
}
/** A binary strip: where it goes and its PNG bytes. null = not ours. */
export function parseLiveStrip(buf: ArrayBuffer | Uint8Array): { row0: number; rows: number; png: Uint8Array } | null {
  const u8 = buf instanceof Uint8Array ? buf : new Uint8Array(buf);
  if (u8.length < 9 + 8 || u8[0] !== 0x01) return null;
  const v = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
  const row0 = v.getUint32(1, false), rows = v.getUint32(5, false);
  const png = u8.subarray(9);
  if (png[0] !== 0x89 || png[1] !== 0x50 || row0 > 100000 || rows > 4096) return null;
  return { row0, rows, png };
}

/** NAVTEX: apply a text delta to what is shown. A delta that does not start where the text ends (a lost frame, a reconnect
 *  that sent at:0 again) replaces from its offset — never duplicates. */
export function applyLiveText(cur: string, m: { at: number; s: string }): string {
  if (m.at <= 0) return m.s;
  if (m.at > cur.length) return cur + m.s;   // ★ a gap we cannot fill: carry on (the saved item will be whole)
  return cur.slice(0, m.at) + m.s;
}

/** The status strip's words: "receiving chart · line 412 · SNR 14 dB" */
export function liveStatusWords(st: { phase: string; mode: string; lines: number; snr?: number } | null, kind: string): string {
  if (!st) return '';
  const parts: string[] = [];
  if (st.phase) parts.push(st.phase);
  if (st.mode && kind === 'sstv') parts.push(st.mode);
  if (st.lines) parts.push(kind === 'navtex' ? `${st.lines} characters` : `line ${st.lines}`);
  if (typeof st.snr === 'number') parts.push(`SNR ${Math.round(st.snr)} dB`);
  return parts.join(' · ');
}
/** The clean-up strip's words — the receiver's own (decoderInput.ts cleanupStripText), '' = no strip. */
export function liveCleanupWords(c: { on: boolean; active: boolean; note: string } | undefined | null): string {
  if (!c || !c.on) return '';
  if (c.active) return 'Auto Interference Removal Active' + (c.note ? ` · ${c.note}` : '');
  return 'Auto Interference Removal Standing By' + (c.note ? ` · ${c.note}` : '');
}
/** The words for a viewer the server turned away, or a stream that ended without a save. */
export const LIVE_FULL_WORDS = 'Live view full — try again shortly. Everything saved is still here to browse.';
export const LIVE_GONE_WORDS = 'That is no longer being received — it will be in the gallery if it was kept.';
export const LIVE_ENDED_WORDS = 'Reception stopped and it was not kept (too short, or no picture in it).';
export const LIVE_LOST_WORDS = 'The live view lost its connection — trying again…';

/** ★★ (Stuart 12-04) A VIEW THAT KEEPS FAILING ASKS LIVE NOW, never "trying again…" for ever. After LIVE_CHECK_AFTER
 *  failed reconnects the client reads live.json; when the list answers and the item is not on it, the item has finished
 *  (saved or dropped): stop and say LIVE_GONE_WORDS. Unknown (no answer, an older server) = keep trying. Web galleryLive.ts
 *  (retryOrGone) and the app's GalleryLiveView both decide here. */
export const LIVE_CHECK_AFTER = 2;
export function liveShouldCheck(attempt: number): boolean { return attempt >= LIVE_CHECK_AFTER; }
export function liveItemGone(liveJson: unknown, id: string): boolean {
  const list = parseLiveList(liveJson);
  return !!list && !list.items.some((x) => x.id === id);
}

/** The saved item a finished live view becomes: enough of a gallery row to open it in place (the list gets the rest on its
 *  next draw). */
export function savedItemOf(hello: { kind: string; title: string; hz: number; started: number; o: string } | null, done: { name: string; title: string }):
  { f: string; k: string; title: string; hz: number; t: number; o: string } {
  return { f: done.name, k: hello?.kind || '', title: done.title || hello?.title || '', hz: hello?.hz || 0, t: hello?.started || Math.floor(Date.now() / 1000), o: hello?.o || '' };
}
