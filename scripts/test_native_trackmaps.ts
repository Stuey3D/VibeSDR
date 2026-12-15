// test_native_trackmaps.ts — ★★★ 12-15 THE NATIVE TRACK MAPS (every MapOverlay track kind on MapLibre Native), their pure
// parts, in node (npx tsx), silent unless a check fails:
//   · the per-kind table (trackKinds.ts) = the page's own track-layer options per KIND (profile, label / focus zooms, the
//     clusters, the sea areas by view, the selection hold, ISM's routes, avdata's aircraft keys); AIR & SEA is `legacy`;
//   · the KEY: each kind's own legend HTML (one copy with the page) read into the MAP card's rows;
//   · declutterTrack: with no groups it IS placeItemLabels (Air & Sea's); the clusters (ISM 18 pt, the warnings 30 pt below
//     zoom 7, the met pills at every zoom), the selected one always standing, an _mz-hidden icon no obstacle, the yielding
//     pills giving way; the count pills;
//   · each kind's REAL items (the screen's own builders) → features: APRS, ISM (with routes), NAVTEX warnings (areas,
//     clusters), the met pills, sondes (altitude trails), VOR (radials, the fix's circle);
//   · the mesh ROUTE (MESH_ROUTE_JS): lines by kind, arrowheads the right way, badges, a tick at a time.
import { trackKindCfg, TRACK_KINDS, isTrackKind, glZoom } from '../src/mapkit/trackKinds';
import { declutterTrack, clusterBadgeFeatures, clusterPillW, clusterZoomsIn, meshRouteFeatures, meshRouteTicks, meshRouteFitPts, meshBadgeText } from '../src/mapkit/trackFeatures';
import { trackLegendItems, legendFromHtml, kindLegendHtml } from '../src/mapkit/trackLegend';
import { itemFeatures, shapeFeatures, allTrailFeatures, placeItemLabels, iconSpec, project, type View } from '../src/mapkit/airSeaFeatures';
import { aprsSanitise, aprsItems, type TrackItem } from '../src/services/tracks';
import { ismSanitise, ismMapItems, ismRouteKnown } from '../src/services/ism';
import { navWarnSanitise, navWarnItems, navMetItems } from '../src/services/navtexWarn';
import { parseSondeReport, sondeTrackItems } from '../src/services/sondes';
import { vorMapSanitise, vorMapItems } from '../src/services/vorMap';
import { meshRoute, type MeshKnown } from '../src/utils/meshRoute';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; if (!c) console.log(`  FAIL ${what}`); };
const eq = (a: unknown, b: unknown, what: string) => ok(JSON.stringify(a) === JSON.stringify(b), `${what}: ${JSON.stringify(a)} ≠ ${JSON.stringify(b)}`);

