/**
 * React Native autolinking overrides.
 *
 * ★ APPLE TV: @maplibre/maplibre-react-native (the native AIR & SEA map) has NO tvOS slice and there are no maps on
 *   Apple TV (src/utils/tv.ts). The tvOS pods are installed from tvos/ (tvos/Podfile, `platform :tvos`), so when
 *   autolinking runs from there the MapLibre pod is not linked at all. The JS side never requires the module on TV
 *   either (src/components/nativemap/index.ts checks IS_TV before its require).
 *   iOS (ios/) and Android link it as normal.
 */
const path = require('path');

const cwd = process.cwd();
const isTvosPods = process.env.VIBE_TVOS === '1' || path.basename(cwd) === 'tvos';

module.exports = {
  dependencies: isTvosPods
    ? { '@maplibre/maplibre-react-native': { platforms: { ios: null } } }
    : {},
};
