/**
 * avMsgs.ts — ★★★ beta97 hotfix THE DATALINK MESSAGES LIST, from the server's message log (Stuart: "is the list limited to
 * 200 messages only for VDL2?" — it showed each aircraft's LATEST message as it changed, a rolling 200, nothing from before
 * the map opened). Shared by the app and the web (one rule, one module):
 *
 *   · EVERY decoded message (ACARS, VDL2, HFDL, ADS-C), from GET /vibeserver/avmsgs.json — the server's own log
 *     (vibe_avi_service.h msgsJson: server-wide, bounded, each message numbered);
 *   · on open a BACKFILL within the map's time window (?window=s), then the newest only (?since=<last id>), de-duplicated
 *     by the message's own number;
 *   · a TIME WINDOW that follows the map's time filter (1 H / 24 H / ALL / THIS SESSION), and a MEMORY CEILING by device
 *     (≈ 500 on a 1 GB phone, more on a bigger device or a desktop);
 *   · the tab says what it shows: "last 1 h", "latest 500" when the ceiling bites, "since opened" on an older server
 *     (no log: the live feed only, as before).
 *
 * ★★★ b101 (Stuart 11-30, "latest 500" at 5.4 messages/s, "the history appears to reset" — "RAM + disk, full 24 h"): the
 * server keeps EVERY message for 24 h (vibe_avi_msglog.h) and says how many match ("total"), pages back (before=) and
 * filters to one aircraft (key=) — a "v":2 answer. The list (AvLog below, one state per list):
 *   · the newest page on open; what is new every 5 s; an OLDER page when the reader reaches the end of the list;
 *   · a tapped aircraft: its OWN list from the server (key=), the whole window, not just what this device held;
 *   · the ceiling is clientMapRows() (4 096 … 32 768 by the device's memory) — never 500 for an unknown memory (Safari);
 *   · the tab: the window ("last 24 h") and the TOTAL; "N of M" only when this device cannot hold them all.
 * An older server (no "v"): as before — window / since / max, the words "latest N" only when its own cap bit.
 *
 * Pure: the callers fetch (the app with withReadAuth, the web with its own fetch) and keep the list.
 *
 * ★★★ b101 digi-msgs: ONE LIST LOGIC FOR EVERY SERVER LOG — the AvLog functions are generic over the message (anything with
 * the server's `id` and `t`) and the log's path (AvLog.path, default AV_MSGS_PATH): the AMATEUR map's MESSAGES
 * (src/services/digiMsgs.ts, /vibeserver/digimsgs.json — vibe_msglog.h, the same engine on the server) runs exactly these.
 */
import type { LiveMsg } from './liveMaps';
import { clientMapRows } from '../utils/mapCeiling';

/** One message from the server's log. */
export interface AvMsg { id: number; t: number; icao?: string; reg?: string; flight?: string; src: string; via?: string; label: string; name?: string;
  text?: string; snr?: number; snrMode?: string }
export interface AvMsgPage<M = AvMsg> { seq: number; keep: number; trunc: boolean; msgs: M[];
  /** ★ b101 a "v":2 server: how many match the window and the key, more past this page, the oldest held, hours removed for space */
  v2: boolean; total: number | null; more: boolean; from: number | null; spaceTrim: boolean }

export const AV_MSGS_PATH = '/vibeserver/avmsgs.json';
/** How often the list asks for what is new while it is on screen (a floor: never faster). */
export const AV_MSGS_POLL_MS = 5000;
/** The most one call returns (the server's own cap is 1500). */
export const AV_MSGS_PAGE = 300;

const str = (v: unknown, max: number) => (typeof v === 'string' ? v.slice(0, max) : undefined);
const num = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : undefined);

