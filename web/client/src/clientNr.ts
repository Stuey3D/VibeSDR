/**
 * clientNr.ts — ★★★ b101 the web client's own NR on a SHARED TUNER (vibe_nr_side.h, local_sdr_shim.cpp onAudioFxPerListener).
 *
 * On a shared dial the server sends the stream WITHOUT NR, and a socket opened with `nrside=1` gets every frame as FORMAT 6:
 * the AGC gain, AM carrier and channel SNR VoiceNR needs, in front of the Opus packet. The page runs VoiceNR (WebAssembly,
 * loaded the first time NR or the notch is switched on) in the audio Worker on what it decodes — ONLY on a frame that
 * carried those values (Stuart 12-02: blind NR left "a roar of noise between the passages" on Shannon VOLMET). While they
 * are not arriving (>1 s of audio without them), or the engine is not here, it says `"at":"server"` and the server runs
 * this listener's NR instead. The page is always its own server's build, so there is no capability sniffing.
 *
 * Pure (no DOM): scripts/test-web-client-nr.ts runs it under node. The audio Worker (audio.ts WORKER_SRC, a blob with no
 * imports) carries a hand-kept copy of parseNrFrame + the freshness rule — ONE RULE, TWO READERS: change both or neither.
 */

export const NR_SIDE_FORMAT = 6;
/** Audio arriving without values this long → the server's NR (vibe_nr_side.h kStaleMs). */
export const NR_STALE_MS = 1000;
export const NR_FLAG_BROADCAST = 1, NR_FLAG_MONO = 2, NR_FLAG_SERVER_NR = 4, NR_FLAG_SERVER_NOTCH = 8, NR_FLAG_SERVER_HISS = 16;

/** ★★ v2 (b101 12-04): hissDb / hissHz — AGC New's treble shelf for this frame (dB ≤ 0, 0 = none; corner Hz). 0 / 0 from a
 *  v1 server. */
export interface NrSide { gainDb: number; carrierDb: number; snrDb: number; flags: number; ver: number; hissDb: number; hissHz: number }

/** A format-6 frame → its values and the inner frame in the ordinary shape ([0] ch, [1] format, [2..5] rate, payload).
 *  null for anything else, or a frame too short to be one. */
export function parseNrFrame(buf: ArrayBuffer): { side: NrSide; inner: ArrayBuffer } | null {
  if (buf.byteLength < 8) return null;
  const u = new Uint8Array(buf);
  if (u[1] !== NR_SIDE_FORMAT) return null;
  const L = u[7];
  if (L < 8 || buf.byteLength < 8 + L) return null;
  const dv = new DataView(buf, 8, L);
  const q = (o: number, nanOk: boolean) => { const v = dv.getInt16(o, true); return nanOk && v === -32768 ? NaN : v / 100; };
  const side: NrSide = { gainDb: q(0, false), carrierDb: q(2, true), snrDb: q(4, true), flags: dv.getUint8(6), ver: dv.getUint8(7),
                         hissDb: L >= 12 ? Math.min(0, q(8, false)) : 0, hissHz: L >= 12 ? dv.getUint16(10, true) : 0 };
  const inner = new Uint8Array(6 + buf.byteLength - 8 - L);
  inner[0] = u[0]; inner[1] = u[6]; inner.set(u.subarray(2, 6), 2);
  inner.set(u.subarray(8 + L), 6);
  return { side, inner: inner.buffer };
}

/** ★★★ Run the client's NR on THIS frame? Only with its values, on mono content, and not where the server already did. */
export function clientShouldRunNr(side: NrSide | null): boolean {
  return !!side && (side.flags & NR_FLAG_MONO) !== 0 && (side.flags & NR_FLAG_SERVER_NR) === 0;
}
export function clientShouldRunNotch(side: NrSide | null): boolean {
  return !!side && (side.flags & NR_FLAG_MONO) !== 0 && (side.flags & NR_FLAG_SERVER_NOTCH) === 0;
}

/** ★★ b101 AGC NEW on this frame? The listener chose it, the server sent a shelf, and did not already apply it. Mono or
 *  stereo alike (AM stereo gets the same shelf on both channels). */
export function clientShouldRunHiss(side: NrSide | null, want: boolean): boolean {
  return want && !!side && side.hissDb < 0 && side.hissHz > 0 && (side.flags & NR_FLAG_SERVER_HISS) === 0;
}

/** ★★ b101 AGC NEW's shelf at a gain the server decided — a port of vibedsp::HissShelf (hiss_ease.h): RBJ high shelf,
 *  S = 1, transposed direct form II, coefficients per call, untouched + cleared at 0 dB. The audio Worker carries a
 *  hand-kept copy (hissDesign / hissRun) — ONE RULE, THREE READERS (C++, this, the Worker): change all or none. */
