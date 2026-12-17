/**
 * bench_native_maps_render.ts — ★★ 12-15 THE NATIVE MAPS' RENDER BENCH: the real map components (NativeTrackMap,
 * NativeSpotMap, NativeHfdlMap) mounted in react-test-renderer on a FAKE CLOCK, fed realistic loads for a simulated minute,
 * counting what they cost the JS thread and what would cross to MapLibre. Repeatable: the same numbers every run.
 *
 *   RTR_DIR=/path/with/react-test-renderer npx tsx --require ./scripts/mapbench/hook.cjs scripts/bench_native_maps_render.ts [scenario…]
 *   (react-test-renderer is not an app dependency:  mkdir -p $RTR_DIR && cd $RTR_DIR && echo '{}' > package.json &&
 *    npm i react-test-renderer@19.2.3 --legacy-peer-deps)
 *
 * What is real: the map components, every builder, React. What is mocked (scripts/mapbench/mocks): React Native's views,
 * Skia's rasteriser (counted), the basemap packs — and MapLibre RN's NATIVE side only: its JS (GeoJSONSource's memo +
 * JSON.stringify per render, Layer's useMemo([props]) + transformStyle) is kept, the native views become counters.
 *
 * Per scenario, per simulated minute (after 10 s to settle):
 *   map renders   the map component's renders (each re-renders every source and layer under it)
 *   stringify     GeoJSONSource's JSON.stringify(data) — calls, MB, real ms
 *   sends         a source's data string CHANGED (what really crosses to native and is re-parsed / re-tiled) — n, MB
 *   layer style   Layer's transformStyle re-runs;  layer cross: a layer's style object crossing to native (a new object);
 *                 layer apply: really different (native re-applies the style)
 *   JS ms         real milliseconds spent in the simulated minute (everything: builders, React, the library's JS)
 *   alloc MB      V8 total_allocated_bytes over the minute
 * The HOST is MapOverlay's way of rendering the map: `inline` = new callback / rx / scope objects every render (MapOverlay
 * before 12-15), `stable` = memoised (after). Unrelated host renders (the screen re-rendering for other reasons) are added
 * with `+host10` (10 a second).
 */
/* eslint-disable @typescript-eslint/no-explicit-any */
import React from 'react';
import v8 from 'v8';
// @ts-ignore — resolved by mapbench/hook.cjs from RTR_DIR
import TR from 'react-test-renderer';
import { newProbe, type Probe } from './mapbench/mocks/maplibre';
import NativeTrackMap from '../src/components/nativemap/NativeTrackMap';
import NativeSpotMap from '../src/components/nativemap/NativeSpotMap';
import NativeHfdlMap from '../src/components/nativemap/NativeHfdlMap';
import { TIER_PARAMS } from '../src/mapkit/mapTier';
import { parseAdsbMapPrefs } from '../src/services/adsbTypes';
import fs from 'fs';
import path from 'path';
import { AircraftDeltaStore } from '../src/services/aircraftDelta';
import { sharedSanitise, avCompose, avLayersOf } from '../src/services/aviationMap';

const clock = (globalThis as any).__clock as { advance: (ms: number) => void; now: () => number };
const act: (fn: () => void) => void = (TR as any).act;
const hr = () => Number(process.hrtime.bigint()) / 1e6;
let seed = 12345;
const rnd = () => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed / 0x7fffffff; };

// ── loads ──
const T0 = 1_765_800_000_000;
function aircraft(n: number, tAbs: number): any[] {
  const t = tAbs - T0;
  const out: any[] = [];
  for (let i = 0; i < n; i++) {
    const hex = (0x400000 + i).toString(16);
    const trk = (i * 37) % 360, sp = 0.0012 * (1 + (i % 5));   // deg per second
    const lat = 48 + (i % 25) * 0.4 + Math.cos(trk * Math.PI / 180) * sp * t / 1000, lon = -6 + Math.floor(i / 25) * 0.6 + Math.sin(trk * Math.PI / 180) * sp * t / 1000;
    out.push({ key: `adsb:${hex}`, lat, lon, _ic: { html: '', w: 0, h: 0 }, _lb: '', _cd: '', _rk: 1e12,
               _adsb: { hex, flight: 'TST' + i, lat, lon, alt_baro: 3000 + (i * 97) % 38000, gs: 250 + (i % 200), track: trk, seen_pos: 0.5, baro_rate: 0, category: 'A3' } });
  }
  return out;
}
/** ★ 12-16 the AIR & SEA map as it really runs: aircraft COME AND GO (a tenth of the keys new every minute), a third by HFDL with
 *  SNAP marks (_snap, a new latest every few seconds), and 20 ground stations — the 22-minute Hermes OOM (build 688). */
