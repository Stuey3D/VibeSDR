/**
 * nativeSpecSocket — the spectrum WebSocket, received natively (Android; iOS / iPad / Mac since 12-13). docs/NATIVE-SPECTRUM-ENGINE.md, stage 2.
 *
 * ★★★ WHY. React Native's WebSocket delivers every message ON the JS thread, so whenever JS was busy (React renders,
 *   GC, the DAB list's live text) spectrum frames reached the waterfall late and then in a burst — on the XCover the
 *   waterfall "renders smoothly then crawls for a bit" (Stuart, 2026-10-12). Here the socket is OkHttp
 *   (VibeSpecSocketModule.kt, handshake identical to RN's) and every message lands natively first: spectrum frames are
 *   decoded and fed to the waterfall engine at once, on the socket's own thread.
 * ★★ JS STILL GETS EVERY MESSAGE, IN ORDER — the meters' smoothing, the squelch baseline and the peak hold step once
 *   per frame, so nothing may be coalesced. The native side queues each message; JS drains the queue when it is free,
 *   exactly as RN's WebSocket delivered a backlog. A spectrum frame arrives ALREADY DECODED (onspec), so the client
 *   skips its own parse; text, gzip control and anything the client would count as a fault arrive as before
 *   (onmessage).
 * ★ The shape is RN's WebSocket — readyState, onopen/onmessage/onclose/onerror, send(), close() — and its event order:
 *   a failure is CLOSED → error → close(1006, message); the queue is drained BEFORE a close is delivered, so no
 *   message ever lands after its socket closed.
 */
import { NativeEventEmitter, NativeModules, Platform } from 'react-native';

type Drained =
  | { k: 0; text: string }
  | { k: 1; data: ArrayBuffer }
  | { k: 2; bins?: Float32Array; seq?: number; n?: number; freq: number; bytes: number; at: number; binHz?: number };   // ★ 12-17 seq = stashed bins (binsInto)   // ★ 12-17 bins absent unless wanted   // ★ binHz: V12 beta83 the span stamp (0 = none)

type Mod = {
  connect(id: number, url: string, headers: Record<string, string> | null, vibeServer: boolean): void;
  send(id: number, text: string): void;
  close(id: number, code: number, reason: string): void;
  destroy(id: number): void;
};

const mod = NativeModules.VibeSpecSocket as Mod | undefined;
const g = globalThis as unknown as {
  __vibeSpecSockDrain?: (id: number) => Drained[];
  __vibeSpecSockWantBins?: (id: number, want: boolean) => void;
  __vibeSpecSockBinsInto?: (id: number, seq: number, into: Float32Array) => boolean;
  __vibeSpecSockMirror?: (id: number, inFlight: boolean, centerHz: number, binBw: number, shared: boolean) => void;
  __vibeSpecSockCounts?: (id: number) => { frames: number; bytes: number; ms: number } | undefined;
  __vibeSpecSockGate?: (id: number, on: boolean) => void;
  __vibeSpecSockForwardSig?: (id: number, forward: boolean) => void;
  __vibeSpecSockLink?: (id: number, clear?: boolean) => NativeLinkStats | undefined;
  __vibeSpectrumCreate?: unknown;
};

/** ★ 12-17 the link's gap statistics, kept natively by ARRIVAL (spec_socket.h linkStats). */
export type NativeLinkStats = { lastAt: number; frames: number; med: number; stalls: number; n: number };

let emitter: NativeEventEmitter | null = null;
let nextId = 1;

/** ★ 12-17 native-everything: the engine's "look again" (bits: 1 texReady, 2 stamps, 4 dB window — av_playout_hook.h),
 *  iOS (VibeSpecSocket.mm) and Android (VibeSpecSocketModule.kt, 12-18). Returns an unsubscribe. Subscribing also keeps the module's events flowing. */
export function onEngineUi(cb: (bits: number) => void): () => void {
  // ★★★ 12-18 Android too (VibeSpecSocketModule.emitEngineUi, registered by spectrum_jsi.cpp nativeSetHooks)
  if ((Platform.OS !== 'ios' && Platform.OS !== 'android') || !mod) return () => {};
  if (!emitter) emitter = new NativeEventEmitter(NativeModules.VibeSpecSocket);
  const sub = emitter.addListener('vibeSpecSocket', (ev: { id: number; type: string; bits?: number }) => {
    if (ev.id === -1 && ev.type === 'engineUi') cb(ev.bits ?? 7);
  });
  return () => sub.remove();
}

/** True when the native socket can be used: Android, the module present, the engine library installed (its kill
 *  switch, debug.vibesdr.spectrumengine=0, leaves these globals absent → the JS WebSocket, as before). */
