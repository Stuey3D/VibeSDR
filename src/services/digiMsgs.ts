/**
 * digiMsgs.ts — ★★★ b101 THE AMATEUR MAP's MESSAGES (Stuart 2026-11-30: "is it possible to save the ft8 etc messages and view
 * them in the list on the map with the expand and explain buttons?" — docs/v12/DIGI-MSGS.md). Shared by the web map's window
 * (web/client/src/digiMsgsStandalone.ts) and the app.
 *
 *   · EVERY FT8 / FT4 / FT2 / WSPR / JS8 / Q65 / FST4 / JTTY / PSK (and the band skimmers' CW / RTTY) decode the server made,
 *     from GET /vibeserver/digimsgs.json — the server's log (vibe_digi_msglog.h over vibe_msglog.h: 24 h, RAM + disk,
 *     server-wide, numbered, across restarts);
 *   · the list logic is the AIR & SEA map's MESSAGES' — src/services/avMsgs.ts AvLog (avLogNext / avLogApply / avLogCount /
 *     avLogEndWords / avMsgLabel), generic over the message and the log's path: the newest page on open, what is new every
 *     5 s (never faster — AV_MSGS_POLL_MS), an older page from the last page of the list, one STATION's own list from the
 *     server (key= its callsign: what it sent and what was sent to it, the whole window);
 *   · this server's own HTTP (the caller's galUrl / withReadAuth), never the Cloudflare Worker.
 * Pure: the callers fetch and draw.
 */
import { avLogNew, avLogNext, avLogApply, AV_MSGS_POLL_MS, type AvLog, type AvLogAsk, type AvMsgPage } from './avMsgs';

export const DIGI_MSGS_PATH = '/vibeserver/digimsgs.json';

/** One decode from the server's log (FT8 … PSK, and ★ 11-30 CW / RTTY overs: mode "CW" / "RTTY", how "TEXT", msg = the sent text). `t`: UTC s (the slot's start); `hz`: RF; `dt`: WSJT-X's DT (s), where the mode has one. */
export interface DigiMsg { id: number; t: number; mode: string; call: string; grid?: string; band?: string; snr: number; hz: number;
  dt?: number; via?: string; how?: string; msg?: string }

/** ★★★ 11-30 a message's longest text: a CW or RTTY over (how "TEXT") is the station's actual sent text, up to 120
 *  characters (the server's cap); FT8 and the rest are far shorter. */
export const DIGI_MSG_MAX = 120;
const str = (v: unknown, max: number, re: RegExp) => (typeof v === 'string' ? v.replace(re, '').slice(0, max) : '');
const num = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : undefined);
/** Printable ASCII only, as the server keeps it (an off-air message: anything may have been sent). */
const text = (v: unknown, max: number) => (typeof v === 'string' ? v.replace(/[^\x20-\x7e]/g, '').slice(0, max) : '');

/** The server's answer, checked field by field (anything else dropped, never trusted). null = not a log page. */
export function parseDigiMsgs(raw: unknown): AvMsgPage<DigiMsg> | null {
  if (!raw || typeof raw !== 'object') return null;
  const o = raw as Record<string, unknown>;
  const seq = num(o.seq);
  if (seq == null || !Array.isArray(o.msgs)) return null;
  const msgs: DigiMsg[] = [];
  for (const x of (o.msgs as unknown[]).slice(0, 1500)) {
    if (!x || typeof x !== 'object') continue;
    const m = x as Record<string, unknown>;
    const id = num(m.id), t = num(m.t);
    const call = str(m.call, 16, /[^A-Za-z0-9/]/g).toUpperCase(), mode = str(m.mode, 16, /[^A-Za-z0-9+\-.]/g);
    if (id == null || t == null || id <= 0 || !call || !mode) continue;
    const grid = str(m.grid, 8, /[^A-Za-z0-9]/g), band = str(m.band, 8, /[^A-Za-z0-9.]/g), via = text(m.via, 40), how = str(m.how, 8, /[^A-Za-z0-9]/g), msg = text(m.msg, DIGI_MSG_MAX);
    const dt = num(m.dt);
    msgs.push({ id, t, mode, call, snr: Math.round(num(m.snr) ?? 0), hz: Math.max(0, num(m.hz) ?? 0),
      ...(grid ? { grid } : {}), ...(band ? { band } : {}), ...(dt != null ? { dt } : {}), ...(via ? { via } : {}), ...(how ? { how } : {}), ...(msg ? { msg } : {}) });
  }
  const v2 = num(o.v) != null && (num(o.v) as number) >= 2;
  return { seq, keep: num(o.keep) ?? 86400, trunc: o.trunc === true, msgs, v2, total: v2 ? num(o.total) ?? null : null,
           more: v2 ? o.more === true : o.trunc === true, from: v2 ? num(o.from) ?? null : null, spaceTrim: o.spaceTrim === true };
}