function aircraftChurn(n: number, tAbs: number): any[] {
  const t = tAbs - T0, gen = Math.floor(t / 6000);   // every 6 s a tenth of a minute later: n/10 keys a minute replaced
  const out: any[] = [];
  for (let j = 0; j < n; j++) {
    const i = j + gen * Math.max(1, Math.round(n / 100));
    const hex = (0x400000 + i).toString(16), hf = i % 3 === 0;
    const trk = (i * 37) % 360, sp = 0.0012 * (1 + (i % 5));
    const lat = 20 + (i % 50) * 0.8 + Math.cos(trk * Math.PI / 180) * sp * t / 1000, lon = -60 + (i % 97) * 1.2 + Math.sin(trk * Math.PI / 180) * sp * t / 1000;
    const fixT = tAbs - ((i * 7919) % 30_000);
    out.push({ key: `a:${hex}`, lat, lon, _ic: { html: "", w: 0, h: 0 }, _lb: "HF" + i, _cd: "<b>" + i + "</b>", _rk: 5e11 - i,
               _adsb: { hex, flight: "TST" + i, lat, lon, alt_baro: 3000 + (i * 97) % 38000, gs: 250 + (i % 200), track: trk, seen_pos: 0.5, baro_rate: 0, category: "A3" },
               ...(hf && !process.env.MB_NO_SNAP ? { _snap: { kind: "hfdl", t: fixT, cs: "HF" + i, via: "Station " + (i % 20), gs: { lat: 10 + (i % 20) * 3, lon: -40 + (i % 20) * 6 }, rgb: "255,166,87" } } : {}) });
  }
  for (let g = 0; g < 20; g++) out.push({ key: `g:${g}`, lat: 10 + g * 3, lon: -40 + g * 6, _ic: { html: "<svg></svg>", w: 20, h: 20 }, _lb: "HFDL Station " + g, _cd: "<b>gs</b>", _rk: 1e11 });
  return out;
}
function seaAreas(n: number): any[] {
  const out: any[] = [];
  for (let i = 0; i < n; i++) {
    const la = -60 + (i % 30) * 4, lo = -170 + Math.floor(i / 30) * 11, ring: number[][] = [];
    for (let k = 0; k < 40; k++) { const a = k / 40 * 2 * Math.PI; ring.push([la + 1.5 * Math.sin(a), lo + 4 * Math.cos(a)]); }
    out.push({ key: `area:${i}`, lat: la, lon: lo, _ic: { html: '', w: 0, h: 0 }, _lb: '', _cd: '<b>Area ' + i + '</b>', _rk: 0,
               _sh: { kind: 'area', rings: [ring], colour: '#3fa7ff', weight: 1.2, opacity: 0.6, fillOpacity: 0.05 } });
  }
  return out;
}
const GRIDS = 'ABCDEFGHIJKLMNOPQR';
function spotRows(n: number, t0: number, off = 0): any[] {
  const out: any[] = [], modes = ['FT8', 'FT4', 'WSPR', 'JS8'], bands = ['20m', '40m', '30m', '17m', '15m', '10m', '80m'];
  for (let i = 0; i < n; i++) {
    const j = i + off;
    const g = GRIDS[j % 18] + GRIDS[Math.floor(j / 18) % 18] + ((j * 7) % 10) + ((j * 3) % 10);
    out.push({ kind: 'digi', time: t0 - (n - i) * 300, mode: modes[j % 4], band: bands[j % 7], call: 'K' + j.toString(36).toUpperCase(), snr: -20 + (j % 30),
               freqHz: 14_074_000 + (j % 2500), grid: g, country: 'US' });
  }
  return out.reverse();   // newest first, as the screen holds them
}
function meshAm(n: number): any {
  const mesh = [];
  for (let i = 0; i < n; i++) mesh.push({ key: 'mesh:' + i, name: 'N' + i, net: i % 2 ? 'MeshCore' : 'Meshtastic', lat: 50 + (i % 20) * 0.1, lon: -2 + Math.floor(i / 20) * 0.1, age: 30 + i, live: i % 3 === 0, what: 'node' });
  return { mesh, beacons: [], live: '' };
}

