/* voiceSkim.ts — ★★★ b101 THE HF VOICE SKIMMER's list, its waterfall marks and the scanner's channel check, for both readers
 * (the web client — web/client/src/main.ts — and the app — SDRScreen + useScanner). ONE RULE, TWO READERS: every label,
 * colour and tune comes from here; scripts/test_voice_skim.ts holds them.
 *
 * The server (android/app/src/main/cpp/vibe_voice_skim.h) finds SSB VOICES in every HF phone segment its radio captures,
 * off the spectrum it already computes (Stuart 11-30, goal_best_allband_skimmer.md "HF VOICE SKIMMING" and "THE COMBINED
 * VOICE SKIMMER"):
 *   • FAST (~1 s) — "SSB Voice": speech-shaped, sideband not yet known. Priority channels act here.
 *   • CONFIRMED (a few s) — "LSB Voice 87%" / "USB Voice 45%": syllabic variation heard, the sideband MEASURED per voice
 *     ("I've seen the odd user be in USB on 80m"); "LSB? Voice 87%" when it is still the band's convention (LSB below
 *     10 MHz, USB above). Band scanning acts on CONFIRMED.
 *
 * Wire (spectrum socket):
 *   → {"type":"voiceskim","on":1,"lo":…,"hi":…,"watch":[[lo,hi],…]}   lo/hi: the part of the list wanted (0 = all);
 *                                                                     watch: extra windows the scanner needs searched
 *   ← {"type":"voices","data":{"on":true,"why":"","tier":"A","binHz":73.2,"cap":[lo,hi],
 *        "v":[{"id","band","hz"(the suppressed carrier — the dial),"lo","hi","sb":"L"|"U","sure","st":1|2,"conf","snr","on","ago","age"}]}}
 *   → {"type":"scanwatch","on":1,"lo","hi","step","pbLo","pbHi"}     ← {"type":"scanact","data":{"cap":[lo,hi],"n","floor","ch":[[hz,snr],…]}}
 * ★ A server without them (before b101) answers neither: no marks, and the scanner keeps its M1 probe.
 */
import type { KnownSignal } from '../utils/knownSignals.ts';

export type VoiceSide = 'L' | 'U';
export interface VoiceRow {
  id: number; band: string;
  /** The suppressed carrier — where a dial goes (Hz). */
  hz: number;
  /** The speech's edges (Hz). */
  lo: number; hi: number;
  sb: VoiceSide;
  /** The sideband was MEASURED (false = the band's convention: "LSB?"). */
  sure: boolean;
  /** 1 = FAST ("SSB Voice"), 2 = CONFIRMED. */
  st: 1 | 2;
  conf: number; snr: number;
  /** Heard in the last ~2 s. */
  on: boolean;
  /** Seconds since last / first heard. */
  ago: number; age: number;
}
export interface VoiceList {
  on: boolean; why: string; tier: 'A' | 'B'; binHz: number; cap: [number, number];
  v: VoiceRow[];
  /** When this list arrived (ms) — the readers drop it when the server falls quiet. */
  at: number;
}

/** The most rows kept (the server sends ≤ 240). */
export const VOICE_MAX = 240;
/** A list older than this (ms) is stale — the server re-sends on change, and at least the empty one. */
export const VOICE_STALE_MS = 30_000;
/** ★★ 12-21 a voice heard within this many seconds is still a place for the scanner to stop (a weak one breaks up). */
export const VOICE_RECENT_S = 8;
/** ★★★ 12-21 A LABEL STAYS this many seconds after its voice was last heard (Stuart: "the voice skimmer labels should also
 *  hang around a bit longer as they get removed too quickly then have to learn from scratch again"). The server keeps a
 *  voice and its sideband/confidence for minutes, but it is "on" only within 2 s of speech — and a label was drawn only
 *  while on, so every pause between overs wiped it and it came back as new. */
export const VOICE_LABEL_HOLD_S = 20;
/** True while a voice gets a label (heard now, or within VOICE_LABEL_HOLD_S) — also the readers' "what is drawn" key. */
export function voiceShown(r: { on: boolean; ago: number }): boolean { return r.on || r.ago <= VOICE_LABEL_HOLD_S; }

const num = (v: unknown, d = 0) => (typeof v === 'number' && Number.isFinite(v) ? v : d);

