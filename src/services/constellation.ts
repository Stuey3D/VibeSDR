/**
 * ★★ V12 beta98 THE CONSTELLATION + DECODER-HEALTH VIEW — the clients' half (server: vibe_constellation.h,
 * docs/v12/CONSTELLATION.md). Shared by the web client (web/client/src/constellationCard.ts) and the app
 * (src/components/ConstellationCard.tsx): one parser, one set of words, one drawing plan — the two clients draw the same.
 *
 * While the card is OPEN (and its box visible) the client sends {"type":"constellation","on":true,"points":N} on the decoder
 * socket; closed / hidden / the decoder gone → {"on":false}. The server then sends, ~4 times a second and to this socket
 * only, a binary frame:
 *    0 u8 0xC5 · 1 u8 version · 2 u8 clusters (2 | 4) · 3 u8 scale · 4 u16 BE n · 6 u16 BE JSON length · n × (i8 I, i8 Q) · JSON
 * The JSON is the decoder's health (what each stage holds); everything the card shows comes from it — the light NAMES too
 * ("lkn"), so no decoder knowledge lives in the clients (feedback: no hardcoded settings).
 */

export const CONSTELLATION_OP = 0xC5;
export const CONSTELLATION_VERSION = 1;
/** What a card asks for: 256 points a frame (≈ 3–4 kB/s while open); the server bounds it to 64–512. */
export const CONSTELLATION_POINTS = 256;
/** The decoders that send it (a satellite pick's or a hand-started one). */
export const CONSTELLATION_DECODERS = ['lrpt', 'fctlm', 'orbcomm'] as const;
export const constellationFor = (decoder: string | null | undefined): boolean =>
  !!decoder && (CONSTELLATION_DECODERS as readonly string[]).includes(decoder);
/** The subscribe / unsubscribe message (the decoder socket). */
export function constellationMsg(on: boolean, points = CONSTELLATION_POINTS): Record<string, unknown> {
  return on ? { type: 'constellation', on: true, points: Math.max(64, Math.min(512, Math.round(points))) } : { type: 'constellation', on: false };
}
/** The card's open / shut choice, remembered per viewer (default OPEN: it opens with the decoder). */
export const CONSTELLATION_OPEN_KEY = 'vibe.constOpen';

/** A stage light: 0 off, 1 trying (amber), 2 locked (green). */
export type LightState = 0 | 1 | 2;
export interface ConstLight { name: string; state: LightState }
export interface ConstHealth {
  dec: string; mod: string; sym: number | null;
  snr: number | null; snrPk: number | null; snrAvg: number | null; need: number | null;
  off: number | null; lock: number | null; ber: number | null; vm: number | null;
  /** the four lights in order, with the names the decoder gave them; a stage the decoder has not got is left out */
  lights: ConstLight[];
  /** per Reed–Solomon block: [good, failed] (LRPT 4 interleaved, FUNcube 2) */
  rsb: Array<[number, number]>;
  frames: number; failed: number;
  carriers: number | null; carrier: string;
  /** the last minute's per-second SNR (sent once a second; empty on the other frames) */
  hist: Array<number | null>;
}
export interface ConstFrame { clusters: 2 | 4; scale: number; pts: Int8Array; health: ConstHealth }

const fin = (v: unknown): number | null => (typeof v === 'number' && Number.isFinite(v) ? v : null);
const str = (v: unknown, n: number): string => (typeof v === 'string' ? v.replace(/[\u0000-\u001f]/g, '').slice(0, n) : '');

/** The health JSON (already parsed) → a ConstHealth, defensively: anything malformed reads as "not measured". */
export function parseConstHealth(j: unknown): ConstHealth {
  const o = (j && typeof j === 'object' ? j : {}) as Record<string, unknown>;
  const lk = Array.isArray(o.lk) ? o.lk : [];
  const names = str(o.lkn, 80).split(',');
  const lights: ConstLight[] = [];
  for (let i = 0; i < 4; i++) {
    const v = typeof lk[i] === 'number' ? (lk[i] as number) : -1;
    const name = (names[i] || '').trim().slice(0, 12);
    if (v < 0 || !name) continue;   // ★ a stage this decoder has not got: no light (never a dead one)
    lights.push({ name, state: (v >= 2 ? 2 : v >= 1 ? 1 : 0) as LightState });
  }
  const rsb: Array<[number, number]> = [];
  if (Array.isArray(o.rsb)) for (const b of o.rsb.slice(0, 4)) {
    if (Array.isArray(b) && typeof b[0] === 'number' && typeof b[1] === 'number') rsb.push([Math.max(0, b[0]), Math.max(0, b[1])]);
  }
  const hist: Array<number | null> = Array.isArray(o.hist) ? o.hist.slice(-60).map(fin) : [];
  return {
    dec: str(o.dec, 12), mod: str(o.mod, 12), sym: fin(o.sym),
    snr: fin(o.snr), snrPk: fin(o.snrPk), snrAvg: fin(o.snrAvg), need: fin(o.need),
    off: fin(o.off), lock: fin(o.lock), ber: fin(o.ber), vm: fin(o.vm),
    lights, rsb, frames: Math.max(0, fin(o.fr) ?? 0), failed: Math.max(0, fin(o.bad) ?? 0),
    carriers: fin(o.carriers), carrier: str(o.cn, 24), hist,
  };
}

