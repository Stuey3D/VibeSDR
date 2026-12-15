/* mapbench mock of nativemap/basemap: a small style (one fill, one symbol layer), no packs. */
import { useMemo } from 'react';
export const STYLE_SRC = { version: 8, sources: {}, layers: [{ id: 'land', type: 'fill' }, { id: 'places-a', type: 'symbol' }] };
export const BASE_ICONS: Record<string, { source: unknown; sdf: boolean }> = {
  'vs-airport': { source: { uri: 'a', scale: 2 }, sdf: true }, 'vs-heli': { source: { uri: 'h', scale: 2 }, sdf: true }, 'vs-port': { source: { uri: 'p', scale: 2 }, sdf: true },
};
export interface Urls { basic: string; relief: string | null; runways: string | null; glyphs: string }
export async function resolveUrls(): Promise<Urls> { return { basic: 'b', relief: null, runways: null, glyphs: 'g' }; }
export function useBasemapStyle(_profile: string, _onFail: (why: string) => void): { style: any; firstSymbol: string | undefined } {
  const style = useMemo(() => STYLE_SRC, []);
  return { style, firstSymbol: 'places-a' };
}