/** The server's answer, checked (anything else from it is dropped, never trusted). null = not a log page. */
export function parseAvMsgs(raw: unknown): AvMsgPage | null {
  if (!raw || typeof raw !== 'object') return null;
  const o = raw as Record<string, unknown>;
  const seq = num(o.seq);
  if (seq == null || !Array.isArray(o.msgs)) return null;
  const msgs: AvMsg[] = [];
  for (const x of (o.msgs as unknown[]).slice(0, 1500)) {
    if (!x || typeof x !== 'object') continue;
    const m = x as Record<string, unknown>;
    const id = num(m.id), t = num(m.t);
    if (id == null || t == null || id <= 0) continue;
    const icao = str(m.icao, 8), reg = str(m.reg, 12), flight = str(m.flight, 12);
    msgs.push({ id, t, ...(icao ? { icao } : {}), ...(reg ? { reg } : {}), ...(flight ? { flight } : {}),
      src: str(m.src, 8) ?? 'ACARS', ...(str(m.via, 48) ? { via: str(m.via, 48) } : {}), label: str(m.label, 4) ?? '',
      ...(str(m.name, 48) ? { name: str(m.name, 48) } : {}), ...(str(m.text, 400) ? { text: str(m.text, 400) } : {}),
      ...(num(m.snr) != null && str(m.snrMode, 12) ? { snr: num(m.snr), snrMode: str(m.snrMode, 12) } : {}) });
  }
  const v2 = num(o.v) != null && (num(o.v) as number) >= 2;
  return { seq, keep: num(o.keep) ?? 86400, trunc: o.trunc === true, msgs, v2, total: v2 ? num(o.total) ?? null : null,
           more: v2 ? o.more === true : o.trunc === true, from: v2 ? num(o.from) ?? null : null, spaceTrim: o.spaceTrim === true };
}

/** The list's window (seconds) from the map's time filter: 1 H, 24 H, ALL (the server keeps a day), THIS SESSION (since `t0`). */
export function avMsgWindowS(range: string | null | undefined, nowS: number, sessionT0?: number | null, keepS = 86400): number {
  const r = String(range ?? '').toLowerCase();
  if (r === '1h') return 3600;
  if (r === '6h') return 6 * 3600;
  if (r === '24h') return Math.min(keepS, 86400);
  if ((r === 'session' || r === 'sess') && sessionT0 && sessionT0 > 0) return Math.max(60, nowS - sessionT0);
  return keepS;   // ALL (and anything unknown): all the server keeps
}

/** ★★★ b101 the memory ceiling: the map ceiling of this device (src/utils/mapCeiling.ts clientMapRows — 4 096 on the
 *  smallest, 32 768 on a desktop), never a fixed 500 for a memory the browser does not say (Safari never says it). The old
 *  argument is ignored (kept so an old caller still builds). */
export function avMsgCeiling(_totalMemoryBytes?: number | null): number {
  return Math.max(1500, clientMapRows());
}

/** New messages merged in: de-duplicated by the server's number, newest first, at most `ceiling`. */
export function avMsgMerge<M extends { id: number } = AvMsg>(have: M[], add: M[], ceiling: number): M[] {
  if (!add.length) return have.length > ceiling ? have.slice(0, ceiling) : have;
  const seen = new Set(have.map((m) => m.id));
  const fresh = add.filter((m) => !seen.has(m.id) && (seen.add(m.id), true));
  if (!fresh.length) return have;
  return [...fresh, ...have].sort((a, b) => b.id - a.id).slice(0, Math.max(1, ceiling));
}

/** Inside the window (seconds back from `nowS`). */
export function avMsgInWindow<M extends { t: number } = AvMsg>(list: M[], windowS: number, nowS: number): M[] {
  const from = nowS - windowS;
  return list.filter((m) => m.t >= from);
}

/** The aircraft's key the map's rows use (the merged table: the ICAO address, else the registration, else the flight). */
export function avMsgKey(m: AvMsg): string { return `a:${m.icao || m.reg || m.flight || ''}`; }

/** As the list's existing rows (liveMaps LiveMsg): who, the source, the label and its words, the body where sent. */
/* ★★★ 12-17 once per message: the log's messages are kept between pages, and the map turned every one of them into a new
 *  LiveMsg on each compose (dev/alloc, the Air & Sea map open). The same message object gives back the same LiveMsg. */
const toLiveMemo = new WeakMap<AvMsg, LiveMsg>();
export function avMsgToLive(m: AvMsg): LiveMsg {
  const hit = toLiveMemo.get(m);
  if (hit) return hit;
  const r = avMsgToLiveMake(m);
  toLiveMemo.set(m, r);
  return r;
}
function avMsgToLiveMake(m: AvMsg): LiveMsg {
  return { id: `log#${m.id}`, key: avMsgKey(m), t: Math.round(m.t), who: m.flight || m.reg || m.icao || 'aircraft', src: m.src,
           label: m.label, labelName: m.name ?? '', ...(m.text ? { text: m.text } : {}), ...(m.snr != null && m.snrMode ? { snr: m.snr, snrMode: m.snrMode } : {}) };
}