// ── 1. the per-kind table = the page's options ──
eq(TRACK_KINDS.length, 9, 'nine track kinds');
ok(isTrackKind('aprs') && isTrackKind('airsea') && !isTrackKind('digi') && !isTrackKind('hfdl') && !isTrackKind('cw'), 'the amateur / CW / HFDL maps are not track kinds');
const A = trackKindCfg('airsea');
ok(A.legacy && !A.clusters && !A.selHold && !A.routes && !A.acKeys, 'AIR & SEA is legacy: no clusters, no hold, no routes, no aircraft keys (drawn as on 12-14)');
eq([A.labelZoomGL, A.focusZoomGL, A.profile], [2, 5, 'airsea'], 'AIR & SEA: labels from 2, focus 5 (the 12-14 constants), its own profile');
eq(glZoom(8), 7, 'Leaflet 8 = MapLibre 7');
const I = trackKindCfg('ism');
eq([I.labelZoomGL, I.focusZoomGL, I.clusterPx, I.profile, I.routes, I.focusOnSelect, I.seaView], [5, 10, 18, 'spots', true, true, false], 'ISM: labels 6→5, focus 11→10, gentler 18 pt clusters, ROUTES, a tap flies in');
eq(I.clusterOf({}), 'i', 'ISM: every node gathers');
const N = trackKindCfg('navtex');
eq([N.labelZoomGL, N.focusZoomGL, N.profile, N.seaView, N.clusterPx], [2, 5, 'marine', true, 30], 'NAVTEX: 3→2 / 6→5, marine, the sea areas by view');
eq([N.clusterOf({ _cl: 'w' }), N.clusterOf({}), N.clusterAlways, N.yieldGroups], ['w', '', ['m'], ['m']], 'NAVTEX: the warnings gather by _cl; the met pills always, and give way');
const P = trackKindCfg('aprs');
eq([P.labelZoomGL, P.focusZoomGL, P.profile, P.seaView, P.selHold, P.routes], [10, 9, 'spots', false, true, false], 'APRS: the layer defaults (11 / 10), spots profile, no sea areas, the hold');
eq([trackKindCfg('dsc').profile, trackKindCfg('ais').profile, trackKindCfg('ais').seaView, trackKindCfg('dsc').seaView], ['marine', 'marine', true, false], 'DSC / AIS: marine; AIS asks for the sea areas, DSC does not');
eq([trackKindCfg('sondes').labelZoomGL, trackKindCfg('sondes').focusZoomGL], [4, 8], 'sondes: 5→4 / 9→8');
eq([trackKindCfg('vormap').labelZoomGL, trackKindCfg('vormap').focusZoomGL, trackKindCfg('vormap').profile], [5, 9, 'aero'], 'VOR: 6→5, focus default 10→9, aero');
const AV = trackKindCfg('avdata');
ok(AV.acKeys && !AV.selHold && AV.profile === 'aero' && AV.labelZoomGL === 4 && AV.focusZoomGL === 7, 'avdata: the aircraft keys, the ADS-B layer owns the camera (no hold), aero, 5→4 / 8→7');
for (const k of TRACK_KINDS) eq(trackKindCfg(k).nm, ['airsea', 'avdata', 'vormap', 'ais', 'navtex', 'dsc'].includes(k), `scale in NM: ${k} (MapCardsHost's rule)`);

// ── 2. the KEY ──
const heads = (k: Parameters<typeof trackLegendItems>[0]) => trackLegendItems(k).filter((x) => x.k === 'h').map((x) => (x as { text: string }).text);
eq(heads('aprs'), ['APRS STATIONS'], 'APRS key heading');
eq(trackLegendItems('aprs').filter((x) => x.k === 'row' && (x as { dot?: string }).dot).length, 5, 'APRS: five colour dots');
ok(trackLegendItems('aprs').some((x) => x.k === 'row' && (x as { sq?: boolean }).sq === true), 'APRS: the digipeater square (border-radius 3px) is square');
eq(heads('ism'), ['ISM · MESH NODES'], 'ISM key heading');
eq(heads('navtex'), ['SHIPS (AIS)', 'DSC POSITIONS', 'NAVTEX · STATIONS RECEIVED', 'WARNINGS', 'WEATHER', 'SEA AREAS'], 'NAVTEX / AIS / DSC: the shipping key, every section');
eq(JSON.stringify(trackLegendItems('ais')), JSON.stringify(trackLegendItems('dsc')), 'AIS and DSC: the same key as NAVTEX');
ok(trackLegendItems('navtex').filter((x) => x.k === 'row' && (x as { svg?: string }).svg).length >= 10, 'NAVTEX: the warning glyphs as SVG');
ok(trackLegendItems('navtex').every((x) => x.k !== 'row' || !(x as { svg?: string }).svg || /^<svg/.test((x as { svg: string }).svg)), 'every SVG row is an <svg> only');
eq(heads('vormap'), ['VOR / ILS MAP'], 'VOR key');
const vr = trackLegendItems('vormap').find((x) => x.k === 'row') as { glyph?: string; gc?: string; text: string };
eq([vr.glyph, vr.gc], ['⬡', '#ffb000'], 'VOR: the hexagon glyph in its amber');
ok(/^a VOR, its radial drawn towards you/.test(vr.text), 'the glyph is not in the row\'s words');
eq(heads('sondes'), ['RADIOSONDES (RS41 · DFM · M10 · M20)'], 'sondes key');
eq(heads('avdata'), ['AVIATION MAP (ADS-B · ACARS · VDL2 · HFDL · ADS-C)'], 'aviation key');
eq(trackLegendItems('airsea'), [], 'AIR & SEA builds its own (unchanged)');
ok(kindLegendHtml('aprs').includes('lg-sec') && kindLegendHtml('airsea') === '', 'the page reads the same HTML');
eq(legendFromHtml('<div class="lg-sec">X</div><div style="display:none"><div class="lg-row"><span>a</span><span>hidden</span></div></div><div class="bar" style="background:linear-gradient(90deg,#000,#fff)"></div><div class="ax"><span>0</span><span>9</span></div>'),
   [{ k: 'h', text: 'X' }, { k: 'bar', stops: ['#000', '#fff'] }, { k: 'axis', labels: ['0', '9'] }], 'hidden parts skipped; the bar and its axis read');

