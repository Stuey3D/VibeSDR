// test_native_spotmaps.ts — ★★★ 12-15 THE NATIVE SPOT AND HFDL MAPS (NativeSpotMap / NativeHfdlMap), their pure parts, in node
// (npx tsx), silent unless a check fails:
//   · the dxcluster frames (spotMapFeed parseSpotFrame): the kind asked for only, a bad frame throws (counted by the socket);
//   · a spot → the map's spot (spotFeatures normSpot): a locator's square, spread by the call (placeIn), RR73 refused, CW's
//     own fields; ONE spot per call|band|MODE, newest first, the tally;
//   · the filters (spotPasses): the HEARD IN windows, the BAND / MODE chips, RADIO, OTHER RADIOS, THIS SESSION, SHOW;
//   · the circles → features (mode colour + letter, CW's band colour, size by SNR), the cluster badge's numbers;
//   · the STATS (spotStats) against the page's own text (DIGI_STATS_JS) for the same stations;
//   · APRS / MESH / BEACONS / the overlay (footprint circles on the sphere), the auto fit's points, the KEY;
//   · HFDL: the addon's feeds cleaned, the tones, the latest flight, SNAP's box, the cards, the rows, the KEY.
import { parseSpotFrame, spotSocketUrl } from '../src/services/spotMapFeed';
import {
  normSpot, gridLL, placeIn, SpotStore, FirstSeenMap, spotPasses, spotStyle, spotFeatures, clusterRadiusOf, clusterLabelOf, spotCard, spotRows,
  spotStats, statItemsOf, amStatsMsg, aprsClean, aprsFeatures, aprsSvgOk, amClean, meshFeatures, meshCard, beaconFeatures, beaconCard, overlayClean, circleRing,
  spotFitPoints, digiLegendItems, cwLegendHtml, spotBudget, spotRowToData, famOf, SHOW_ALL, BAND_COLOUR, CLUSTER_ZOOM_GL, type SpotFilter, type MapSpot,
} from '../src/mapkit/spotFeatures';
import {
  hfdlAircraftClean, hfdlGroundClean, rxOfDescription, hfdlLatest, acToneIx, gsToneIx, hfAcSvg, hfGsSvg, hfdlAcFeatures, hfdlGsFeatures, hfdlAcCard, hfdlGsCard,
  hfdlRows, hfdlSnapBox, hfdlLegendHtml, sigBars, sigMeter, hfdlToast,
} from '../src/mapkit/hfdlFeatures';
import { legendFromHtml } from '../src/mapkit/trackLegend';
import { DIGI_STATS_JS, type DigiStatItem } from '../src/utils/digiMapStats';
import { DIGI_MODE_STYLE } from '../src/utils/digiModes';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; if (!c) console.log(`  FAIL ${what}`); };
const eq = (a: unknown, b: unknown, what: string) => ok(JSON.stringify(a) === JSON.stringify(b), `${what}: ${JSON.stringify(a)} ≠ ${JSON.stringify(b)}`);

// ── 1. the dxcluster frames ──
eq(parseSpotFrame('{"type":"digital_spot","data":{"callsign":"G4AAA"}}', false), { callsign: 'G4AAA' }, 'a digital spot on the digital map');
eq(parseSpotFrame('{"type":"digital_spot","data":{"callsign":"G4AAA"}}', true), null, 'a digital spot is not the CW map\'s');
eq(parseSpotFrame('{"type":"cw_spot","data":{"dx_call":"K1ABC"}}', true), { dx_call: 'K1ABC' }, 'a CW spot on the CW map');
eq(parseSpotFrame('{"type":"chat","data":{}}', false), null, 'other traffic ignored');
let threw = false; try { parseSpotFrame('{bad', false); } catch { threw = true; }
ok(threw, 'a bad frame throws (the socket counts it — never silently)');
eq(spotSocketUrl('https://sdr.example.org/', 'u 1'), 'wss://sdr.example.org/ws/dxcluster?user_session_id=u%201', 'the socket url: ws(s), the session id encoded');

