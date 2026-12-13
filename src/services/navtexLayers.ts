/** The NAVTEX map's layer toggles — on their own so the AIR & SEA layer list (shippingMap.ts) can name them without pulling
 *  the whole of navtexWarn.ts into the web page's first visit (12-13: navtexWarn was 33.6 KB gz of it). navtexWarn re-exports it. */
export const NAV_LAYERS = [
  { id: 'stations', label: 'STATIONS', words: 'Show the stations received' },
  { id: 'warnings', label: 'WARNINGS', words: 'Show the navigational warnings' },
  { id: 'weather', label: 'WEATHER', words: 'Show the latest forecast for each sea area' },
];
