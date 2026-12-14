// test_native_airsea.ts — ★★★ 12-14 THE NATIVE AIR & SEA MAP's pure parts, in node (npx tsx), silent unless a check fails:
//   · mapTier: the tier from the device's signals (Mac high, ≤ 3.1 GB / low-RAM / pre-A12 low, GLES 2 fallback, unknown mid),
//     one step down only, the first seconds' frame verdict, the numbers per tier (low = no waterfall drawer);
//   · the "N of M on the map" ceiling: never silent, the selected one and emergencies always kept, the lists untouched;
//   · the feature builders: aircraft glyph per kind × tone, rotation, the two-line label in the altitude colour (adsblayer's
//     own label rules), rings (adsblayer ringsFor), the ADS-B RANGE outline, the item icons read back from their HTML (a
//     rotation → icon-rotate so 360 headings are ONE picture, the faded wrapper → opacity, the DX halo), shapes, trails;
//   · NO THIRD COPY: the tones match adsblayer.js's own TONES line, and the native style is vibemapgl.js prepareStyle's
//     output for every profile (only the glyphs and the pack URLs differ).
import { readFileSync } from 'node:fs';
import { mapTier, tierSignalsOf, stepDown, tierParams, frameVerdict, onMapWords, TIER_PARAMS } from '../src/mapkit/mapTier';
import {
  adsb, ingestAircraft, aircraftFeatures, acLabel, acImageId, iconSpec, itemFeatures, shapeFeatures, allTrailFeatures, ringFeatures,
  rangeFeatures, parseRange, budget, fitPoints, fitCamera, acCardHtml, TONES_DARK, ndbFeatures, ndbMarkerSvg, airSeaLegend, type AcStore,
} from '../src/mapkit/airSeaFeatures';
import { prepareNativeStyle } from '../src/mapkit/nativeMapStyle';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; if (!c) console.log(`  FAIL ${what}`); };
const GB = 1024 ** 3;

// ── the tier ──
const sig = (o: Record<string, unknown>, os = 'android') => tierSignalsOf(o, os);
ok(mapTier(sig({ totalMemoryBytes: 8 * GB, cores: 8 })).tier === 'high', '8 GB, 8 cores = high');
ok(mapTier(sig({ totalMemoryBytes: 8 * GB, cores: 4 })).tier === 'mid', '8 GB but 4 cores = mid');
ok(mapTier(sig({ totalMemoryBytes: 4 * GB, cores: 8 })).tier === 'mid', '4 GB = mid');
ok(mapTier(sig({ totalMemoryBytes: 3 * GB, cores: 8 })).tier === 'low', '3 GB = low');
ok(mapTier(sig({ totalMemoryBytes: 8 * GB, isLowRamDevice: true })).tier === 'low', 'Android low-RAM flag = low');
ok(mapTier(sig({ totalMemoryBytes: 8 * GB, glEsVersion: 0x20000 })).tier === 'fallback', 'OpenGL ES 2 only = fallback (the WebView map)');
ok(mapTier(sig({ totalMemoryBytes: 8 * GB, glEsVersion: 0x30002, cores: 8 })).tier === 'high', 'OpenGL ES 3.2 decides nothing more');
ok(mapTier(sig({ totalMemoryBytes: 8 * GB, model: 'iPhone10,6' }, 'ios')).tier === 'low', 'an iPhone X (A11) = low');
ok(mapTier(sig({ totalMemoryBytes: 2 * GB, isMac: true }, 'ios')).tier === 'high', 'a Mac is high whatever it reports');
ok(mapTier(sig(undefined as never, 'ios')).tier === 'mid', 'an old binary with no getter = mid');
ok(stepDown('high') === 'mid' && stepDown('mid') === 'low' && stepDown('low') === 'low' && stepDown('fallback') === 'fallback', 'one step down, never to fallback');
ok(TIER_PARAMS.high.hz === 5 && TIER_PARAMS.low.hz === 2 && TIER_PARAMS.mid.hz >= 2 && TIER_PARAMS.mid.hz <= 5, 'the rate is 2–5 Hz');
ok(!TIER_PARAMS.low.wfDrawer && TIER_PARAMS.mid.wfDrawer && TIER_PARAMS.high.wfDrawer, 'low tier: no waterfall drawer');
ok(!TIER_PARAMS.low.animate && TIER_PARAMS.low.labels < TIER_PARAMS.mid.labels && TIER_PARAMS.low.trailPts < TIER_PARAMS.high.trailPts, 'low tier: no glide, fewer labels, shorter trails');
ok(tierParams('fallback') === TIER_PARAMS.low, 'fallback reads as low');
ok(frameVerdict(Array(60).fill(16.7)) === 'ok' && frameVerdict(Array(60).fill(40)) === 'slow' && frameVerdict(Array(10).fill(40)) === 'unknown', 'frame verdict');
ok(frameVerdict([...Array(40).fill(16.7), ...Array(20).fill(50)]) === 'slow', 'a third of the frames late = slow');