// ── 2. a spot → the map's spot ──
const io91 = gridLL('IO91'); ok(!!io91 && Math.abs(io91.lat - 51.5) < 1e-9 && Math.abs(io91.lon - -1) < 1e-9, 'IO91 = the square\'s centre (51.5, -1)');
eq(gridLL('RR73'), null, 'RR73 is a sign-off, never a square');
eq(gridLL('io91wm') !== null, true, 'a six-character locator, any case');
const pp = placeIn('IO91', 'G4AAA', 51.5, -1);
ok(Math.abs(pp[0] - 51.5) <= 0.45 && Math.abs(pp[1] - -1) <= 0.9 && (pp[0] !== 51.5 || pp[1] !== -1), 'placeIn: inside the 2° × 1° square, off the centre');
eq(placeIn('IO91', 'G4AAA', 51.5, -1), pp, 'placeIn: the same call, the same place');
eq(placeIn('IO91wm', 'G4AAA', 51.5, -1), [51.5, -1], 'placeIn: a six-character locator is drawn as given');
const rx = { lat: 51.5, lon: -0.1 };
const now = Date.UTC(2026, 11, 15, 12, 0, 0);
const d1 = normSpot({ callsign: 'F5BBB', grid: 'JN18', mode: 'ft8', band: '20m', snr: -5, frequency: 14074000, timestamp: new Date(now - 60_000).toISOString(), country: 'France' }, false, rx, now)!;
ok(!!d1 && d1.mode === 'FT8' && d1.call === 'F5BBB' && d1.t === now - 60_000 && d1.distKm != null && d1.distKm > 250 && d1.distKm < 450, 'a digital spot: upper-case mode, its time, the distance from the receiver');
const c1 = normSpot({ dx_call: 'K1ABC', latitude: 42, longitude: -71, band: '20m', wpm: 24, snr: 12, frequency: 14025000, time: new Date(now).toISOString() }, true, rx, now)!;
ok(c1.mode === 'CW' && c1.call === 'K1ABC' && c1.wpm === 24 && c1.plat === 42, 'a CW spot: dx_call, time, wpm, a lat/lon drawn where it is');
eq(normSpot({ callsign: 'X', mode: 'FT8' }, false, rx, now), null, 'no place, no spot');
eq(normSpot({ callsign: 'X', grid: 'RR73' }, false, rx, now), null, 'RR73 places nothing');
const sd = spotRowToData({ grid: 'IO91', mode: 'FT8', band: '40m', call: 'G0XYZ', snr: -12, freqHz: 7074000, time: now, country: 'England', radios: ['a'] });
eq([sd.callsign, sd.frequency, sd.timestamp, sd.radios], ['G0XYZ', 7074000, now, ['a']], 'the app\'s own spot in the dxcluster shape');

// ── 3. the store ──
const st = new SpotStore();
st.ingest(d1);
st.ingest(normSpot({ callsign: 'F5BBB', grid: 'JN18', mode: 'FT8', band: '20m', snr: 3, frequency: 14074000, timestamp: new Date(now - 10_000).toISOString(), country: 'France' }, false, rx, now));
st.ingest(normSpot({ callsign: 'F5BBB', grid: 'JN18', mode: 'FT8', band: '40m', snr: 3, frequency: 7074000, timestamp: new Date(now - 5_000).toISOString(), country: 'France' }, false, rx, now));
eq(st.spots.length, 2, 'one spot per call|band|MODE (no count cap, the newest report replaces)');
eq(st.spots[0].band, '40m', 'newest first');
eq(st.byKey.get('F5BBB|20m|FT8')?.snr, 3, 'the newer report kept');
const tl = st.tally('F5BBB'); eq([tl.n, tl.bands], [2, ['40m', '20m']], 'the tally: heard twice, on 40 m and 20 m');

// ── 4. the filters ──
const F = (o: Partial<SpotFilter> = {}): SpotFilter => ({ cw: false, fams: ['FT8', 'FT4', 'WSPR', 'PSK'], mode: 'ALL', band: 'ALL', radio: '', age: 'ALL',
  bOff: new Set(), mOff: new Set(), scope: { mine: '', others: true, t0: 0 }, show: SHOW_ALL, ...o });
