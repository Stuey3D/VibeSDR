/* ══════════════════════════════════════════════════════════════════════════════════════════════
 * place-labels.mjs — THE PLACE-NAME HIERARCHY, defined once (beta98, Stuart 11-29).
 *
 * ★★★ WHY. Stuart, on the Pi 500's mesh map over Bristol: "Bristol needs to be in larger font here as it's the major
 *     city; the other places seem to be suburbs or satellite towns of Bristol. So large towns/cities get larger, more
 *     prominent font; villages and tiny towns get smaller. For instance Northampton at that zoom level would be larger
 *     and Moulton, Brixworth etc. would be smaller." Bristol (pop 430k, rank 3) was drawn at the same 9 px as
 *     Kingswood (rank 5): the style only ever lifted rank 0-2 and capitals, so every city under half a million wore a
 *     village's type.
 *
 * ★★ ONE TABLE, FIVE READERS. This is the definition; each reader takes it its own way —
 *    • web/mapkit/vibemap-style.json — the GPU map (web, app WebView, directory): scripts/gen-place-labels.mjs writes
 *      the place layers' expressions FROM this file, then sync-mapgl-assets.mjs copies the style to the app and the
 *      directory. Never hand-edit the place layers' size/colour/sort-key — run the generator.
 *    • web/mapkit/vibemap.js — the Leaflet/canvas fallback: PLACE_TIERS there is a copy, held equal by
 *      scripts/test-place-labels.mjs.
 *    • handheld-ui/src/map_render.h — the R36S's own renderer: its kPlaceTier table, also held equal by the test.
 *    • web/mapkit/tracklayer.js / adsblayer.js — item labels give way to the names of tier 0-2 (cities).
 *
 * ★★ THE TIER IS IMPORTANCE, FROM POPULATION. The tiles' `rank` is NE's scalerank for the basic pack (tier0/1 — Bristol
 *    8, Dover 7: a cartographer's selection order, not a size) and a population band for the detail pack (tier2,
 *    GeoNames: 0 = >5M, 1 = >1M, 2 = >500k, 3 = >100k, 4 = >50k, 5 = >20k, 6 = >10k, 7 = >5k). `pr` is that same
 *    population band written for the NE places too (gen-map-data.mjs neRank), so one rule serves both packs.
 *    `rank` still decides WHICH places a zoom shows (the filters are unchanged); `pr` decides how LOUD each one is.
 *    A tile without `pr` (an old pack) falls back to `rank` — never a missing label.
 *
 *     tier 0  CAPITAL / MEGACITY   national capital (kind 1) or > 5M      gold capital, else brightest, UPPERCASE z6+
 *     tier 1  MAJOR CITY           > 500k                                  bold, large
 *     tier 2  CITY                 > 100k   (Bristol, Northampton)         bold, grows to 14 px by z12
 *     tier 3  LARGE TOWN           > 50k                                   regular, 10-12 px
 *     tier 4  TOWN / SUBURB        > 10k    (Kingswood, Mangotsfield)      regular, 9 px, dimmer
 *     tier 5  VILLAGE              smaller  (Brixworth, Moulton)           regular, 8-9 px, dimmest
 *
 * ★ Sizes are BEFORE the style's vibesdr:textScale (1.2, applied by vibemapgl.js) — the GPU map draws 1.2× these.
 * ★ Zoom is MapLibre's (Leaflet's minus one). Every curve is monotone in zoom and in tier: a city never shrinks as you
 *   close in on it, and a suburb never outranks its city at any zoom (test-place-labels.mjs walks every pair).
 * ══════════════════════════════════════════════════════════════════════════════════════════════ */

/** The zoom stops every size curve shares (MapLibre zooms). */
export const ZOOMS = [4, 6, 8, 10, 12];

