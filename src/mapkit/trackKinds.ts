/**
 * trackKinds.ts — ★★★ 12-15 THE NATIVE TRACK MAP, ONE PER KIND (src/components/nativemap/NativeTrackMap.tsx). Every
 * MapOverlay "track" kind (the WebView page's shared track layer, web/mapkit/tracklayer.js) is drawn by the one native map;
 * what differs between them is what the page's own track-layer options say per KIND (MapOverlay buildHtml trkMake /
 * trkFitMake / acMake), read here into one table:
 *
 *   · the basemap profile (the page's GLVM profile: aero / marine / spots);
 *   · labelZoom / focusZoom (Leaflet's 256 px zooms there; MapLibre's are one less);
 *   · the clusters (cluster(): ISM gathers every node at 18 px, the rest by the item's _cl; clusterZoom 8;
 *     clusterAlways / yieldGroups ['m'] — the met labels);
 *   · the sea areas asked for by view (navtex / ais / airsea: trkView);
 *   · a selection holds the view (trkSelFit) — every kind whose camera is the shared auto fit;
 *   · ISM: a tap flies to the node and draws its ROUTE / HEARD BY lines (MESH_ROUTE_JS);
 *   · the aviation map (avdata): the ADS-B layer owns the camera and its MAP keys (RINGS · RANGE · LABELS).
 *
 * ★★★ AIR & SEA ('airsea') IS `legacy`: the native map draws it exactly as it did before this table existed (Stuart tested
 *     it all day 12-14) — no clusters, no yielding groups, no selection hold. Each new behaviour is gated on !legacy.
 * ★ Pure (no React Native): scripts/test_native_trackmaps.ts reads it in Node.
 */

export type TrackKind = 'ais' | 'aprs' | 'dsc' | 'ism' | 'navtex' | 'sondes' | 'avdata' | 'vormap' | 'airsea';
export const TRACK_KINDS: readonly TrackKind[] = ['ais', 'aprs', 'dsc', 'ism', 'navtex', 'sondes', 'avdata', 'vormap', 'airsea'];
export function isTrackKind(k: unknown): k is TrackKind { return typeof k === 'string' && (TRACK_KINDS as readonly string[]).includes(k); }

/** Leaflet zoom (the page's tracklayer options) → MapLibre zoom (512 px tiles: one less). */
export const glZoom = (leaflet: number): number => leaflet - 1;

export interface TrackKindCfg {
  kind: TrackKind;
  /** ★ Air & Sea as it was — every new behaviour below is off for it */
  legacy: boolean;
  /** the basemap profile the page opens on (trk.profile, when the screen gives one, wins) */
  profile: string;
  /** item names drawn from this MapLibre zoom (tracklayer labelZoom − 1) */
  labelZoomGL: number;
  /** a row chosen flies in to at least this MapLibre zoom (tracklayer focusZoom − 1) */
  focusZoomGL: number;
  /** the screen-space clusters and yielding groups (tracklayer clusterPass / yieldPass) */
  clusters: boolean;
  /** an item's cluster group ('' = never gathers) — the page's cluster() */
  clusterOf: (it: { _cl?: unknown }) => string;
  /** gathered below this MapLibre zoom (clusterZoom 8 − 1) */
  clusterZoomGL: number;
  /** how close (screen pt) two must be to gather */
  clusterPx: number;
  /** groups that gather at every zoom where their icons overlap */
  clusterAlways: readonly string[];
  /** groups whose icons give way to everything else (the weather pills) */
  yieldGroups: readonly string[];
  /** tell the host where the view is (trkView — the sea areas in it) */
  seaView: boolean;
  /** a selection pauses the auto fit until FIT or the selection is cleared (trkSelFit) */
  selHold: boolean;
  /** a tap on an item flies to it at focusZoom too (ISM) */
  focusOnSelect: boolean;
  /** the items' _rt: ROUTE / HEARD BY lines (ISM) */
  routes: boolean;
  /** the MAP card's aircraft keys (RINGS · RANGE · LABELS): the ADS-B layer owns the camera (avdata) */
  acKeys: boolean;
  /** ★★★ 12-15 SNAP (mapSnap.ts): the camera follows each new HFDL / DSC position — the maps that draw them (Air & Sea, the
   *  DSC box's map). The key only shows while the map has something SNAP can follow. */
  snap: boolean;
  /** MapChrome's scale bar in NM (the aviation / marine maps) — MapCardsHost's own rule, here for the tests */
  nm: boolean;
}

const PROFILE: Record<TrackKind, string> = {
  airsea: 'airsea', avdata: 'aero', vormap: 'aero', navtex: 'marine', ais: 'marine', dsc: 'marine', aprs: 'spots', ism: 'spots', sondes: 'spots',
};
/** tracklayer labelZoom / focusZoom per kind (Leaflet zooms; undefined = the layer's defaults 11 / 10) */
const LABEL_Z: Partial<Record<TrackKind, number>> = { ism: 6, navtex: 3, airsea: 3, sondes: 5, avdata: 5, vormap: 6 };
const FOCUS_Z: Partial<Record<TrackKind, number>> = { ism: 11, navtex: 6, airsea: 6, sondes: 9, avdata: 8 };

export function trackKindCfg(kind: TrackKind): TrackKindCfg {
  const legacy = kind === 'airsea';
  return {
    kind, legacy,
    profile: PROFILE[kind] ?? 'spots',
    labelZoomGL: glZoom(LABEL_Z[kind] ?? 11),
    focusZoomGL: glZoom(FOCUS_Z[kind] ?? 10),
    clusters: true,   // ★★★ 12-17 Air & Sea too (Stuart: "still no clustering happening in the app" — the web's Air & Sea clusters: main.ts asViewOpts cluster/clusterZoom 8); its other legacy gates stand
    clusterOf: kind === 'ism' ? () => 'i' : (it) => (it && it._cl ? String(it._cl) : ''),
    clusterZoomGL: glZoom(8),
    clusterPx: kind === 'ism' ? 18 : 30,
    clusterAlways: ['m'],
    yieldGroups: ['m'],
    seaView: kind === 'navtex' || kind === 'ais' || kind === 'airsea',
    selHold: !legacy && kind !== 'avdata',
    focusOnSelect: kind === 'ism',
    routes: kind === 'ism',
    acKeys: kind === 'avdata',
    snap: kind === 'airsea' || kind === 'dsc',
    nm: kind === 'airsea' || kind === 'avdata' || kind === 'vormap' || kind === 'ais' || kind === 'navtex' || kind === 'dsc',
  };
}
