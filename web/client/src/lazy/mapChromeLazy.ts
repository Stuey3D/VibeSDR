/**
 * lazy/mapChromeLazy.ts — b100 page diet (Stuart 11-29: a FernSDR-class first visit "so that poor internet connections and
 * low end devices can handle it"). The map window and its card system (mapChrome.ts — TrackView, the cards, their CSS) are
 * 179 KB of script, 49 KB of every first visit's gzip, and no radio's first screen shows a map. They are fetched the first
 * time a map opens (lazyModule.ts); every map after that opens at once.
 */
import type * as MapChrome from '../mapChrome';
import { lazyModule } from './lazyModule';

export type MapChromeModule = typeof MapChrome;
const mc = lazyModule<MapChromeModule>(() => import('../mapChrome'), 'the map');
export const mapChromeNow = mc.now, loadMapChrome = mc.load, whenMapChrome = mc.when;
