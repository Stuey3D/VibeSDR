/**
 * nativemap — ★★ the native AIR & SEA map's ONE door (MapOverlay reads it here, never the component directly).
 *
 * ★★★ tvOS: the MapLibre pod is not linked into the TV app (react-native.config.js drops it when the pods are installed
 *     from tvos/), and the TV bundle is the same JavaScript — so the component is required LAZILY, and only off TV. On a
 *     TV, in tests and anywhere the native view is missing, `nativeAirSea()` is null and the host keeps the WebView map.
 */
import { Platform } from 'react-native';
import { IS_TV } from '../../utils/tv';

type Mod = typeof import('./NativeAirSeaMap');
let mod: Mod | null | undefined;

/** The component module, or null when the native map cannot be used in this binary. */
export function nativeAirSea(): Mod | null {
  if (mod !== undefined) return mod;
  mod = null;
  if (IS_TV || (Platform.OS !== 'ios' && Platform.OS !== 'android')) return mod;
  try {
    // ★ an older binary without the pod throws here (TurboModuleRegistry.getEnforcing) — caught: the WebView map
    mod = require('./NativeAirSeaMap') as Mod;
  } catch { mod = null; }
  return mod;
}
export type { NativeAirSeaHandle, NativeCard } from './NativeAirSeaMap';