const seen = new FirstSeenMap();
const s20 = st.byKey.get('F5BBB|20m|FT8')!;
ok(spotPasses(s20, F(), seen, now), 'ALL passes');
ok(!spotPasses(s20, F({ age: '2m' }), seen, now + 3 * 60_000), 'the 2 m window drops a 3-minute-old spot');
ok(spotPasses(s20, F({ age: '15m' }), seen, now), '15 m keeps it');
ok(!spotPasses(s20, F({ band: '40m' }), seen, now), 'BAND');
ok(!spotPasses(s20, F({ mode: 'FT4' }), seen, now), 'MODE (family)');
ok(!spotPasses(s20, F({ bOff: new Set(['20m']) }), seen, now), 'a BAND chip off');
ok(!spotPasses(s20, F({ mOff: new Set(['FT8']) }), seen, now), 'a MODE chip off');
ok(!spotPasses(s20, F({ show: { ...SHOW_ALL, spots: false } }), seen, now), 'SHOW spots off');
const sr = { ...s20, radios: ['b'] } as MapSpot;
ok(!spotPasses(sr, F({ radio: 'a' }), seen, now) && spotPasses(sr, F({ radio: 'b' }), seen, now), 'RADIO: another radio\'s station hidden');
ok(spotPasses({ ...s20, radios: [] }, F({ radio: 'a' }), seen, now), 'RADIO: a station with no radio always shows');
ok(!spotPasses(sr, F({ scope: { mine: 'a', others: false, t0: 0 } }), seen, now), 'OTHER RADIOS off hides another radio\'s station');
ok(!spotPasses({ ...s20, call: 'OLD1', first: (now / 1000 - 3600) * 1000 }, F({ scope: { mine: '', others: true, t0: Math.round(now / 1000) } }), seen, now), 'THIS SESSION: first heard before the session, hidden');
eq(famOf('PSK63', ['PSK']), 'PSK', 'PSK63 is PSK');
eq(famOf('QPSK31', ['PSK']), 'PSK', 'QPSK31 is PSK');

// ── 5. the circles ──
const sty = spotStyle(s20, false);   // snr 3 → strong
eq([sty.radius, sty.fill, sty.stroke, sty.letter, sty.size], [10, DIGI_MODE_STYLE.FT8.colour, DIGI_MODE_STYLE.FT8.colour, DIGI_MODE_STYLE.FT8.letter, 11], 'a strong FT8 spot: r 8+2, its mode\'s colour rimmed in it, its letter at 11');
const weak = spotStyle({ ...s20, snr: -25 }, false);
eq([weak.radius, weak.stroke, weak.size], [6, '#1A1A1A', 9], 'a weak one: r 4+2, the dark rim, the letter at 9');
const cws = spotStyle(c1, true);
eq([cws.radius, cws.fill, cws.letter], [8, BAND_COLOUR['20m'], undefined], 'CW: the band\'s colour, no letter');
const sf = spotFeatures([s20], false, null);
const p0 = sf.features[0].properties as Record<string, unknown>;
eq([p0.k, p0.r, p0.l, (sf.features[0].geometry as GeoJSON.Point).coordinates], ['F5BBB|20m|FT8', 10, DIGI_MODE_STYLE.FT8.letter, [s20.plon, s20.plat]], 'one point per spot, its circle in its properties, at its spread place');
eq([Math.round(clusterRadiusOf(2) * 10) / 10, Math.round(clusterRadiusOf(1024) * 10) / 10, clusterRadiusOf(1e6)], [9.2, 17, 17], 'the cluster badge: 8 + 1.2·log2 n, at most 17');
eq([clusterLabelOf(12), clusterLabelOf(2500)], ['12', '2k'], 'the count, "Nk" from 1000');
eq(CLUSTER_ZOOM_GL, 6, 'clustered below GL 6 (the page\'s Leaflet 7)');
eq([spotBudget(4000), spotBudget(800)], [Infinity, 6400], 'the high tier draws every spot; a low one a generous ceiling (said "N of M")');

// ── 6. the card and the rows ──
const card = spotCard(s20, st.tally('F5BBB'), true, now);
ok(card.title === 'F5BBB' && card.lines.some((l) => l.t === '14.0740 MHz') && card.lines.some((l) => l.t.startsWith('Heard 2×')) && card.keys?.[0]?.id === 'msgs', 'the popup: call, MHz, Heard 2×, the MESSAGES key');
eq(spotCard(s20, st.tally('F5BBB'), false, now).keys, [], 'no MESSAGES key while the station card cannot open (never a dead key)');
const rows = spotRows(st.spots, 1);
eq([rows.n, rows.rows.length, rows.rows[0].key], [2, 1, 'F5BBB|40m|FT8'], 'the LIST: newest first, cut to the ceiling, n says how many');