/** A `voices` message's data, checked. null = not one. */
export function parseVoices(d: unknown, now = Date.now()): VoiceList | null {
  if (!d || typeof d !== 'object') return null;
  const o = d as Record<string, unknown>;
  const cap = Array.isArray(o.cap) && o.cap.length === 2 ? [num(o.cap[0]), num(o.cap[1])] as [number, number] : [0, 0] as [number, number];
  const v: VoiceRow[] = [];
  for (const x of Array.isArray(o.v) ? o.v.slice(0, VOICE_MAX) : []) {
    if (!x || typeof x !== 'object') continue;
    const r = x as Record<string, unknown>;
    const hz = num(r.hz), lo = num(r.lo), hi = num(r.hi);
    if (!(hz > 0) || !(hi > lo) || hi - lo > 6000 || Math.abs(hz - (lo + hi) / 2) > 5000) continue;
    v.push({
      id: num(r.id), band: typeof r.band === 'string' ? r.band.slice(0, 6) : '', hz, lo, hi,
      sb: r.sb === 'U' ? 'U' : 'L', sure: r.sure === true, st: r.st === 2 ? 2 : 1,
      conf: Math.max(0, Math.min(99, Math.round(num(r.conf)))), snr: num(r.snr), on: r.on === true,
      ago: Math.max(0, num(r.ago)), age: Math.max(0, num(r.age)),
    });
  }
  return {
    on: o.on === true, why: typeof o.why === 'string' ? o.why.slice(0, 120) : '', tier: o.tier === 'B' ? 'B' : 'A',
    binHz: num(o.binHz), cap, v, at: now,
  };
}

/** ★★ THE LABEL (Stuart 11-30 "LABEL STAGES"): FAST "SSB Voice"; CONFIRMED "LSB Voice 87%" — "LSB? Voice 87%" while the
 *  sideband is the band's convention, not measured. The same words as the server's vibevoice::labelOf. */
export function voiceLabel(r: Pick<VoiceRow, 'st' | 'sb' | 'sure' | 'conf'>): string {
  if (r.st !== 2) return 'SSB Voice';
  return `${r.sb === 'U' ? 'USB' : 'LSB'}${r.sure ? '' : '?'} Voice ${r.conf}%`;
}
/** ★★★ 12-21 THE 500 Hz GRID (Stuart: "90-95% are on either the 1KHz or 500Hz mark"; the scanner stopped on 3737.170 and
 *  7101.640, labels tuned 3718.25 and 3779.94 — garbled). The skimmer reads the carrier from where the speech stops, and the
 *  weak low end of a voice goes unseen, so an LSB reading sits HIGH (those four: +170, +140, +250, −60 Hz; Stuart: 3718.25
 *  "is more likely 3718"). SSB_SKIM_BIAS_HZ comes off toward the carrier (down for LSB, up for USB, mirrored — no USB
 *  examples yet), then the NEAREST 500 Hz mark: the rare genuine …700 lands 200 Hz out, a nudge fixes it. */
export const SSB_GRID_HZ = 500;
export const SSB_SKIM_BIAS_HZ = 100;
/** ★ "When its quiet like tonight you tend to find most being on the 1KHz mark" (Stuart 12-21): a reading within this of a
 *  whole kHz IS that kHz; the …500 mark only when the reading is clearly nearer it (within 200 Hz). */
export const SSB_KHZ_PREFER_HZ = 300;
export function snapSsbCarrier(hz: number, sb: 'U' | 'L' = 'L'): number {
  const c = hz + (sb === 'U' ? SSB_SKIM_BIAS_HZ : -SSB_SKIM_BIAS_HZ);
  const k = Math.round(c / 1000) * 1000;
  return Math.abs(c - k) <= SSB_KHZ_PREFER_HZ ? k : Math.round(c / SSB_GRID_HZ) * SSB_GRID_HZ;
}
/** Where a tap tunes (and the scanner stops): the carrier on the 500 Hz grid (snapSsbCarrier), in the voice's own sideband. */
/** ★★★ 12-21 A VOICE'S CARRIER AND SIDEBAND = WHAT ITS RECENT READINGS SAY MOST OFTEN, not the latest reading.
 *  (Stuart: "keeps landing 500Hz out 3689.5 … should be 3690"; "the skimmer did falsly identify a signal as USB I think
 *  because of another very thin signal at the lower end of it".) The Air's own list for that voice, every 2 s for 60 s:
 *  carrier mostly 3689.9–3690.3 (→ 3690) but a stray 3689.73 (→ 3689.5, his landing), and 7 of 31 readings called it USB
 *  (carrier then ~3 kHz low at the column's other edge, 3686.6–3687.0).
 *  SIDEBAND: a vote over the last VOICE_SB_N readings; inside the 160/80/40 m ham bands LSB starts VOICE_LSB_LEAN ahead —
 *  a LEAN, not a rule (Stuart: "I do see the occasional USB signal in the 40/80m bands"): a real USB voice there wins
 *  after two readings. 60 m (USB by law) and everything else: no lean.
 *  CARRIER: each reading put on the winning sideband (a reading on the other one is moved from the column's other edge,
 *  ±VOICE_EDGE_HZ outside it — measured 300 Hz on the L readings), snapped to the grid, and the most frequent mark over
 *  the last VOICE_VOTE_N wins (a tie: the most recent). One reading per list ARRIVAL. On the capture: sideband right
 *  31/31 and carrier 31/31 (latest reading: 8 wrong). */
