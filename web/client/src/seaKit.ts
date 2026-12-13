/**
 * seaKit.ts — ★★ 12-13 web page diet (Stuart: "no point loading map code for a listener who just wants to listen to Radio
 * Caroline"; maps and gallery on demand, never preloaded while listening). The AIR & SEA map's maritime rules — the shipping
 * layers (shippingMap.ts), the DSC coast stations (dscCoast.ts), the NAVTEX hazard glyphs (navtexIcons.ts) and the sea
 * areas (seaAreas.ts) — fetched as ONE chunk the first time the map opens (main.ts asOpen, beside the map window's own
 * chunk) or a shipping fetch is made (navFetchAll). Everything in main.ts that uses them runs only after that: the map's
 * draw (asRender returns while it is not open), its options, its toggles and its polls. And what a ship LOOKS like on it
 * (tracks.ts: its icon, label, card, rows) — the reports themselves are read up front (trackWire.ts).
 */
export { shipLayersOf, shipLayersFor, shipToggle, shipLayersPresent, shipOn, storeSanitise, shipShips, shipItems, shipRows, shipStatus,
         dscPinsFromCalls, dscPinsFromGallery, dscPinsMerge, dscInRange, dscPinItems, dscPinRows, dscStatus, shipLegendHtml, windLegendRows,
         DSC_SHIP_EMPTY } from '../../../src/services/shippingMap';
export { coastSanitise, coastItems, coastRows, coastShipRows, coastStatus, coastShipIndex, COAST_EMPTY } from '../../../src/services/dscCoast';
export { NAV_HAZARD_COLOURS, NAV_HAZARDS, NAV_MARK_ROWS, navGlyphSvg, navMarkRowSvg } from '../../../src/services/navtexIcons';
export { seaCompose, seaAreasFor, seaAreasInView, seaPlaceMet, seaLegendHtml, seaAttribution } from '../../../src/services/seaAreas';
export { aisIcon, aisLabel, aisCard, aisRows, aisStatus, aisSafetyHtml, compass8 } from './tracks';
