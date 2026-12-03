#!/usr/bin/env node
/* test_adsb_layer.mjs — the PURE half of web/mapkit/adsblayer.js (VibeAdsbLayer.maths): distance and
 * bearing, dead-reckoning, the icon table, the altitude text, ring spacing, the fit / centred camera,
 * the auto-zoom decisions (calm under drift, prompt when an aircraft leaves the view) and the label
 * placer. Silent: no browser, no audio, no network. Also checks the generated copies are not stale.
 *
 *   node scripts/test_adsb_layer.mjs
 */
import { readFileSync, existsSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import vm from 'node:vm';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const SRC = path.join(root, 'web/mapkit/adsblayer.js');
const src = readFileSync(SRC, 'utf8');
const ctx = { console, Math, Number, String, Set, Map, Array, Object, JSON, isFinite, setTimeout, clearTimeout };
ctx.globalThis = ctx;
vm.createContext(ctx);
vm.runInContext(src, ctx, { filename: SRC });
const M = ctx.VibeAdsbLayer && ctx.VibeAdsbLayer.maths;

let fails = 0, passes = 0;
function ok(cond, what) { if (cond) passes++; else { fails++; console.error('FAIL', what); } }
function near(a, b, tol, what) { ok(Math.abs(a - b) <= tol, `${what}: ${a} vs ${b} (±${tol})`); }

ok(!!M, 'VibeAdsbLayer.maths is exported');
ok(!src.includes('`'), 'no backticks in adsblayer.js (the app injects it into a template literal)');

// ── distance, bearing, destination ──
near(M.distNm(0, 0, 1, 0), 60.04, 0.05, 'one degree of latitude ≈ 60 NM');
near(M.distNm(51.4700, -0.4543, 49.0097, 2.5479), 188, 2, 'Heathrow → Charles de Gaulle ≈ 188 NM');
near(M.bearingDeg(0, 0, 0, 1), 90, 1e-6, 'due east');
near(M.bearingDeg(0, 0, 1, 0), 0, 1e-6, 'due north');
near(M.bearingDeg(52, 0, 51, 1), 148, 2, 'south-east-ish');
{
  const d = M.destination(52.29, -0.85, 135, 100);
  near(M.distNm(52.29, -0.85, d.lat, d.lon), 100, 0.01, 'destination → distance round trip');
  near(M.bearingDeg(52.29, -0.85, d.lat, d.lon), 135, 0.01, 'destination → bearing round trip');
}
ok(M.cardinal(0) === 'N' && M.cardinal(135) === 'SE' && M.cardinal(359) === 'N' && M.cardinal(-90) === 'W', 'cardinal points');
near(M.wrapLon(179, -179), -181, 1e-9, 'wrapLon unwraps across the antimeridian');

// ── dead-reckoning ──
{
  const fix = { lat: 0, lon: 0, gs: 360, track: 90, t: 0 };
  const p = M.deadReckon(fix, 10000);          // 360 kt × 10 s = 1 NM east
  near(M.distNm(0, 0, p.lat, p.lon), 1, 0.001, 'dead-reckon 10 s at 360 kt = 1 NM');
  near(p.lat, 0, 1e-9, '…due east');
  const far = M.deadReckon(fix, 600000);
  near(M.distNm(0, 0, far.lat, far.lon), 360 * M.MAX_DR_S / 3600, 0.001, 'dead-reckoning holds after MAX_DR_S');
  const still = M.deadReckon({ lat: 1, lon: 2, gs: null, track: 90, t: 0 }, 5000);
  ok(still.lat === 1 && still.lon === 2, 'no speed → no movement');
  const early = M.deadReckon(fix, -5000);
  ok(early.lat === 0 && early.lon === 0, 'never reckons backwards');
}

// ── ★★ 11-28 the heading from two fixes (derivedFace — the server's vibe_aircraft_share.h derivedTrack, for an older server) ──
{
  const E = 0.5 / Math.cos(55.25 * Math.PI / 180);
  const a = { lat: 55, lon: -20, pt: 0, src: 'HFDL' }, b = { lat: 55.5, lon: -20 + E, pt: 600000, src: 'HFDL' };
  near(M.derivedFace(a, b), 45, 1.5, 'two HFDL fixes NE of each other: ≈ 45°');
  ok(M.derivedFace(a, { lat: 55.009, lon: -20, pt: 60000, src: 'HFDL' }) === null, 'fixes 1 km apart: none (jitter never spins it)');
  ok(M.derivedFace(a, { ...b, pt: 31 * 60000 }) === null, 'the previous fix over 30 min old: none');
  ok(M.derivedFace(a, { ...b, src: 'VDL2' }) === null, 'two sources: none');
  ok(M.derivedFace({ ...a, src: 'ADS-B' }, { ...b, src: 'ADS-B' }) === null, 'ADS-B never derives (it reports its track)');
  ok(M.derivedFace({ ...a, src: 'VDL2' }, { ...b, src: 'VDL2' }) !== null && M.derivedFace({ ...a, src: 'ACARS' }, { ...b, src: 'ACARS' }) !== null
     && M.derivedFace({ ...a, src: 'ADS-C' }, { ...b, src: 'ADS-C' }) !== null, 'VDL2, ACARS and ADS-C derive too');
  ok(M.DERIVE_MIN_KM === 2 && M.DERIVE_MAX_GAP_MS === 1800000, 'the server\'s numbers: 2 km, 30 min');
}

// ── the icon table ──
const want = { A1: 'light', A2: 'regional', A3: 'jet', A4: 'b757', A5: 'heavy', A6: 'fighter', A7: 'heli',
               B1: 'glider', B2: 'balloon', B3: 'parachute', B4: 'ultralight', B6: 'uav', B7: 'space',
               C1: 'ground', C2: 'ground', C3: 'obstacle', A0: 'jet', '': 'jet', ZZ: 'jet', a5: 'heavy' };
for (const [c, k] of Object.entries(want)) ok(M.iconFor(c) === k, `category ${JSON.stringify(c)} → ${k} (got ${M.iconFor(c)})`);
ok(M.iconFor(undefined) === 'jet', 'no category → generic jet');
for (const k of new Set(Object.values(want))) ok(ctx.VibeAdsbLayer.ICONS.includes(k), `an icon is drawn for ${k}`);
{
  const svg = ctx.VibeAdsbLayer.iconSvg('heavy', '80,255,120', 0.9, 45);
  ok(svg.startsWith('<svg') && svg.includes('rotate(45.0,20,20)'), 'iconSvg rotates about the centre');
  ok(ctx.VibeAdsbLayer.iconSvg('balloon', '1,2,3', 1, 45).includes('rotate(0,20,20)'), 'a balloon never rotates');
}

// ── altitude / vertical rate text ──
ok(M.altText(35000) === '35,000 ft', 'feet, always (Stuart 2026-10-24) — no flight levels');
ok(M.altText(12240) === '12,200 ft', 'to the nearest hundred, with the thousands comma');
ok(M.altText(3420) === '3,400 ft', 'low altitude in feet too');
ok(M.altText('ground') === 'GND', 'on the ground');
ok(M.altText(undefined) === '—', 'unknown altitude');
ok(M.altShort(36975) === '37,000 ft' && M.altShort(2500) === '2,500 ft' && M.altShort(null) === '', 'label altitude = the list\'s format');
ok(M.vsText(50) === 'level' && M.vsText(1216).startsWith('↑ 1,216') && M.vsText(-640).startsWith('↓ 640'), 'vertical rate (the arrow says which way, no sign)');
ok(M.vsLabel(-1920) === 'Descent' && M.vsLabel(1216) === 'Climb' && M.vsLabel(40) === 'Level' && M.vsLabel(null) === 'Vertical',
   'the card row is named Descent / Climb / Level (Stuart: a descending aircraft read "Climb")');
ok(M.vsCardText(0, 37000) === 'cruising' && M.vsCardText(64, 3000) === 'level' && M.vsCardText(-1920, 20700).startsWith('↓ 1,920'),
   'level at FL200+ reads cruising, lower reads level (a hold is not a cruise)');

// ── the trail: the step rule, and the blended altitude gradient ──
{
  const tr = [];
  ok(M.trailPush(tr, 51.0, -1.0, 20000) && tr.length === 1, 'trail: the first point is kept');
  ok(!M.trailPush(tr, 51.001, -1.0, 20000), 'trail: under 0.3 NM and 250 ft, not kept');
  ok(M.trailPush(tr, 51.001, -1.0, 19700), 'trail: 300 ft of descent is a point, however close');
  ok(M.trailPush(tr, 51.01, -1.0, 19700), 'trail: 0.5 NM on is a point');
  const big = [];
  for (let i = 0; i < M.TRAIL_MAX + 5; i++) M.trailPush(big, 50 + i * 0.01, 0, 1000);
  ok(big.length <= M.TRAIL_MAX && big.length > M.TRAIL_MAX / 2, 'trail: at the cap it halves, it does not grow');
  // a Heathrow arrival: FL400 down to 2 000 ft — violet at the start, orange-red at the head
  const pts = [];
  for (let i = 0; i <= 50; i++) pts.push([52.5 - i * 0.02, -1.5 + i * 0.01, 40000 - i * 760]);
  const g = M.trailGradient(pts, 'dark', 1);
  ok(g && g[0] === 'interpolate' && g[2][0] === 'line-progress', 'gradient: a line-progress interpolate');
  const stops = [];
  for (let i = 3; i < g.length; i += 2) stops.push([g[i], g[i + 1]]);
  ok(stops.every((st, i) => i === 0 || st[0] > stops[i - 1][0]), 'gradient: stops rise strictly');
  const hue = (c) => Number(/hsl\((\d+)/.exec(c)[1]);
  ok(hue(stops[0][1]) === Math.round(M.altHue(40000)) && hue(stops[stops.length - 1][1]) === Math.round(M.altHue(2000)),
     'gradient: FL400 violet at the old end, 2 000 ft orange at the head — the altitude arrows\' colours');
  ok(stops.length > 20, 'gradient: blended (many stops), not three bands');
  const half = M.trailGradient(pts, 'dark', 0.5);
  ok(half[half.length - 1] === 'rgba(0,0,0,0)' && half.some((v, i) => i > 2 && typeof v === 'number' && v > 0.49 && v < 0.52 && half[i + 1] === 'rgba(0,0,0,0)'),
     'gradient: the draw-in — drawn to half, transparent beyond');
  ok(M.trailGradient([[51, 0, 1000]], 'dark', 1) === null, 'gradient: one point is no line');
  const unk = M.trailGradient([[51, 0, null], [51.1, 0, 30000], [51.2, 0, null]], 'dark', 1);
  ok(unk && unk.length >= 7, 'gradient: unknown altitudes take a known one');
  // ★★★ b101 a DATALINK trail (Stuart 12-03): HFDL check-ins 15 min apart, each fix timed — the gaps dashed, never solid
  const T = 1.8e9;
  const dl = [[53, -15, null, T], [53.5, -17, 35000, T + 900], [53.6, -17.3, 35000, T + 1100], [54, -19, 36000, T + 2000], [54.1, -19.2, null]];
  const gaps = M.trailGaps(dl);
  ok(JSON.stringify(gaps) === '[true,false,true,false]', 'datalink: over 5 min between timed fixes is a gap; the live head (no time) is not: ' + JSON.stringify(gaps));
  ok(M.trailGaps(pts).every((x) => !x), 'an ADS-B trail (no times) never has a gap');
  const dg = M.trailGradient(dl, 'dark', 1, gaps);
  const dstops = [];
  for (let i = 3; i < dg.length; i += 2) dstops.push([dg[i], dg[i + 1]]);
  ok(dstops.every((st, i) => i === 0 || st[0] > dstops[i - 1][0]), 'datalink gradient: stops still rise strictly');
  ok(dstops.filter((st) => st[1] === 'rgba(0,0,0,0)').length === 4, 'datalink gradient: both gaps transparent in the solid line (two stops each)');
  const gl = M.trailGapLines(dl, 'dark', 1, gaps);
  ok(gl.length === 2 && gl.every((f) => f.geometry.coordinates.length === 2 && /^hsl/.test(f.properties.c)), 'the gaps as dashed lines, altitude-coloured');
  ok(gl[1].properties.c === M.altColour(35000, 'dark'), 'a gap takes the altitude known at its start');
  ok(M.trailGapLines(dl, 'dark', 0.2, gaps).length <= 1, 'the draw-in reveals the gaps as it reaches them');
  ok(M.trailGapLines(pts, 'dark', 1, M.trailGaps(pts)).length === 0, 'no gap lines on an ADS-B trail');
}
ok(M.emergencyOf({ squawk: '7700' }) === 'EMERGENCY 7700' && M.emergencyOf({ emergency: 'none' }) === '' &&
   M.emergencyOf({ emergency: 'general' }) === 'EMERGENCY' && M.emergencyOf({}) === '', 'emergency states');

// ── ring spacing ──
ok(M.ringStep(0.5, 110) === 50, '0.5 NM/px at 110 px → 50 NM rings');
ok(M.ringStep(0.02, 110) === 2, 'close in → 2 NM rings');
ok(M.ringStep(8, 110) === 1000, 'far out → 1000 NM rings');
{
  // ★ The step never shrinks as the view zooms OUT (monotonic in NM per pixel).
  let prev = 0, mono = true;
  for (let z = 12; z >= 2; z -= 0.1) { const s = M.ringStep(M.nmPerPx(52, z, 512), 110); if (s < prev) mono = false; prev = s; }
  ok(mono, 'ring step is monotonic with zoom');
}

// ── the camera ──
const rx = { lat: 52.29, lon: -0.85 };
const VIEW = { w: 800, h: 600, pad: 48, tileSize: 512, minZoom: 1.5, maxZoom: 10 };
{
  const pts = [M.destination(rx.lat, rx.lon, 0, 60), M.destination(rx.lat, rx.lon, 200, 120), M.destination(rx.lat, rx.lon, 80, 30)];
  const cam = M.cameraFor(Object.assign({ points: pts, rx, fit: false }, VIEW));
  ok(cam.center.lat === rx.lat && cam.center.lon === rx.lon, 'fit off: receiver dead centre');
  ok(!M.anyOutside(pts, cam, VIEW.w, VIEW.h, VIEW.pad - 1, 512), 'fit off: every aircraft inside the padded view');
  // ★ "just" contains: a quarter of a zoom level closer and something falls out.
  ok(M.anyOutside(pts, { center: cam.center, zoom: cam.zoom + 0.25 }, VIEW.w, VIEW.h, VIEW.pad, 512), 'fit off: the view is as close as it can be');
}
{
  // Traffic mostly to the SOUTH-EAST: the receiver ends up towards the TOP-LEFT and the zoom is closer.
  const pts = [100, 120, 140, 160].map((b, i) => M.destination(rx.lat, rx.lon, b, 60 + 25 * i));
  const fit = M.cameraFor(Object.assign({ points: pts, rx, fit: true }, VIEW));
  const centred = M.cameraFor(Object.assign({ points: pts, rx, fit: false }, VIEW));
  const o = M.screenOffset(fit, rx.lat, rx.lon, 512);
  ok(o.x < 0 && o.y < 0, `fit on: receiver in the top-left (offset ${o.x.toFixed(0)}, ${o.y.toFixed(0)})`);
  ok(fit.zoom > centred.zoom + 0.5, `fit on zooms closer than centred (${fit.zoom.toFixed(2)} vs ${centred.zoom.toFixed(2)})`);
  ok(!M.anyOutside(pts.concat([rx]), fit, VIEW.w, VIEW.h, VIEW.pad - 1, 512), 'fit on: receiver and aircraft all inside');
}
{
  const none = M.cameraFor(Object.assign({ points: [], rx, fit: true, emptyZoom: 7 }, VIEW));
  ok(none && none.zoom === 7 && none.center.lat === rx.lat, 'no aircraft: the receiver at the empty zoom');
  ok(M.cameraFor(Object.assign({ points: [], rx: null }, VIEW)) === null, 'nothing at all: no camera');
  const one = M.cameraFor(Object.assign({ points: [{ lat: rx.lat, lon: rx.lon }], rx, fit: false }, VIEW));
  ok(one.zoom === VIEW.maxZoom, 'an aircraft overhead: clamped to maxZoom, never street level');
  const noRx = M.cameraFor(Object.assign({ points: [{ lat: 10, lon: 10 }, { lat: 11, lon: 12 }], rx: null, fit: false }, VIEW));
  near(noRx.center.lat, 10.5, 0.05, 'no receiver: always fits the box');
  // Across the antimeridian: a box of 2 degrees, not 358.
  const am = M.cameraFor(Object.assign({ points: [{ lat: 0, lon: 179 }, { lat: 0, lon: -179 }], rx: null, fit: true }, VIEW));
  ok(am.zoom > 5, `antimeridian: a small box (zoom ${am.zoom.toFixed(2)})`);
}

// ── auto-zoom: prompt OUT, patient IN, calm under drift ──
{
  const az = new M.AutoZoom();
  const cur = { center: rx, zoom: 7 };
  // An aircraft appears 200 NM out: out at once.
  const pts = [M.destination(rx.lat, rx.lon, 90, 200)];
  const tgt = M.cameraFor(Object.assign({ points: pts, rx, fit: false }, VIEW));
  const out = M.anyOutside(pts, cur, VIEW.w, VIEW.h, 24, 512);
  ok(out, 'the 200 NM arrival is outside the old view');
  const g = az.decide(10000, cur, tgt, out, VIEW.w, VIEW.h, 512, false);
  ok(g && g.zoom < tgt.zoom && Math.abs(g.zoom - (tgt.zoom - az.slack)) < 1e-9, 'zooms out at once, with slack');
  ok(az.decide(10500, cur, tgt, true, VIEW.w, VIEW.h, 512, false) === null, 'never twice inside minGap');
  ok(az.decide(20000, cur, tgt, true, VIEW.w, VIEW.h, 512, true) === null, 'never while a move is running');
}
{
  // It drops off: back IN to the next furthest — only after it has stayed that way for inHold.
  const az = new M.AutoZoom();
  const cur = { center: rx, zoom: 5 };
  const tgt = M.cameraFor(Object.assign({ points: [M.destination(rx.lat, rx.lon, 10, 40)], rx, fit: false }, VIEW));
  ok(tgt.zoom > cur.zoom + az.inHyst, 'the near aircraft wants a much closer view');
  let moved = null, at = 0;
  for (let t = 0; t <= 6000 && !moved; t += 1000) { moved = az.decide(t, cur, tgt, false, VIEW.w, VIEW.h, 512, false); at = t; }
  ok(moved && at >= az.inHold, `zooms in only after inHold (at ${at} ms)`);
}
{
  // ★★ CALM: twenty aircraft drifting and jittering for five minutes, the view following them. The camera
  //    may move, but rarely — never the once-a-second nudging that reads as a nervous map.
  const az = new M.AutoZoom();
  let cur = null, moves = 0;
  const base = Array.from({ length: 20 }, (_, i) => ({ b: i * 18, d: 20 + (i * 7) % 90, gs: 250 + (i * 31) % 200, trk: (i * 47) % 360 }));
  for (let t = 0; t <= 300000; t += 1000) {
    const pts = base.map((a) => {
      const p = M.destination(rx.lat, rx.lon, a.b, a.d);
      const q = M.destination(p.lat, p.lon, a.trk, a.gs * t / 3600000);         // flying on
      return M.destination(q.lat, q.lon, (t * 7) % 360, 0.05);                   // ±0.05 NM position noise
    });
    const tgt = M.cameraFor(Object.assign({ points: pts, rx, fit: true }, VIEW));
    if (!cur) { cur = { center: tgt.center, zoom: tgt.zoom - az.slack }; continue; }
    const g = az.decide(t, cur, tgt, M.anyOutside(pts, cur, VIEW.w, VIEW.h, 24, 512), VIEW.w, VIEW.h, 512, false);
    if (g) { moves++; cur = g; }
  }
  ok(moves <= 8, `five minutes of drifting traffic moved the camera ${moves} times (≤ 8)`);
  console.log(`  (calm check: ${moves} camera moves in 300 s of drift)`);
}

// ── labels ──
{
  const items = [{ id: 'a', x: 100, y: 100, w: 50, h: 24, pri: 3 }, { id: 'b', x: 100, y: 108, w: 50, h: 24, pri: 1 },
                 { id: 'c', x: 400, y: 300, w: 50, h: 24, pri: 2 }];
  const first = M.placeLabels(items, new Set(), 800, 600, 60);
  ok(first.has('b') && !first.has('a') && first.has('c'), 'overlapping labels: the higher priority wins');
  const sticky = M.placeLabels(items, new Set(['a']), 800, 600, 60);
  ok(sticky.has('a') && !sticky.has('b'), 'a label already shown keeps its place (no flicker)');
  const edge = M.placeLabels([{ id: 'e', x: 780, y: 100, w: 50, h: 24, pri: 0 }], new Set(), 800, 600, 60);
  ok(!edge.has('e'), 'a label that would run off the edge is not drawn');
  const many = Array.from({ length: 200 }, (_, i) => ({ id: 'm' + i, x: (i % 20) * 40, y: Math.floor(i / 20) * 60 + 20, w: 30, h: 22, pri: i }));
  ok(M.placeLabels(many, new Set(), 800, 600, 60).size <= 60, 'label count capped');
}

// ── animation curves ──
{
  let lo = 1, hi = 0;
  for (let t = 0; t < 2400; t += 10) { const b = M.breath(t); lo = Math.min(lo, b); hi = Math.max(hi, b); }
  near(lo, 0.15, 0.01, 'breath floor = the HFDL pglow 0.15'); near(hi, 1, 0.01, 'breath peak');
  near(M.easeInOut(0), 0, 1e-12, 'ease starts at 0'); near(M.easeInOut(1), 1, 1e-12, 'ease ends at 1');
  ok(M.GLIDE_MS === 2200 && M.RING_MS === 1400 && M.RING_REPEATS === 3 && M.BREATHE_MS === 1200, 'the HFDL constants');
}

// ── military (Stuart, 2026-10-24): blue, from the military address blocks we are sure of and military callsigns ──
{
  ok(M.isMilitary({ hex: '43c0a1' }), 'UK military block 43C000-43CFFF');
  ok(M.isMilitary({ hex: 'ae1234' }), 'US military block AE0000-AFFFFF');
  ok(!M.isMilitary({ hex: '4840d6', flight: 'KLM1023' }), 'an airliner is not military');
  ok(M.isMilitary({ hex: '400001', flight: 'RRR4951' }), 'an RAF callsign');
  ok(M.isMilitary({ hex: 'a00001', flight: 'RCH871' }), 'a US airlift callsign');
  ok(!M.isMilitary({ hex: '~43c0a1' }), 'a non-ICAO (~) address is not read as a block');
  ok(!M.isMilitary({ hex: '400001', flight: 'RRRX' }), 'a callsign must carry digits after the prefix');
  // ★★ V12 aircraft data: the server's mil:1 wins (its block table + the Mictronics flag), else the rule above
  ok(M.isMilitary({ hex: '3f1234', mil: 1 }), 'the server says military (a German block we do not list)');
  ok(!M.isMilitary({ hex: '3f1234' }), '…and without the server it is not');
}
{
  // ── V12 aircraft data in the card: the small pure helpers ──
  ok(M.engText('2J') === '2 \u00d7 jet' && M.engText('4T') === '4 \u00d7 turboprop' && M.engText('') === '' && M.engText('9Z') === '', 'engines in words');
  ok(M.flagEmoji('gb') === '\u{1F1EC}\u{1F1E7}' && M.flagEmoji('G') === '' && M.flagEmoji('<b') === '', 'flag emoji from ISO alpha-2 only');
  ok(M.routeShort({ from: 'EHAM', to: 'EGSS', fromIata: 'AMS', toIata: 'STN', plausible: true }) === 'AMS \u2192 STN', 'route short, IATA');
  ok(M.routeShort({ from: 'EHAM', to: 'EGSS', fromIata: 'AMS' }) === 'EHAM \u2192 EGSS', 'route short, ICAO when an end lacks IATA');
  ok(M.routeShort({ from: 'EHAM', to: 'EGSS', plausible: false }) === '', 'an implausible route is not shown short');
  ok(M.opBadge({ op: 'RYR' }) === 'RYR' && M.opBadge({ op: '<s>' }) === '' && M.opBadge({}) === '', 'operator badge');
  ok(M.imgKey('RYR-B738') === 'RYR-B738' && M.imgKey('../etc') === '' && M.imgKey('a/b') === '' && M.imgKey('x'.repeat(41)) === '', 'image keys are the server index\'s keys only');
  ok(M.WAKE.H === 'Heavy' && M.WAKE.J === 'Super', 'wake categories');
  ok(M.shortAirport('London Luton Airport') === 'London Luton' && M.shortAirport('Belfast International Airport') === 'Belfast'
     && M.shortAirport('RAF Lakenheath') === 'RAF Lakenheath', 'airport names shortened for the card');
  ok(M.toneKey({ hex: '43c0a1', seen_pos: 1 }) === 'military', 'military takes the blue');
  ok(M.toneKey({ hex: '43c0a1', squawk: '7700', seen_pos: 1 }) === 'alert', 'an emergency still wins over military');
  ok(M.toneKey({ hex: '43c0a1', alt_baro: 'ground' }) === 'ground', 'on the ground is still grey');
}

// ── the altitude arrow: direction from the vertical rate, colour from the altitude, fading through the spectrum ──
{
  ok(M.trendOf({ alt_baro: 20000, baro_rate: 1500 }) === '\u25B2', 'climbing = up arrow');
  ok(M.trendOf({ alt_baro: 20000, baro_rate: -900 }) === '\u25BC', 'descending = down arrow');
  ok(M.trendOf({ alt_baro: 35000, baro_rate: 64 }) === '\u25CF', 'level (within 300 ft/min) = the dot');
  ok(M.trendOf({ alt_baro: 'ground' }) === '' && M.trendOf({ flight: 'X' }) === '', 'nothing on the ground or without an altitude');
  near(M.altHue(0), 15, 0.01, 'near the ground: orange-red');
  near(M.altHue(10000), 120, 0.01, '10 000 ft: green');
  near(M.altHue(40000), 285, 0.01, 'FL400: violet');
  ok(M.altHue(15000) > 120 && M.altHue(15000) < 180, 'between the stops it fades (15 000 ft between green and cyan)');
  ok(M.altHue(60000) === 285 && M.altHue(-50) === 15, 'clamped at both ends');
}

// ── ONE ALTITUDE COLOUR, THREE READERS: the layer, the web client's list and the app's list must agree ──
{
  for (const rel of ['web/client/src/adsb.ts', 'src/services/adsbList.ts']) {
    const t = readFileSync(path.join(root, rel), 'utf8');
    const m = t.match(/ALT_HUES[^=]*=\s*(\[\[[^;]*\]\])/);
    ok(!!m && JSON.stringify(JSON.parse(m[1])) === JSON.stringify(M.ALT_HUES), `${rel} uses the layer's altitude colours`);
  }
}

// ── ONE MILITARY RULE, THREE READERS ──
{
  const lay = readFileSync(path.join(root, 'web/mapkit/adsblayer.js'), 'utf8');
  const blocks = (t) => (t.match(/MIL_BLOCKS[^=]*=\s*(\[\[[^;]*\]\])/) || [])[1];
  const calls = (t) => (t.match(/MIL_CALLS\s*=\s*(\/[^\n;]*\/)/) || [])[1];
  for (const rel of ['web/client/src/adsb.ts', 'src/services/adsbList.ts']) {
    const t = readFileSync(path.join(root, rel), 'utf8');
    ok(blocks(t) === blocks(lay) && !!blocks(lay), `${rel} uses the layer's military address blocks`);
    ok(calls(t) === calls(lay) && !!calls(lay), `${rel} uses the layer's military callsigns`);
  }
  // ★ Stuart, 2026-10-24: the key says "Military", not the hedged "military (where it can be told)".
  ok(/legRow\(TONE\.military, '\\u2708', 'Military'\)/.test(lay) && !/can be told/.test(lay), 'the legend row reads "Military"');
}

// ── the live list's corner: the cheaper inset, and the camera kept clear of it ──
{
  const wide = M.insetFor({ corner: 'bottom-left', w: 420, h: 340 }, 2000, 1100);
  ok(wide.l === 420 && wide.b === 0, 'wide screen: a left margin costs less than a bottom one');
  const phone = M.insetFor({ corner: 'bottom-left', w: 360, h: 260 }, 390, 780);
  ok(phone.b === 260 && phone.l === 0, 'phone: a bottom margin costs less than a left one');
  const none = M.insetFor(null, 800, 600);
  ok(!none.l && !none.r && !none.t && !none.b, 'no obstacle, no inset');
  const capped = M.insetFor({ corner: 'bottom-left', w: 2000, h: 2000 }, 800, 600);
  ok(capped.l <= 480 && capped.b <= 360, 'an inset never takes more than 60 % of the view');
}

// ── V12 beta94 THE RANGE OUTLINE's ring (rangeRing), closed — ★ b96-rangefeed its vertices on the BOUNDARIES between bins,
//    at the further of the two, so a bin's whole edge is at least its range (every counted position on or inside) ──
{
  const km = new Array(360).fill(0);
  ok(M.rangeRing(52.29, -0.85, km) === null, 'range outline: nothing heard = no ring');
  km[0] = 100;
  ok(M.rangeRing(52.29, -0.85, km) === null, 'range outline: one bearing (two boundary vertices) is not an outline');
  km[90] = 200; km[180] = 300; km[270] = 50;
  const r = M.rangeRing(52.29, -0.85, km);
  ok(r && r.length === 9 && r[0][0] === r[8][0] && r[0][1] === r[8][1], 'range outline: four lone bearings → a closed ring of eight (both ends of each bin)');
  near(M.distNm(52.29, -0.85, r[4][1], r[4][0]) * 1.852, 300, 0.5, 'range outline: bin 180 drawn at its 300 km…');
  near(M.bearingDeg(52.29, -0.85, r[4][1], r[4][0]), 180, 0.05, '…from its lower boundary (180°)');
  near(M.bearingDeg(52.29, -0.85, r[5][1], r[5][0]), 181, 0.05, '…to its upper one (181°)');
  ok(M.rangeRing(NaN, 0, km) === null && M.rangeRing(1, 1, null) === null, 'range outline: no centre or no bins = none');
}
// ── ★★ b96-rangefeed (Stuart 11-27, "range ring still too slow to update": the furthest aircraft sat outside the line).
//    EVERY POSITION THAT COUNTED IS ON OR INSIDE THE LINE, wherever in its 1° bin it was — through the real shape rule.
//    The old ring (a vertex on each bin's middle) drew a bin's range only at its middle: its edges were cut short by the
//    lower neighbour, so the aircraft that set it, near a bin edge, was up to a few km outside. ──
{
  const C = [52.29, -0.85];
  const inside = (ring, lat, lon) => { let c = false; for (let i = 0, j = ring.length - 1; i < ring.length; j = i++) { const [xi, yi] = ring[i], [xj, yj] = ring[j]; if ((yi > lat) !== (yj > lat) && lon < (xj - xi) * (lat - yi) / (yj - yi) + xi) c = !c; } return c; };
  let seed = 11; const rnd = () => ((seed = (seed * 16807) % 2147483647) / 2147483647);
  const km = new Array(360).fill(0), pts = [];
  // a real-looking sky: 300 believed positions, 60–380 km, bearings anywhere in their bins (the live outline's own offer)
  for (let k = 0; k < 300; k++) { const b = rnd() * 360, d = 60 + 320 * rnd(); const p = M.destination(C[0], C[1], b, d * 1000 / 1852); if (M.rangeOffer(km, C[0], C[1], p.lat, p.lon)) pts.push(p); }
  const ring = M.rangeRing(C[0], C[1], M.rangeShape(km));
  // the counted positions themselves, a hair (0.1 %) in — on the line counts as on it
  let out = 0, worst = 0;
  for (const p of pts) {
    const b = M.bearingDeg(C[0], C[1], p.lat, p.lon), d = M.distNm(C[0], C[1], p.lat, p.lon);
    const q = M.destination(C[0], C[1], b, d * 0.999);
    if (!inside(ring, q.lat, q.lon)) { out++; worst = Math.max(worst, d * 1.852); }
  }
  ok(pts.length > 150 && out === 0, `range outline: every one of ${pts.length} counted positions is on or inside the line (${out} outside, furthest ${worst.toFixed(0)} km)`);
  // the worst case for the old ring: a bin's furthest at its very edge beside a lower neighbour
  const k2 = new Array(360).fill(100); k2[40] = 300;
  const r2 = M.rangeRing(C[0], C[1], M.rangeShape(k2));
  const edge = M.destination(C[0], C[1], 40.02, 300 * 0.999 * 1000 / 1852), edge2 = M.destination(C[0], C[1], 40.98, 300 * 0.999 * 1000 / 1852);
  ok(inside(r2, edge.lat, edge.lon) && inside(r2, edge2.lat, edge2.lon), 'range outline: a 300 km catch at either edge of its bin is inside (the old ring left it ~4.5 km out)');
}

// ── V12 beta95 THE LIVE OUTLINE (rangeConsistent / rangeOffer / rangeMerge) and NO NEEDLES (rangeSmooth) ──
{
  const t0 = 1000000;
  ok(!M.rangeConsistent(null, { lat: 52, lon: 0, t: t0 }), 'live outline: a first position proves nothing');
  ok(M.rangeConsistent({ lat: 52, lon: 0, t: t0 }, { lat: 52.05, lon: 0, t: t0 + 10000 }), 'live outline: 3 NM in 10 s (1 080 kt) is flight');
  ok(!M.rangeConsistent({ lat: 52, lon: 0, t: t0 }, { lat: 53, lon: 0, t: t0 + 10000 }), 'live outline: 60 NM in 10 s is a bad fix');
  ok(M.rangeConsistent({ lat: 52, lon: 0, t: t0 }, { lat: 52.003, lon: 0, t: t0 }), 'live outline: the same block (dt 0) floors at 1 s');
  const km = new Array(M.RANGE_BINS).fill(0);
  const east = M.destination(52.29, -0.85, 90.4, 100);         // 100 NM at 90.4° → bin 90
  ok(M.rangeOffer(km, 52.29, -0.85, east.lat, east.lon) && Math.abs(km[90] - 185.2) < 0.2, 'live outline: 100 NM east grows bin 90 to 185 km');
  ok(!M.rangeOffer(km, 52.29, -0.85, M.destination(52.29, -0.85, 90.6, 50).lat, M.destination(52.29, -0.85, 90.6, 50).lon), 'live outline: nearer on the same bearing never shrinks it');
  const far = M.destination(52.29, -0.85, 200, 400);           // 741 km: past the 650 km cap
  ok(!M.rangeOffer(km, 52.29, -0.85, far.lat, far.lon) && km[200] === 0, 'live outline: beyond 650 km is a bad fix, not range');
  const merged = M.rangeMerge([10, 0, 30], [5, 20]);
  ok(merged.length === 3 && merged[0] === 10 && merged[1] === 20 && merged[2] === 30, 'live outline: merge = max per bearing (server + live)');
  ok(M.rangeMerge(null, [1, 2])[1] === 2, 'live outline: no server outline = the live one');
}
{
  // a lone far aircraft among unheard bearings: a bump (neighbours lent 90 % / 75 %), never lowered itself
  const km = new Array(360).fill(0);
  km[0] = 100; km[90] = 100; km[180] = 100; km[270] = 300;
  const sm = M.rangeSmooth(km);
  ok(sm[270] === 300 && Math.abs(sm[269] - 270) < 1e-9 && Math.abs(sm[271] - 270) < 1e-9 && Math.abs(sm[268] - 225) < 1e-9, 'no needles: a far bearing lends its ±2° neighbours 90 % / 75 %');
  ok(sm[267] === 0 && sm[273] === 0, 'no needles: nothing beyond ±2°');
  ok(sm[0] === 100 && Math.abs(sm[359] - 90) < 1e-9 && Math.abs(sm[2] - 75) < 1e-9, 'no needles: wraps through north');
  const flat = new Array(360).fill(120);
  ok(M.rangeSmooth(flat).every((v) => v === 120), 'no needles: a smooth outline is unchanged');
  const spike = new Array(360).fill(100); spike[45] = 200;
  const ss = M.rangeSmooth(spike);
  ok(ss[45] === 200 && ss[44] === 180 && ss[46] === 180 && ss[43] === 150 && ss[48] === 100, 'no needles: one far bearing in a full ring becomes a bump');
  const r = M.rangeRing(52.29, -0.85, sm);
  ok(r && r.length === 4 * 6 + 1, 'no needles: the ring joins only heard (and lent) bearings — no dive to the receiver');
}

// ── ★★★ beta96 THE OUTLINE'S SHAPE (rangeShape — Stuart 11-26: "still a STAR" on the Sony / Almere) ──
{
  ok(M.RANGE_GAP_DEG === 10 && M.RANGE_CLOSE_DEG === 4 && M.RANGE_TAPER === 0.03 && M.RANGE_SPREAD_DEG === 8, 'shape: the named constants (gap 10°, close ±4°, taper 3 %/°, spread ±8°)');
  // a STARRY set: a dense near core (60–90 km, dips where few aircraft were) plus a few far aircraft at isolated bearings,
  // and a sea sector 200°–239° with nothing heard
  let seed = 7; const rnd = () => ((seed = (seed * 16807) % 2147483647) / 2147483647);
  const km = new Array(360).fill(0);
  for (let i = 0; i < 360; i++) if (i < 200 || i >= 240) km[i] = rnd() < 0.3 ? 0 : 60 + 30 * rnd();   // sparse core: 30 % empty, short runs
  for (const [b, r] of [[20, 280], [75, 310], [130, 260], [300, 290], [341, 240]]) km[b] = r;          // the needles
  for (let i = 200; i < 240; i++) km[i] = 0;
  const sh = M.rangeShape(km);
  let worst = 0, at = -1;
  for (let i = 0; i < 360; i++) {
    if (!(sh[i] > 0)) continue;
    const a = sh[(i + 4) % 360], b = sh[(i + 356) % 360];
    if (!(a > 0) || !(b > 0)) continue;     // an edge of the gap: no neighbour 4° that way
    const r = sh[i] / Math.max(a, b);
    if (r > worst) { worst = r; at = i; }
  }
  ok(worst <= 1.25, `shape: no vertex more than 25 % longer than both its neighbours 4° away (worst ${worst.toFixed(3)} at ${at}°)`);
  let rawWorst = 0;
  for (let i = 0; i < 360; i++) { const a = km[(i + 4) % 360], b = km[(i + 356) % 360]; if (km[i] > 0 && a > 0 && b > 0) rawWorst = Math.max(rawWorst, km[i] / Math.max(a, b)); }
  ok(rawWorst > 2, `shape: …where the raw maxima were a star (worst ${rawWorst.toFixed(2)})`);
  ok(km.every((v, i) => sh[i] >= v), 'shape: no bearing is ever lowered — each true furthest point stays on (or inside) the outline');
  ok(sh[75] === 310, 'shape: the furthest aircraft (310 km at 75°) is a vertex of the outline');
  let gapDrawn = 0; for (let i = 200; i < 240; i++) if (sh[i] > 0) gapDrawn++;
  ok(gapDrawn === 0, `shape: the 40° sea sector invents no range (${gapDrawn} bearings drawn there)`);
  // the dips: an empty or low bearing between two well-heard ones is lifted to their level
  const dip = new Array(360).fill(100); dip[50] = 0; dip[51] = 40; dip[52] = 0;
  const dd = M.rangeShape(dip);
  ok(dd[50] >= 100 && dd[51] >= 100 && dd[52] >= 100, `shape: a dip between well-heard bearings is closed (${dd[50]}, ${dd[51]}, ${dd[52]})`);
  // no spokes: the ring has no vertex at the receiver and no vertex in the gap
  const ring = M.rangeRing(52.29, -0.85, sh);
  const nearRx = ring.filter((p) => M.distNm(52.29, -0.85, p[1], p[0]) < 5).length;
  const inGap = ring.slice(0, -1).filter((p) => { const b = M.bearingDeg(52.29, -0.85, p[1], p[0]); return b > 200.5 && b < 239.5; }).length;
  ok(nearRx === 0 && inGap === 0, `shape: the outline closes across the gap — no spoke to the receiver (${nearRx}), no vertex in the gap (${inGap})`);
  // a smooth outline is unchanged; an empty one stays empty
  ok(M.rangeShape(new Array(360).fill(120)).every((v) => v === 120), 'shape: a smooth outline is unchanged');
  ok(M.rangeShape(new Array(360).fill(0)).every((v) => v === 0), 'shape: nothing heard = nothing drawn');
  // one far bearing in a full ring: a broad bump (8° each way), not a needle
  const sp = new Array(360).fill(100); sp[45] = 200;
  const ss = M.rangeShape(sp);
  ok(ss[45] === 200 && Math.abs(ss[44] - 194) < 1e-9 && Math.abs(ss[41] - 176) < 1e-9 && Math.abs(ss[53] - 152) < 1e-9 && ss[60] === 100, 'shape: one far bearing becomes a broad bump (−3 % of it per degree)');
}

// ── ★★ beta96 the outline is LABELLED "ADS-B RANGE" (Stuart 11-26: never to be taken for the distance rings) ──
{
  ok(M.RANGE_LABEL === 'ADS-B RANGE', 'the label reads ADS-B RANGE');
  const km = new Array(360).fill(0);
  km[10] = 100; km[100] = 140; km[200] = 320; km[300] = 90;
  const ring = M.rangeRing(52.29, -0.85, km);
  const p = M.rangeLabelPoint(52.29, -0.85, ring);
  ok(p && Math.abs(M.distNm(52.29, -0.85, p[1], p[0]) - 320 * 1000 / 1852) < 0.5 && Math.abs(M.bearingDeg(52.29, -0.85, p[1], p[0]) - 200.5) <= 0.55,
     'the Leaflet label sits on the furthest vertex (320 km, bin 200\'s edge)');
  ok(M.rangeLabelPoint(52.29, -0.85, null) === null && M.rangeLabelPoint(NaN, 0, ring) === null, 'no outline or no centre: no label');
  // the GPU map: a symbol layer along the outline, in the map's own lettering, repeated so it shows at every zoom
  ok(/id: 'vsadsb-range-lbl', type: 'symbol', source: 'vsadsb-range', filter: \['==', \['get', 'k'\], 'l'\]/.test(src), 'GPU: the label layer reads the outline\'s label feature');
  ok(/'symbol-placement': 'line', 'symbol-spacing': \d+/.test(src) && /'text-font': \['JetBrains Mono Regular'\], 'text-size': 11/.test(src), 'GPU: along the line, repeated, the map lettering');
  ok(/'text-keep-upright': true/.test(src), 'GPU: kept upright (readable on every side of the outline)');
  ok(/properties: \{ k: 'l', t: RANGE_LABEL \}/.test(src), 'GPU: the drawn outline carries the label feature');
  ok(src.includes("'vsadsb-range-lbl', 'vsadsb-range-line'"), 'GPU: the label layer is removed with the others on destroy');
  // the KEY and the RANGE button say the same words
  ok(/'<div class="vsadsb-rg" hidden><div class="t">' \+ RANGE_LABEL/.test(src), 'KEY: headed ADS-B RANGE');
  ok(src.includes("mk('RANGE', 'ADS-B RANGE outline: the furthest aircraft heard on each bearing (not the distance rings)')"), 'RANGE button: the tooltip names ADS-B RANGE');
  ok(src.includes("'ADS-B RANGE outline on' : 'ADS-B RANGE outline off'"), 'RANGE button: the live tooltip agrees');
}

// ── the generated copies (scripts/gen-adsblayer-source.mjs) ──
{
  const copies = [['directory/public/mapgl/vendor/adsblayer.js', (t) => t],
                  ['web/client/src/generated/adsbLayerSource.ts', (t) => JSON.parse(t.slice(t.indexOf('= ') + 2, t.lastIndexOf(';')).replace(/<\\\/script/gi, '</script'))],
                  ['src/generated/adsbLayerSource.ts', (t) => JSON.parse(t.slice(t.indexOf('= ') + 2, t.lastIndexOf(';')).replace(/<\\\/script/gi, '</script'))]];
  for (const [rel, read] of copies) {
    const f = path.join(root, rel);
    if (!existsSync(f)) { ok(false, `${rel} missing — run node scripts/gen-adsblayer-source.mjs`); continue; }
    let got = null;
    try { got = read(readFileSync(f, 'utf8')); } catch (e) { got = null; }
    ok(got === src, `${rel} matches web/mapkit/adsblayer.js (else run node scripts/gen-adsblayer-source.mjs)`);
  }
}

// ── V12 Mode S Comm-B rows on the card (commbRows): what is shown, the heading line, nothing when absent ──
{
  const html = M.commbRows({ nav_altitude_mcp: 3000, nav_qnh: 1020, mag_heading: 42.7, ias: 252, mach: 0.42, tas: 424, roll: -12.3,
                             ws: 22, wd: 344.5, oat: -48.75, acas_ra: { age: 3, active: true, advisory: 'Climb' } }).join('');
  ok(html.includes('From its replies to radar (Mode S)'), 'Comm-B rows say where they came from');
  ok(html.includes('3,000 ft') && html.includes('set 1020 hPa'), 'selected altitude and pressure setting');
  ok(html.includes('43\u00b0 magnetic') && html.includes('IAS 252 kt') && html.includes('Mach 0.42') && html.includes('TAS 424 kt'), 'heading and airspeeds');
  ok(html.includes('12\u00b0 left'), 'bank angle, left wing down');
  ok(html.includes('22 kt from 345\u00b0') && html.includes('-49 \u00b0C outside'), 'wind and temperature');
  ok(html.includes('Advisory: Climb') && html.includes('3 s ago'), 'the TCAS advisory first, with its age');
  ok(M.commbRows(undefined).length === 0 && M.commbRows({}).length === 0, 'no Comm-B: no rows, no heading line');
  ok(!M.commbRows({ acas_ra: { advisory: '<b>x</b>', active: true } }).join('').includes('<b>'), 'advisory text escaped');
}

// ── ★★ beta96 iconClassOf — THE ONE RULE for every aircraft on every map (Stuart 11-26) ──
{
  const C = M.iconClassOf;
  const rows = [
    // the emitter category wins over the aircraft data
    [{ category: 'A7', t: 'A320', wtc: 'M', eng: '2J', species: 'L' }, 'heli', 'category A7 beats an A320 in the data'],
    [{ category: 'a5' }, 'heavy', 'category is case-blind'],
    [{ category: 'A3', species: 'H' }, 'jet', 'A3 says large aircraft: the jet, even with a helicopter letter'],
    [{ category: 'A0', species: 'H' }, 'heli', 'A0 says nothing: the data decides'],
    // the aircraft data (DB fields, readsb names; the aviation map's "type")
    [{ t: 'EC35', species: 'H', wtc: 'L', eng: '2T' }, 'heli', 'description H → helicopter (before the turboprop rule)'],
    [{ t: 'MTOS', species: 'G', wtc: 'L', eng: '1P' }, 'heli', 'description G (gyroplane) → helicopter'],
    [{ t: 'B744', species: 'L', wtc: 'H', eng: '4J' }, 'heavy', 'wake H jet → heavy'],
    [{ type: 'A388', wtc: 'J', eng: '4J' }, 'heavy', 'wake J (A380) → heavy, via "type"'],
    [{ t: 'B752', wtc: 'M', eng: '2J' }, 'b757', 'B752 → the 757'],
    [{ type: 'B753' }, 'b757', 'B753 alone → the 757'],
    [{ t: 'AT76', wtc: 'M', eng: '2T', species: 'L' }, 'regional', 'turboprop → regional'],
    [{ t: 'C172', wtc: 'L', eng: '1P', species: 'L' }, 'light', 'piston → light'],
    [{ t: 'PIVI', eng: '1E' }, 'light', 'electric → light'],
    [{ t: 'EA50', wtc: 'L', eng: '2J' }, 'regional', 'a light JET → regional, never the propeller glyph'],
    [{ t: 'XXXX', wtc: 'L' }, 'light', 'wake L, engines unknown → light'],
    [{ t: 'GLID', wtc: 'L' }, 'glider', 'GLID → glider'],
    [{ t: 'DG80', desc: 'DG Flugzeugbau DG-800 glider' }, 'glider', 'a glider by its description'],
    [{ t: 'BALL' }, 'balloon', 'BALL → balloon'],
    [{ t: 'EUFI', wtc: 'M', eng: '2J', mil: 1 }, 'fighter', 'Eurofighter → fighter'],
    [{ type: 'F16' }, 'fighter', 'F16 alone → fighter'],
    [{ t: 'ULAC' }, 'ultralight', 'ULAC → ultralight'],
    [{ t: 'A320', wtc: 'M', eng: '2J', species: 'L' }, 'jet', 'an A320 → the jet'],
    // the type alone (an older server: no wake / engines / description)
    [{ type: 'B77W' }, 'heavy', 'type alone: B77W → heavy'],
    [{ type: 'A359' }, 'heavy', 'type alone: A359 → heavy'],
    [{ type: 'EC45' }, 'heli', 'type alone: EC45 → helicopter'],
    [{ type: 'DH8D' }, 'regional', 'type alone: DH8D → regional'],
    [{ type: 'C152' }, 'light', 'type alone: C152 → light'],
    [{ type: 'A20N' }, 'jet', 'type alone, unknown family → jet'],
    // unknown
    [{}, 'jet', 'nothing known → jet'], [null, 'jet', 'null → jet'], ['A7', 'jet', 'a bare string is not an aircraft → jet'],
    [{ category: 'Z9', t: '' }, 'jet', 'unknown category, no data → jet'],
  ];
  for (const [a, want, what] of rows) ok(C(a) === want, `iconClassOf: ${what} (got ${C(a)})`);
  ok(ctx.VibeAdsbLayer.ICONS.every((k) => typeof ctx.VibeAdsbLayer.AC_CLASS_NAME[k] === 'string'), 'every glyph class has words for the KEY');
  // ★ the block the community kit lifts stands on its own (build-community-kit.mjs): evaluate it with nothing else defined
  const b = src.indexOf('/* ══ ACICONS — BEGIN'), e = src.indexOf('/* ══ ACICONS — END');
  ok(b > 0 && e > b, 'the ACICONS block is marked');
  const lone = vm.createContext({});
  let standalone = null;
  try { standalone = vm.runInContext('(function(){' + src.slice(b, e) + '\nreturn { iconClassOf, acIconSvg, AC_CLASS_NAME, ICONS };})()', lone); } catch (err) { console.error(err); }
  ok(!!standalone && standalone.iconClassOf({ type: 'B744' }) === 'heavy' && standalone.iconClassOf({ category: 'A7' }) === 'heli', 'the ACICONS block runs on its own, the same answers');
  ok(!!standalone && standalone.acIconSvg('heli', '#ff0', 26, 90) === ctx.VibeAdsbLayer.acIconSvg('heli', '#ff0', 26, 90), 'the lifted block draws the same SVG');
  ok(ctx.VibeAdsbLayer.iconSvg('jet', '1,2,3', 0.9, 45).includes('fill="rgba(1,2,3,0.9)"') && ctx.VibeAdsbLayer.iconSvg('jet', '1,2,3', 0.9, 45).includes('width="40"'),
     'iconSvg still draws the layer\'s 40 px rgba glyph');
}

// ★★ b100 (Stuart 11-29): VRR only while someone touches the map (MapLibre's own loop); sat watching, at most 30 fps
ok(/const PASSIVE_FPS_MAX = 30;/.test(src) && /Math\.min\(PASSIVE_FPS_MAX, Math\.max\(5, Math\.ceil\(want\)\)\)/.test(src) && !/Math\.min\(120, Math\.max\(5/.test(src),
   'b100: the passive frame clock is capped at 30 fps (no 120 fps bursts while aircraft turn)');
console.log(`${fails ? 'FAILED' : 'ok'} — ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