/** A new list: every message ('') or one station's (its callsign — the server's key). */
export function digiLogNew(key = ''): AvLog<DigiMsg> { return avLogNew<DigiMsg>(key.toUpperCase(), DIGI_MSGS_PATH); }

/** The list's window from the amateur map's (DIGI_WINDOWS ids: 1h · 24h · 7d · 30d · all; THIS SESSION from `t0`) — the log
 *  keeps a day, so every window past 24 h is the day. */
export function digiMsgWindowS(win: string, nowS: number, sessT0?: number | null, keepS = 86400): number {
  if (sessT0 && sessT0 > 0) return Math.max(60, Math.min(keepS, nowS - sessT0));
  return win === '1h' ? 3600 : keepS;
}

/**
 * ★ ONE LIST FOLLOWING THE LOG (the air & sea map's avLogTick, as one object): every message, and — a station chosen — that
 * station's own list from the server. `tick()` asks at most once per AV_MSGS_POLL_MS whatever calls it (the floor), one call
 * at a time; `older()` asks for an older page at the next tick the floor allows. The caller says when the list is wanted
 * (the map open, the page visible) and draws on `onChange`.
 */
export class DigiLogFollower {
  all: AvLog<DigiMsg> = digiLogNew();
  one: AvLog<DigiMsg> | null = null;
  key = '';
  windowS = 86400;
  private at = -1e9; private busy = false; private wantOlder = false; private kickT: ReturnType<typeof setTimeout> | null = null;
  constructor(private o: { fetchJson: (path: string) => Promise<{ ok: boolean; status: number; json: unknown }>; ceiling: number; now?: () => number;
    onChange: () => void; wanted: () => boolean; floorMs?: number }) {}
  private floor() { return this.o.floorMs ?? AV_MSGS_POLL_MS; }
  private now() { return this.o.now ? this.o.now() : Date.now(); }
  /** The list shown: the station's (once it answered) or every message. */
  shown(): AvLog<DigiMsg> { return this.key && this.one && this.one.key === this.key && this.one.ok ? this.one : this.all; }
  setKey(k: string) {
    const key = String(k || '').toUpperCase();
    if (key === this.key) return;
    this.key = key; this.one = null; this.wantOlder = false;
    this.kick();
  }
  setWindow(s: number) {
    if (Math.abs(s - this.windowS) < 1) return;
    const wider = s > this.all.win + 1;
    this.windowS = s;
    if (wider) this.kick();
  }
  older() { const st = this.shown(); if (st.v2 && st.more && !this.wantOlder) { this.wantOlder = true; this.kick(); } }
  reset() { this.all = digiLogNew(); this.one = null; this.wantOlder = false; }
  /** As soon as the floor allows — never sooner. */
  kick() {
    if (this.kickT) return;
    const wait = Math.max(0, this.floor() - 250 - (this.now() - this.at));
    this.kickT = setTimeout(() => { this.kickT = null; void this.tick(); }, wait + 20);
  }
  stop() { if (this.kickT) clearTimeout(this.kickT); this.kickT = null; }
  async tick(): Promise<void> {
    if (!this.o.wanted() || this.busy || this.all.ok === false) return;
    const t = this.now();
    if (t - this.at < this.floor() - 250) return;   // ★ the floor: never faster, whatever calls it
    this.at = t; this.busy = true;
    try {
      if (this.key && this.all.v2 && this.one?.key !== this.key) this.one = digiLogNew(this.key);
      if (!this.key) this.one = null;
      const st = this.one ?? this.all;
      const ask: AvLogAsk = avLogNext(st, { windowS: this.windowS, ceiling: this.o.ceiling, wantOlder: this.wantOlder });
      const r = await this.o.fetchJson(ask.query);
      if (!r.ok) {
        if (r.status === 404 || r.status === 501 || r.status === 503) { this.all = { ...this.all, ok: false }; this.o.onChange(); }   // an older server: no log
        return;
      }
      const page = parseDigiMsgs(r.json);
      if (!page) { this.all = { ...this.all, ok: false }; this.o.onChange(); return; }
      const next = avLogApply(st, ask, page, { windowS: this.windowS, ceiling: this.o.ceiling });
      if (st === this.one) this.one = next; else if (st === this.all) this.all = next;
      if (ask.kind === 'older') this.wantOlder = false;
      this.o.onChange();
    } catch { /* a dropped call: the next tick tries again */ } finally { this.busy = false; }
  }
}