const fmtN = (x: number) => Math.round(x).toLocaleString('en-GB');
/** The tab's words: the window the list covers and — only when this device does not hold every one — "N of" (the tab's
 *  count, the server's total, completes it: "last 24 h · 4,096 of 6,075").
 *  `held`: the messages this list holds (unfiltered on an older server); `total`: the server's count for the window (and
 *  the aircraft, when filtered) — a v2 server's; `capped`: an older server's cap bit. Never "latest N" with a filtered count. */
export function avMsgLabel(o: { windowS: number; keepS?: number; shown?: number; held?: number; total?: number | null; capped: boolean; log: boolean;
  session?: boolean; v2?: boolean; ceiling?: number; coverS?: number | null }): string {
  if (!o.log) return 'since opened';
  const keep = o.keepS ?? 86400;
  const win = o.coverS != null && o.coverS > 0 && o.coverS < o.windowS - 600 ? o.coverS : o.windowS;   // hours removed for space: say what is held
  const h = win / 3600;
  const base = o.session ? 'this session' : win >= keep ? 'last 24 h' : h >= 1 ? `last ${Math.round(h)} h` : `last ${Math.max(1, Math.round(win / 60))} min`;
  const held = o.held ?? o.shown ?? 0;
  if (o.v2) {
    // ★ the tab's own count is the TOTAL (avLogCount), so the words end "… 4,096 of" and the tab reads "last 24 h · 4,096 of 6,075"
    if (o.total != null && o.ceiling != null && held >= o.ceiling && o.total > held) return `${base} \u00b7 ${fmtN(held)} of`;
    return base;
  }
  if (o.capped) return `latest ${fmtN(held)}`;   // ★ an older server's own cap: what it HOLDS, never a filtered count
  return base;
}

/** The URL's query (the caller adds the base and its auth): a backfill (no cursor) or what came after `since`. */
export function avMsgsQuery(o: { since?: number; before?: number; key?: string; windowS: number; max?: number; path?: string }): string {
  return `${o.path || AV_MSGS_PATH}?window=${Math.max(60, Math.round(o.windowS))}&max=${Math.max(1, Math.min(1500, o.max ?? AV_MSGS_PAGE))}${o.since ? `&since=${Math.floor(o.since)}` : ''}`
    + `${o.before ? `&before=${Math.floor(o.before)}` : ''}${o.key ? `&key=${encodeURIComponent(o.key)}` : ''}`;
}

/* ── ★★★ b101 ONE LIST'S STATE (the whole log, or one aircraft's): what to ask next, and the answer applied ─────────── */
/** An older page asks for this many (one call per poll at most, so the pages are big). */
export const AV_MSGS_OLDER_PAGE = 1500;
export interface AvLog<M extends { id: number; t: number } = AvMsg> {
  key: string;          ///< '' = every message; else the aircraft (ICAO address / registration / flight) the server filters by
  msgs: M[];            ///< newest first, at most the ceiling
  cur: number;          ///< the newest number seen (since=)
  win: number;          ///< the window the last backfill covered (s)
  ok: boolean | null;   ///< null = not asked yet; false = no log on this server (an older one: the live feed)
  v2: boolean;          ///< the server pages and counts
  total: number | null; ///< how many match the window (and the key) on the server
  more: boolean;        ///< older ones match past the oldest held
  capped: boolean;      ///< an older server's cap bit (its backfill was cut)
  from: number | null;  ///< the oldest the server holds (t)
  spaceTrim: boolean;   ///< hours inside the 24 h removed for space
  path?: string;        ///< ★ b101 the log asked (default AV_MSGS_PATH — the datalink's; /vibeserver/digimsgs.json the spots')
}
export function avLogNew<M extends { id: number; t: number } = AvMsg>(key = '', path?: string): AvLog<M> {
  return { key, msgs: [], cur: 0, win: 0, ok: null, v2: false, total: null, more: false, capped: false, from: null, spaceTrim: false, ...(path ? { path } : {}) };
}
export type AvLogAsk = { kind: 'back' | 'new' | 'older'; query: string };
/** What to ask on this tick: a BACKFILL (on open, a wider window, a fresh filter), an OLDER page (the reader is at the end,
 *  the server has more, this device has room), else what is NEW. One call a tick — the poll floor is the caller's. */
