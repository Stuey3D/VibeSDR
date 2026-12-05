/**
 * rnSvgRender.cjs — draws an SVG string through react-native-svg's OWN JavaScript, the way SvgXml does in the app: its xml
 * parse → SvgAst → Svg / G / Path … render() and every extract* (transforms, colours, props). react-native is stubbed (no
 * native views); the native components are their names. A string that would make SvgXml or an element throw in the app
 * throws here. ★ b101 (Mac Ha 12-05): the AIS ship's root `style="transform:rotate(45deg)"` threw in Svg.render — the KEY
 * closed the AIR & SEA map. Used by scripts/test_map_legend.ts.
 *   renderSvg(xml) → null when it draws, else the error's first line.
 */
const Module = require('module');
const path = require('path');
const NM = path.join(__dirname, '../../node_modules/');
const norm = require(require.resolve('@react-native/normalize-colors', { paths: [NM + 'react-native'] }));
const React = require(NM + 'react');
const flatten = (s) => Array.isArray(s) ? Object.assign({}, ...s.map(flatten)) : (s || {});
const rn = {
  processColor: (c) => { if (c == null || typeof c === 'number') return c; const n = norm(c); return n == null ? undefined : ((n << 24) | (n >>> 8)) >>> 0; },
  StyleSheet: { create: (x) => x, flatten, hairlineWidth: 1 },
  Platform: { OS: 'android', select: (o) => o.android ?? o.default },
  PanResponder: { create: () => ({ panHandlers: {} }) },
  Touchable: { Mixin: { touchableGetInitialState: () => ({}) } }, Animated: {},
  findNodeHandle: () => 1, NativeModules: {}, TurboModuleRegistry: { get: () => null, getEnforcing: () => ({}) },
  Image: { resolveAssetSource: (x) => x }, I18nManager: { isRTL: false },
};
const origLoad = Module._load;
let svgMods = null;
function load() {
  if (svgMods) return svgMods;
  Module._load = function (req) {
    if (req === 'react-native') return rn;
    if (req.startsWith('react-native/Libraries/Utilities/codegenNativeComponent')) return { __esModule: true, default: (name) => name };
    if (req.startsWith('react-native/')) return {};
    return origLoad.apply(this, arguments);
  };
  try { svgMods = require(NM + 'react-native-svg/lib/commonjs/xml.js'); } finally { Module._load = origLoad; }
  return svgMods;
}
function walk(el) {
  if (el == null || typeof el !== 'object') return;
  if (Array.isArray(el)) return el.forEach(walk);
  const { type, props } = el;
  if (typeof type === 'string' || type === React.Fragment) return walk(props.children);
  if (type && type.prototype && type.prototype.isReactComponent) {
    const p = { ...(type.defaultProps || {}), ...props }; const inst = new type(p); inst.props = p; return walk(inst.render());
  }
  if (typeof type === 'function') return walk(type(props));
  if (type && type.render) return walk(type.render(props, null));
  if (type && type.type) return walk(React.createElement(type.type, props));
}
function renderSvg(xml, size = 18, color = '#ffffff') {
  const { parse, SvgAst } = load();
  const origErr = console.error; console.error = (e) => { throw e instanceof Error ? e : new Error(String(e)); };   // a caught-and-logged error counts
  try { walk(React.createElement(SvgAst, { ast: parse(xml), override: { xml, width: size, height: size, color } })); return null; }
  catch (e) { return String((e && e.message) || e).split('\n')[0]; }
  finally { console.error = origErr; }
}
module.exports = { renderSvg };