/** A binary frame → points + health; null for anything else (another opcode, a short or inconsistent frame). */
export function parseConstFrame(buf: ArrayBuffer | Uint8Array): ConstFrame | null {
  const u8 = buf instanceof Uint8Array ? buf : new Uint8Array(buf);
  if (u8.length < 8 || u8[0] !== CONSTELLATION_OP || u8[1] !== CONSTELLATION_VERSION) return null;
  const clusters = u8[2] === 2 ? 2 : u8[2] === 4 ? 4 : 0;
  if (!clusters) return null;
  const scale = Math.max(1, u8[3]);
  const n = (u8[4] << 8) | u8[5], jl = (u8[6] << 8) | u8[7];
  if (n > 512 || u8.length !== 8 + n * 2 + jl) return null;
  const pts = new Int8Array(u8.buffer, u8.byteOffset + 8, n * 2).slice();
  let health: ConstHealth;
  try {
    const tail = u8.subarray(8 + n * 2);
    let txt = '';
    // ★ the health is ASCII; TextDecoder where it exists (browsers, Hermes ≥ RN 0.74), a plain copy otherwise
    if (typeof TextDecoder !== 'undefined') txt = new TextDecoder().decode(tail);
    else for (let i = 0; i < tail.length; i++) txt += String.fromCharCode(tail[i]);
    health = parseConstHealth(JSON.parse(txt));
  } catch { return null; }
  return { clusters, scale, pts, health };
}

/** ★ The app's frame bus: the DecoderClient's frames go straight to the card that is listening — never through the
 *  screen's React state (the SATELLITE box must not re-render 4 times a second for them). */
export class ConstBus {
  private subs = new Set<(f: ConstFrame) => void>();
  on(cb: (f: ConstFrame) => void): () => void { this.subs.add(cb); return () => { this.subs.delete(cb); }; }
  emit(f: ConstFrame) { for (const cb of this.subs) cb(f); }
  get listeners(): number { return this.subs.size; }
}
export const constellationBus = new ConstBus();

// ── Drawing: one plan, two canvases (web Canvas 2D, app Skia) ───────────────────────────────────────────────────────
/** The box spans ±kSpan × scale: a clean point (±scale) sits at ~45 % of the half-width — room for a smear to show. */
export const CONST_SPAN = 2.2;
/** How many frames the persistence keeps (the newest brightest): ~1.5 s at 4 a second. */
export const CONST_PERSIST = 6;

/** Points → pixel pairs (x, y, x, y …) in a `size` × `size` box (y up = Q up). Points past the edge are clamped to it. */
export function constPixels(pts: Int8Array, scale: number, size: number): Float32Array {
  const n = pts.length >> 1, out = new Float32Array(n * 2);
  const h = size / 2, k = h / (scale * CONST_SPAN);
  for (let i = 0; i < n; i++) {
    out[2 * i] = Math.max(0, Math.min(size - 1, h + pts[2 * i] * k));
    out[2 * i + 1] = Math.max(0, Math.min(size - 1, h - pts[2 * i + 1] * k));
  }
  return out;
}
/** Where the clusters SHOULD sit (the faint targets): 4 for QPSK / OQPSK, 2 for BPSK / ORBCOMM's steps. */
export function constTargets(clusters: 2 | 4, size: number): Array<[number, number]> {
  const h = size / 2, d = h / CONST_SPAN;
  return clusters === 4 ? [[h + d, h - d], [h - d, h - d], [h - d, h + d], [h + d, h + d]] : [[h + d, h], [h - d, h]];
}
/** How the points sit against the modulation's ideal — the server's clusterStats (vibe_constellation.h), here for the
 *  card's spoken label: each point folded onto the first cluster, evm = 10·log10(|centroid|² / spread); `balance` the
 *  smallest cluster's share × the count (1 = all equally full). */
