/**
 * nativeMeter — the JS side of the NATIVE signal meter, squelch trackers and binaural (12-17, native-everything).
 *
 * ★★★ WHY (Stuart 12-17: "make EVERYTHING native in one big build … squelch binaural tuning and SNR meters are the main
 *   things to keep an eye on"): every spectrum frame used to wake JS to step the meters, the auto squelch and binaural.
 *   They now step natively on the spectrum socket's thread (android/app/src/main/cpp/spectrum/meter_core.*, auto_squelch*,
 *   binaural_tracker*) and are drawn on the GPU (modules/vibe-spectrum/VibeGpuMeters.mm). JS only PUSHES settings when
 *   the user changes something — each push sends only the keys that changed.
 * ★ Parity: every step is the JS's own, proven bit for bit on recorded frames (scripts/parity_meter_dump.ts,
 *   scripts/parity_trackers_dump.ts). Android keeps the JS path until its GPU renderer lands.
 */
import { Platform } from 'react-native';
import { installSpectrumEngine } from './nativeSpecSocket';

export type MeterCfg = Partial<{
  isLocal: boolean; isKiwi: boolean; isOwrx: boolean; icom: boolean; signalMode: 'snr' | 'smeter' | 'dbfs';
  visualGain: number; hwSquelch: number; kiwiSq: number; owrxSq: number; snrSq: number;
  sqlDragging: boolean; sqlAuto: boolean; sqlBAuto: boolean; autoMargin: number;
  abOn: boolean; abActiveB: boolean; squelchB: number; abOtherValid: boolean;
  abOtherFreq: number; abOtherMode: string; abOtherLo: number; abOtherHi: number;
  appActive: boolean; hwNrLevel: number; hwNrAuto: boolean; serverNrOn: boolean; hwClientNr: boolean; nrRouteClient: boolean;
  noBar: boolean; chanFreq: number; chanMode: string; chanLo: number; chanHi: number; sinkId: number;
}>;

export type MeterReadout = {
  barMap: 'level' | 'snr' | 'snrpk' | 'dbf'; cal: number; vg: number; floorEma: number; sqlN: number; sqlAutoOk: boolean;
  sqlVal: number; level: number;
  // ★ 12-17 for the watch and the scanner (frames reach JS while they run)
  peak?: number; nrLive?: number; snrDb?: number; snrShowDb?: number; levelDbm?: number; text?: string; active?: boolean;
};

const g = globalThis as unknown as {
  __vibeMeterConfig?: (o: MeterCfg & { reset?: boolean }) => void;
  __vibeMeterExternal?: (kind: string, a?: number, b?: number) => void;
  __vibeMeterRead?: () => MeterReadout | undefined;
  __vibeMeterStep?: (bins: Float32Array | null, centerHz: number, bwHz: number, binCount: number, trueCenterHz?: number, trueBwHz?: number) => boolean;
};

/** The native meter is compiled in and installed (iOS; the engine's JSI install ran). */
export function nativeMeterAvailable(): boolean {
  // ★ the engine's JSI is installed lazily (first waterfall / socket) — install it now, or a switch read at module load
  //   would see nothing for the whole run (blocking-synchronous install method, a no-op once done)
  const native = Platform.OS === 'ios' || Platform.OS === 'android';   // ★ 12-18 Android: the same meter core (spectrum_jsi.cpp)
  if (native && typeof g.__vibeMeterConfig !== 'function') installSpectrumEngine();
  return native && typeof g.__vibeMeterConfig === 'function' && typeof g.__vibeMeterRead === 'function';
}

let last: Record<string, unknown> = {};

/** Push the settings — only the keys whose value changed since the last push (NaN-safe). */
export function meterConfig(c: MeterCfg): void {
  const f = g.__vibeMeterConfig;
  if (!f) return;
  const out: Record<string, unknown> = {};
  let any = false;
  for (const k of Object.keys(c) as (keyof MeterCfg)[]) {
    const v = c[k];
    if (v === undefined) continue;
    if (Object.is(last[k], v)) continue;
    out[k] = v; last[k] = v; any = true;
  }
  if (any) f(out as MeterCfg);
}

