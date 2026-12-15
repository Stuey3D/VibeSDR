/**
 * mapTier.ts — ★★ THE NATIVE MAP's DEVICE TIER (the native maps — AIR & SEA, APRS, DSC, ISM, and 12-15 AMATEUR, CW, HFDL — src/components/nativemap). Under the hood only:
 * no setting, no words on screen except the honest "N of M on the map" when a tier draws fewer markers than it holds.
 *
 * From what the app already reads once per process (services/deviceClass.ts — RAM, model, Mac, Android's low-RAM flag,
 * and since this change the GPU's OpenGL ES version and the core count, both one cheap read), the same signals
 * Transparency effects (constants/transparency.ts) and HIGH-RESOLUTION TEXTURES (constants/assetDensity.ts) judge by:
 *
 *   high      a Mac, or ≥ 5.5 GB and ≥ 6 cores (or cores unknown)        5 Hz, 4 000 markers, long trails, 60 labels
 *   mid       more than 3.1 GB (LOW_MEMORY_BYTES)                         3 Hz, 2 000 markers, 40 labels
 *   low       3.1 GB or less, Android's low-RAM flag, an iPhone before A12 2 Hz, 800 markers, short trails, 20 labels,
 *                                                                         no glide, and NO waterfall drawer on the map
 *   fallback  an Android GPU without OpenGL ES 3 (MapLibre Native 13 needs it) — today's WebView map for the session
 *
 * Then ONE step down (never up, never to fallback) if the first seconds' frames say the device is struggling (frameVerdict).
 *
 * ★ Pure: no React Native import — Node runs the test straight from this file (scripts/test_native_airsea.ts).
 */
import { LOW_MEMORY_BYTES, isPreA12Model } from '../constants/transparency';

export type MapTier = 'high' | 'mid' | 'low' | 'fallback';

export interface MapTierSignals {
  os: 'ios' | 'android' | 'other';
  totalMemoryBytes: number | null;
  isLowRamDevice: boolean;
  isMac: boolean;
  modelId: string | null;
  /** Logical cores, or null when the getter is older than this change. */
  cores: number | null;
  /** Android: the GPU's OpenGL ES major version (reqGlEsVersion >> 16), or null when unknown. iOS: null (Metal). */
  glesMajor: number | null;
}

export interface TierParams {
  /** How often the map's sources are rebuilt from the live data (aircraft glide between at this rate). */
  hz: number;
  /** The most markers drawn (aircraft + items); the rest are counted ("N of M on the map") and stay in the lists. */
  maxMarkers: number;
  /** Points kept per aircraft trail (the selected one's is drawn). */
  trailPts: number;
  /** The most aircraft / item labels placed at once. */
  labels: number;
  /** Dead-reckoned glide between reports, label fades. Off = the position each report gives. */
  animate: boolean;
  /** The map's waterfall drawer is offered (MapChrome wf). */
  wfDrawer: boolean;
}

export const TIER_PARAMS: Record<Exclude<MapTier, 'fallback'>, TierParams> = {
  high: { hz: 5, maxMarkers: 4000, trailPts: 400, labels: 60, animate: true, wfDrawer: true },
  mid: { hz: 3, maxMarkers: 2000, trailPts: 200, labels: 40, animate: true, wfDrawer: true },
  low: { hz: 2, maxMarkers: 800, trailPts: 80, labels: 20, animate: false, wfDrawer: false },
};

const GB = 1024 ** 3;
export const HIGH_MEMORY_BYTES = 5.5 * GB;
export const HIGH_CORES = 6;

/** What the native deviceClass() getter handed back, checked — anything malformed decides nothing. */
export function tierSignalsOf(raw: unknown, os: string): MapTierSignals {
  const o = (raw && typeof raw === 'object' ? raw : {}) as Record<string, unknown>;
  const n = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) && v > 0 ? v : null);
  const gl = n(o.glEsVersion);
  return {
    os: os === 'ios' || os === 'android' ? os : 'other',
    totalMemoryBytes: n(o.totalMemoryBytes),
    isLowRamDevice: o.isLowRamDevice === true,
    isMac: o.isMac === true,
    modelId: typeof o.model === 'string' && o.model.trim() ? o.model.trim() : null,
    cores: n(o.cores),
    // ★ reqGlEsVersion packs the major in the top 16 bits (0x30002 = 3.2)
    glesMajor: gl != null ? Math.floor(gl / 65536) : null,
  };
}

/** ★★ THE DECISION. The first rule that fires wins; `why` is for the developer log, never shown. */
export function mapTier(s: MapTierSignals): { tier: MapTier; why: string } {
  if (s.os === 'android' && s.glesMajor != null && s.glesMajor < 3) return { tier: 'fallback', why: `OpenGL ES ${s.glesMajor}` };
  if (s.isMac) return { tier: 'high', why: 'Mac' };
  if (s.isLowRamDevice) return { tier: 'low', why: 'low-RAM device' };
  if (s.os === 'ios' && isPreA12Model(s.modelId)) return { tier: 'low', why: 'before A12' };
  const mem = s.totalMemoryBytes;
  if (mem == null) return { tier: 'mid', why: 'memory unknown' };
  if (mem <= LOW_MEMORY_BYTES) return { tier: 'low', why: '≤ 3.1 GB' };
  if (mem >= HIGH_MEMORY_BYTES && (s.cores == null || s.cores >= HIGH_CORES)) return { tier: 'high', why: '≥ 5.5 GB' };
  return { tier: 'mid', why: 'mid memory' };
}

/** One step down — the frame check's only move. Low stays low (the WebView is not a cure for a slow phone). */
export function stepDown(t: MapTier): MapTier {
  return t === 'high' ? 'mid' : t === 'mid' ? 'low' : t;
}

/** The numbers for a tier (fallback never draws natively; it reads as low for safety). */
export function tierParams(t: MapTier): TierParams {
  return TIER_PARAMS[t === 'fallback' ? 'low' : t];
}

/** ★ THE FIRST SECONDS' FRAMES: the JS thread's frame intervals (ms) while the map settles with its data. Struggling =
 *  more than a quarter of the frames late (over 2 frames at 60 Hz), or the median over 1.5 frames. Too few samples
 *  (under 30) decides nothing. */
export function frameVerdict(intervalsMs: readonly number[]): 'ok' | 'slow' | 'unknown' {
  const v = intervalsMs.filter((x) => Number.isFinite(x) && x > 0 && x < 2000);
  if (v.length < 30) return 'unknown';
  const late = v.filter((x) => x > 34).length / v.length;
  const med = v.slice().sort((a, b) => a - b)[Math.floor(v.length / 2)];
  return late > 0.25 || med > 25 ? 'slow' : 'ok';
}

/** ★★ "N of M on the map" — '' when everything held is drawn. Never silent, never in the lists (they keep everything). */
export function onMapWords(shown: number, total: number): string {
  if (!(total > shown) || shown < 0) return '';
  const n = (x: number) => Math.round(x).toLocaleString('en-GB');
  return `${n(shown)} of ${n(total)} on the map`;
}