// ── 7. the STATS, against the page's own text ──
// eslint-disable-next-line no-new-func
const lib = new Function(`${DIGI_STATS_JS}; return { digiStats: digiStats };`)() as { digiStats: (items: DigiStatItem[], me: { lat: number; lon: number } | null) => unknown };
const many: MapSpot[] = [];
const calls = [['G4AAA', 'IO92', 'England', '20m', 'FT8'], ['DL1CC', 'JO62', 'Germany', '40m', 'FT4'], ['K1DDD', 'FN42', 'United States', '20m', 'WSPR'],
  ['W2EEE', 'FN30', 'United States', '30m', 'WSPR'], ['JA1FFF', 'PM95', 'Japan', '15m', 'FT8'], ['VK2GGG', 'QF56', 'Australia', '20m', 'FT8']];
calls.forEach(([c, g, co, b, m], i) => { const x = normSpot({ callsign: c, grid: g, country: co, band: b, mode: m, snr: -10 + i, timestamp: now - i * 1000 }, false, rx, now); if (x) many.push(x); });
const items = statItemsOf(many, ['FT8', 'FT4', 'WSPR']);
eq(spotStats(items, rx), lib.digiStats(items as DigiStatItem[], rx), 'spotStats = the page\'s digiStats (numbers, order, bearings)');
eq(spotStats(items.slice().reverse(), rx), lib.digiStats(items.slice().reverse() as DigiStatItem[], rx), '…in any order');
const am1 = amStatsMsg(spotStats(items, rx), { call: 'G0APR', km: 123.4 }, 3);
ok(am1.t === 'amStats' && am1.n === 6 && (am1.aprs as { km: number }).km === 123 && am1.aprsN === 3, 'the amStats message (the STATS card reads it)');

// ── 8. APRS, MESH, BEACONS, the overlay ──
const svg = '<svg xmlns="http://www.w3.org/2000/svg" width="28" height="28"><circle cx="14" cy="14" r="9"/></svg>';
eq(aprsSvgOk(svg), svg, 'our own APRS symbol passes');
eq(aprsSvgOk('<svg onload="x()"></svg>'), '', 'a symbol with a handler is refused');
const ap = aprsClean([{ key: 'G0APR-9', call: 'G0APR-9', lat: 51.6, lon: -0.2, svg, age: 30, trail: [[51.5, -0.3], [51.6, -0.2]] }, { key: 'bad', lat: 'x', lon: 0 }], 100);
eq(ap.length, 1, 'APRS: a station with no place dropped');
const af = aprsFeatures(ap, null);
ok(af.points.features.length === 1 && typeof (af.points.features[0].properties as Record<string, unknown>).img === 'string' && af.svgs.size === 1, 'APRS: its symbol as one picture');
eq((af.trails.features[0].geometry as GeoJSON.LineString).coordinates, [[-0.3, 51.5], [-0.2, 51.6]], 'APRS: the trail, lon/lat');
const amx = amClean({ mesh: [{ key: 'mesh:1', name: 'Node', net: 'MeshCore', lat: 51, lon: 0, age: 60, live: true, rt: { seg: [] } }], beacons: [{ key: 'bcn:4U1UN', call: '4U1UN', lat: 40.75, lon: -73.97, age: 100, bands: ['20m'], best: 2 }], live: 'mesh' });
const mf = meshFeatures(amx.mesh, true, null);
eq([(mf.features[0].properties as Record<string, unknown>).c, (mf.features[0].properties as Record<string, unknown>).r], ['#ff9f43', 7], 'MESH: MeshCore orange, bigger while it is the live layer');
ok(meshCard(amx.mesh[0], false, '#fff').keys?.[0]?.label === 'ROUTE' && meshCard(amx.mesh[0], true, '#fff').keys?.[0]?.label === 'HIDE ROUTE', 'MESH: the card\'s ROUTE key');
const bf = beaconFeatures(amx.beacons, false, rx, null);
eq((bf.lines.features[0].geometry as GeoJSON.LineString).coordinates, [[rx.lon, rx.lat], [-73.97, 40.75]], 'BEACONS: the dashed line from the receiver');
ok(beaconCard(amx.beacons[0], '#fff').lines[1].t.startsWith('Down to 10 W'), 'BEACONS: the card\'s power');
const ring = circleRing(0, 0, 1000, 36);
const kmTo = (p: [number, number]) => { const r = Math.PI / 180; return 6371 * Math.acos(Math.cos(p[1] * r) * Math.cos(p[0] * r)); };
ok(ring.every((q) => Math.abs(kmTo(q) - 1000) < 0.5), 'a footprint circle is 1000 km from its centre all round (great circle)');
const ov = overlayClean({ label: 'ISS PASS', colour: '#ff0', lines: [[[0, 0], [1, 1], ['x', 2]]], circles: [{ lat: 10, lon: 10, km: 2000 }], points: [{ lat: 5, lon: 5, label: 'AOS' }] }, 100)!;
eq([ov.label, ov.colour, ov.lines.features.length, ov.fills.features.length, ov.points.features.length], ['ISS PASS', '#ff0', 1, 1, 1], 'the overlay cleaned');
eq((ov.lines.features[0].geometry as GeoJSON.LineString).coordinates.length, 2, 'the overlay: a bad point dropped');
const fp = spotFitPoints(many, ap, amx.mesh, amx.beacons, SHOW_ALL, '1h');
eq(fp.length, many.length + 1 + 1 + 1, 'the auto fit frames the spots, APRS, mesh and beacons in the window');
eq(spotFitPoints(many, ap, amx.mesh, amx.beacons, { ...SHOW_ALL, mesh: false }, '1h').length, many.length + 2, '…not a layer switched off');

