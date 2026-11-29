/**
 * lazy/mapChromeLazy.ts — b100 page diet (Stuart 11-29: a FernSDR-class first visit "so that poor internet connections and
 * low end devices can handle it"). The map window and its card system (mapChrome.ts — TrackView, the cards, their CSS) are
 * 179 KB of script, 49 KB of every first visit's gzip, and no radio's first screen shows a map. They are fetched the first
 * time a map opens; every map after that opens at once.
 *
 *  mapChromeNow()   the module if it is in, else null (a caller that must draw NOW)
 *  loadMapChrome()  fetch it (once; a dropped link may try again on the next call)
 *  whenMapChrome(f) f now if it is in, else after it lands — the opener's own call made again, so a map key pressed before
 *                   the chunk arrived still opens its map (never a dead key)
 */
import type * as MapChrome from '../mapChrome';

export type MapChromeModule = typeof MapChrome;
let mod: MapChromeModule | null = null;
let loading: Promise<MapChromeModule> | null = null;

export function mapChromeNow(): MapChromeModule | null { return mod; }
export function loadMapChrome(): Promise<MapChromeModule> {
  return loading ??= import('../mapChrome').then((m) => (mod = m), (e) => { loading = null; throw e; });
}
/** ★ A failed fetch says so once on the console and leaves the key working: the next press tries again. */
export function whenMapChrome(f: (m: MapChromeModule) => void): void {
  if (mod) { f(mod); return; }
  loadMapChrome().then(f, (e) => console.warn('the map did not load — press again to retry', e));
}
