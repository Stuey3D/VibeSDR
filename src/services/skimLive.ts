/**
 * skimLive.ts — ★★★ 11-30 THE AMATEUR MAP's LIVE VIEW (Stuart: the list switches, like a live view, to the CW / RTTY
 * SKIMMER VIEW — every signal the server's background CW and RTTY skimmers are decoding right now, unconfirmed ones (no call
 * yet) included). The map's own list and markers stay CONFIRMED spots only; LIVE is the skimmers' rows.
 * ★ b101 moved here from web/client/src/skimLive.ts so the app's amateur map runs the SAME poll and row pieces (the web file
 *   now draws its HTML from skimRowModel and re-exports the rest).
 *
 * The server's answer, GET /vibeserver/skimlive.json (this server's own HTTP — the stations' host — never the Worker):
 *   { v: 1, t: <ms>, lists: [{ kind: 'cw' | 'rtty', band: '40m', centre, width, signals: [ … ] }] }
 * where `signals` are exactly the decoder socket's cw_signals rows (id, hz, audio, wpm, wpmLo, wpmHi, snr, q, active, last,
 * first, call, country, text) — for RTTY the RTTY skimmer's (id, hz, shift, set, baud, reverse, settings, snr, q, active,
 * last, first, call, country, text).
 * ★ Polled every SKIM_LIVE_POLL_MS (2 s, never faster), only while LIVE is on and the list is shown.
 */
import { cwWpmText, cwAgeText } from '../utils/cwFormat.ts';
import { digiModeStyle } from '../utils/digiModes.ts';

export const SKIM_LIVE_PATH = '/vibeserver/skimlive.json';
/** The floor between two asks (ms). */
export const SKIM_LIVE_POLL_MS = 2000;
/** The text a row keeps (its live tail — the row shows its end, ellipsised from the left). */
const TAIL = 160;

/** What an RTTY row says until its parameters are found (Stuart's words). */
export const RTTY_WAITING = 'RTTY detected — waiting for parameter detection';
/** The row's short RTTY settings ("45/170 R") — the full words are in the text and at the top of the card. */
export function rttyShort(r: { set: boolean; shift: number; baud: number; reverse: boolean } | undefined): string {
  if (!r || !r.set) return '…';
  const b = r.baud < 47 ? '45' : r.baud < 60 ? '50' : '75';
  return `${b}/${Math.round(r.shift)}${r.reverse ? ' R' : ''}`;
}

export interface SkimSig {
  id: number; hz: number; audio: number; snr: number; q: string; active: boolean; last: number; first: number;
  call: string; country: string; text: string;
  wpm?: number; wpmLo?: number; wpmHi?: number;
  rtty?: { set: boolean; shift: number; baud: number; reverse: boolean; settings: string };
}
export interface SkimRow { key: string; kind: 'cw' | 'rtty'; band: string; sig: SkimSig }

const num = (v: unknown, d = 0) => (typeof v === 'number' && Number.isFinite(v) ? v : d);
const str = (v: unknown, cap: number) => (typeof v === 'string' ? v.slice(0, cap) : '');
const Q = new Set(['high', 'medium', 'low', 'poor']);

/** Every signal of the answer, checked, as rows: the ones heard now first, then the most recently heard. */
export function skimRows(j: any): SkimRow[] {
  const out: SkimRow[] = [];
  if (!j || typeof j !== 'object' || !Array.isArray(j.lists)) return out;
  for (const l of j.lists.slice(0, 64)) {
    if (!l || (l.kind !== 'cw' && l.kind !== 'rtty') || !Array.isArray(l.signals)) continue;
    const kind: 'cw' | 'rtty' = l.kind, band = str(l.band, 8);
    for (const x of l.signals.slice(0, 2000)) {
      if (!x || typeof x !== 'object') continue;
      const sig: SkimSig = {
        id: num(x.id), hz: num(x.hz), audio: num(x.audio), snr: num(x.snr), q: Q.has(x.q) ? x.q : 'poor', active: !!x.active,
        last: num(x.last), first: num(x.first), call: str(x.call, 16).replace(/[^A-Za-z0-9/]/g, ''), country: str(x.country, 48),
        text: str(x.text, 4000).slice(-TAIL),
      };
      if (kind === 'cw') { sig.wpm = num(x.wpm); if (x.wpmLo != null) sig.wpmLo = num(x.wpmLo); if (x.wpmHi != null) sig.wpmHi = num(x.wpmHi); }
      else sig.rtty = { set: !!x.set, shift: num(x.shift), baud: num(x.baud), reverse: !!x.reverse, settings: str(x.settings, 60) };
      out.push({ key: `s:${kind}:${band}:${sig.id}`, kind, band, sig });
    }
  }
  return out.sort((a, b) => (+b.sig.active - +a.sig.active) || b.sig.last - a.sig.last || a.sig.hz - b.sig.hz);
}