// ── "N of M on the map" ──
ok(onMapWords(800, 800) === '' && onMapWords(800, 3200) === '800 of 3,200 on the map', 'N of M words');
const store: AcStore = new Map();
const now = 1_700_000_000_000;
const fleet = Array.from({ length: 900 }, (_, i) => ({ key: `adsb:${(0x400000 + i).toString(16)}`, lat: 51 + (i % 30) * 0.1, lon: -1 + Math.floor(i / 30) * 0.1, _ic: { html: '', w: 0, h: 0 }, _lb: '', _cd: '',
  _adsb: { hex: (0x400000 + i).toString(16), flight: 'TST' + i, lat: 51 + (i % 30) * 0.1, lon: -1 + Math.floor(i / 30) * 0.1, alt_baro: 30000, gs: 400, track: 90, seen_pos: 1, baro_rate: i === 5 ? 1500 : 0, squawk: i === 899 ? '7700' : undefined } }));
ingestAircraft(store, fleet, now, 80);
ok(store.size === 900, 'every aircraft held');
const items = Array.from({ length: 300 }, (_, i) => ({ key: 's' + i, lat: 50, lon: i * 0.01, _ic: { html: '<svg width="14" height="14"></svg>', w: 14, h: 14 }, _lb: 'SHIP ' + i, _cd: '' }));
const b = budget([...store.values()], items, 800, { selected: 's299', rx: { lat: 51, lon: -1 } });
ok(b.shown === 800 && b.total === 1200 && b.words === '800 of 1,200 on the map', 'cut to the tier, and said');
ok(b.items.some((x) => x.key === 's299'), 'the selected item is always drawn');
ok(b.ac.some((s) => s.hex === (0x400000 + 899).toString(16)), 'an emergency (7700) is always drawn');
ok(b.ac.length > 0 && b.items.length > 0, 'both kinds keep a share');
ok(budget([...store.values()], items, 4000, { selected: null, rx: null }).words === '', 'nothing cut, nothing said');