export function constClusters(pts: Int8Array, clusters: 2 | 4): { evm: number; balance: number } {
  const n = pts.length >> 1;
  if (!n) return { evm: 0, balance: 0 };
  let sx = 0, sy = 0; const q = [0, 0, 0, 0];
  for (let k = 0; k < n; k++) {
    const i = pts[2 * k], v = pts[2 * k + 1];
    sx += Math.abs(i); sy += clusters === 4 ? Math.abs(v) : (i >= 0 ? v : -v);
    q[clusters === 4 ? (i >= 0 ? 0 : 1) + (v >= 0 ? 0 : 2) : (i >= 0 ? 0 : 1)]++;
  }
  const cI = sx / n, cQ = sy / n; let e = 0;
  for (let k = 0; k < n; k++) {
    const i = pts[2 * k], v = pts[2 * k + 1];
    const fi = Math.abs(i), fq = clusters === 4 ? Math.abs(v) : (i >= 0 ? v : -v);
    e += (fi - cI) ** 2 + (fq - cQ) ** 2;
  }
  return { evm: 10 * Math.log10(Math.max(1e-9, cI * cI + cQ * cQ) / Math.max(1e-9, e / n)), balance: (Math.min(...q.slice(0, clusters)) * clusters) / n };
}
/** The scatter in words (its spoken label): "four tight clusters" / "fat clusters" / "a smear". */
export function constShapeWords(pts: Int8Array, clusters: 2 | 4): string {
  const s = constClusters(pts, clusters), c = clusters === 4 ? 'four' : 'two';
  return s.evm >= 8 && s.balance > 0.5 ? `${c} tight clusters` : s.evm >= 4.5 ? `${c} fat clusters` : 'a smear, no clusters';
}
/** The persistence: the last CONST_PERSIST frames, oldest first, each with its opacity (newest 1, oldest ≈ 0.15). */
export class ConstPersist {
  private frames: Int8Array[] = [];
  push(pts: Int8Array) { this.frames.push(pts); if (this.frames.length > CONST_PERSIST) this.frames.shift(); }
  clear() { this.frames = []; }
  get length() { return this.frames.length; }
  layers(): Array<{ pts: Int8Array; alpha: number }> {
    const n = this.frames.length;
    return this.frames.map((pts, i) => ({ pts, alpha: n <= 1 ? 1 : 0.15 + 0.85 * (i / (n - 1)) ** 1.5 }));
  }
}
/** The SNR sparkline as an SVG path string ("M x y L …"), for Path2D (web) and Skia.Path.MakeFromSVGString (app). The
 *  range is fixed 0–20 dB, widened to hold what came, so a flat line reads as flat; null seconds break the line. */
export function sparkPath(hist: Array<number | null>, w: number, h: number): { d: string; lo: number; hi: number; needY: (v: number) => number } {
  let lo = 0, hi = 20;
  for (const v of hist) if (v != null) { lo = Math.min(lo, Math.floor(v)); hi = Math.max(hi, Math.ceil(v)); }
  const y = (v: number) => h - 1 - ((v - lo) / Math.max(1, hi - lo)) * (h - 2);
  const n = hist.length;
  let d = '', pen = false;
  for (let i = 0; i < n; i++) {
    const v = hist[i];
    if (v == null) { pen = false; continue; }
    const x = n <= 1 ? w - 1 : (i / (n - 1)) * (w - 1);
    d += `${pen ? 'L' : 'M'}${x.toFixed(1)} ${y(v).toFixed(1)}`;
    pen = true;
  }
  return { d, lo, hi, needY: y };
}