// ── 9. the KEYs ──
const lg = digiLegendItems({ FT8: 3, FT4: 1, JS8: 2 }, { modes: [{ m: 'FT8', colour: '#f00', ink: '#000', letter: '8' }, { m: 'FT4', colour: '#0f0', ink: '#000', letter: '4' }], rxSvg: null,
  aprs: { n: 1, on: true, leg: [{ svg, words: 'Car' }] }, overlay: { label: 'ISS PASS', colour: '#ff0' } });
eq(lg.filter((x) => x.k === 'row' && x.letter).map((x) => (x as { text: string; n?: string }).text + '=' + (x as { n?: string }).n), ['FT8=3', 'FT4=1', 'JS8=2', 'APRS (its symbol where it sends one)=1'], 'the AMATEUR KEY: a row per mode with its count (one not offered added), APRS');
ok(lg.some((x) => x.k === 'row' && (x as { svg?: string }).svg === svg) && lg.some((x) => x.k === 'row' && x.text === 'ISS PASS'), 'the KEY: APRS symbols, the overlay');
const cwl = legendFromHtml(cwLegendHtml());
eq([cwl.filter((x) => x.k === 'h').length, cwl.filter((x) => x.k === 'row').length], [2, 16], 'the CW KEY: BAND COLOUR (13 bands) and SNR / SIZE (3)');

// ── 10. HFDL ──
const nowS = Math.floor(now / 1000);
const acs = hfdlAircraftClean([
  { key: 'A1', flight: 'BAW123', reg: 'G-ABCD', icao: '400ABC', type: 'B77W', lat: 55, lon: -30, true_trk_valid: true, true_trk_deg: 270, bearing: 10, last_seen: nowS - 30, freq_khz: 8977, gs_id: 2, sig_level: -38.2, tracked_km: 1852, gnd_spd_kts: 480, msg_count: 7 },
  { key: 'A2', flight: '', reg: 'N123', lat: 40, lon: -50, bearing: 45, last_seen: nowS - 1000 },
  { key: 'A3', lat: null, lon: 1 }, { lat: 1, lon: 1 }, { key: 'A4', lat: 95, lon: 0 },
]);
eq(acs.map((a) => a.key), ['A1', 'A2'], 'HFDL aircraft: no place / no key / off the globe dropped');
eq([acs[0].hdg, acs[1].hdg], [270, 45], 'the true track when valid, else the bearing');
eq([acToneIx(nowS - 30, nowS), acToneIx(nowS - 200, nowS), acToneIx(nowS - 600, nowS), acToneIx(nowS - 1000, nowS)], [0, 1, 2, 3], 'aircraft tones by age: <2 · <5 · <15 min · older');
const gss = hfdlGroundClean([{ gs_id: 2, location: 'Shannon, Ireland', lat: 52.7, lon: -8.9, last_sig_level: -45, frequencies: [{ freq_khz: 8977, enabled: true }, { freq_khz: 11384, enabled: false }] },
  { gs_id: 3, lat: 40, lon: -74, last_sig_level: 0, last_heard: nowS - 7300 }, { gs_id: 4 }]);
