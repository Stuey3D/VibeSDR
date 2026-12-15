/**
 * basemap.ts — ★★ the native maps' ONE basemap (12-15, out of NativeTrackMap.tsx so the spot and HFDL maps draw the same
 * land): the bundled packs' URLs (Android's APK assets, iOS's unpacked documents copy), the style, and the basemap's own
 * SDF icons (airports, heliports, ports — drawn at 2 px a point as the web registers them).
 */
import { useEffect, useMemo, useRef, useState } from 'react';
import { Image, NativeModules, Platform } from 'react-native';
import { ensureMapglPack, mapglDir, bundlePackUris } from '../../services/mapglPack';
import { prepareNativeStyle } from '../../mapkit/nativeMapStyle';

export const STYLE_SRC = require('../../../assets/mapgl/vibemap-style.json');
const at2x = (m: number) => ({ source: { uri: Image.resolveAssetSource(m).uri, scale: 2 }, sdf: true });
export const BASE_ICONS: Record<string, { source: unknown; sdf: boolean }> = {
  'vs-airport': at2x(require('../../../assets/mapgl/icons/vs-airport.png')),
  'vs-heli': at2x(require('../../../assets/mapgl/icons/vs-heli.png')),
  'vs-port': at2x(require('../../../assets/mapgl/icons/vs-port.png')),
};

export interface Urls { basic: string; relief: string | null; runways: string | null; glyphs: string }
export async function resolveUrls(): Promise<Urls> {
  if (Platform.OS === 'android') {
    const mod = NativeModules.VibePowerModule as { mapglBundleDir?: () => Promise<string> } | undefined;
    if (!mod?.mapglBundleDir) throw new Error('no map bundle');
    const abs = (await mod.mapglBundleDir()).replace(/\/+$/, '');
    return { basic: 'pmtiles://asset://mapgl/vibemap-basic.pmtiles', relief: 'pmtiles://asset://mapgl/vibemap-relief.pmtiles',
             runways: 'pmtiles://asset://mapgl/vibemap-runways.pmtiles', glyphs: 'file://' + abs + '/fonts/{fontstack}/{range}.pbf' };
  }
  await ensureMapglPack();
  const packs = bundlePackUris();
  const u = (n: string) => { const p = packs.get(n); if (!p) throw new Error('no pack ' + n); return 'pmtiles://' + (p.startsWith('file://') ? p : 'file://' + p); };
  const docs = mapglDir().uri.replace(/\/+$/, '');
  return { basic: u('vibemap-basic.pmtiles'), relief: u('vibemap-relief.pmtiles'), runways: u('vibemap-runways.pmtiles'), glyphs: docs + '/fonts/{fontstack}/{range}.pbf' };
}

/** The style for a profile, or null while the packs are found (onFail when they cannot be). */
export function useBasemapStyle(profile: string, onFail: (why: string) => void): { style: any; firstSymbol: string | undefined } {
  const [urls, setUrls] = useState<Urls | null>(null);
  const failRef = useRef(onFail); failRef.current = onFail;
  useEffect(() => { let live = true; resolveUrls().then((u) => { if (live) setUrls(u); }, (e) => failRef.current('pack: ' + String(e?.message ?? e))); return () => { live = false; }; }, []);
  const style = useMemo(() => {
    if (!urls) return null;
    try { return prepareNativeStyle(STYLE_SRC, { basicUrl: urls.basic, reliefUrl: urls.relief, runwaysUrl: urls.runways, glyphs: urls.glyphs, profile }); }
    catch (e: any) { failRef.current('style: ' + String(e?.message ?? e)); return null; }   // eslint-disable-line @typescript-eslint/no-explicit-any
  }, [urls, profile]);
  const firstSymbol = useMemo(() => (style ? (style.layers as any[]).find((l) => l.type === 'symbol')?.id : undefined), [style]);   // eslint-disable-line @typescript-eslint/no-explicit-any
  return { style, firstSymbol };
}