/** Per tier: size at each of ZOOMS, bold or not, text colour, halo width, dot radius. */
export const TIERS = [
  { name: 'capital', sizes: [11, 13, 16, 19, 22], bold: true,  colour: 'rgba(244,250,246,1)',    halo: 1.5, dot: 2.6 },
  { name: 'major',   sizes: [10, 11.5, 13.5, 15.5, 17], bold: true, colour: 'rgba(240,248,243,1)', halo: 1.4, dot: 2.4 },
  { name: 'city',    sizes: [9.5, 10.5, 12, 13.5, 14.5], bold: true, colour: 'rgba(232,246,236,0.97)', halo: 1.4, dot: 2.2 },
  { name: 'town',    sizes: [9, 9.5, 10, 11, 12], bold: false, colour: 'rgba(218,238,224,0.9)',  halo: 1.1, dot: 1.8 },
  { name: 'suburb',  sizes: [8.5, 9, 9, 9.5, 10], bold: false, colour: 'rgba(205,228,212,0.8)',  halo: 1,   dot: 1.5 },
  { name: 'village', sizes: [8, 8, 8.5, 8.5, 9], bold: false, colour: 'rgba(192,216,200,0.68)', halo: 1,   dot: 1.3 },
];
/** A national capital's own colour (the style's and vibemap.js's MAP_CAPITAL). */
export const CAPITAL_GOLD = '#f0c56a';
/** The halo every place name wears (the map's sea, deepened) — unchanged from before the hierarchy. */
export const HALO = '#123049';
/** Tiers 0..CITY_TIER are "cities": the names an item's label gives way to (tracklayer/adsblayer). */
export const CITY_TIER = 2;

/** pr (population band, 0 = biggest) -> tier, before the capital rule. */
export function tierOfBand(band) {
  if (band <= 0) return 0;
  if (band <= 2) return 1;
  if (band <= 3) return 2;
  if (band <= 4) return 3;
  if (band <= 6) return 4;
  return 5;
}
/** A place's tier from its tile properties ({ rank, kind, pr }) — the JS twin of the style's TIER expression. */
export function placeTier(p) {
  if ((p.kind ?? 0) === 1) return 0;
  return tierOfBand(p.pr ?? p.rank ?? 9);
}
/** Size (px, before textScale) of a tier at a MapLibre zoom: linear between stops, clamped at the ends. */
export function tierSize(tier, z) {
  const s = TIERS[tier].sizes;
  if (z <= ZOOMS[0]) return s[0];
  for (let i = 1; i < ZOOMS.length; i++) {
    if (z <= ZOOMS[i]) return s[i - 1] + (s[i] - s[i - 1]) * (z - ZOOMS[i - 1]) / (ZOOMS[i] - ZOOMS[i - 1]);
  }
  return s[s.length - 1];
}
/** Placement order key: lower is placed first (wins a collision). Tier first, then band, a capital ahead of all. */
export function sortKey(p) {
  const band = p.pr ?? p.rank ?? 9;
  return placeTier(p) * 100 + band * 10 + ((p.kind ?? 0) === 2 ? 0 : 5) - ((p.kind ?? 0) === 1 ? 1000 : 0);
}

/* ── The MapLibre expressions ───────────────────────────────────────────────────────────────── */
const KIND = ['coalesce', ['get', 'kind'], 0];
const BAND = ['coalesce', ['get', 'pr'], ['get', 'rank'], 9];
/** tier as an expression (0..5). */
export const TIER = ['case', ['==', KIND, 1], 0, ['step', BAND, 0, 1, 1, 3, 2, 4, 3, 5, 4, 7, 5]];
const byTier = (vals) => ['match', TIER, 0, vals[0], 1, vals[1], 2, vals[2], 3, vals[3], 4, vals[4], vals[5]];

export function textSize() {
  const out = ['interpolate', ['linear'], ['zoom']];
  ZOOMS.forEach((z, i) => out.push(z, byTier(TIERS.map((t) => t.sizes[i]))));
  return out;
}
export function textFont() {
  return ['case', ['<=', TIER, CITY_TIER], ['literal', ['JetBrains Mono Bold']], ['literal', ['JetBrains Mono Regular']]];
}
export function textColour() {
  return ['case', ['==', KIND, 1], CAPITAL_GOLD, byTier(TIERS.map((t) => t.colour))];
}
export function haloWidth() { return byTier(TIERS.map((t) => t.halo)); }
export function dotRadius() { return byTier(TIERS.map((t) => t.dot)); }
export function symbolSortKey() {
  return ['+', ['*', TIER, 100], ['*', BAND, 10], ['case', ['==', KIND, 2], 0, 5], ['case', ['==', KIND, 1], -1000, 0]];
}
/** Only tier 0 shouts (UPPERCASE, tracked out) — from z6, as before. */
export function textTransform() { return ['step', ['zoom'], 'none', 6, ['case', ['==', TIER, 0], 'uppercase', 'none']]; }
export function letterSpacing() {
  return ['step', ['zoom'], 0.02, 6, ['match', TIER, 0, 0.18, 1, 0.06, 2, 0.04, 0.02]];
}
/** ★ Cities take the spot ABOVE their dot first (an item marker on the city centre — Bristol's BS1 Repeater — sits on
 *  the dot, and its own label runs to the right); towns and villages keep the old right-hand first. One anchor list
 *  (text-variable-anchor is not data-driven), the offsets per tier through text-variable-anchor-offset. */