export function nativeSpecSocketAvailable(): boolean {
  if ((Platform.OS !== 'android' && Platform.OS !== 'ios') || !mod) return false;
  installSpectrumEngine();
  return !!g.__vibeSpecSockDrain && !!g.__vibeSpecSockMirror;
}

/** ★★★ The engine's and the sinks' JSI functions into this runtime, once. Android: VibePowerModule (its kill switch
 *  debug.vibesdr.spectrumengine=0). iOS / iPad / Mac (12-13, Stuart: "iOS needs a full native build like android"):
 *  modules/vibe-spectrum/VibeSpecSocket.mm. Anything missing → the globals stay absent → the JS path, as before. */
export function installSpectrumEngine(): void {
  if (g.__vibeSpecSockDrain && g.__vibeSpectrumCreate) return;
  const host = (Platform.OS === 'android' ? NativeModules.VibePowerModule
    : Platform.OS === 'ios' ? NativeModules.VibeSpecSocket : undefined) as { installSpectrumEngine?: () => boolean } | undefined;
  try { host?.installSpectrumEngine?.(); } catch { /* stays unavailable */ }
}

type Handler<E> = ((ev: E) => void) | null;

export class NativeSpecSocket {
  static CONNECTING = 0; static OPEN = 1; static CLOSING = 2; static CLOSED = 3;
  CONNECTING = 0; OPEN = 1; CLOSING = 2; CLOSED = 3;
  readyState = 0;
  binaryType = 'arraybuffer';
  onopen: Handler<unknown> = null;
  onmessage: Handler<{ data: string | ArrayBuffer }> = null;
  onclose: Handler<{ code: number; reason: string }> = null;
  onerror: Handler<{ message: string }> = null;
  /** A decoded spectrum frame (bins in SERVER order, frequency Hz, its size on the wire, when it ARRIVED — epoch ms). */
  /** ★ 12-17 `bins` is NULL when the client said it does not want them (setWantBins) — the frame still arrives, on time,
   *  with its bin count `n`; the engine had the bins natively. */
  onspec: ((bins: Float32Array | null, freq: number, wireBytes: number, arrivedAt: number, binHz: number, n: number) => void) | null = null;
  /** After each drained batch — the client re-mirrors its view state then. */
  ondrained: (() => void) | null = null;

  private readonly id = nextId++;
  private sub: { remove(): void } | null;
  private done = false;

  constructor(url: string, _protocols: undefined, opts: { headers?: Record<string, string> } | undefined, vibeServer: boolean) {
    if (!emitter) emitter = new NativeEventEmitter(NativeModules.VibeSpecSocket);
    this.sub = emitter.addListener('vibeSpecSocket', (ev: { id: number; type: string; code?: number; reason?: string; message?: string }) => {
      if (ev.id !== this.id) return;
      switch (ev.type) {
        case 'pending': this.drain(); break;
        case 'open':
          this.readyState = this.OPEN;
          this.applyNative();   // ★★★ 12-17 the sink exists now — anything said before it did was dropped
          this.onopen?.({});
          break;
        case 'closed':
          this.drain();
          this.readyState = this.CLOSED;
          this.onclose?.({ code: ev.code ?? 1000, reason: ev.reason ?? '' });
          this.finish();
          break;
        case 'failed':
          this.drain();
          this.readyState = this.CLOSED;
          this.onerror?.({ message: ev.message ?? '' });
          this.onclose?.({ code: 1006, reason: ev.message ?? '' });   // RN: CLOSE_ABNORMAL
          this.finish();
          break;
      }
    });
    mod!.connect(this.id, url, opts?.headers ?? null, vibeServer);
  }

  private drain() {
    if (this.done) return;
    const items = g.__vibeSpecSockDrain?.(this.id) ?? [];
    for (let i = 0; i < items.length; i++) {
      const it = items[i];
      if (it.k === 2) {
        let bins = it.bins ?? null;
        if (!bins && it.seq !== undefined && (it.n ?? 0) > 0) {
          // ★★★ 12-17 ONE array, reused — native copies the frame into it (a new one per frame was the GC's diet). The
          //   clients copy it straight into their own (this.bins.set), as they did the fresh one.
          if (this.binsBuf.length !== it.n) this.binsBuf = new Float32Array(it.n!);
          bins = g.__vibeSpecSockBinsInto?.(this.id, it.seq, this.binsBuf) ? this.binsBuf : null;
        }
        this.onspec?.(bins, it.freq, it.bytes, it.at, it.binHz ?? 0, it.n ?? bins?.length ?? 0);
      }
      else if (it.k === 1) this.onmessage?.({ data: it.data });
      else this.onmessage?.({ data: it.text });
    }
    if (items.length) this.ondrained?.();
  }

