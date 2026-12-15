/**
 * bench_native_maps.ts — ★★ 12-15 THE NATIVE MAPS' FEATURE BUILDERS, HEADLESS: what one tick of each costs the JS thread at
 * realistic loads (ms and MB allocated per tick, median of the runs), and what the send-only-changes signature (fcSig) costs
 * beside the JSON it saves. The components' own render costs: bench_native_maps_render.ts.
 *
 *   npx tsx scripts/bench_native_maps.ts
 *
 * ★ V8 here; Hermes on a phone is several times slower at the same work — read the ratios, not the absolute times.
 */
/* eslint-disable @typescript-eslint/no-explicit-any */
import v8 from 'v8';
import { ingestAircraft, aircraftFeatures, budget, itemFeatures, shapeFeatures, placeAcLabels, acWhere, acLabel, fcSig, type AcStore } from '../src/mapkit/airSeaFeatures';
import { SpotStore, FirstSeenMap, normSpot, spotPasses, spotFeatures, spotRowToData, meshFeatures, amClean, SHOW_ALL, type SpotFilter } from '../src/mapkit/spotFeatures';

const hr = () => Number(process.hrtime.bigint()) / 1e6;
const alloc = () => v8.getHeapStatistics().total_allocated_bytes;
function bench(name: string, n: number, fn: (i: number) => unknown): void {
  for (let i = 0; i < 3; i++) fn(i);   // warm
  const ms: number[] = [], mb: number[] = [];
  for (let i = 0; i < n; i++) { const a0 = alloc(), t0 = hr(); fn(i); ms.push(hr() - t0); mb.push((alloc() - a0) / 1e6); }
  const med = (x: number[]) => x.slice().sort((a, b) => a - b)[Math.floor(x.length / 2)];
  console.log(`${name.padEnd(58)} ${med(ms).toFixed(2).padStart(7)} ms  ${med(mb).toFixed(2).padStart(6)} MB  per tick`);
}

// ── Air & Sea: 500 aircraft ──
const T0 = 1_765_800_000_000;
const acItems = (t: number) => Array.from({ length: 500 }, (_, i) => {
  const hex = (0x400000 + i).toString(16), trk = (i * 37) % 360, sp = 0.0012 * (1 + (i % 5));
  const lat = 48 + (i % 25) * 0.4 + Math.cos(trk * Math.PI / 180) * sp * t / 1000, lon = -6 + Math.floor(i / 25) * 0.6 + Math.sin(trk * Math.PI / 180) * sp * t / 1000;
  return { key: `adsb:${hex}`, lat, lon, _adsb: { hex, flight: 'TST' + i, lat, lon, alt_baro: 3000 + (i * 97) % 38000, gs: 300, track: trk, seen_pos: 0.5, category: 'A3' } };
});
const store: AcStore = new Map();
const view = { lat: 52, lon: -1, zoom: 6, w: 1400, h: 900 };
bench('aircraft: ingest one report (500)', 40, (i) => ingestAircraft(store, acItems(i * 500), T0 + i * 500, 400));
const acs = [...store.values()];
bench('aircraft: budget + features (500, glide)', 40, (i) => aircraftFeatures(budget(acs, [], 4000, { selected: null, rx: { lat: 52, lon: -1 } }).ac, T0 + i * 200, { selected: null, animate: true, labelled: new Set() }));
let prev = new Set<string>();
bench('aircraft: label placement (500, 60 labels)', 40, (i) => {
  prev = placeAcLabels(view, acs.map((s) => { const w = acWhere(s, T0 + i * 200, true), l = acLabel(s.a); return { key: s.key, lat: w.lat, lon: w.lon, lines: [l.name, l.alt], sel: false, em: false }; }), { lat: 52, lon: -1 }, prev, 60);
});
const acFc = aircraftFeatures(acs, T0, { selected: null, animate: true, labelled: new Set() }).fc;
bench('aircraft: fcSig (500 points)', 40, () => fcSig(acFc, 180 / (512 * 64)));
bench('aircraft: JSON.stringify (what a send costs JS)', 40, () => JSON.stringify(acFc));

// ── 900 sea areas ──
const areas = Array.from({ length: 900 }, (_, i) => {
  const la = -60 + (i % 30) * 4, lo = -170 + Math.floor(i / 30) * 11, ring: number[][] = [];
  for (let k = 0; k < 40; k++) { const a = k / 40 * 2 * Math.PI; ring.push([la + 1.5 * Math.sin(a), lo + 4 * Math.cos(a)]); }
  return { key: `area:${i}`, lat: la, lon: lo, _ic: { html: '', w: 0, h: 0 }, _lb: '', _cd: '', _sh: { kind: 'area', rings: [ring], colour: '#3fa7ff' } } as any;
});
bench('sea areas: shapeFeatures (900 × 40 pts)', 20, () => shapeFeatures(areas, null, 4));
const sh = shapeFeatures(areas, null, 4);
bench('sea areas: fcSig fills + lines (the 12-14 keep-same)', 20, () => fcSig(sh.fills, 1e-6) + fcSig(sh.lines, 1e-6));
bench('sea areas: JSON.stringify fills + lines (one send)', 20, () => JSON.stringify(sh.fills).length + JSON.stringify(sh.lines).length);
bench('sea areas: itemFeatures (900)', 20, () => itemFeatures(areas, { selected: null, zoom: 4, view: null }));

// ── 10 000 spots, 300 mesh nodes ──
const GR = 'ABCDEFGHIJKLMNOPQR';
const sstore = new SpotStore(), seen = new FirstSeenMap();
for (let j = 0; j < 10_000; j++) {
  const g = GR[j % 18] + GR[Math.floor(j / 18) % 18] + ((j * 7) % 10) + ((j * 3) % 10);
  sstore.ingest(normSpot(spotRowToData({ time: Date.now() - j * 300, mode: ['FT8', 'FT4', 'WSPR', 'JS8'][j % 4], band: '20m', call: 'K' + j.toString(36).toUpperCase(), snr: -10, freqHz: 14_074_000, grid: g, country: 'US' }), false, { lat: 52, lon: -1 }));
}
const filt: SpotFilter = { cw: false, fams: ['FT8', 'FT4', 'WSPR', 'JS8'], mode: 'ALL', band: 'ALL', radio: '', age: 'ALL', bOff: new Set(), mOff: new Set(), scope: { mine: '', others: true, t0: 0 }, show: SHOW_ALL };
bench(`spots: the pass filter (${sstore.spots.length})`, 20, () => sstore.spots.filter((s) => spotPasses(s, filt, seen)));
const shown = sstore.spots.filter((s) => spotPasses(s, filt, seen));
bench(`spots: spotFeatures (${shown.length})`, 20, () => spotFeatures(shown, false, null));
const spFc = spotFeatures(shown, false, null);
bench(`spots: fcSig (${shown.length}) — dropped 12-15`, 20, () => fcSig(spFc as any, 1e-6));
bench(`spots: JSON.stringify (${shown.length}, one send)`, 20, () => JSON.stringify(spFc));
const am = amClean({ mesh: Array.from({ length: 300 }, (_, i) => ({ key: 'mesh:' + i, name: 'N' + i, lat: 50 + (i % 20) * 0.1, lon: -2 + Math.floor(i / 20) * 0.1, age: 30 })) });
bench('mesh: meshFeatures (300)', 40, () => meshFeatures(am.mesh, false, null));