// ── 3. declutterTrack ──
const V: View = { lat: 52, lon: -1, zoom: 9, w: 800, h: 600 };
let seed = 7; const rnd = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
const many = Array.from({ length: 60 }, (_, i) => ({ key: 'k' + i, lat: 52 + (rnd() - 0.5) * 0.6, lon: -1 + (rnd() - 0.5) * 1.2, label: 'NAME' + i.toString().repeat(1 + (i % 3)),
  rank: Math.floor(rnd() * 10), w: 18, h: 18, hasIcon: i % 5 !== 0 }));
const rx = { lat: 52.01, lon: -0.98 };
const lbA = placeItemLabels(V, many, 'k3', rx, []), lbB = declutterTrack(V, many, { selected: 'k3', rx, labelsOn: true }).labels;
eq([...lbB.entries()].sort(), [...lbA.entries()].sort(), 'no groups, no pills: exactly Air & Sea\'s placeItemLabels');
ok(lbA.size > 5 && lbA.size < 60, 'some names given up (a real declutter)');
// clusters (ISM: 18 pt, below zoom 7)
const pt = (k: string, lat: number, lon: number, rank = 0, extra: Record<string, unknown> = {}) => ({ key: k, lat, lon, label: k, rank, w: 20, h: 20, hasIcon: true, group: 'i', ...extra });
const Z5: View = { lat: 52, lon: -1, zoom: 5, w: 800, h: 600 };
const near = [pt('a', 52, -1, 5), pt('b', 52.01, -1.01, 9), pt('c', 52.02, -0.99, 1), pt('far', 53.5, 1, 1)];
const clI = { zoomGL: 7, px: 18, always: ['m'] };
const d5 = declutterTrack(Z5, near, { selected: null, rx: null, labelsOn: true, clusters: clI });
eq([...d5.heads.entries()], [['b', ['a', 'c']]], 'zoom 5: three close nodes gather under the best-ranked; the far one stands alone');
eq([...d5.hidden].sort(), ['a', 'c'], '…the gathered are not drawn');
ok(!d5.labels.has('a') && !d5.labels.has('c'), '…nor named');
const d5s = declutterTrack(Z5, near, { selected: 'c', rx: null, labelsOn: true, clusters: clI });
ok(!d5s.hidden.has('c') && d5s.heads.get('c')?.join() === 'b,a', 'the selected one always stands — and carries the count');
const d8 = declutterTrack({ ...Z5, zoom: 8 }, near, { selected: null, rx: null, labelsOn: true, clusters: clI });
eq([d8.heads.size, d8.hidden.size], [0, 0], 'zoom 8 (≥ 7): no gathering');
ok(clusterZoomsIn(Z5, 'b', d5.heads, 'i', 7, ['m']) && !clusterZoomsIn(Z5, 'far', d5.heads, 'i', 7, ['m']), 'a tap on the count zooms in; a lone node does not');
ok(!clusterZoomsIn({ ...Z5, zoom: 12.5 }, 'b', d5.heads, 'i', 7, ['m']), '…never past zoom 12');
// always groups gather at any zoom where their icons overlap; the met pills give way
const pills = [pt('m1', 52, -1, 3, { group: 'm', yields: true, w: 60, h: 24 }), pt('m2', 52.0005, -0.9995, 1, { group: 'm', yields: true, w: 60, h: 24 }),
  pt('stn', 52.0001, -1.0002, 9, { group: '' })];
