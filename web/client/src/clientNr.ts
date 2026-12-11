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
/** ★★★ b103 (a TEF — Stuart 12-07: "server is tuning commands and plain audio, browser handle the rest"): STEREO_OK — two ears
 *  this client may NR LINKED (the server's VoiceNR::processLinked); AUTO_ASIDE — full quieting, Adaptive runs nothing;
 *  CLIENT_FX — plain audio: the listener's ELECTRIC NOTCH runs here too (vibe_nr_side.h). */
export const NR_FLAG_STEREO_OK = 32, NR_FLAG_AUTO_ASIDE = 64, NR_FLAG_CLIENT_FX = 128;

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
/** ★★★ b103 the whole plan for one frame — ONE RULE, TWO READERS (this + the Worker's cnrPlan in audio.ts): ELECTRIC NOTCH
 *  (only on plain audio, CLIENT_FX), NR on mono or LINKED on two ears (STEREO_OK; never where the server ran it, and not
 *  while Adaptive stands aside), the auto notch on mono only. */
export function clientNrPlan(side: NrSide | null, want: ClientNrWant, ch: number): { mains: boolean; stereo: boolean; nr: boolean; notch: boolean } {
  const none = { mains: false, stereo: false, nr: false, notch: false };
  if (!side) return none;
  const mono = (side.flags & NR_FLAG_MONO) !== 0;
  // ★★★ 12-09 an SDR's broadcast FM stereo (the page says so — want.wfm) is G's too: never a frame the server NR'd or notched
  const wfmTwo = !!want.wfm && (side.flags & (NR_FLAG_SERVER_NR | NR_FLAG_SERVER_NOTCH)) === 0;
  const stereo = !mono && ch === 2 && ((side.flags & NR_FLAG_STEREO_OK) !== 0 || wfmTwo);
  if (!mono && !stereo) return none;
  return {
    mains: !!want.mains && (side.flags & NR_FLAG_CLIENT_FX) !== 0,
    stereo,
    nr: want.nr && (side.flags & NR_FLAG_SERVER_NR) === 0 && !(want.auto && (side.flags & NR_FLAG_AUTO_ASIDE) !== 0),
    notch: want.notch && mono && (side.flags & NR_FLAG_SERVER_NOTCH) === 0,
  };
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
export interface ClientNrWant { nr: boolean; strength: number; auto: boolean; notch: boolean; /** ★★ b101 AGC New */ hiss?: boolean;
  /** ★★★ b103 ELECTRIC NOTCH on plain audio (a TEF) and its grid */ mains?: boolean; mainsHz?: number;
  /** ★★★ 12-09 G ON SDR FM: the PAGE knows it is on an SDR's broadcast FM (mode WFM, not a TEF) and runs G on its two ears —
   *  the server's frames stay exactly as before (an older APP's linked NR would turn FM stereo underwater) */
  wfm?: boolean }

/** The `nr` message with its `at` (the server ignores `at` where it does not apply — a locked range's own DSP). */
export function nrMsg(on: boolean, strength: number, auto: boolean | undefined, at: 'client' | 'server' | null): Record<string, unknown> {
  const m: Record<string, unknown> = { type: 'nr', on, strength };
  if (auto !== undefined) m.auto = auto;
  if (at) { m.at = at; m.stereo = 1; }   // ★★★ b103 the page runs two ears LINKED itself (an app's NR is mono: it never says so)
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
  /** In place on `l` (mono), or `l` + `r` (two ears, LINKED). true when it ran. */
  apply(l: Float32Array, side: NrSide | null, want: ClientNrWant, r: Float32Array | null = null): boolean {
    const plan = clientNrPlan(side, want, r ? 2 : 1);
    if (!side || (!plan.mains && !plan.nr && !plan.notch)) return false;
    const n = l.length, two = plan.stereo && !!r;
    const p = (this.ex.vnr_buffer as (h: number, n: number) => number)(this.h, two ? 2 * n : n);
    if (!p) return false;
    (this.ex.vnr_set as (...a: number[]) => void)(this.h, want.strength, want.auto ? 1 : 0, side.gainDb, side.carrierDb, side.snrDb, (side.flags & 1) || (want.wfm ? 1 : 0));
    const buf = () => new Float32Array(this.ex.memory.buffer, p, two ? 2 * n : n);
    buf().set(l); if (two) buf().set(r!, n);
    if (plan.mains) (this.ex.vnr_mains as (...a: number[]) => void)(this.h, n, two ? 1 : 0, want.mainsHz === 60 ? 60 : 50, 0);
    // ★★★ 12-09 FM STEREO: the SIDE NR in place of the linked NR (see audio.ts cnrApply — one rule, two readers)
    // ★★★ ONLY FM gets G (AM stereo / Binaural AM: kServerNotch → the LINKED NR); an SDR's FM −4 dB on G's curve (no
    //    kClientFx). ONE RULE, TWO READERS: audio.ts's Worker.
    /* ★★★ 12-11 TWO FM NRs (Stuart: "one for the audio only feed of a TEF and another for SDR where we control the demodulation
     *  and processing ourselves" — the TEF does its own processing first). The TEF keeps the 12-09 tuning (its figure as is).
     *  An SDR's sig.snr is the RF channel SNR, and FM's capture makes the audio far cleaner than that reads: on the Pi 500
     *  Radio 1 99.7 reads 7.8 dB and sounds good with NR off ("just a very slight crunch") — the old −4 put it at NR75 of 75.
     *  ★ CORRECTED the same evening: the 7.8 dB above was read while the Pi's AGC was still moving — settled, Radio 1 reads
     *  47 dB ("so should be 0"). Stuart's targets on the Pi: 98.8 (5 dB) NR75, Diverse FM 102.8 (8 dB) "around 50", Radio 1
     *  (47) and Heart (49) none. So an SDR's figure goes on G's scale as 2.5 + 3·SNR: ≤ 5 dB the whole slider, 8 dB ≈ NR50,
     *  10 dB ≈ NR25, 11 dB ≈ NR12, ≥ 12 dB none (G's big-signal fade).
     *  ★★ THEN THE METER ITSELF WAS FIXED (c9d3098fc): an SDR's WFM sig.snr is now the MPX 15–19 kHz gap noise against full
     *  deviation — the true C/N within ±0.5 dB from 9 to 25 dB, ~32 ceiling, zoom-proof. The old figure read the band's
     *  neighbours as the floor (~6–10 dB for any station on a busy band). Starting curve on the new scale, from FM theory
     *  until Stuart reads his four stations on it: 3.1 + 1.6·SNR — ≤ 9 dB the whole slider, ~14.5 dB ≈ NR50, ≥ ~19 dB none.
     *  ONE RULE, TWO READERS. */
    const fmTwo = two && (side.flags & NR_FLAG_SERVER_NOTCH) === 0, gSnr = (side.flags & NR_FLAG_CLIENT_FX) !== 0 ? side.snrDb : Math.min(60, Math.max(0, 3.1 + 1.6 * side.snrDb));
    this.sideLive = -1;
    if (fmTwo) { if (plan.nr) this.sideLive = (this.ex.vnr_side as (...a: number[]) => number)(this.h, n, want.strength, want.auto ? 1 : 0, gSnr); }
    else if (two) { if (plan.nr) (this.ex.vnr_process_linked as (h: number, n: number) => void)(this.h, n); }
    else (this.ex.vnr_process as (...a: number[]) => void)(this.h, n, plan.nr ? 1 : 0, plan.notch ? 1 : 0);
    const out = buf(); l.set(out.subarray(0, n)); if (two) r!.set(out.subarray(n, 2 * n));
    this.lastTwo = two;
    return true;
  }
  /** ★★★ 12-09 the side NR's level in use (as a strength) on the last two-ear frame — -1 before one ran */
  sideLive = -1;
  private lastTwo = false;
  live(): number { return this.lastTwo && this.sideLive >= 0 ? this.sideLive : (this.ex.vnr_live as (h: number) => number)(this.h); }
}