/** One LIVE row as data: the call (or '' while unconfirmed) in its mode's colour; MHz · band · CW / RTTY · speed or settings
 *  · SNR (`kv`); heard now / when (`age`); the text as it arrives (`shown` — its end; EXPLAIN reads it in plain English);
 *  `title` the full words (a screen reader's / the web's tooltip). */
export interface SkimRowModel { key: string; call: string; colour: string; kv: string[]; shown: string; waiting: boolean; age: string; active: boolean; q: string; title: string }
export function skimRowModel(r: SkimRow, o: { explain: boolean; plain?: (t: string) => string; now?: number }): SkimRowModel {
  const s = r.sig, rt = s.rtty;
  const mode = r.kind === 'cw' ? 'CW' : 'RTTY';
  const st = digiModeStyle(mode);
  const colour = /^#[0-9a-fA-F]{3,8}$/.test(st.colour) ? st.colour : '#9fb0c2';
  const speed = r.kind === 'cw' ? cwWpmText({ wpm: s.wpm ?? 0, wpmLo: s.wpmLo, wpmHi: s.wpmHi }) : rttyShort(rt);
  const kv = [s.hz > 0 ? `${(s.hz / 1e6).toFixed(4)} MHz` : '', r.band, mode, speed, `${s.snr >= 0 ? '+' : ''}${Math.round(s.snr)} dB`].filter(Boolean);
  const raw = s.text.trim();
  const waiting = r.kind === 'rtty' && !(rt && rt.set);
  const shown = waiting ? RTTY_WAITING : (o.explain && o.plain && raw ? o.plain(raw) : raw);
  const age = cwAgeText(s.last, o.now ?? Date.now());
  const title = [s.call ? s.call + (s.country ? ` (${s.country})` : '') : 'Not yet confirmed — no call heard yet',
    r.kind === 'rtty' ? (rt && rt.set ? rt.settings : 'settings being worked out') : speed, `${s.q} copy`, s.active ? 'heard now' : `last heard ${age} ago`].join(' · ');
  return { key: r.key, call: s.call, colour, kv, shown, waiting, age, active: s.active, q: s.q, title };
}

/** What the LIVE list's status line says. */
export function skimStatusWords(rows: readonly SkimRow[]): string {
  const act = rows.filter((r) => r.sig.active).length, unc = rows.filter((r) => !r.sig.call).length;
  return 'LIVE · ' + rows.length.toLocaleString('en-GB') + ' CW / RTTY signal' + (rows.length === 1 ? '' : 's') + ' (' + act + ' heard now' + (unc ? ', ' + unc + ' not yet confirmed' : '') + ')';
}
/** What an empty LIVE list says (null = not asked yet). */
export function skimEmptyWords(ok: boolean | null): string {
  return ok === null ? 'Asking the server for its skimmers’ signals…'
    : 'No CW or RTTY signal is being decoded right now — the background skimmers list each one here as soon as it is heard.';
}

/** The poll: every 2 s (never faster) while `wanted()` (LIVE on, the list shown); the last good answer's rows held. */
export class SkimLivePoller {
  rows: SkimRow[] = [];
  /** null = not asked yet; true = the server answers; false = it has no such list (an older server) */
  ok: boolean | null = null;
  t = 0;
  private timer: ReturnType<typeof setInterval> | null = null;
  private busy = false;
  private lastAsk = 0;
  // ★ a plain field, not a parameter property: node's strip-only TypeScript (the tests, via web/client/src/rttySkim.ts) refuses those
  private o: { fetchJson: (url: string) => Promise<{ ok: boolean; status: number; json: any }>; url: string;
    wanted: () => boolean; onChange: () => void; now?: () => number };
  constructor(o: { fetchJson: (url: string) => Promise<{ ok: boolean; status: number; json: any }>; url: string;
    wanted: () => boolean; onChange: () => void; now?: () => number }) { this.o = o; }
  private now() { return this.o.now ? this.o.now() : Date.now(); }
  /** One ask, if the floor allows and nothing is in flight. */
  tick(force = false): void {
    if (this.busy || !this.o.url) return;
    if (!force && !this.o.wanted()) return;
    const t = this.now();
    if (this.lastAsk && t - this.lastAsk < SKIM_LIVE_POLL_MS - 50) return;
    this.lastAsk = t; this.busy = true;
    this.o.fetchJson(this.o.url).then((r) => {
      if (r.ok && r.json && Array.isArray(r.json.lists)) { this.ok = true; this.rows = skimRows(r.json); this.t = num(r.json.t, this.now()); }
      else if (r.status === 404) { this.ok = false; this.rows = []; }
    }).catch(() => { /* a dropped ask: the next one */ }).then(() => { this.busy = false; this.o.onChange(); });
  }
  start(): void { if (this.timer) return; this.tick(); this.timer = setInterval(() => this.tick(), SKIM_LIVE_POLL_MS); }
  stop(): void { if (this.timer) { clearInterval(this.timer); this.timer = null; } }
  get running(): boolean { return !!this.timer; }
}