// ── The words ───────────────────────────────────────────────────────────────────────────────────────────────────────
const db = (v: number | null) => (v == null ? '—' : `${v >= 0 ? '' : '−'}${Math.abs(v).toFixed(1)}`);
/** "SNR 6.1 dB · peak 8.0 · avg 4.2 · needs ~4" */
export function constSnrText(h: ConstHealth): string {
  const p = [`SNR ${db(h.snr)} dB`];
  if (h.snrPk != null) p.push(`peak ${db(h.snrPk)}`);
  if (h.snrAvg != null) p.push(`avg ${db(h.snrAvg)}`);
  if (h.need != null) p.push(`needs ~${h.need.toFixed(0)}`);
  return p.join(' · ');
}
/** "OQPSK 72k · carrier −905 Hz · lock 0.86" / "SDPSK 4.8k · 137.4600 MHz · 2 carriers" */
export function constModeText(h: ConstHealth): string {
  const p: string[] = [];
  if (h.mod) p.push(h.sym != null ? `${h.mod} ${h.sym >= 10000 ? `${Math.round(h.sym / 1000)}k` : h.sym >= 1000 ? `${(h.sym / 1000).toFixed(1).replace(/\.0$/, '')}k` : Math.round(h.sym)}` : h.mod);
  if (h.carrier) p.push(h.carrier);
  if (h.off != null) p.push(`carrier ${h.off >= 0 ? '+' : '−'}${Math.abs(Math.round(h.off))} Hz`);
  if (h.lock != null) p.push(`lock ${h.lock.toFixed(2)}`);
  if (h.carriers != null && h.carriers > 1) p.push(`${h.carriers} carriers`);
  return p.join(' · ');
}
/** "Viterbi BER 3.1 % · RS 33/2 33/2 33/2 33/2" — the code's view; "" when the decoder has neither. */
export function constCodeText(h: ConstHealth): string {
  const p: string[] = [];
  if (h.ber != null) p.push(`Viterbi BER ${(h.ber * 100).toFixed(h.ber < 0.1 ? 1 : 0)} %`);
  if (h.rsb.length) p.push(`RS ${h.rsb.map(([g, f]) => `${g}/${f}`).join(' ')}`);
  return p.join(' · ');
}
/** "frames 29 good · 2 failed" ("packets" for ORBCOMM, whose check is per packet) */
export function constFramesText(h: ConstHealth): string {
  const w = h.dec === 'orbcomm' ? 'packets' : 'frames';
  return `${w} ${h.frames} good · ${h.failed} failed`;
}
/** What the picture says, in a few plain words — read from the lights and the signal, never guessed. */
export function constVerdict(h: ConstHealth): string {
  const L = (name: string) => h.lights.find((l) => l.name === name)?.state ?? -1;
  const demod = L('DEMOD'), sync = L('SYNC'), last = h.lights.length ? h.lights[h.lights.length - 1].state : -1;
  if (h.lights.length && h.lights.every((l) => l.state === 2)) return 'decoding cleanly';
  if (demod === 0 || (demod === -1 && sync <= 0)) {
    return h.snr != null && h.snr >= 1.5 ? 'a signal, carrier not locked — the points spin in a ring' : 'no signal — the points are noise';
  }
  if (sync === 0) return 'carrier locked, no frame sync yet';
  if (last === 1) return 'synced — some blocks pass, the frame does not (just too weak)';
  if (last === 0) return 'synced — frames failing the error check (too weak)';
  return 'locking…';
}
/** The card's ? text — what the picture is and how to read it. */
export const CONSTELLATION_HELP =
  'Each dot is one received symbol after the receiver has found the timing and the carrier — the points the decoder decides on. '
  + 'Clean reception gives tight clusters where the faint rings are (four for QPSK / OQPSK, two for BPSK and ORBCOMM); '
  + 'weak signal makes them fat until they touch; a carrier that is heard but not locked turns them into a ring; noise is a round smear. '
  + 'The lights show how far down the chain the signal gets: DEMOD (carrier and timing), VITERBI (the convolutional code — its channel bit-error rate), '
  + 'SYNC (frames found) and RS / CHECK (frames passing their error check). Amber = part of the way. '
  + 'It is only sent while this card is open.';