export function hissDesign(fs: number, cornerHz: number, gainDb: number): number[] {
  const A = Math.pow(10, gainDb / 40);
  const w0 = 2 * Math.PI * Math.min(cornerHz, 0.45 * fs) / fs;
  const cw = Math.cos(w0), sw = Math.sin(w0);
  const alpha = sw / 2 * Math.SQRT2;
  const sA = 2 * Math.sqrt(A) * alpha;
  const a0 = (A + 1) - (A - 1) * cw + sA;
  return [A * ((A + 1) + (A - 1) * cw + sA) / a0, -2 * A * ((A - 1) + (A + 1) * cw) / a0, A * ((A + 1) + (A - 1) * cw - sA) / a0,
          2 * ((A - 1) - (A + 1) * cw) / a0, ((A + 1) - (A - 1) * cw - sA) / a0];   // b0 b1 b2 a1 a2
}
export class HissShelf {
  private c: number[] = [1, 0, 0, 0, 0];
  private db = 0; private hz = 0;
  private z = [0, 0, 0, 0];   // L z1 z2, R z1 z2
  reset() { this.z.fill(0); this.db = 0; }
  /** In place on l (and r, when given). */
  apply(l: Float32Array, r: Float32Array | null, fs: number, gainDb: number, cornerHz: number) {
    if (!(gainDb < 0) || !(cornerHz > 0) || l.length === 0) { this.reset(); return; }
    if (gainDb !== this.db || cornerHz !== this.hz) { this.c = hissDesign(fs, cornerHz, gainDb); this.db = gainDb; this.hz = cornerHz; }
    this.run(l, 0);
    if (r) this.run(r, 2);
  }
  private run(p: Float32Array, o: number) {
    const [b0, b1, b2, a1, a2] = this.c;
    let z1 = this.z[o], z2 = this.z[o + 1];
    for (let i = 0; i < p.length; i++) {
      const x = p[i], y = b0 * x + z1;
      z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y;
      p[i] = y;
    }
    this.z[o] = Number.isFinite(z1) ? z1 : 0; this.z[o + 1] = Number.isFinite(z2) ? z2 : 0;
  }
}

/** Where this listener's NR runs: 'client' only while the engine is loaded AND the values are arriving. */
export class ClientNrMode {
  at: 'client' | 'server' = 'server';
  private lastSideAt = -Infinity;
  /** An audio frame arrived (with or without values). Returns true when `at` changed — the caller re-sends nr/notch. */
  frame(hasSide: boolean, engineReady: boolean, nowMs: number): boolean {
    if (hasSide) this.lastSideAt = nowMs;
    const want = engineReady && nowMs - this.lastSideAt <= NR_STALE_MS ? 'client' : 'server';
    if (want === this.at) return false;
    this.at = want;
    return true;
  }
}

/** What the listener chose (the Audio panel's NR slider / Adaptive / auto notch), as the Worker needs it. */
export interface ClientNrWant { nr: boolean; strength: number; auto: boolean; notch: boolean; /** ★★ b101 AGC New */ hiss?: boolean }

/** The `nr` message with its `at` (the server ignores `at` where it does not apply — a locked range's own DSP). */
export function nrMsg(on: boolean, strength: number, auto: boolean | undefined, at: 'client' | 'server' | null): Record<string, unknown> {
  const m: Record<string, unknown> = { type: 'nr', on, strength };
  if (auto !== undefined) m.auto = auto;
  if (at) m.at = at;
  return m;
}
export function notchMsg(on: boolean, at: 'client' | 'server' | null): Record<string, unknown> {
  return at ? { type: 'notch', on, at } : { type: 'notch', on };
}

/** ★★ The engine on the MAIN thread — the page's path where there is no AudioWorklet / WebCodecs (a plain-http LAN page:
 *  the WASM Opus decoder feeds _playPcm). The same exports, driven exactly as the Worker drives them (audio.ts cnrApply:
 *  notch → NR, the frame's values first). ONE RULE, TWO READERS. */
export class ClientNrEngine {
  private ex: Record<string, unknown> & { memory: WebAssembly.Memory };
  private h: number;
  constructor(inst: WebAssembly.Instance) {
    this.ex = inst.exports as never;
    const init = this.ex._initialize as (() => void) | undefined;
    if (init) init();
    this.h = (this.ex.vnr_create as (sr: number) => number)(48000);
  }
  static async create(mod: WebAssembly.Module): Promise<ClientNrEngine> {
    return new ClientNrEngine(await WebAssembly.instantiate(mod, {}));
  }
  /** In place on `l` (mono). true when it ran. */
  apply(l: Float32Array, side: NrSide | null, want: ClientNrWant): boolean {
    if (!side || !(side.flags & NR_FLAG_MONO)) return false;
    const doNr = want.nr && clientShouldRunNr(side), doNotch = want.notch && clientShouldRunNotch(side);
    if (!doNr && !doNotch) return false;
    const n = l.length;
    const p = (this.ex.vnr_buffer as (h: number, n: number) => number)(this.h, n);
    if (!p) return false;
    (this.ex.vnr_set as (...a: number[]) => void)(this.h, want.strength, want.auto ? 1 : 0, side.gainDb, side.carrierDb, side.snrDb, side.flags & 1);
    new Float32Array(this.ex.memory.buffer, p, n).set(l);
    (this.ex.vnr_process as (...a: number[]) => void)(this.h, n, doNr ? 1 : 0, doNotch ? 1 : 0);
    l.set(new Float32Array(this.ex.memory.buffer, p, n));
    return true;
  }
  live(): number { return (this.ex.vnr_live as (h: number) => number)(this.h); }
}
