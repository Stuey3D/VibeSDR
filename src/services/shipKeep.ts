/** ★ How long the AIR & SEA map draws a stored ship (shippingMap.ts — the ships' own time rule, never the NAVTEX filter). On
 *  its own so airSeaViewer.ts (the landing's AIR & SEA button, in the web page's first visit) can read it without pulling all
 *  of shippingMap.ts in with it (12-13 page diet). shippingMap re-exports it. */
export const SHIP_KEEP_SEC = 6 * 3600;