const dm = declutterTrack({ ...V, zoom: 12 }, pills, { selected: null, rx: null, labelsOn: true, clusters: clI });
ok(dm.heads.get('m1')?.join() === 'm2', 'the met pills gather at zoom 12 where they overlap (clusterAlways)');
ok(dm.hidden.has('m1') && dm.hidden.has('m2'), 'a pill over a station\'s icon gives way (yieldGroups)');
const dmSel = declutterTrack({ ...V, zoom: 12 }, pills, { selected: 'm1', rx: null, labelsOn: true, clusters: clI });
ok(!dmSel.hidden.has('m1'), '…but the selected pill stands');
// an icon hidden below its _mz: no obstacle, no name
const zh = declutterTrack(V, [pt('x', 52, -1, 1, { group: '', zhid: true }), pt('y', 52, -1.0003, 0, { group: '' })], { selected: null, rx: null, labelsOn: true });
ok(!zh.labels.has('x') && zh.labels.get('y') === 'r', 'an _mz-hidden item is nameless and no obstacle');
const off = declutterTrack(V, many, { selected: 'k3', rx, labelsOn: false });
eq(off.labels.size, 0, 'below the label zoom: no names (the host adds the selected one)');
// the count pills
const cb = clusterBadgeFeatures(d5.heads, new Map([['b', { lat: 52.01, lon: -1.01, w: 20, h: 20 }]]));
eq(cb.fc.features.map((f) => (f.properties as { t: string }).t), ['3'], 'the pill says 3 (two gathered + itself)');
eq((cb.fc.features[0].properties as { off: number[] }).off, [9.5, -9.5], '…on the icon\'s top-right corner (.vtl-cl right −7, top −7)');
eq([clusterPillW(3), clusterPillW(42), clusterPillW(123)], [15, 18, 24], 'pill widths: min 15, +6 a digit');

// ── 4. each kind's REAL items → features ──
const RX = { lat: 52.2405, lon: -0.9025 };
// APRS
const al = aprsSanitise({ baud: 1200, frames: 3, stations: [
  { key: 'M0ABC-9', from: 'M0ABC-9', kind: 'position', sym: '/>', lat: 50.95, lon: -1.35, course: 90, speed: 48, seen: 4, age: 4, count: 6, posAge: 4, trail: [[50.94, -1.36], [50.95, -1.35]] },
  { key: 'G4WX', from: 'G4WX', kind: 'weather', sym: '/_', lat: 51.2, lon: -0.8, wx: { tempC: 11 }, seen: 400, age: 400, count: 2, posAge: 400 },
  { key: 'B5ALL', from: 'B5ALL', kind: 'status', sym: 'D&', seen: 4000, age: 4000, count: 1, posAge: -1 } ] })!;