// ── one scenario ──
interface Res { name: string; probe: Probe; jsMs: number; allocMB: number; mapComp: number }
type HostMode = 'inline' | 'stable';
async function run(name: string, mk: (host: HostMode) => { el: () => React.ReactElement; tick?: (tMs: number) => void; step?: (sim: number) => void; dataMs: number; zoom: number; select?: (p: Probe) => void }, host: HostMode, extraHz: number, bg = false): Promise<Res> {
  (globalThis as any).__mlProbe = newProbe();
  const sc = mk(host);
  let setTick: (x: number) => void = () => {};
  function Host() {
    const [, st] = React.useState(0);
    setTick = st;
    return sc.el();
  }
  let r: any;
  act(() => { r = TR.create(React.createElement(Host)); });
  await act(async () => { await Promise.resolve(); });
  for (let i = 0; i < 3; i++) await act(async () => { await Promise.resolve(); });   // the style (resolveUrls)
  const P = (): Probe => (globalThis as any).__mlProbe;
  // the map's size, then it loads, then the camera settles where the scenario looks
  act(() => { const v = r.root.findAll((n: any) => n.type === 'View' && typeof n.props.onLayout === 'function')[0]; v?.props.onLayout({ nativeEvent: { layout: { width: 1400, height: 900 } } }); });
  await act(async () => { P().mapProps?.onDidFinishLoadingMap?.(); await Promise.resolve(); await Promise.resolve(); });
  act(() => { P().mapProps?.onRegionDidChange?.({ nativeEvent: { center: [-1, 52], zoom: sc.zoom } }); });
  if (sc.select) act(() => sc.select!(P()));
  const step = 50;
  let nextData = 0, nextHost = 0, sim = 0;
  const simulate = (ms: number) => {
    const end = sim + ms;
    while (sim < end) {
      act(() => {
        clock.advance(step); sim += step;
        sc.step?.(sim);   // a camera event this step (its own render, as on the device)
        if (sim >= nextData) { nextData += sc.dataMs; sc.tick?.(clock.now()); setTick(sim); }
        else if (extraHz && sim >= nextHost) { setTick(-sim); }
        if (extraHz && sim >= nextHost) nextHost += 1000 / extraHz;
      });
    }
  };
  simulate(10_000); if (process.env.MB_DEBUG) console.log("warm", JSON.stringify(P().sends), P().imagesN, P().rasters);
  (globalThis as any).__mlProbe = Object.assign(newProbe(), { mapProps: P().mapProps });
  if (bg) act(() => (globalThis as any).__setAppState('background'));   // --bg: the measured minute with the app in the background
  (globalThis as any).__mapComp = 0;
  const a0 = v8.getHeapStatistics().total_allocated_bytes, t0 = hr();
  /* ★ 12-16 MB_LEAK_MIN=n (run with node --expose-gc): n simulated minutes, the heap LEFT after a full GC each minute —
   *  the Mac app died of a Hermes OOM after 22 min on the AIR & SEA map (build 688): what grows without bound? */
  const leakMin = Number(process.env.MB_LEAK_MIN) || 0;
  if (leakMin) {
    const gc = (globalThis as any).gc as (() => void) | undefined;
    const used = () => { gc?.(); gc?.(); return v8.getHeapStatistics().used_heap_size / 1e6; };
    const base = used(), row: string[] = [];
    for (let m = 1; m <= leakMin; m++) { simulate(60_000); row.push(`${m}:${used().toFixed(0)}`); }
    console.log(`   heap MB after GC (base ${base.toFixed(0)}${gc ? '' : ', NO gc — run with --expose-gc'}): ${row.join(' ')}`);
  } else
  simulate(60_000);
  if (process.env.MB_WHY) console.log("WHY", JSON.stringify((globalThis as any).__why));
  const jsMs = hr() - t0, allocMB = (v8.getHeapStatistics().total_allocated_bytes - a0) / 1e6;
  const probe = P();
  if (bg) act(() => (globalThis as any).__setAppState('active'));
  act(() => r.unmount());
  return { name: `${name} [${host}${extraHz ? ' +host' + extraHz : ''}${bg ? ' background' : ''}]`, probe, jsMs, allocMB, mapComp: probe.mapRenders };
}

