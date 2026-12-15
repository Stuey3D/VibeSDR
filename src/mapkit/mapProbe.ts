/**
 * mapProbe.ts — ★★ 12-15 THE NATIVE MAPS' COST COUNTERS (dev only). Off unless switched on: in a dev build, from the JS console
 *   globalThis.__mapProbe = true
 * and every minute the console gets one line per map: its renders, the chrome's renders, the GeoJSON sources' sends (per
 * source, with bytes), the stringify work, the pictures registered and the JS time in the feature builders. Off, every call
 * here is one boolean test. Release builds never switch it on (the flag is only read when __DEV__).
 *
 * The same counts, headless and repeatable: scripts/bench_native_maps_render.ts (the components on a fake clock) and
 * scripts/bench_native_maps.ts (the builders alone).
 * ★ Pure: no React Native import.
 */
declare const __DEV__: boolean | undefined;

interface Counts {
  renders: Record<string, number>;
  sends: Record<string, { n: number; bytes: number }>;
  stringify: number; strBytes: number;
  images: number;
  buildMs: Record<string, number>;
}
const fresh = (): Counts => ({ renders: {}, sends: {}, stringify: 0, strBytes: 0, images: 0, buildMs: {} });
let c = fresh();
let since = 0;

/** on only in a dev build with globalThis.__mapProbe set */
export function probeOn(): boolean {
  return typeof __DEV__ !== 'undefined' && !!__DEV__ && !!(globalThis as { __mapProbe?: unknown }).__mapProbe;
}
function tick(): void {
  const now = Date.now();
  if (!since) { since = now; return; }
  if (now - since < 60_000) return;
  const min = (now - since) / 60_000, r = (x: number) => Math.round(x / min);
  const sends = Object.entries(c.sends).sort((a, b) => b[1].bytes - a[1].bytes)
    .map(([k, s]) => `${k} ${r(s.n)}×/${(s.bytes / min / 1e6).toFixed(2)}MB`).join(', ');
  const renders = Object.entries(c.renders).map(([k, n]) => `${k} ${r(n)}`).join(', ');
  const ms = Object.entries(c.buildMs).map(([k, v]) => `${k} ${(v / min).toFixed(0)}ms`).join(', ');
  // eslint-disable-next-line no-console
  console.log(`[mapProbe] per min — renders: ${renders} | sends: ${sends || 'none'} | stringify ${r(c.stringify)} (${(c.strBytes / min / 1e6).toFixed(1)} MB) | pictures ${r(c.images)} | builders: ${ms || 'none'}`);
  c = fresh(); since = now;
}
/** a component rendered (the map, MapCardsHost, MapChrome …) */
export function probeRender(who: string): void { if (!probeOn()) return; c.renders[who] = (c.renders[who] ?? 0) + 1; tick(); }
/** a GeoJSON source's data string changed — it crosses to MapLibre */
export function probeSend(id: string, bytes: number): void { if (!probeOn()) return; const s = (c.sends[id] ??= { n: 0, bytes: 0 }); s.n++; s.bytes += bytes; tick(); }
/** a GeoJSON object stringified (once per object — nativemap/mlSource) */
export function probeStringify(bytes: number): void { if (!probeOn()) return; c.stringify++; c.strBytes += bytes; }
/** pictures registered with the map (each a rasterised SVG) */
export function probeImages(n: number): void { if (!probeOn()) return; c.images += n; }
/** time a feature builder: `const t = probeT0(); …; probeT1('ac', t)` */
export function probeT0(): number { return probeOn() ? Date.now() : 0; }
export function probeT1(what: string, t0: number): void { if (!t0 || !probeOn()) return; c.buildMs[what] = (c.buildMs[what] ?? 0) + (Date.now() - t0); }