export const VOICE_VOTE_N = 9;
export const VOICE_SB_N = 30;
export const VOICE_LSB_LEAN = 2;
export const VOICE_EDGE_HZ = 300;
export const VOICE_VOTE_MAX_AGE_MS = 30_000;
const LSB_LEAN_BANDS = new Set(['160m', '80m', '40m']);
type VoiceReading = { id: number; hz: number; lo?: number; hi?: number; sb?: string; band?: string };
export class VoiceCarrierVote {
  private h = new Map<number, { at: number; r: { hz: number; lo: number; hi: number; sb: 'U' | 'L' }[]; band: string }>();
  private lastList = -1;
  /** Note one list (call with every list; repeats of the same `listAt` are ignored). */
  note(listAt: number, voices: ReadonlyArray<VoiceReading>): void {
    if (listAt === this.lastList) return;
    this.lastList = listAt;
    for (const v of voices) {
      if (!Number.isFinite(v.hz)) continue;
      const rd = { hz: v.hz, lo: Number.isFinite(v.lo) ? v.lo! : NaN, hi: Number.isFinite(v.hi) ? v.hi! : NaN, sb: (v.sb === 'U' ? 'U' : 'L') as 'U' | 'L' };
      const e = this.h.get(v.id);
      if (!e || listAt - e.at > VOICE_VOTE_MAX_AGE_MS) this.h.set(v.id, { at: listAt, r: [rd], band: v.band ?? '' });
      else { e.at = listAt; e.band = v.band ?? e.band; e.r.push(rd); if (e.r.length > VOICE_SB_N) e.r.shift(); }
    }
    for (const [id, e] of this.h) if (listAt - e.at > VOICE_VOTE_MAX_AGE_MS) this.h.delete(id);
  }
  /** The voice's sideband and carrier mark, or null when it has no readings (the caller uses the latest reading). */
  pick(id: number): { hz: number; sb: 'U' | 'L' } | null {
    const e = this.h.get(id);
    if (!e || !e.r.length) return null;
    let nL = LSB_LEAN_BANDS.has(e.band) ? VOICE_LSB_LEAN : 0, nU = 0;
    for (const r of e.r) r.sb === 'L' ? nL++ : nU++;
    const sb: 'U' | 'L' = nL >= nU ? 'L' : 'U';
    const marks: number[] = [];
    for (const r of e.r.slice(-VOICE_VOTE_N)) {
      let c = r.hz;
      if (r.sb !== sb) {
        const edge = sb === 'L' ? r.hi + VOICE_EDGE_HZ : r.lo - VOICE_EDGE_HZ;
        if (!Number.isFinite(edge)) continue;   // no edges sent: the reading cannot be moved, leave it out
        c = edge;
      }
      marks.push(snapSsbCarrier(c, sb));
    }
    if (!marks.length) return null;
    const n = new Map<number, number>();
    let best = marks[marks.length - 1], bestN = 0;
    for (let k = marks.length - 1; k >= 0; k--) {          // newest first: a tie goes to the most recent
      const c = (n.get(marks[k]) ?? 0) + 1; n.set(marks[k], c);
      if (c > bestN) { bestN = c; best = marks[k]; }
    }
    return { hz: best, sb };
  }
}

export function voiceTune(r: Pick<VoiceRow, 'hz' | 'sb'>): { frequency: number; mode: 'usb' | 'lsb' } {
  return { frequency: snapSsbCarrier(r.hz, r.sb === 'U' ? 'U' : 'L'), mode: r.sb === 'U' ? 'usb' : 'lsb' };
}
/** The marks' colour: a warm amber (speech) — apart from the labels' lilac, CW teal, RTTY olive and satellites' blue. */
export const VOICE_LABEL_COLOUR = '#ffb454';
/** …and a FAST one's (not yet confirmed): the same, dimmer. */
export const VOICE_FAST_COLOUR = 'rgba(255,180,84,0.6)';