const noop = () => {};
const prefs = parseAdsbMapPrefs(null);
const SCEN: Record<string, (h: HostMode) => any> = {
  /* Air & Sea, 500 aircraft, a report every 500 ms (2 Hz), zoomed out (5) — and the same zoomed in (9) */
  airsea_z5: (h) => airsea(h, 5, false),
  airsea_z9: (h) => airsea(h, 9, false),
  airsea_z9_sel: (h) => airsea(h, 9, true),
  /* ★ 12-16 aircraft coming and going, HFDL SNAP on (MB_LEAK_MIN=30 for the heap over half an hour) */
  airsea_churn: (h) => airsea(h, 3, false, 0, true),
  /* ★ 12-16 a RECORDED aircraft.json delta feed (MB_CAP=<dir of d001.json…>, polled every 3 s from a real server), through the
   *  app's own path (AircraftDeltaStore → sharedSanitise → avCompose 'app') into the map, replayed in a loop */
  airsea_real: (h) => {
    const dir = process.env.MB_CAP || '';
    const files = dir ? fs.readdirSync(dir).filter((x) => /^d\d+\.json$/.test(x)).sort().map((x) => JSON.parse(fs.readFileSync(path.join(dir, x), 'utf8'))) : [];
    if (!files.length) throw new Error('MB_CAP: no d*.json');
    const st = stableProps(h), layers = avLayersOf(null), rx = { lat: 52.31, lon: -0.88 };
    let store = new AircraftDeltaStore(), i = 0, items: any[] = [];
    const next = () => {
      if (i >= files.length) { i = 0; store = new AircraftDeltaStore(); }   // the first file is the whole table: start again
      const res = store.apply(files[i++]);
      const j = res.json ? sharedSanitise(res.json) : null;
      if (j) items = avCompose(null, j, 'datalink', layers, rx, 'app').items as any[];
    };
    next();
    return { dataMs: 3000, zoom: 2, tick: () => next(),
      el: () => { st.reset(); return React.createElement(NativeTrackMap, { kind: 'airsea', items, rx: st.rx(), imageBase: null, adsbPrefs: prefs, ndb: null, tier: TIER_PARAMS.high,
        trail: st.trail, onMessage: st.fn(), onCard: st.fn(), onBudget: st.fn(), onFail: st.fn(), onSlow: st.fn() } as any); } };
  },
  /* Air & Sea with 900 sea areas under 500 aircraft (the areas' objects kept between reports, as SDRScreen's navTrk keeps them) */
  airsea_areas: (h) => airsea(h, 5, false, 900),
  /* NAVTEX map: 900 sea areas, a report every 5 s */
  navtex: (h) => {
    const areas = seaAreas(900);
    let items = areas.slice();
    const st = stableProps(h);
    return { dataMs: 5000, zoom: 4, tick: () => { items = areas.slice(); },
             el: () => React.createElement(NativeTrackMap, { kind: 'navtex', items, rx: st.rx(), imageBase: null, adsbPrefs: prefs, ndb: null, tier: TIER_PARAMS.high,
               trail: st.trail, onMessage: st.fn(), onCard: st.fn(), onBudget: st.fn(), onFail: st.fn(), onSlow: st.fn() } as any) };
  },
  /* AMATEUR map, on-device decoder: 10 000 spots, a 40-spot FT8 burst every 15 s, 300 mesh nodes */
  digi_10k: (h) => digi(h, false),
  /* the same with a station's card open (the card rides the camera — a 2 s pan every 10 s) */
  digi_10k_card: (h) => digi(h, true),
  /* HFDL: 400 aircraft, the addon polled every 5 s, the latest flight's glow breathing */
  hfdl: (h) => {
    const acs: any[] = [];
    for (let i = 0; i < 400; i++) acs.push({ icao: (0xa00000 + i).toString(16), flight: 'HF' + i, lat: 20 + (i % 40), lon: -60 + Math.floor(i / 40) * 10, last_seen: Math.floor(clock.now() / 1000) - i * 5, gs_id: i % 16, freq: 8977 });
    const gss: any[] = [];
    for (let i = 0; i < 16; i++) gss.push({ id: i, name: 'GS ' + i, lat: -40 + i * 5, lon: -150 + i * 18, sig: i % 4 });
    (globalThis as any).fetch = async (u: string) => ({ ok: true, status: 200, json: async () => (u.includes('aircraft') ? { aircraft: acs.map((a) => ({ ...a, last_seen: a.last_seen })) } : u.includes('groundstations') ? { ground_stations: gss } : {}),
                                                      text: async () => JSON.stringify(u.includes('aircraft') ? { aircraft: acs } : u.includes('groundstations') ? { ground_stations: gss } : {}) });
    const st = stableProps(h);
    return { dataMs: 5000, zoom: 3, tick: (t: number) => { acs[0].last_seen = Math.floor(t / 1000); },
             el: () => React.createElement(NativeHfdlMap, { baseUrl: 'https://x.example', rx: st.rx(), inkRgb: '255,180,60', insets: st.ins(), tier: TIER_PARAMS.high,
               onMessage: st.fn(), onBudget: st.fn(), onFail: st.fn(), onSlow: st.fn() } as any) };
  },
};
/** MapOverlay's props: `inline` = new each render (before 12-15), `stable` = the same objects (after) */
function stableProps(h: HostMode) {
  const fns = new Map<number, () => void>(); let i = 0;
  const rxS = { lat: 52, lon: -1 }, insS = { top: 0, bottom: 0, left: 0, right: 0 };
  const trailS = () => Promise.resolve([] as [number, number][]);
  return {
    fn: () => { if (h === 'inline') return () => {}; const k = i++; if (!fns.has(k)) fns.set(k, noop); return fns.get(k)!; },
    rx: () => (h === 'inline' ? { lat: 52, lon: -1 } : rxS),
    ins: () => (h === 'inline' ? { top: 0, bottom: 0, left: 0, right: 0 } : insS),
    trail: h === 'inline' ? (() => Promise.resolve([])) as any : trailS,
    reset: () => { i = 0; },
  };
}
function airsea(h: HostMode, zoom: number, sel: boolean, areasN = 0, churn = false) {
  const areas = seaAreas(areasN), acs = churn ? aircraftChurn : aircraft;
  let items = [...acs(churn ? 400 : 500, clock.now()), ...areas];
  const st = stableProps(h);
  // ★ one ref callback, as MapOverlay's one ref object
  const selRef = sel ? (x: any) => { if (x) (globalThis as any).__selectFirst = () => x.call('__trkFocus', 'adsb:400000'); } : undefined;
  return {
    dataMs: 500, zoom,
    tick: (t: number) => { items = [...acs(churn ? 400 : 500, t), ...areas]; },
    select: sel ? (p: Probe) => p.mapProps && (globalThis as any).__selectFirst?.() : undefined,
    el: () => { st.reset(); return React.createElement(NativeTrackMap, { kind: 'airsea', items, rx: st.rx(), imageBase: null, adsbPrefs: prefs, ndb: null, tier: TIER_PARAMS.high,
      trail: st.trail, onMessage: st.fn(), onCard: st.fn(), onBudget: st.fn(), onFail: st.fn(), onSlow: st.fn(),
      ref: selRef } as any); },
  };
}
function digi(h: HostMode, card: boolean) {
  let pushed = spotRows(10_000, clock.now()), n = 10_000;
  const am = meshAm(300);
  const st = stableProps(h);
  const fams = ['FT8', 'FT4', 'WSPR', 'JS8'], scopeS = { mine: '', others: true, t0: 0 }, showS = { spots: true, aprs: true, mesh: true, beacons: true }, offS = { band: [], mode: [] };
  let burstAt = 0;
  const cardRef = card ? (x: any) => { if (x) (globalThis as any).__spotFocus = () => x.call('__amFocus', 'mesh:5'); } : undefined;
  return {
    dataMs: 1000, zoom: 3,
    tick: (t: number) => {
      if (t - burstAt >= 15_000) { burstAt = t; pushed = [...spotRows(40, t, n), ...pushed]; n += 40; }
    },
    select: card ? () => (globalThis as any).__spotFocus?.() : undefined,
    /* a 2 s pan every 10 s: a region event each 50 ms step, then the settle */
    step: card ? (sim: number) => {
      const P = (globalThis as any).__mlProbe as Probe, ph = sim % 10_000;
      if (ph > 0 && ph <= 2000) P.mapProps?.onRegionIsChanging?.({ nativeEvent: { center: [-1 + ph / 5000, 52], zoom: 3 } });
      else if (ph === 2050) P.mapProps?.onRegionDidChange?.({ nativeEvent: { center: [-0.6, 52], zoom: 3 } });
    } : undefined,
    el: () => { st.reset(); return React.createElement(NativeSpotMap, { kind: 'digi', remote: null, pushed, rx: st.rx(), fams: h === 'inline' ? fams.slice() : fams, storeWin: false, win: null,
      aprs: null, aprsFocus: '', amateur: am, overlay: null, radios: null, scope: h === 'inline' ? { ...scopeS } : scopeS, show: h === 'inline' ? { ...showS } : showS,
      off: h === 'inline' ? { band: [], mode: [] } : offS, msgsOk: true, tier: TIER_PARAMS.high,
      onMessage: st.fn(), onBudget: st.fn(), onFail: st.fn(), onSlow: st.fn(),
      ref: cardRef } as any); },
  };
}

