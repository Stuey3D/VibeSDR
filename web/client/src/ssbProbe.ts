/**
 * ssbProbe.ts — ★★★ 12-21 THE APP'S SSB EAR ON THE WEB PAGE. Stuart: web Binaural Tuning was "very hit or miss compared
 * to the app" (he switched it off) — the page only had the waterfall cue (±150-200 Hz, nothing within ~150 Hz of the dial),
 * never the estimator that hears the voice's harmonics. This runs THAT estimator: vibedsp/binaural.cpp + ssb_offset.cpp
 * compiled to WebAssembly (web/wasm/ssbprobe_wasm.cpp, BinauralTuning's probe path — the app's FAST estimator, its gates,
 * the median, a moved dial carried), in its OWN Worker, on a 48 kHz mono copy of what the listener hears that the decode
 * Worker posts straight to it (AudioPlayer.setSsbTap). Fetched only when Binaural Tuning is on in USB/LSB.
 * Measured: the same answers as the app's native engine on Stuart's mistuned 3622 clips, stretch for stretch.
 */
import type { AudioPlayer } from './audio';
import { noteFault } from '../../../src/services/faultLog';

/** The probe Worker. Plain JS in a blob (no imports): the compiled module is posted in. */
const PROBE_SRC = `
let ex = null, mem = null, h = 0, sb = 0, dial = 0, lastPost = 0;
const t0 = performance.now();
const wasi = { clock_time_get: (id, prec, out) => { new DataView(mem.buffer).setBigUint64(out, BigInt(Math.round((performance.now() - t0) * 1e6)), true); return 0; } };
function feed(x) {
  if (!ex || !sb || !(x instanceof Float32Array) || !x.length) return;
  const p = ex.sp_buffer(h, x.length);
  if (!p) return;
  new Float32Array(mem.buffer, p, x.length).set(x);
  ex.sp_feed(h, x.length, 48000);
  const now = performance.now();
  if (now - lastPost >= 200) { lastPost = now; const v = ex.sp_read(h); self.postMessage({ type: 'ans', hz: Number.isNaN(v) ? null : v, dial }); }
}
self.onmessage = (e) => {
  const d = e.data || {};
  if (d.type === 'wasm') {
    WebAssembly.instantiate(d.module, { wasi_snapshot_preview1: wasi }).then((inst) => {
      ex = inst.exports; mem = ex.memory; h = ex.sp_create(); ex.sp_set(h, sb, dial);
    }).catch((err) => self.postMessage({ type: 'fault', why: String(err && err.message || err) }));
  } else if (d.type === 'set') { sb = d.sb; dial = d.dial; if (ex) ex.sp_set(h, sb, dial); }
  else if (d.type === 'port' && d.port) { d.port.onmessage = (m) => feed(m.data); }
};`;

export class WebSsbProbe {
  private w: Worker | null = null;
  private loading = false;
  private sb = 0;
  private dial = NaN;
  /** The latest trusted answer as an ABSOLUTE carrier (the dial it was read at + the offset), NaN = none. */
  carrier = NaN;
  /** When it came (ms) — an answer older than STALE_MS is not used. */
  at = 0;
  static readonly STALE_MS = 2500;

  constructor(readonly player: AudioPlayer) {}

  /** sideband +1 USB, −1 LSB, 0 off; the dial in Hz. Cheap to call every frame: only a change is sent. */
  set(sideband: number, dialHz: number): void {
    if (sideband === this.sb && (sideband === 0 || dialHz === this.dial)) return;
    const was = this.sb;
    if (sideband !== was) this.carrier = NaN;
    this.sb = sideband; this.dial = dialHz;
    if (sideband !== 0) this.start();
    this.w?.postMessage({ type: 'set', sb: sideband, dial: dialHz });
    // ★ the audio copy only while it listens: on at off→on, off at on→off (a dial move keeps the same port)
    if (this.w && (was === 0) !== (sideband === 0)) this.player.setSsbTap(sideband !== 0 ? () => this.port() : null);
  }

  /** The voice's offset from the dial NOW (+ = above → tune up), or NaN. */
  offsetAt(dialHz: number, now: number = Date.now()): number {
    return Number.isFinite(this.carrier) && now - this.at <= WebSsbProbe.STALE_MS ? this.carrier - dialHz : NaN;
  }

  stop(): void {
    this.set(0, 0);
    this.player.setSsbTap(null);
    this.w?.terminate(); this.w = null; this.carrier = NaN;
  }

  private port(): MessagePort {
    const ch = new MessageChannel();
    this.w?.postMessage({ type: 'port', port: ch.port2 }, [ch.port2]);
    return ch.port1;
  }

  private start(): void {
    if (this.w || this.loading) return;
    this.loading = true;
    import('./generated/ssbProbeWasm').then(async (m) => {
      const simdProbe = new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 5, 1, 96, 0, 1, 123, 3, 2, 1, 0, 10, 10, 1, 8, 0, 65, 0, 253, 15, 253, 98, 11]);
      const b64 = WebAssembly.validate(simdProbe) ? m.SSBPROBE_WASM_SIMD : m.SSBPROBE_WASM_SCALAR;
      const mod = await WebAssembly.compile(Uint8Array.from(atob(b64), (c) => c.charCodeAt(0)));
      const url = URL.createObjectURL(new Blob([PROBE_SRC], { type: 'application/javascript' }));
      const w = new Worker(url);
      URL.revokeObjectURL(url);
      w.onmessage = (e: MessageEvent) => {
        const d = e.data || {};
        if (d.type === 'ans') {
          if (typeof d.hz === 'number' && Number.isFinite(d.hz)) { this.carrier = d.dial + d.hz; this.at = Date.now(); }
          else this.carrier = NaN;
        } else if (d.type === 'fault') noteFault('web-audio', 'ssbprobe', d.why);
      };
      w.postMessage({ type: 'wasm', module: mod });
      this.w = w;
      w.postMessage({ type: 'set', sb: this.sb, dial: this.dial });
      if (this.sb !== 0) this.player.setSsbTap(() => this.port());
    }).catch((e) => noteFault('web-audio', 'ssbprobe-load', e))
      .finally(() => { this.loading = false; });
  }
}
