/**
 * nativemap — ★★ the native TRACK map's ONE door (MapOverlay reads it here, never the component directly). One map for
 * every track kind (AIR & SEA, APRS, DSC, ISM, and the legacy per-mode kinds — src/mapkit/trackKinds.ts), and (12-15) the
 * spot maps (AMATEUR / DIGI, CW — NativeSpotMap) and the HFDL map (NativeHfdlMap).
 *
 * ★★★ tvOS: the MapLibre pod is not linked into the TV app (react-native.config.js drops it when the pods are installed
 *     from tvos/), and the TV bundle is the same JavaScript — so the component is required LAZILY, and only off TV. On a
 *     TV, in tests and anywhere the native view is missing, `nativeTrackMap()` is null and the host keeps the WebView map.
 */
import { Platform } from 'react-native';
import { IS_TV } from '../../utils/tv';

type Mod = typeof import('./NativeTrackMap');
let mod: Mod | null | undefined;

/** The component module, or null when the native map cannot be used in this binary. */
export function nativeTrackMap(): Mod | null {
  if (mod !== undefined) return mod;
  mod = null;
  if (IS_TV || (Platform.OS !== 'ios' && Platform.OS !== 'android')) return mod;
  try {
    // ★ an older binary without the pod throws here (TurboModuleRegistry.getEnforcing) — caught: the WebView map
    mod = require('./NativeTrackMap') as Mod;
  } catch { mod = null; }
  return mod;
}
/* ★★★ 12-15 THE SPOT MAPS (AMATEUR / DIGI, CW) and THE HFDL MAP — their own doors, the same rule (lazy, never on TV). */
type SpotMod = typeof import('./NativeSpotMap');
type HfdlMod = typeof import('./NativeHfdlMap');
let spotMod: SpotMod | null | undefined, hfdlMod: HfdlMod | null | undefined;
export function nativeSpotMap(): SpotMod | null {
  if (spotMod !== undefined) return spotMod;
  spotMod = null;
  if (!nativeTrackMap()) return spotMod;
  try { spotMod = require('./NativeSpotMap') as SpotMod; } catch { spotMod = null; }
  return spotMod;
}
export function nativeHfdlMap(): HfdlMod | null {
  if (hfdlMod !== undefined) return hfdlMod;
  hfdlMod = null;
  if (!nativeTrackMap()) return hfdlMod;
  try { hfdlMod = require('./NativeHfdlMap') as HfdlMod; } catch { hfdlMod = null; }
  return hfdlMod;
}
/** ★ 12-14's name for the same door (the AIR & SEA map was the first kind drawn natively). */
export const nativeAirSea = nativeTrackMap;
export type { NativeTrackHandle, NativeAirSeaHandle, NativeCard } from './NativeTrackMap';