// ── the aircraft ──
const sel = fleet[5].key;
const af = aircraftFeatures([...store.values()].slice(0, 10), now, { selected: sel, animate: true, labelled: new Set([fleet[0].key]) });
const f5 = af.fc.features.find((f) => (f.properties as any).k === sel)!.properties as any;
ok(f5.img === acImageId(store.get(fleet[5]._adsb.hex)!.kind, 'fresh', true) && f5.z === 1000, 'the selected aircraft: its glow picture, drawn on top');
ok(f5.lbl === 'TST5' && /FL300|30,000 ft/.test(f5.al) && /▲/.test(f5.al) && /^hsl\(/.test(f5.alc), 'its label: callsign, altitude with the climb arrow, in the altitude colour');
ok(f5.rot === 90, 'rotated to its track');
const f1 = af.fc.features.find((f) => (f.properties as any).k === fleet[1].key)!.properties as any;
ok(f1.lbl === undefined, 'an unplaced label is not drawn');
const moved = af.drawn.find((d) => d.key === fleet[0].key)!;
ok(moved.lon > fleet[0].lon, 'glides on along its track (dead reckoning)');
ok(acLabel({ hex: 'abc123', alt_baro: 'ground' }).name === 'ABC123' && acLabel({ hex: 'abc123', alt_baro: 'ground' }).alt === 'GND', 'no callsign = the hex; on the ground GND, the layer\'s own');
// ★ no third copy: the tones are the file's
const src = readFileSync('web/mapkit/adsblayer.js', 'utf8');
const line = src.match(/dark:\s*\{ fresh: '([^']+)', aging: '([^']+)', stale: '([^']+)', ground: '([^']+)', alert: '([^']+)', military: '([^']+)' \}/);
ok(!!line && line.slice(1).join('|') === [TONES_DARK.fresh, TONES_DARK.aging, TONES_DARK.stale, TONES_DARK.ground, TONES_DARK.alert, TONES_DARK.military].join('|'), 'the tones are adsblayer.js TONES.dark');
ok(/ADS-B RANGE/.test(acCardHtml({ hex: 'abc', alt_baro: 1000 }, null, null)) === false && /Altitude/.test(acCardHtml({ hex: 'abc', alt_baro: 1000, gs: 120 }, null, null)), 'the aircraft card has its rows');
ok(/From you/.test(acCardHtml({ hex: 'abc', alt_baro: 1000 }, { lat: 51, lon: 0 }, { lat: 52, lon: 0 })), 'the card says how far from you');

// ── rings, range ──
const v = { lat: 51, lon: -1, zoom: 6, w: 400, h: 800 };
const rg = ringFeatures({ lat: 51, lon: -1 }, v);
ok(rg.lines.features.length >= 2 && rg.labels.features.length === rg.lines.features.length * 4, 'rings, four labels each');
ok(rg.labels.features.every((f) => / NM$/.test(String((f.properties as any).t))), 'ring labels in NM');
const km = Array.from({ length: 360 }, (_, i) => 200 + (i % 40));
const rd = parseRange({ ok: true, km, allKm: km.map((x) => x + 50), window: 24, lat: 51, lon: -1 });
const rf = rangeFeatures({ lat: 51, lon: -1 }, rd, true);
ok(rf.features.some((f) => (f.properties as any).k === 'w' && f.geometry.type === 'Polygon'), 'the range outline');
ok(rf.features.some((f) => (f.properties as any).k === 'l' && (f.properties as any).t === 'ADS-B RANGE'), 'labelled ADS-B RANGE along it');
ok(rf.features.some((f) => (f.properties as any).k === 'a'), 'the all-time line when asked');
ok(parseRange({ ok: false }) === null && rangeFeatures(null, null, false).features.length === 0, 'no range answer, no outline');

// ── the items' icons, read back from their HTML ──
const ship = (rot: number) => ({ html: `<svg width="14" height="26" viewBox="0 0 14 26" style="transform:rotate(${rot}deg)"><path d="M7 1 Z" fill="#3cf"/></svg>`, w: 26, h: 26 });
const a = iconSpec(ship(45))!, c = iconSpec(ship(270))!;
ok(a.rot === 45 && c.rot === 270 && a.key === c.key && !/rotate/.test(a.svg!), 'a heading becomes icon-rotate: one picture for every heading');
ok(/xmlns=/.test(a.svg!), 'the svg carries its namespace (Skia reads it)');
const faded = iconSpec({ html: `<div style="opacity:.45">${ship(10).html}</div>`, w: 26, h: 26 })!;
ok(Math.abs(faded.op - 0.45) < 1e-9 && faded.key === a.key, 'the faded wrapper becomes icon-opacity, same picture');
const dx = iconSpec({ html: `<span style="display:inline-block;filter:drop-shadow(0 0 2px #ffd34d) drop-shadow(0 0 3px #ffd34d)">${ship(0).html}</span>`, w: 26, h: 26 })!;
ok(dx.halo === '#ffd34d' && dx.key !== a.key, 'the DX halo is its own picture');
const box = iconSpec({ html: '<div style="width:60px;height:12px;font:600 8.5px/12px ui-monospace;color:#9cf">FORTIES</div>', w: 60, h: 12 })!;
ok(!!box.box && !box.svg, 'a text box is drawn as a box');
ok(iconSpec({ html: '', w: 1, h: 1 }) === null, 'an empty icon (a forecast area\'s) draws nothing');
const itf = itemFeatures([{ ...items[0], _ic: ship(30), _rk: 3 } as any, { ...items[1], _vb: [-80, 100, -70, 120] } as any], { selected: null, zoom: 5, view: [40, -10, 60, 10] });
ok(itf.fc.features.length === 1 && (itf.fc.features[0].properties as any).rot === 30, 'an item out of its view box (_vb) is not made');

// ── shapes and trails ──
const sh = shapeFeatures([{ ...items[0], _sh: { kind: 'area', rings: [[[50, 0], [51, 0], [51, 1]]], colour: '#ff6b5a', faded: true } } as any,
                          { ...items[1], _sh: { kind: 'route', pts: [[50, 0], [51, 1]] } } as any], null, 5);
ok(sh.fills.features.length === 1 && (sh.lines.features[0].properties as any).d === 1 && (sh.fills.features[0].properties as any).fo === 0.05, 'a faded area: dashed, faint fill');
ok((sh.lines.features[1].properties as any).c === '#ffd34d', 'a route in the layer\'s gold');
const tr = allTrailFeatures([{ ...items[0], _trk: { pts: [[50, 0], [50.1, 0], [50.2, 0]], cols: ['#f00', '#0f0'] } } as any], null, 80);
ok(tr.features.length === 2 && (tr.features[1].properties as any).c === '#0f0', 'a sonde track: a segment per colour');

// ── the auto fit ──
const pts = fitPoints([...items.slice(0, 40).map((x) => ({ ...x, _fg: 'ships' })), { ...items[50], lat: 10, lon: 10, _fg: 'ships' }] as any, 'ships', { lat: 51, lon: -1 });
ok(pts.length === Math.ceil(41 * 0.95), 'FIT TO trims the furthest 5 %');
const cam = fitCamera(pts, { lat: 51, lon: -1 }, 400, 800, { l: 0, r: 0, t: 0, b: 0 })!;
ok(!!cam && cam.zoom <= 10 && cam.zoom > 1, 'the fit camera, never street level');

// ── NDB, the key ──
const nb = ndbFeatures([{ key: '7', ident: 'BIA', label: 'BIA', lat: 50, lon: -1, bars: 3, stale: false, kind: 'match' }], [{ lat: 50.5, lon: -1, ident: 'XX' }], true);
ok(nb.b.features.length === 1 && nb.u.features.length === 1 && nb.images.size === 1, 'NDB beacons and the unheard');
ok(ndbMarkerSvg(3, 'match', false).includes(adsb() && (globalThis as any).VibeNdbLayer.BAR_ON[3]), 'the NDB bars in ndblayer.js\'s colours');
ok(airSeaLegend(false, true).some((x) => x.k === 'check') && !airSeaLegend(false, false).some((x) => x.k === 'check'), 'the key offers the all-time outline only with the outline');

// ── the style: vibemapgl.js prepareStyle's own output ──
require('../web/mapkit/vibemapgl.js');
const VM = (globalThis as any).VibeMapGL;
const style = JSON.parse(readFileSync('assets/mapgl/vibemap-style.json', 'utf8'));
for (const profile of ['airsea', 'airsea-plain', 'aero', 'marine']) {
  const web = VM.prepareStyle(style, { hasDetail: false, basicUrl: 'B', reliefUrl: 'R', runwaysUrl: 'W', detailUrl: null, profile });
  const nat = prepareNativeStyle(style, { basicUrl: 'B', reliefUrl: 'R', runwaysUrl: 'W', glyphs: web.glyphs, profile });
  ok(JSON.stringify(nat.layers) === JSON.stringify(web.layers), `the ${profile} profile's layers match vibemapgl.js`);
  ok(JSON.stringify(Object.keys(nat.sources).sort()) === JSON.stringify(Object.keys(web.sources).sort()), `the ${profile} profile's sources match`);
}

console.log(`test_native_airsea: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