/** A new connection: every smoothing state back to its mount value; then the full settings again. */
export function meterReset(c: MeterCfg): void {
  last = {};
  g.__vibeMeterConfig?.({ reset: true });
  meterConfig(c);
}

/** A level that arrives in JS (Kiwi / OWRX S-meter 'smeter', Icom 'icom', 'meterDb', 'vfoBLvl', 'clientNr', 'link', 'rate'). */
export function meterExternal(kind: string, a?: number, b?: number): void { g.__vibeMeterExternal?.(kind, a, b); }

/** What the squelch drags / scanner / watch read back (the old meterMapRef, meterCalRef, floorEmaRef, sqlNormRef …). */
export function meterRead(): MeterReadout | undefined { return g.__vibeMeterRead?.(); }

/** One JS-received frame (Kiwi / OpenWebRX — their spectrum arrives in JS). */
export function meterStep(bins: Float32Array | null, centerHz: number, bwHz: number, binCount: number, trueCenterHz?: number, trueBwHz?: number): boolean {
  return g.__vibeMeterStep?.(bins, centerHz, bwHz, binCount, trueCenterHz, trueBwHz) ?? false;
}

/** The published meter as MeterValues (ControlsBar's shape) — `null` while dark; `lastSeq` back = unchanged. */
export function meterBoard(lastSeq?: number): (Record<string, unknown> & { seq: number }) | number | null | undefined {
  return (g as unknown as { __vibeMeterBoard?: (s?: number) => (Record<string, unknown> & { seq: number }) | number | null })
    .__vibeMeterBoard?.(lastSeq);
}

// ── ★★★ 12-17 AUTO SQUELCH + BINAURAL natively (auto_squelch_hook.h, binaural_live.h) ─────────────────────────────────
export type SqlSend = { vfo: 'A' | 'B'; backend: 'vibe' | 'kiwi' | 'owrx' | 'icom' | 'ubersdr'; open: boolean; db: number };
const gx = g as unknown as {
  __vibeSqlSendsDrain?: () => SqlSend[];
  __vibeAutoSqlReset?: (v: 'A' | 'B') => void;
  __vibeBinauralConfig?: (o: Record<string, unknown>) => void;
  __vibeBinauralReset?: () => void;
  __vibeBinauralStereo?: (hint: number) => void;
};
/** The trackers' queued sends, oldest first (A: open → sqlApply(backend, null), else sqlApply(backend, db); B: setSquelchVfo). */
export function drainSqlSends(): SqlSend[] { return gx.__vibeSqlSendsDrain?.() ?? []; }
/** Auto switched ON: the tracker starts from the next sample, as SqlAutoTrack.reset / the A seed did. */
export function autoSqlReset(v: 'A' | 'B'): void { gx.__vibeAutoSqlReset?.(v); }

export type BinauralCfg = Partial<{ live: boolean; serverLive: boolean; serverIq: boolean; dabOn: boolean; mode: string;
  statusMode: string; dialHz: number; lo: number; hi: number }>;
let lastBin: Record<string, unknown> = {};
/** Binaural's per-frame inputs — only what changed. `live` false sends the centred, narrow position natively. */
export function binauralConfig(c: BinauralCfg): void {
  const f = gx.__vibeBinauralConfig;
  if (!f) return;
  const out: Record<string, unknown> = {};
  let any = false;
  for (const k of Object.keys(c) as (keyof BinauralCfg)[]) {
    const v = c[k];
    if (v === undefined || Object.is(lastBin[k], v)) continue;
    out[k] = v; lastBin[k] = v; any = true;
  }
  if (any) f(out);
}
export function binauralStereo(hint: number): void { gx.__vibeBinauralStereo?.(hint); }
export function binauralReset(): void { gx.__vibeBinauralReset?.(); }
