/* mapbench/hook.cjs — preloaded by bench_native_maps_render.ts's runner (see that file). Node only, never in the app.
 *  · a FAKE CLOCK: Date.now, setTimeout/setInterval, requestAnimationFrame run on simulated time (__clock.advance(ms)),
 *    so a simulated minute takes a second and every run is the same;
 *  · module redirects: react-native, MapLibre RN, Skia, AsyncStorage and the basemap to the mocks beside this file
 *    (the MapLibre mock keeps the library's own per-render work — see mocks/maplibre.tsx); react to the repo's copy and
 *    react-test-renderer to RTR_DIR (it is not a dependency of the app). */
const Module = require('module');
const path = require('path');
const REPO = path.resolve(__dirname, '../..');
const NM = path.join(REPO, 'node_modules');
const M = path.join(__dirname, 'mocks');
const RTR = process.env.RTR_DIR ? path.join(process.env.RTR_DIR, 'node_modules') : null;

// ── the fake clock ──
let now = 1_765_800_000_000, seq = 0;
const timers = new Map();
const realNow = Date.now;
Date.now = () => now;
const add = (fn, ms, every, args) => { const id = ++seq; timers.set(id, { at: now + Math.max(0, ms | 0), fn, every, args }); return id; };
globalThis.setTimeout = (fn, ms, ...a) => add(fn, ms, 0, a);
globalThis.setInterval = (fn, ms, ...a) => add(fn, ms, Math.max(1, ms | 0), a);
globalThis.clearTimeout = globalThis.clearInterval = (id) => { timers.delete(id); };
globalThis.setImmediate = (fn, ...a) => add(fn, 0, 0, a);
globalThis.requestAnimationFrame = (fn) => add(() => fn(now), 16, 0, []);
globalThis.cancelAnimationFrame = (id) => { timers.delete(id); };
globalThis.__clock = {
  now: () => now,
  realNow,
  pending: () => timers.size,
  /** run every timer due within ms, in time order (a timer added while running fires if due) */
  advance(ms) {
    const end = now + ms;
    for (;;) {
      let nid = 0, nt = Infinity;
      for (const [id, t] of timers) if (t.at < nt || (t.at === nt && id < nid)) { nt = t.at; nid = id; }
      if (!nid || nt > end) break;
      now = Math.max(now, nt);
      const t = timers.get(nid);
      if (t.every) t.at = now + t.every; else timers.delete(nid);
      t.fn(...t.args);
    }
    now = end;
  },
};
globalThis.__DEV__ = false;
globalThis.IS_REACT_ACT_ENVIRONMENT = true;
globalThis.fetch = () => new Promise(() => {});   // never answers (the range / trail fetches)

// ── the redirects ──
const MAP = {
  'react-native': path.join(M, 'react-native.tsx'),
  '@maplibre/maplibre-react-native': path.join(M, 'maplibre.tsx'),
  '@shopify/react-native-skia': path.join(M, 'skia.ts'),
  '@react-native-async-storage/async-storage': path.join(M, 'asyncStorage.ts'),
};
const orig = Module._resolveFilename;
Module._resolveFilename = function (req, parent, ...rest) {
  if (MAP[req]) return MAP[req];
  if (req === 'react' || req.startsWith('react/')) return orig.call(this, path.join(NM, req), parent, ...rest);
  if (req === 'react-test-renderer' || req === 'react-is' || req === 'scheduler' || req.startsWith('scheduler/')) {
    if (!RTR) throw new Error('mapbench: set RTR_DIR to a folder with react-test-renderer@19.2.3 installed (see bench_native_maps_render.ts)');
    return orig.call(this, path.join(RTR, req), parent, ...rest);
  }
  if (req === './basemap' || /nativemap[\\/]basemap$/.test(req) || /nativemap[\\/]basemap\.ts$/.test(req)) return path.join(M, 'basemap.ts');
  if (/[\\/]iconRaster$/.test(req) || req === './iconRaster') return path.join(M, 'iconRaster.ts');
  return orig.call(this, req, parent, ...rest);
};
// React's dev build marks every render on the performance timeline (a million entries a scenario): not measured here
try { performance.mark = () => undefined; performance.measure = () => undefined; } catch { /* read-only: leave it */ }
// every GeoJSON FeatureCollection stringified (by the library's GeoJSONSource or by the app's own once-per-object cache) is
// counted on __mlProbe: calls, bytes, real ms
const realStringify = JSON.stringify;
JSON.stringify = function (v, ...a) {
  if (!v || v.type !== 'FeatureCollection' || !globalThis.__mlProbe) return realStringify.call(this, v, ...a);
  const t0 = Number(process.hrtime.bigint());
  const s = realStringify.call(this, v, ...a);
  const p = globalThis.__mlProbe; p.stringify++; p.strBytes += s.length; p.strMs += (Number(process.hrtime.bigint()) - t0) / 1e6;
  return s;
};