function fmt(r: Res): string {
  const p = r.probe, sends = Object.entries(p.sends), sn = sends.reduce((a, [, s]) => a + s.n, 0), sb = sends.reduce((a, [, s]) => a + s.bytes, 0);
  const top = sends.sort((a, b) => b[1].bytes - a[1].bytes).slice(0, 4).map(([k, s]) => `${k} ${s.n}×/${(s.bytes / 1e6).toFixed(2)}MB`).join(', ');
  return [
    `── ${r.name}`,
    `   map renders ${p.mapRenders}/min · source renders ${p.srcRenders}`,
    `   stringify ${p.stringify}/min, ${(p.strBytes / 1e6).toFixed(1)} MB, ${p.strMs.toFixed(0)} ms`,
    `   sends ${sn}/min, ${(sb / 1e6).toFixed(2)} MB  (${top})`,
    `   layer style ${p.layerStyle} · cross ${p.layerCross} · apply ${p.layerApply} · images sends ${p.imagesSends} (${p.imagesN} pictures) · rasters ${p.rasters}`,
    `   JS ${r.jsMs.toFixed(0)} ms/min · alloc ${r.allocMB.toFixed(0)} MB/min`,
  ].join('\n');
}

(async () => {
  const args = process.argv.slice(2);
  const hosts: HostMode[] = args.includes('--inline') ? ['inline'] : args.includes('--stable') ? ['stable'] : ['inline', 'stable'];
  const extras = args.includes('--host10') ? [0, 10] : [0];
  const names = args.filter((a) => !a.startsWith('--'));
  for (const n of names.length ? names : Object.keys(SCEN)) {
    if (!SCEN[n]) { console.log('unknown scenario ' + n); continue; }
    for (const h of hosts) for (const x of extras) console.log(fmt(await run(n, SCEN[n], h, x, args.includes('--bg'))));
  }
  process.exit(0);
})().catch((e) => { console.error(e); process.exit(1); });