export function variableAnchorOffset() {
  return ['case', ['<=', TIER, CITY_TIER],
    ['literal', ['bottom', [0, -0.8], 'left', [0.6, 0], 'right', [-0.6, 0], 'top', [0, 0.8]]],
    ['literal', ['left', [0.55, 0], 'right', [-0.55, 0], 'top', [0, 0.55], 'bottom', [0, -0.55]]]];
}

/** ★ The 'major' profiles' filter (aviation, AIR & SEA, marine, the community map: "large cities however far you zoom in")
 *  — a national capital, or a city by POPULATION: > 500k (band <= 2) below z6, then every city > 100k (band <= 3). It was
 *  NE's scalerank <= 3, which without High Detail Maps dropped Bristol (scalerank 8) from the community map altogether.
 *  The z4-5 cut keeps the world view as sparse as before (528 tier0 / 748 tier1 candidates, was 544 / 556). */
export const MAJOR_BAND_LOW = 2, MAJOR_BAND = 3, MAJOR_ZOOM = 6;
export function majorFilter() {
  return ['any', ['==', KIND, 1], ['<=', BAND, MAJOR_BAND_LOW], ['all', ['>=', ['zoom'], MAJOR_ZOOM], ['<=', BAND, MAJOR_BAND]]];
}

/** ★★ ON THE AIRCRAFT AND SHIP MAPS THE AIRFIELDS AND PORTS STILL WIN. A bigger, bolder city name takes more room, and the
 *  place layers sit above the airports/ports in the style, so MapLibre placed them first: at z5 over England, Birmingham
 *  took BHX's spot, London took LTN and LGW, Glasgow GLA (the render comparison, 11-29). On these profiles the airport
 *  and port layers are lifted above the names (vibemapgl.js poiOverPlaces) — the airfield is the subject there; the
 *  city is how you find it. Every other map (spots, mesh, APRS, the directory) keeps the names first. */
export const POI_OVER_PLACES = ['aero', 'aero-plain', 'airsea', 'airsea-plain', 'marine'];
export const POI_LAYERS = ['ports', 'airports-4', 'airports-6', 'airports-7', 'airports-8'];
/** ★ …but a CAPITAL / megacity (tier 0) still wins over an airfield — London stays on the aviation map with LHR, LGW and
 *  LTN around it. Each place symbol layer is split: `<id>` draws tiers 1-5, `<id>-top` (above the lifted airports) draws
 *  tier 0. Their own filter clause rides in the layer's metadata (vibesdr:tierClause), so a 'major' profile's filter is
 *  ANDed with it (vibemapgl.js) rather than replacing it. */
export const TOP_SUFFIX = '-top';
export const TIER0 = ['==', TIER, 0];
export const NOT_TIER0 = ['!=', TIER, 0];

/** Write the hierarchy into one place SYMBOL layer (in place). Filters, zooms and the source are left alone. */
export function applyToSymbolLayer(l) {
  l.layout['text-font'] = textFont();
  l.layout['text-size'] = textSize();
  l.layout['symbol-sort-key'] = symbolSortKey();
  l.layout['text-transform'] = textTransform();
  l.layout['text-letter-spacing'] = letterSpacing();
  delete l.layout['text-variable-anchor'];
  delete l.layout['text-radial-offset'];
  l.layout['text-variable-anchor-offset'] = variableAnchorOffset();
  l.layout['text-justify'] = 'auto';
  l.paint['text-color'] = textColour();
  l.paint['text-halo-color'] = HALO;
  l.paint['text-halo-width'] = haloWidth();
  delete l.paint['text-opacity'];
  return l;
}
/** …and into one place DOT (circle) layer. */
export function applyToDotLayer(l) {
  l.paint['circle-radius'] = dotRadius();
  return l;
}