const ai = aprsItems(al, RX);
const af = itemFeatures(ai, { selected: null, zoom: 8, view: null });
eq(af.fc.features.map((f) => (f.properties as { k: string }).k), ['M0ABC-9', 'G4WX'], 'APRS: the stations with a position (the status-only one is list-only)');
ok(af.fc.features.every((f) => typeof (f.properties as { img?: string }).img === 'string'), 'APRS: every station has its symbol picture');
ok(af.drawn.every((d) => d.label && d.hasIcon), 'APRS: names and icons');
// ISM — nodes, a suspect, and a node with a route
const ism = ismSanitise({ type: 'ism', centre: 868.6e6, devices: [
  { key: 'r1', kind: 'meshcore', make: 'MeshCore', model: 'repeater', name: 'Moulton', long: 'Moulton Rptr', role: 'repeater', ntype: 'repeater', node: '5a5b5c5d', lat: 52.29, lon: -0.84, hops: 0, freq: 869.618e6, snr: 9, seen: 60, age: 60, count: 3, line: 'MeshCore · Moulton', level: -90 },
  { key: 'r2', kind: 'meshcore', make: 'MeshCore', model: 'repeater', name: 'Edgehill', long: 'Edgehill', role: 'repeater', ntype: 'repeater', node: '9f000001', lat: 52.26, lon: -1.16, hops: 0, direct: 1, freq: 869.618e6, snr: 6, seen: 60, age: 60, count: 3, line: 'MeshCore · Edgehill', level: -90 },
  { key: 'n1', kind: 'meshcore', make: 'MeshCore', model: 'chat node', name: 'Alice', long: 'Alice', role: 'chat node', ntype: 'companion', node: 'aabbccdd', lat: 52.4, lon: -0.6, hops: 2, relays: '5a 9f', freq: 869.618e6, snr: 3, seen: 40, age: 40, count: 2, line: 'MeshCore · Alice', level: -95 },
] })!;
const ii = ismMapItems(ism, RX, false, ismRouteKnown(ism.devices, RX)) as unknown as TrackItem[];
ok(ii.length === 3 && ii.every((i) => iconSpec(i._ic)), 'ISM: every node with its icon');
const rtItem = ii.find((i) => i.key === 'n1') as (TrackItem & { _rt?: { label: string; seg: unknown[] } }) | undefined;
ok(!!rtItem?._rt && rtItem._rt.label === 'ROUTE' && rtItem._rt.seg.length > 0, 'ISM: the node heard through relays carries its ROUTE (drawn by meshRouteFeatures)');
eq(meshRouteFeatures(rtItem?._rt as never, 99).lines.features.length, rtItem?._rt?.seg.length, '…every segment of it drawn at its last tick');
// NAVTEX warnings: an area, points, and items gathering
const now = Math.floor(Date.now() / 1000);
const wr = navWarnSanitise({ now, warnings: [
  { id: 'NA12', first: now - 3600, last: now - 60, n: 2, cls: 'wreck', pts: [[50.1, -2], [50.3, -2], [50.3, -1.6], [50.1, -1.6]], shape: 'area', f: 'NA12.txt' },
  { id: 'NB13', first: now - 7200, last: now - 30, n: 1, cls: 'buoy', pts: [[50.12, -1.95]], f: 'NB13.txt' } ] })!;
const wi = navWarnItems(wr.list, now, 'app') as unknown as TrackItem[];
ok(wi.every((i) => (i as { _cl?: string })._cl === 'w'), 'NAVTEX warnings gather (_cl w)');
const ws = shapeFeatures(wi, null, 8);
eq([ws.fills.features.length, ws.lines.features.length], [1, 1], 'the area warning: a fill and its outline');
const navCfg = trackKindCfg('navtex');
const wd = itemFeatures(wi, { selected: null, zoom: 5, view: null }).drawn.map((d) => ({ ...d, group: navCfg.clusterOf(wi.find((i) => i.key === d.key) as never) }));
eq(declutterTrack({ lat: 50.2, lon: -1.8, zoom: 5, w: 800, h: 600 }, wd, { selected: null, rx: null, labelsOn: true, clusters: { zoomGL: 7, px: 30, always: ['m'] } }).heads.size, 1, 'zoomed out, the two warnings gather into one count');
// the met pills: always-gathering, yielding
const met = navMetItems([{ id: 'humber', name: 'Humber', kind: 's', lat: 53.9, lon: 1.9, fc: [{ t: now, wind: 'SW 5', dir: 225, f: 5 }], stale: false } as never], now, 'app') as unknown as Array<TrackItem & { _cl?: string }>;
ok(met.length === 0 || met.every((m) => m._cl === 'm'), 'the met pills are group m');
// sondes: the altitude trails
const sr = parseSondeReport({ type: 'sondes', sondes: [{ serial: 'T1234567', type: 'RS41', lat: 52.5, lon: -1.2, alt: 12000, climb: 5,
  track: [[52.3, -1.0, 100], [52.4, -1.1, 6000], [52.5, -1.2, 12000]] }] });
