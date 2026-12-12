/**
 * RadioDNS PROGRAMME INFO for FM, resolved IN THE APP — for the servers that cannot do it for us (FM-DX, OpenWebRX / OWRX+).
 * Stuart 12-12: "we never added the radiovis lookup for other servers in the app, so no FM-DX or OWRX; these both send us
 * the PI code so should be able to get the radiovis lookup done."
 *
 * ★★★ WHY SPI AND NOT RadioVIS. A VibeServer TEF gets its programme image + NOW text from the SERVER (vibeserver/radiovis.h:
 *     one STOMP connection per broker, relayed on tefRds as "prog"). RadioVIS is STOMP over RAW TCP (port 61613) — measured
 *     12-12: no `_radiovis-http._tcp` SRV and no WebSocket listener at the BBC or Global — and React Native has no raw TCP
 *     socket without a native module. What the app CAN reach is the broadcaster's SPI over HTTPS (radiodns.ts already does
 *     for the logo): its PROGRAMME INFORMATION file (…/fm/<gcc>/<pi>/<freq>/<YYYYMMDD>_PI.xml) names each programme with
 *     its time, a description and its image. So off a VibeServer the NOW row is the SCHEDULE's current programme, not the
 *     broker's live slide. Measured 12-12: Global (Heart, Capital, LBC…) publishes it with programme art; the BBC's PI files
 *     are 404 / 401 (manufacturer agreement) and Bauer's redirect to its SI — those stations simply show nothing here.
 *
 * ★★ LIGHT (1 GB phones — [[android_potato_phone_users]]):
 *    - nothing is asked until the PI is STABLE: the same PI on the same frequency seen twice, and never one the receiver
 *      marked unsure (FM-DX's '?');
 *    - ONE document per station per UTC day, cached per (freq, PI, GCC); the current programme is then picked from it
 *      locally, and the hand-over to the next one is a local timer — no polling at all while a schedule is good;
 *    - a station with no programme info is remembered for an hour; a failure backs off 1 min doubling to 30 min;
 *    - a retune (or a new PI) clears the row at once, drops the pending timer and ignores a late answer for the old one;
 *    - documents over 512 KB are refused unread; one image (the smallest ≥ 320 px wide), never the 2048 px one.
 */
import { fmFqdn, radioDnsSpiBase } from './radiodns';
import { eccForIso } from './rdsCountry';

/** ★★ 12-12 THE OWRX SWITCH — Stuart: "the RadioDNS for OWRX hasn't been designed yet, so wire it in, but we have no way of
 *  displaying it (yet)". OFF = OpenWebRX / OWRX+ make NO RadioDNS programme requests and show no NOW text. (Their PI / ECC
 *  are read regardless — the "PI:" in the strip and the broadcaster's logo, Stuart 12-12: "logos are fine on OWRX".) Turn it on in the same change as the OWRX display (useRadioDnsProg in SDRScreen
 *  already holds the result as `owrxProg`). FM-DX is not behind it. */
export const OWRX_RADIODNS_PROG = false;

export interface ProgInfo { img: string; text: string }
export interface SpiProgramme { start: number; stop: number; text: string; img: string }

const HIT_TTL = 6 * 3600 * 1000;      // ★ re-read a good schedule at most every 6 h (late changes) — or when it runs out
const MISS_TTL = 3600 * 1000;         // no SPI / no PI file for this station
const FAIL_BASE = 60 * 1000;          // could not ask: 1 min, doubling…
const FAIL_MAX = 30 * 60 * 1000;      // …to 30 min
const PI_MS = 8000;
const MAX_DOC = 512 * 1024;
/** Same-PI sightings before a lookup — a single mis-decoded PI never costs a request. */
export const PI_STABLE_COUNT = 2;

// ── the pure parts ─────────────────────────────────────────────────────────────────────────────

/** The ECC to build the GCC from: the transmitted one first; else the one the station's country implies at its PI nibble;
 *  else the RECEIVER's country (a domestic station — most encoders never send group 1A). '' = cannot build a name. */