eq(gss.map((g) => [g.id, g.name, g.sig]), [['2', 'Shannon, Ireland', -45], ['3', 'GS 3', null]], 'ground stations: a name or "GS id"; 0 dBFS = no signal');
eq([gsToneIx(-30), gsToneIx(-45), gsToneIx(-60), gsToneIx(null)], [0, 1, 2, 3], 'station tones: strong · medium · weak · no sig');
ok(hfAcSvg(0).includes('rgba(80,255,120,0.92)') && hfGsSvg(3).includes('stroke="rgba(200,40,40,0.90)"') && !hfGsSvg(0).includes('200,40,40'), 'the glyphs: the tone; the ✕ only when silent');
eq(rxOfDescription({ receiver: { gps: { lat: 51.5, lon: -0.1 } } }), { lat: 51.5, lon: -0.1 }, 'the receiver from /api/description');
eq(rxOfDescription({ receiver: { gps: { lat: 0, lon: 0 } } }), null, '…none at 0,0');
eq(hfdlLatest(acs)?.key, 'A1', 'the latest flight = the newest report');
const names = new Map(gss.map((g) => [g.id, g.name]));
eq(hfdlToast(hfdlLatest(acs), names), { cs: 'BAW123', gs: 'Shannon, Ireland', t: (nowS - 30) * 1000, key: 'A1', gsid: '2' }, 'the pill: callsign via station');
const acf = hfdlAcFeatures(acs, 'A1', null, nowS);
eq([(acf.features[0].properties as Record<string, unknown>).img, (acf.features[0].properties as Record<string, unknown>).rot, (acf.features[1].properties as Record<string, unknown>).img], ['hf-ac-0-g', 270, 'hf-ac-3'], 'the latest glows; turned to its track; the old one red');
eq((hfdlGsFeatures(gss, '2', null).features[0].properties as Record<string, unknown>).img, 'hf-gs-1-g', 'its station glows too');
const box = hfdlSnapBox(acs[0], gss[0]);
ok(box[0].lat < 52.7 - 0 && box[1].lat > 55 && box[0].lon <= -30 - 4 && box[1].lon >= -8.9 + 4, 'SNAP: the flight and its station padded 30 % (at least 4°)');
const ac1 = hfdlAcCard(acs[0], names, { lat: 51.5, lon: -0.1 }, '#fa0', now);
const tbl = Object.fromEntries((ac1.table ?? []).map((r) => [r[0], r[1]]));
ok(ac1.title === 'BAW123' && ac1.sub === '400ABC' && tbl.Freq === '8.977 MHz' && tbl.Via === 'Shannon, Ireland' && tbl.Signal.includes('-38.2 dBFS') && tbl.Tracked === '1,000 NM • 480 kts' && tbl.Msgs === '7' && tbl.Seen === '30s ago',
  'the aircraft card: Freq · Via · Signal · Tracked (NM) · Msgs · Seen');
eq([sigBars(-30), sigBars(-50), sigBars(-70), sigBars(0)], [3, 2, 1, 0], 'the signal bars');
eq(sigMeter(0).bars, '✕ NO SIG', 'no signal says so');
const g3 = hfdlGsCard(gss[1], null, '#fa0', nowS);
ok(g3.lines[0].t.includes('No sig — last 2h 1m ago') && g3.lines.some((l) => l.t === 'No frequencies listed'), 'a silent station: how long silent, no frequencies');
const g2 = hfdlGsCard(gss[0], { lat: 51.5, lon: -0.1 }, '#fa0', nowS);
eq(g2.table?.map((r) => r[1]), ['● ON', '○ off'], 'its frequencies ON / off');
const hr = hfdlRows(acs, rx, 10);
eq([hr.n, hr.rows[0].name, hr.rows[0].second, hr.rows[1].name], [2, 'BAW123', 'G-ABCD · B77W · HFDL', 'N123'], 'the LIST: newest first, flight or reg');
const hl = legendFromHtml(hfdlLegendHtml());
eq(hl.filter((x) => x.k === 'h').map((x) => x.text), ['AIRCRAFT AGE', 'GND STATION'], 'the HFDL KEY');

console.log(`native spot / HFDL maps: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