const si = sondeTrackItems(sr, RX);
ok(si.length === 1 && !!si[0]._trk, 'a sonde carries its whole track');
const st = allTrailFeatures(si, null, 400);
ok(st.features.length >= 2 && st.features.every((f) => /^#|^rgb|^hsl/.test(String((f.properties as { c: string }).c))), 'the sonde\'s track: a segment per fix, coloured by altitude');
eq(allTrailFeatures(si, 'T1234567', 400).features.every((f) => (f.properties as { s: number }).s === 1), true, 'the selected sonde\'s track is the thick one');
// VOR: radials and the fix's circle
const vm = vorMapSanitise({ type: 'vormap', now, beacons: [
  { hz: 113.65e6, kind: 'vor', ident: 'DTY', trueBrg: 270, fresh: true, last: now, level: -60, station: { ident: 'DTY', name: 'Daventry', lat: 52.18, lon: -1.11, var: -1 } },
  { hz: 116.4e6, kind: 'vor', ident: 'BPK', trueBrg: 315, fresh: true, last: now, level: -62, station: { ident: 'BPK', name: 'Brookmans Park', lat: 51.75, lon: -0.1, var: -1 } } ] });
const vi = vorMapItems(vm);
ok(vi.length >= 2, 'VOR: the named beacons on the map');
const vs = shapeFeatures(vi, null, 8);
ok(vs.lines.features.length >= 2, 'VOR: the radials drawn towards the receiver');
ok(!vi.some((i) => i.key === 'fix') || vs.fills.features.length === 1, 'VOR: the fix\'s circle of uncertainty (when the radials cross)');

// ── 5. the mesh ROUTE ──
const K = (id: string, name: string, lat: number, lon: number, x: Partial<MeshKnown> = {}): MeshKnown => ({ id, name, lat, lon, seen: 60, ...x });
const kn = [K('82aa0001', 'MagpiesNest', 51.62, -1.26), K('82aa0002', 'NN6', 52.33, -0.98), K('5d000002', 'Haddenham', 51.77, -0.94), K('5d000001', 'M1ACB', 53.48, -2.24),
  K('3e000001', 'Edgehill', 52.26, -1.16, { direct: true })];
const rt = meshRoute({ lat: 51.45, lon: -1.0, relays: ['82', '5d', '3e'], node: 'ffeeddcc' }, kn, RX)!;
const n = meshRouteTicks(rt);
ok(n >= 2, 'the route has ticks');
const f1 = meshRouteFeatures(rt, 1), fN = meshRouteFeatures(rt, n);
ok(f1.lines.features.length < fN.lines.features.length && f1.lines.features.length >= 1, 'revealed a tick at a time');
eq(fN.lines.features.length, rt.seg.length, 'at the last tick every segment is drawn');
eq(fN.arrows.features.length, fN.lines.features.length, 'an arrowhead on each line');
eq(fN.badges.features.length, rt.marks.length, 'a badge per hop');
ok(fN.lines.features.every((f) => [0, 1, 2].includes((f.properties as { d: number }).d)), 'lines: solid · dashed · dotted');
ok(fN.images.every((im) => /^<svg xmlns/.test(im.svg)), 'the pictures are SVG for the rasteriser');
const east = meshRouteFeatures({ ...rt, seg: [{ t: 1, a: [52, -1], b: [52, 0], dash: false, gap: false }], marks: [], ticks: 1 }, 1);
eq((east.arrows.features[0].properties as { rot: number }).rot, 0, 'an eastward line: the arrow unturned (it points right)');
const north = meshRouteFeatures({ ...rt, seg: [{ t: 1, a: [52, -1], b: [53, -1], dash: false, gap: true }], marks: [], ticks: 1 }, 1);
eq([(north.arrows.features[0].properties as { rot: number }).rot, (north.lines.features[0].properties as { d: number }).d, (north.arrows.features[0].properties as { op: number }).op], [-90, 2, 0.5], 'northward: −90°, a gap is dotted and its arrow dim');
eq([meshBadgeText({ i: 2, g: true }), meshBadgeText({ i: 1, x: '×14', g: false }), meshBadgeText({ i: 1, x: '<b>', g: false })], ['2 likely', '×14', 'b'], 'badge words (sanitised)');
ok(meshRouteFitPts(rt).length >= 2, 'the route\'s fit points');
eq(meshRouteFeatures(null, 3).lines.features.length, 0, 'no route: nothing');

// ── 6. a sanity check: the projection the declutter uses is the page's ──
const p0 = project(V, V.lat, V.lon);
eq([Math.round(p0.x), Math.round(p0.y)], [400, 300], 'the view\'s centre is the screen\'s');

console.log(`test_native_trackmaps: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