export function progEcc(pi: string, ecc?: number | string | null, stationIso?: string, receiverIso?: string): string {
  const e = eccHex(ecc);
  if (e) return e;
  return eccForIso(stationIso, pi) || eccForIso(receiverIso, pi) || '';
}

/** A transmitted ECC as two hex digits: a number (0xE1 / 225), "E1", "0xe1". '' for none / 0. */
export function eccHex(ecc?: number | string | null): string {
  if (typeof ecc === 'number') return ecc > 0 && ecc <= 0xff ? ecc.toString(16).toUpperCase().padStart(2, '0') : '';
  if (typeof ecc !== 'string') return '';
  const m = /^\s*(?:0x)?([0-9a-f]{1,2})\s*$/i.exec(ecc);
  if (!m) return '';
  const n = parseInt(m[1], 16);
  return n > 0 ? n.toString(16).toUpperCase().padStart(2, '0') : '';
}

/** A PI as four upper-case hex digits ("0xC201", "c201", 49665 → "C201"); '' for none, '0000' or anything with '?'. */
export function cleanPi(pi?: string | number | null): string {
  let s = '';
  if (typeof pi === 'number') s = pi > 0 && pi <= 0xffff ? pi.toString(16) : '';
  else if (typeof pi === 'string') {
    if (pi.includes('?')) return '';
    s = pi.trim().replace(/^0x/i, '');
  }
  if (!/^[0-9a-f]{1,4}$/i.test(s)) return '';
  s = s.toUpperCase().padStart(4, '0');
  return s === '0000' ? '' : s;
}

/** The PI file for one UTC day: `<base>/radiodns/spi/3.1/fm/<gcc>/<pi>/<freq>/<YYYYMMDD>_PI.xml`. */
export function spiPiUrl(base: string, pi: string, ecc: string, freqHz: number, dayMs: number): string {
  if (!base || pi.length !== 4 || ecc.length < 2 || !(freqHz > 0)) return '';
  const p = pi.toLowerCase();
  const gcc = p[0] + ecc.toLowerCase().slice(-2);
  const f = String(Math.round(freqHz / 10000)).padStart(5, '0');
  const d = new Date(dayMs);
  const ymd = `${d.getUTCFullYear()}${String(d.getUTCMonth() + 1).padStart(2, '0')}${String(d.getUTCDate()).padStart(2, '0')}`;
  return `${base}/radiodns/spi/3.1/fm/${gcc}/${p}/${f}/${ymd}_PI.xml`;
}