export function avLogNext<M extends { id: number; t: number }>(st: AvLog<M>, o: { windowS: number; ceiling: number; wantOlder: boolean }): AvLogAsk {
  const key = st.key || undefined, path = st.path;
  // ★ the backfill is as big as one call carries (1 500): an older server cannot page back, so its first answer is all it gives
  if (!st.cur || o.windowS > st.win + 1) return { kind: 'back', query: avMsgsQuery({ windowS: o.windowS, key, max: Math.min(o.ceiling, AV_MSGS_OLDER_PAGE), path }) };
  if (o.wantOlder && st.v2 && st.more && st.msgs.length < o.ceiling && st.msgs.length) {
    const before = st.msgs[st.msgs.length - 1].id;
    return { kind: 'older', query: avMsgsQuery({ windowS: o.windowS, key, before, max: Math.min(AV_MSGS_OLDER_PAGE, o.ceiling - st.msgs.length), path }) };
  }
  return { kind: 'new', query: avMsgsQuery({ windowS: o.windowS, key, since: st.cur, max: AV_MSGS_PAGE, path }) };
}
/** The answer applied (a new state). A NEW page that could not carry everything since the cursor (a sleeping tab came
 *  back): the list starts again from the newest — a hole is never left in it. A server whose numbers went BACK (an older
 *  server restarted): the same. */
export function avLogApply<M extends { id: number; t: number }>(st: AvLog<M>, ask: AvLogAsk, page: AvMsgPage<M> | null, o: { windowS: number; ceiling: number }): AvLog<M> {
  if (!page) return { ...st, ok: false };
  const n: AvLog<M> = { ...st, ok: true, v2: page.v2, from: page.from, spaceTrim: page.spaceTrim };
  if (page.v2 && page.total != null && ask.kind !== 'older') n.total = page.total;
  if (ask.kind !== 'back' && (page.seq < st.cur)) return { ...avLogNew<M>(st.key, st.path), ok: true, v2: page.v2 };   // the numbers went back
  if (ask.kind === 'new' && page.more) return { ...avLogNew<M>(st.key, st.path), ok: true, v2: page.v2, total: n.total };   // a gap: start again
  if (ask.kind === 'back') { n.win = o.windowS; n.more = page.more; n.capped = !page.v2 && page.trunc; n.msgs = avMsgMerge(st.msgs, page.msgs, o.ceiling); }
  else if (ask.kind === 'older') { n.more = page.more; n.msgs = avMsgMerge(st.msgs, page.msgs, o.ceiling); }
  else n.msgs = avMsgMerge(st.msgs, page.msgs, o.ceiling);
  if (n.msgs.length >= o.ceiling && ask.kind === 'new' && st.msgs.length >= o.ceiling) n.more = true;   // the oldest fell off the end
  n.cur = Math.max(st.cur, page.seq);
  return n;
}
/** The tab's count: the server's total for the list (v2), else what is held in the window. */
export function avLogCount<M extends { id: number; t: number }>(st: AvLog<M>, heldInWindow: number): number {
  return st.v2 && st.total != null ? Math.max(st.total, heldInWindow) : heldInWindow;
}
/** ★ The line at the END of the list: more drawn on scrolling, older ones fetched, or why the list stops. '' = none. */
export function avLogEndWords<M extends { id: number; t: number }>(o: { drawn: number; held: number; st: AvLog<M>; ceiling: number; noun?: string; who?: string }): string {
  const noun = o.noun ?? 'messages', who = o.who ?? 'an aircraft';
  // ★★★ 11-30 the LIST draws pages of 100 (listPages.ts): every message held is reachable, so only the server's older ones remain
  if (o.st.v2 && o.st.more && o.held < o.ceiling) return `${fmtN(Math.max(0, (o.st.total ?? o.held) - o.held))} older ${noun} on the server \u2014 \u25b6 on the last page loads them`;
  if (o.st.v2 && o.st.more && o.held >= o.ceiling) return `This device holds the newest ${fmtN(o.held)} of ${fmtN(o.st.total ?? o.held)} \u2014 tap ${who} to see all of its ${noun}`;
  return '';
}