/** ★★ THE WATERFALL MARKS: every voice heard now, at the middle of its speech with its span as the bar, labelled by stage;
 *  a tap tunes the carrier in its sideband. Sorted by hz (the label layer's contract). Not heard now = not marked. */
export function voiceMarks(list: VoiceList | null | undefined, now = Date.now()): KnownSignal[] {
  if (!list || !list.on || now - list.at > VOICE_STALE_MS) return [];
  const out: KnownSignal[] = [];
  const since = Math.max(0, (now - list.at) / 1000);
  for (const r of list.v) {
    if (!r.on && r.ago + since > VOICE_LABEL_HOLD_S) continue;   // ★★★ 12-21 a pause between overs keeps the label
    const t = voiceTune(r);
    out.push({
      hz: Math.round((r.lo + r.hi) / 2), lo: Math.round(r.lo), hi: Math.round(r.hi), label: voiceLabel(r), dec: '',
      dialHz: t.frequency, mode: t.mode, prio: 3, src: 'voice',
      voice: { sb: r.sb, sure: r.sure, st: r.st, conf: r.conf },
      alts: r.st === 2 ? [`${r.sb === 'U' ? 'USB' : 'LSB'}${r.sure ? '' : '?'} ${r.conf}%`, 'Voice'] : ['Voice'],
    });
  }
  return out.sort((a, b) => a.hz - b.hz);
}
/** True for a voice mark. */
export function isVoiceLabel(s: KnownSignal | null | undefined): boolean { return !!s && s.src === 'voice'; }
/** What a hover or a screen reader says for a mark. */
export function voiceLabelHint(s: KnownSignal): string {
  const v = s.voice;
  if (!v) return s.label;
  const side = v.sb === 'U' ? 'upper sideband' : 'lower sideband';
  return v.st === 2
    ? `Voice on ${side}${v.sure ? '' : ' (assumed)'}, ${v.conf} percent sure — ${(s.dialHz / 1e3).toFixed(2)} kHz. Tap to listen.`
    : `Speech heard at ${(s.dialHz / 1e3).toFixed(2)} kHz, still being confirmed. Tap to listen.`;
}

/** The subscription. `watch`: windows a scan needs searched besides the amateur segments (≤ 8, each ≤ 1 MHz). */
export function voiceSkimMsg(on: boolean, opts: { lo?: number; hi?: number; watch?: [number, number][] } = {}): Record<string, unknown> {
  const m: Record<string, unknown> = { type: 'voiceskim', on: on ? 1 : 0 };
  if (opts.lo != null && opts.hi != null && opts.hi > opts.lo) { m.lo = Math.round(opts.lo); m.hi = Math.round(opts.hi); }
  if (opts.watch?.length) m.watch = opts.watch.slice(0, 8).filter(([a, b]) => b > a && b - a <= 1e6).map(([a, b]) => [Math.round(a), Math.round(b)]);
  return m;
}

// ── THE SCANNER's CHANNEL CHECK ─────────────────────────────────────────────────────────────────────────────────────

export interface ScanAct {
  /** The capture the check covered (Hz). */
  cap: [number, number];
  /** Channels tested in that row. */
  n: number;
  floor: number;
  /** Active channels: dial Hz and how far over the floor (dB). */
  ch: { hz: number; snr: number }[];
  at: number;
}
export function scanWatchMsg(on: boolean, r?: { lo: number; hi: number; step: number; pbLo: number; pbHi: number }): Record<string, unknown> {
  if (!on || !r) return { type: 'scanwatch', on: 0 };
  return { type: 'scanwatch', on: 1, lo: Math.round(r.lo), hi: Math.round(r.hi), step: r.step, pbLo: Math.round(r.pbLo), pbHi: Math.round(r.pbHi) };
}
export function parseScanAct(d: unknown, now = Date.now()): ScanAct | null {
  if (!d || typeof d !== 'object') return null;
  const o = d as Record<string, unknown>;
  if (!Array.isArray(o.cap) || o.cap.length !== 2 || !Array.isArray(o.ch)) return null;
  const ch: ScanAct['ch'] = [];
  for (const x of o.ch.slice(0, 400)) if (Array.isArray(x) && x.length >= 2 && num(x[0]) > 0) ch.push({ hz: num(x[0]), snr: num(x[1]) });
  return { cap: [num(o.cap[0]), num(o.cap[1])], n: num(o.n), floor: num(o.floor), ch, at: now };
}