function decodeXml(s: string): string {
  return s.replace(/<!\[CDATA\[([\s\S]*?)\]\]>/g, '$1')
    .replace(/&#x([0-9a-f]+);/gi, (_, h) => safeChar(parseInt(h, 16)))
    .replace(/&#(\d+);/g, (_, d) => safeChar(parseInt(d, 10)))
    .replace(/&quot;/g, '"').replace(/&apos;/g, "'").replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&amp;/g, '&');
}
function safeChar(n: number): string { try { return n > 31 && n < 0x110000 ? String.fromCodePoint(n) : ' '; } catch { return ' '; } }
/** Broadcaster text for the screen: control characters out, spaces folded, ≤ 200 characters (the VibeServer path's cap). */
export function cleanProgText(s: string): string {
  return decodeXml(s).replace(/[\u0000-\u001f\u007f]/g, ' ').replace(/\s+/g, ' ').trim().slice(0, 200);
}

/** ISO 8601 duration ("PT2H", "PT1H30M", "PT45M30S") → ms; 0 when unreadable. */
export function isoDurationMs(d: string): number {
  const m = /^P(?:(\d+)D)?(?:T(?:(\d+)H)?(?:(\d+)M)?(?:(\d+(?:\.\d+)?)S)?)?$/.exec(d.trim());
  if (!m) return 0;
  return (((+(m[1] || 0) * 24 + +(m[2] || 0)) * 60 + +(m[3] || 0)) * 60 + +(m[4] || 0)) * 1000;
}

const attr = (tag: string, name: string): string => new RegExp(`\\b${name}="([^"]*)"`).exec(tag)?.[1] ?? '';

/** One image for a programme: the smallest at least 320 px wide (a 600 × 320 slide, not the 2048 px square), else the
 *  widest offered. http(s) only. */
function pickImage(block: string): string {
  let best = '', bestW = 0, fall = '', fallW = -1;
  const tag = /<multimedia\b[^>]*>/g;
  let m: RegExpExecArray | null;
  while ((m = tag.exec(block))) {
    const url = decodeXml(attr(m[0], 'url'));
    if (!/^https?:\/\/[^\s"'<>]{4,1000}$/i.test(url)) continue;
    const w = Number(attr(m[0], 'width')) || 0;
    if (w >= 320 && (!best || w < bestW)) { best = url; bestW = w; }
    if (w > fallW) { fall = url; fallW = w; }
  }
  return best || fall;
}

/** The programmes in an SPI programme-information document, in time order. The NOW text is the programme's longest name,
 *  then " — " and its description when it has one (the broadcaster's own words, unedited). */
export function parseSpiSchedule(xml: string): SpiProgramme[] {
  const out: SpiProgramme[] = [];
  if (!xml || xml.length > MAX_DOC) return out;
  const prog = /<programme\b[^>]*>([\s\S]*?)<\/programme>/g;
  let m: RegExpExecArray | null;
  while ((m = prog.exec(xml))) {
    const b = m[1];
    const name = (/<longName\b[^>]*>([\s\S]*?)<\/longName>/.exec(b)?.[1]
               ?? /<mediumName\b[^>]*>([\s\S]*?)<\/mediumName>/.exec(b)?.[1]
               ?? /<shortName\b[^>]*>([\s\S]*?)<\/shortName>/.exec(b)?.[1] ?? '');
    const desc = (/<shortDescription\b[^>]*>([\s\S]*?)<\/shortDescription>/.exec(b)?.[1]
               ?? /<longDescription\b[^>]*>([\s\S]*?)<\/longDescription>/.exec(b)?.[1] ?? '');
    const t = /<time\b[^>]*>/.exec(b)?.[0] ?? '';
    const startS = attr(t, 'actualTime') || attr(t, 'time');
    const dur = isoDurationMs(attr(t, 'actualDuration') || attr(t, 'duration'));
    const start = Date.parse(startS);
    if (!Number.isFinite(start) || !(dur > 0)) continue;
    const n = cleanProgText(name), d = cleanProgText(desc);
    const text = n && d && d.toLowerCase() !== n.toLowerCase() ? `${n} — ${d}`.slice(0, 200) : (n || d);
    const img = pickImage(b);
    if (!text && !img) continue;
    out.push({ start, stop: start + dur, text, img });
  }
  return out.sort((a, b) => a.start - b.start);
}

/** The programme on air at `now`, or null. */
export function progAt(list: SpiProgramme[], now: number): SpiProgramme | null {
  for (const p of list) if (p.start <= now && now < p.stop) return p;
  return null;
}

// ── the cache (module-wide: one per (freq, PI, GCC), whichever screen asks) ─────────────────────────────

type Entry = { list: SpiProgramme[]; at: number; kind: 'hit' | 'miss' | 'fail'; fails: number; retryAt: number };
const cache = new Map<string, Entry>();
/** Test hook. */
export function _clearProgCache(): void { cache.clear(); }

export interface ProgDeps {
  /** GET a URL's text; resolves { ok, status, text }. Throws on a network failure / timeout. */
  getText?: (url: string, signal?: AbortSignal) => Promise<{ ok: boolean; status: number; text: string }>;
  /** The SPI base for a RadioDNS name (radiodns.ts by default). */
  spiBase?: (fqdn: string) => Promise<{ base: string; failed: boolean }>;
  now?: () => number;
  setTimer?: (fn: () => void, ms: number) => unknown;
  clearTimer?: (t: unknown) => void;
}

async function defaultGetText(url: string, signal?: AbortSignal) {
  const ac = new AbortController();
  const t = setTimeout(() => ac.abort(), PI_MS);
  const onAbort = () => ac.abort();
  signal?.addEventListener?.('abort', onAbort);
  try {
    const r = await fetch(url, { signal: ac.signal });
    // ★ Refuse a huge document unread when the server says how big it is.
    const len = Number(r.headers?.get?.('content-length') || 0);
    if (len > MAX_DOC) return { ok: false, status: 413, text: '' };
    return { ok: r.ok, status: r.status, text: r.ok ? await r.text() : '' };
  } finally { clearTimeout(t); signal?.removeEventListener?.('abort', onAbort); }
}

export interface ProgInput {
  /** The PI as the server gave it ('' / '?'-marked = none). */
  pi: string | number | null | undefined;
  /** The receiver's own "this PI is sure" (FM-DX: no '?'); false = never looked up. Default true. */
  sure?: boolean;
  /** Transmitted ECC (number or hex), if any. */
  ecc?: number | string | null;
  /** The station's country (ISO), if known (FM-DX tx / country_iso, an ECC-resolved country). */
  stationIso?: string;
  /** The receiver's country (ISO) — the fallback GCC for a domestic station. */
  receiverIso?: string;
  freqHz: number;
}

/**
 * Follows ONE receiver's tuned station and says what programme is on (onProg). Feed it every RDS/state update; it decides
 * when to ask. stop() on leaving the screen.
 */
export class RadioDnsProgWatcher {
  private d: Required<ProgDeps>;
  private onProg: (p: ProgInfo | null) => void;
  private candKey = '';
  private candCount = 0;
  private liveKey = '';          // the station being followed (fqdn), '' = none
  private livePi = ''; private liveEcc = ''; private liveHz = 0;
  private gen = 0;
  private timer: unknown = null;
  private ac: AbortController | null = null;
  private shown: ProgInfo | null = null;
  private stopped = false;

  constructor(onProg: (p: ProgInfo | null) => void, deps: ProgDeps = {}) {
    this.onProg = onProg;
    this.d = {
      getText: deps.getText ?? defaultGetText,
      spiBase: deps.spiBase ?? radioDnsSpiBase,
      now: deps.now ?? Date.now,
      setTimer: deps.setTimer ?? ((fn, ms) => setTimeout(fn, ms)),
      clearTimer: deps.clearTimer ?? ((t) => clearTimeout(t as ReturnType<typeof setTimeout>)),
    };
  }

  /** The station now — call on every state/RDS update. null = nothing tuned / not FM / screen hidden: let go.
   *  ★ A PI that drops out or turns unsure ('?') on the SAME frequency is a weak moment, not a new station — the row is
   *    held (no art flicker on a fading signal). A retune, or a different sure PI, lets go at once. */
  update(inp: ProgInput | null): void {
    if (this.stopped) return;
    if (!inp || !(inp.freqHz > 0)) { this.candKey = ''; this.candCount = 0; this.follow(''); return; }
    const hz = Math.round(inp.freqHz / 10000) * 10000;
    const pi = inp.sure !== false ? cleanPi(inp.pi) : '';
    if (this.liveKey && (hz !== this.liveHz || (pi && pi !== this.livePi))) this.follow('');
    if (!pi) { this.candKey = ''; this.candCount = 0; return; }
    // ★ The same PI on the same frequency, seen PI_STABLE_COUNT times in a row, before anything is asked.
    const raw = `${pi}|${hz}`;
    if (raw !== this.candKey) { this.candKey = raw; this.candCount = 1; }
    else this.candCount++;
    if (this.candCount < PI_STABLE_COUNT) return;
    const ecc = progEcc(pi, inp.ecc, inp.stationIso, inp.receiverIso);
    const fq = ecc ? fmFqdn(pi, ecc, hz) : '';
    if (!fq || fq === this.liveKey) return;
    if (this.liveKey) this.follow('');   // ★ an ECC arriving late names a different bearer: start again under it
    this.livePi = pi; this.liveEcc = ecc; this.liveHz = hz;
    this.follow(fq);
  }

  /** Stop for good (screen gone). */
  stop(): void {
    this.follow('');
    this.stopped = true;
  }

  private emit(p: ProgInfo | null): void {
    const same = (!p && !this.shown) || (!!p && !!this.shown && p.img === this.shown.img && p.text === this.shown.text);
    if (same) return;
    this.shown = p;
    this.onProg(p);
  }

  private clearTimer(): void {
    if (this.timer != null) { this.d.clearTimer(this.timer); this.timer = null; }
  }

  private follow(key: string): void {
    if (key === this.liveKey && key) return;
    this.gen++;
    this.clearTimer();
    this.ac?.abort(); this.ac = null;
    this.liveKey = key;
    if (!key) { this.livePi = ''; this.liveEcc = ''; this.liveHz = 0; }
    this.emit(null);
    if (key) void this.tick(this.gen);
  }

  /** Show what is on from the cache, fetching only when the cache says to; then sleep until the next change. */
  private async tick(g: number): Promise<void> {
    if (g !== this.gen || !this.liveKey) return;
    const key = this.liveKey;
    const now = this.d.now();
    let e = cache.get(key);
    const fresh = e && (e.kind === 'hit' ? now - e.at < HIT_TTL && !!progAt(e.list, now)
                       : e.kind === 'miss' ? now - e.at < MISS_TTL
                       : now < e.retryAt);
    if (!fresh) {
      e = await this.fetchFor(key, g);
      if (g !== this.gen) return;     // ★ retuned while asking: the answer is for a station we left
    }
    if (!e) return;
    const cur = e.kind === 'hit' ? progAt(e.list, this.d.now()) : null;
    this.emit(cur ? { img: cur.img, text: cur.text } : null);
    // ★ The next wake-up: the programme's end (a local hand-over, no request unless the schedule ran out), the miss's
    //   expiry, or the failure's back-off — never sooner than 30 s, never later than an hour.
    const t = this.d.now();
    const next = cur ? cur.stop - t + 1000
               : e.kind === 'miss' ? e.at + MISS_TTL - t
               : e.kind === 'fail' ? e.retryAt - t
               : MISS_TTL;
    this.timer = this.d.setTimer(() => { this.timer = null; void this.tick(g); }, Math.max(30_000, Math.min(3600_000, next)));
  }

  private async fetchFor(key: string, g: number): Promise<Entry | undefined> {
    const prev = cache.get(key);
    const pi = this.livePi, ecc = this.liveEcc, hz = this.liveHz;
    const now = this.d.now();
    const fail = (): Entry => {
      const fails = (prev?.kind === 'fail' ? prev.fails : 0) + 1;
      return { list: [], at: now, kind: 'fail', fails, retryAt: now + Math.min(FAIL_MAX, FAIL_BASE * 2 ** (fails - 1)) };
    };
    let entry: Entry;
    try {
      const sb = await this.d.spiBase(key);
      if (g !== this.gen) return undefined;
      if (sb.failed) entry = fail();
      else if (!sb.base) entry = { list: [], at: now, kind: 'miss', fails: 0, retryAt: 0 };
      else {
        this.ac = new AbortController();
        // ★ Today's file (UTC); if nothing in it covers now, the neighbouring day's (a schedule can be cut at local
        //   midnight). At most two requests per station per day.
        let list: SpiProgramme[] = [];
        let anyOk = false, hardFail = false;
        const days = [now, now + (new Date(now).getUTCHours() >= 12 ? 1 : -1) * 86400_000];
        for (const day of days) {
          const url = spiPiUrl(sb.base, pi, ecc, hz, day);
          const r = await this.d.getText(url, this.ac.signal);
          if (g !== this.gen) return undefined;
          if (r.ok) { anyOk = true; list = list.concat(parseSpiSchedule(r.text)); }
          else if (r.status >= 500 || r.status === 429) hardFail = true;
          if (progAt(list, now)) break;
        }
        list.sort((a, b) => a.start - b.start);
        entry = progAt(list, now) ? { list, at: now, kind: 'hit', fails: 0, retryAt: 0 }
              : hardFail && !anyOk ? fail()
              : { list: [], at: now, kind: 'miss', fails: 0, retryAt: 0 };   // 404 / 401 / empty: none published
      }
    } catch {
      if (g !== this.gen) return undefined;
      entry = fail();
    }
    this.ac = null;
    cache.set(key, entry);
    return entry;
  }
}
