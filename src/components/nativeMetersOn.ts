/**
 * ★★★ 12-17 ONE SWITCH FOR THE NATIVE METERS (native-everything): the native meter core is installed AND this binary has
 * the GPU meter views — iOS / iPadOS / the Mac app. Then the meter, auto squelch and binaural step natively per spectrum
 * frame and draw on the GPU; JS only pushes settings. Elsewhere (Android until its GPU renderer, an older binary) the JS
 * path runs exactly as before. Read once at start — it cannot change while the app runs.
 */
import { Platform, Settings } from 'react-native';
import { GPU_METERS_OK } from './native/GpuMeters';
import { nativeMeterAvailable } from '../services/nativeMeter';

/** ★ the fallback: vibesdr://dev/nativemeters?on=0 (useDeepLinks) — the JS path again from the next launch, no new build */
const switchedOff = (): boolean => {
  if (Platform.OS !== 'ios') return false;
  try { return !!Settings.get('VibeNativeMetersOff'); } catch { return false; }
};

export const NATIVE_METERS: boolean = !switchedOff() && GPU_METERS_OK && nativeMeterAvailable();