  /** ★★★ 12-17 POTATO: whether frames carry their bins (spec_socket.h setWantBins). Native is asked only on a change;
   *  an older binary without the call keeps sending them, as before. */
  private wantBins = true;
  private binsBuf: Float32Array = new Float32Array(0);
  setWantBins(want: boolean) {
    if (this.done || want === this.wantBins) return;
    this.wantBins = want;
    g.__vibeSpecSockWantBins?.(this.id, want);
  }

  /** ★★★ 12-17 FRAME GATING (spec_socket.h setGate): frames reach JS only when it has work with them; `sig` text stops
   *  reaching JS too (the meter reads it natively). Native is asked only on a change. False until told — as before. */
  private gated = false;
  setGate(on: boolean) {
    if (this.done || on === this.gated) return;
    if (!g.__vibeSpecSockGate || !g.__vibeSpecSockLink) return;   // an older binary: every frame, as before
    this.gated = on;
    g.__vibeSpecSockGate(this.id, on);
    g.__vibeSpecSockForwardSig?.(this.id, !on);
  }
  get isGated(): boolean { return this.gated && !this.done; }
  /** ★★★ 12-17 (7012's counter: 191 frames decoded natively in 20 s, the gate never ran) the native SINK is made by the
   *  module's connect — an async bridge call — so setGate / setWantBins said right after the constructor (as the clients
   *  do) reached a sink that did not exist yet and were silently dropped: every frame, its bins and every `sig` text still
   *  went to JS (700 / 701 = 699). Said again here, once the socket is open (the sink is created before the connection). */
  private applyNative() {
    if (this.done) return;
    if (!this.wantBins) g.__vibeSpecSockWantBins?.(this.id, false);
    if (this.gated) { g.__vibeSpecSockGate?.(this.id, true); g.__vibeSpecSockForwardSig?.(this.id, false); }
    const m = this.lastMirror;
    if (m) g.__vibeSpecSockMirror?.(this.id, m[0], m[1], m[2], m[3]);
  }
  /** The link's gap statistics by arrival (undefined once closed / on an older binary). */
  linkStats(): NativeLinkStats | undefined { return this.done ? undefined : g.__vibeSpecSockLink?.(this.id); }
  /** Forget the gap history (a legit rate change / reconnect is not a stall). */
  clearGaps() { if (!this.done) g.__vibeSpecSockLink?.(this.id, true); }

  /** The client's view state, for the native side's frame geometry (see _emitSpectrum). */
  private lastMirror: [boolean, number, number, boolean] | null = null;
  mirror(inFlight: boolean, centerHz: number, binBw: number, shared: boolean) {
    this.lastMirror = [inFlight, centerHz, binBw, shared];
    if (!this.done) g.__vibeSpecSockMirror?.(this.id, inFlight, centerHz, binBw, shared);
  }

  /** ★★ The link meter's counts since the last call, taken natively as frames ARRIVE — spectrum frames, binary
   *  bytes, and the milliseconds that covers. A JS count measures the JS thread (a rotation's 1-2 s freeze read as a
   *  starved link: SpecSocketSink::takeCounts). Undefined once closed. */
  takeCounts(): { frames: number; bytes: number; ms: number } | undefined {
    return this.done ? undefined : g.__vibeSpecSockCounts?.(this.id);
  }

  send(data: string) {
    if (this.readyState === this.CONNECTING) throw new Error('INVALID_STATE_ERR');   // as RN
    mod!.send(this.id, data);
  }

  close(code?: number, reason?: string) {
    if (this.readyState === this.CLOSING || this.readyState === this.CLOSED) return;
    this.readyState = this.CLOSING;
    mod!.close(this.id, typeof code === 'number' ? code : 1000, typeof reason === 'string' ? reason : '');
  }

  private finish() {
    if (this.done) return;
    this.done = true;
    this.sub?.remove(); this.sub = null;
    mod!.destroy(this.id);
  }
}

/** ★ 12-17 the native auto squelch queued a send (auto_squelch_hook.h) — drain it with __vibeSqlSendsDrain. iOS only. */
export function onSqlSend(cb: () => void): () => void {
  if ((Platform.OS !== 'ios' && Platform.OS !== 'android') || !mod) return () => {};   // ★★★ 12-18 Android too
  if (!emitter) emitter = new NativeEventEmitter(NativeModules.VibeSpecSocket);
  const sub = emitter.addListener('vibeSpecSocket', (ev: { id: number; type: string }) => {
    if (ev.id === -1 && ev.type === 'sqlSend') cb();
  });
  return () => sub.remove();
}