// ── The pass record (gallery) ───────────────────────────────────────────────────────────────────────────────────────
export interface PassSnap { why: 'peak' | 'mid'; t: number; snr: number | null; pts: Int8Array }
export interface PassRecord {
  dec: string; mod: string; clusters: 2 | 4; scale: number; t0: number; secs: number; need: number | null;
  /** per second: SNR dB (null none), the lights bitmask (1 demod · 2 Viterbi · 4 sync · 8 frames), good frames */
  snr: Array<number | null>; flags: number[]; frames: number[];
  snaps: PassSnap[]; verdict: string;
}
function unb64(s: string): Uint8Array {
  const A = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
  const out: number[] = [];
  let acc = 0, bits = 0;
  for (let i = 0; i < s.length; i++) {
    const v = A.indexOf(s[i]);
    if (v < 0) continue;
    acc = ((acc << 6) | v) & 0xffffff; bits += 6;
    if (bits >= 8) { bits -= 8; out.push((acc >> bits) & 0xff); }
  }
  return Uint8Array.from(out);
}
/** The record item's JSON (text or parsed) → a PassRecord; null for anything that is not one. Bounded (≤ 1800 s, ≤ 4 snaps). */
export function parsePassRecord(j: unknown): PassRecord | null {
  let o: any = j;
  if (typeof j === 'string') { try { o = JSON.parse(j); } catch { return null; } }
  if (!o || typeof o !== 'object' || o.v !== 1) return null;
  const clusters = o.clusters === 2 ? 2 : o.clusters === 4 ? 4 : 0;
  if (!clusters) return null;
  const a = unb64(str(o.snr, 4000)).slice(0, 1800), f = unb64(str(o.fl, 4000)).slice(0, 1800), r = unb64(str(o.fr, 4000)).slice(0, 1800);
  const snr: Array<number | null> = Array.from(a, (b) => { const s = b > 127 ? b - 256 : b; return s === -128 ? null : s / 2; });
  const snaps: PassSnap[] = [];
  if (Array.isArray(o.snaps)) for (const s of o.snaps.slice(0, 4)) {
    if (!s || typeof s !== 'object') continue;
    const p = unb64(str(s.pts, 1400));
    if (p.length < 2) continue;
    snaps.push({ why: s.why === 'mid' ? 'mid' : 'peak', t: fin(s.t) ?? 0, snr: fin(s.snr), pts: new Int8Array(p.buffer, 0, p.length & ~1).slice() });
  }
  return {
    dec: str(o.dec, 12), mod: str(o.mod, 12), clusters, scale: Math.max(1, fin(o.scale) ?? 45), t0: fin(o.t0) ?? 0,
    secs: snr.length, need: fin(o.need), snr, flags: Array.from(f), frames: Array.from(r), snaps, verdict: str(o.verdict, 160),
  };
}
/** A gallery item's pass record: the name of its record item ("hl"), validated like the outline's. "" = none. */
export function passRecordOfItem(it: { hl?: unknown }): string {
  return typeof it.hl === 'string' && /^[A-Za-z0-9._\-/ ]{1,160}$/.test(it.hl) && !it.hl.includes('..') ? it.hl : '';
}
/** The stage rows of the timeline: per light, the runs of seconds it held ([from, to) in seconds). */
export const PASS_STAGES: Array<{ bit: number; name: string }> = [
  { bit: 1, name: 'DEMOD' }, { bit: 2, name: 'VITERBI' }, { bit: 4, name: 'SYNC' }, { bit: 8, name: 'FRAMES' },
];
export function passRuns(flags: number[], bit: number): Array<[number, number]> {
  const out: Array<[number, number]> = [];
  let s = -1;
  for (let i = 0; i <= flags.length; i++) {
    const on = i < flags.length && (flags[i] & bit) !== 0;
    if (on && s < 0) s = i;
    if (!on && s >= 0) { out.push([s, i]); s = -1; }
  }
  return out;
}
/** "12 min 04 s · best 8.2 dB · 6 min at or above the +4 a decode needs · frames in 412 s" */
export function passSummaryText(r: PassRecord): string {
  const best = r.snr.reduce<number | null>((m, v) => (v != null && (m == null || v > m) ? v : m), null);
  const above = r.need != null ? r.snr.filter((v) => v != null && v >= (r.need as number)).length : 0;
  const withFrames = r.flags.filter((f) => f & 8).length;
  const p = [`${Math.floor(r.secs / 60)} min ${String(r.secs % 60).padStart(2, '0')} s`];
  if (best != null) p.push(`best ${db(best)} dB`);
  if (r.need != null) p.push(`${above} s at or above the +${r.need.toFixed(0)} a decode needs`);
  p.push(withFrames ? `frames in ${withFrames} s` : 'no frame decoded');
  return p.join(' · ');
}
export function passSnapCaption(s: PassSnap, r: PassRecord): string {
  const at = `${Math.floor(s.t / 60)}:${String(Math.round(s.t) % 60).padStart(2, '0')}`;
  return `${s.why === 'peak' ? 'at the best signal' : 'mid-pass'} · ${at} in · ${s.snr != null ? `${db(s.snr)} dB` : 'no reading'} · ${r.clusters === 4 ? '4' : '2'} clusters expected`;
}
