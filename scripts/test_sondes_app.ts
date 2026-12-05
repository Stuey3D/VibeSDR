// test_sondes_app.ts — V12 radiosondes, the clients' half (src/services/sondes.ts): the SONDES report parsed defensively
// (bounded, control characters out, bad numbers and positions dropped), ★ NO TEMPERATURE unless the calibration is whole,
// the list's lines, the map's items / rows / card (escaped) and a chosen sonde's track, the bands. The server's own shapes
// are checked end to end in scripts/test-server-sondes.mjs, the web page in test-web-sondes.mjs.
import { sondeRanges } from '../src/services/sondes';
import { sondeRanges as webSondeRanges } from '../web/client/src/sondes';
import { readFileSync } from 'node:fs';
import { sondeSnrMode, parseSondeBands, parseSondeReport, sondeCard, sondeClimb, sondeDetail, sondeEmpty, sondeLine, sondeStatus, sondeTemp,
         sondeTrackItems, sondeTrackRows, sondeTrail, sondeMHz, sondeWeather, sondeAltColour, sondeAllTrails, sondeBurst } from '../src/services/sondes';
import { altColour as acAltColour } from '../src/services/adsbList';

let fail = 0;
const ok = (c: boolean, what: string) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };

const real = { type: 'sondes', band: 'mid', bandName: '402–404 MHz', hz: 403005000, lo: 402000000, hi: 404000000, dropped: 0,
  chans: [{ hz: 403299770, db: 18.0, n: 19 }], frames: 56, gain: 43.4, gainAuto: 1,
  sondes: [
    { serial: 'S3310411', kind: 'RS41', hz: 403299770, age: 1.2, n: 19, frame: 3019, snr: 5.5, cal: 19, txHz: 403300000, batt: 2.9,
      lat: 50.21851, lon: -5.32593, alt: 3499, climb: 5.2, speed: 5.0, heading: 53, sats: 9, posAge: 1.2, maxAlt: 3499,
      track: [[50.218, -5.327, 3400], [50.2185, -5.326, 3499]] },
    { serial: 'U0912345', kind: 'RS41', hz: 403849764, age: 0.4, n: 18, frame: 3053, cal: 51, temp: -41.3,
      lat: 52.3, lon: -1.1, alt: 25986, climb: -14.0, speed: 12, heading: 270, sats: 8, maxAlt: 31000, track: [] },
    { serial: 'T1520789', kind: 'RS41', hz: 402700000, age: 3, n: 4, frame: 10, cal: 4, enc: true, track: [] },
  ] };
const r = parseSondeReport(real);
ok(!!r && r.band === 'mid' && r.sondes.length === 3 && r.frames === 56 && r.chans.length === 1, 'a real report parses');
ok(!!r && sondeLine(r.sondes[0]) === 'S3310411 · 3,499 m · +5.2 m/s', `the line: ${r && sondeLine(r.sondes[0])}`);
ok(!!r && sondeLine(r.sondes[1]) === 'U0912345 · 25,986 m · −14.0 m/s', `a falling one: ${r && sondeLine(r.sondes[1])}`);
ok(!!r && sondeTemp(r.sondes[0]) === 'calibrating (19 of 51 received)', `★ calibration 19 of 51: ${r && sondeTemp(r.sondes[0])}`);
ok(!!r && sondeTemp(r.sondes[1]) === '−41.3 °C', `a whole calibration: ${r && sondeTemp(r.sondes[1])}`);
// ★ a temperature sent beside an incomplete calibration is NOT shown (never a guessed PTU, whatever a server sends)
const liar = parseSondeReport({ type: 'sondes', sondes: [{ serial: 'S0000001', cal: 50, temp: 12.3, track: [] }] });
ok(!!liar && liar.sondes[0].temp === undefined && sondeTemp(liar.sondes[0]) === 'calibrating (50 of 51 received)', '★ temp with cal 50 is dropped');
// ★★ b101 no track seen climbing (first heard on the way down): no burst claimed, the highest HEARD instead
ok(!!r && sondeDetail(r.sondes[1]) === '403.850 MHz · −41.3 °C · descending' && /Highest heard<\/span> 31,000 m/.test(sondeCard(r.sondes[1])), `first heard falling: ${r && sondeDetail(r.sondes[1])}`);
{ // ★★ b101 Stuart's Sony vs Pi 500, 12-02: the same sonde, one server saw the climb, the other only the fall
  const climbSeen = parseSondeReport({ type: 'sondes', sondes: [{ serial: 'Y1713001', kind: 'RS41', hz: 403.5e6, lat: 52.6, lon: -1.2, alt: 11000, climb: -10.3, maxAlt: 17717,
    track: [[52, -1, 300], [52.2, -1.1, 6000], [52.4, -1.15, 12000], [52.5, -1.18, 17717], [52.55, -1.19, 14000], [52.6, -1.2, 11000]] }] });
  const fallOnly = parseSondeReport({ type: 'sondes', sondes: [{ serial: 'Y1713001', kind: 'RS41', hz: 403.5e6, lat: 52.6, lon: -1.2, alt: 9000, climb: -10.3, maxAlt: 12018,
    track: [[52.5, -1.18, 12018], [52.55, -1.19, 10500], [52.6, -1.2, 9000]] }] });
  const a1 = climbSeen!.sondes[0], b1 = fallOnly!.sondes[0];
  ok(/burst 17\.7 km$/.test(sondeDetail(a1)) && /Burst<\/span> near 17,717 m/.test(sondeCard(a1)) && sondeBurst(a1)?.lat === 52.5, `climb + fall seen: burst at the peak (${sondeDetail(a1)})`);
  ok(/descending$/.test(sondeDetail(b1)) && !/urst/.test(sondeCard(b1)) && /Highest heard<\/span> 12,018 m/.test(sondeCard(b1)) && sondeBurst(b1) === null, `fall only: no burst claimed, no star (${sondeDetail(b1)})`);
}
ok(!!r && /encrypted$/.test(sondeDetail(r.sondes[2])) && !/calibrat/.test(sondeDetail(r.sondes[2])), `an encrypted sonde: ${r && sondeDetail(r.sondes[2])}`);
ok(!!r && sondeDetail(r.sondes[0]).startsWith('403.300 MHz'), 'where it was heard, to the kHz');
ok(sondeMHz(402699771) === '402.700 MHz' && sondeClimb(-0.04) === '−0.0 m/s' && sondeClimb(undefined) === '', 'the units');
ok(!!r && /402–404 MHz · 3 sondes · listening on 1 signal · gain 43\.4 dB auto/.test(sondeStatus(r)), `the status: ${r && sondeStatus(r)}`);
ok(/Searching 402\.0–404\.0 MHz for radiosondes \(RS41, DFM, M10 and M20/.test(sondeEmpty({ ...r!, sondes: [] })) && /Taking the receiver/.test(sondeEmpty(null)), 'the empty list says what it is doing');
ok(parseSondeReport({ type: 'avdata', sondes: [] }) === null && parseSondeReport(null) === null && parseSondeReport({ type: 'sondes' }) === null, 'not a report: null');
const hostile = parseSondeReport({ type: 'sondes', sondes: [{ serial: 'S1<b>\u0000\u001b', lat: 99, lon: 5, alt: 'x', cal: 999, track: [[1, 2, 3], [100, 0, 0], 'x', [NaN, 1]] }, { lat: 1 }, 7, null] });
ok(!!hostile && hostile.sondes.length === 1 && hostile.sondes[0].serial === 'S1<b>' && hostile.sondes[0].lat === undefined && hostile.sondes[0].lon === undefined
   && hostile.sondes[0].alt === undefined && hostile.sondes[0].cal === 51 && hostile.sondes[0].track.length === 1, `hostile fields cleaned: ${JSON.stringify(hostile?.sondes[0])}`);
ok(!!hostile && !sondeCard(hostile.sondes[0]).includes('<b>S1<b>') && sondeCard(hostile.sondes[0]).includes('S1&lt;b&gt;'), 'the card escapes the serial');
const many = parseSondeReport({ type: 'sondes', sondes: Array.from({ length: 500 }, (_, i) => ({ serial: `S${i}`, track: Array.from({ length: 1000 }, () => [1, 1, 1]) })) });
ok(!!many && many.sondes.length === 64 && many.sondes[0].track.length === 400, 'bounded: 64 sondes, 400 track points (the server\'s own limits)');
// the app's map
const items = sondeTrackItems(r);
ok(items.length === 2 && items[0].key === 'S3310411' && /ellipse/.test(items[0]._ic.html) && /#ff8a4d/.test(items[1]._ic.html), 'map items: the two with a position, the falling one orange');
const rows = sondeTrackRows(r, { lat: 50.1, lon: -5.2 });
ok(rows.length === 3 && rows[0].key === 'S3310411' && /km$/.test(rows[0].range) && rows[2].noPos && rows[2].range === 'no position', `map rows nearest first: ${rows.map((x) => `${x.key} ${x.range}`).join(', ')}`);
ok(rows[0].trend === 1 && rows[1].trend === -1, 'climbing / falling arrows');
ok(sondeTrail(r, 'S3310411').length === 2 && sondeTrail(r, 'nope').length === 0, 'a chosen sonde\'s track from the report');
const b = parseSondeBands([{ id: 'lo', name: '400–402 MHz', hz: 401005000, lo: 400e6, hi: 402e6 }, { id: 'mid' }, 'x']);
ok(b.length === 1 && b[0].id === 'lo' && b[0].hi === 402e6, 'bands: a malformed one dropped');

// ── ★★ V12 2026-11-17 (Stuart): the app opens SONDES straight into its map, as the web does ──
ok(JSON.stringify(sondeRanges(b)) === JSON.stringify(webSondeRanges(b as any)) && sondeRanges(b)[0].label === '400–402',
   "the map's band keys: the web's, word for word");
const scr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
const map = readFileSync(new URL('../src/components/MapOverlay.tsx', import.meta.url), 'utf8');
ok(/if \(IS_APPLE_TV\) setSdBoxOpen\(true\); else setSdMapOpen\(true\);\s*sdOnRef\.current = true; setSdOn\(true\);\s*c\.sondes\(true\);/.test(scr),
   'SONDES opens into its map (the box only on the Apple TV, which has no maps)');
ok(/if \(!sdOnRef\.current\) \{ (?:wholeMapYield\('sondes'\); )?sdOnRef\.current = true; if \(IS_APPLE_TV\) setSdBoxOpen\(true\); else setSdMapOpen\(true\); \}/.test(scr),
   '…and so does joining a receiver somebody else put on SONDES');
ok(/shownMap === 'sondes' \? exitSondes\(\)/.test(scr) && /sondes: 'EXIT SONDES'/.test(map),
   "the map's key reads EXIT SONDES and leaves the mode");
ok(/ranges: sondeRanges\(sdCap\?\.bands \?\? \[\]\)/.test(scr), 'the band keys are on the map');
// ── ★★ V12 2026-11-19 the other types (docs/v12/SONDES-TYPES.md): the type leads the line; each type's own calibration ──
const t = parseSondeReport({ type: 'sondes', sondes: [
  { serial: '19012345', kind: 'DFM', model: 'DFM-09', hz: 402.7e6, cal: 4, calOf: 6, temp: -20.1, alt: 5000, climb: 5, lat: 52, lon: 0, track: [] },
  { serial: '19012346', kind: 'DFM', model: 'DFM-09', hz: 402.7e6, cal: 6, calOf: 6, temp: -20.1, track: [] },
  { serial: '903-2-24660', kind: 'M10', hz: 404.2e6, cal: 0, calOf: 0, temp: 15, alt: 700, track: [] },
  { serial: '504-2-01234', kind: 'M20', hz: 405.1e6, cal: 0, calOf: 0, track: [] },
  { serial: 'S0000002', cal: 51, temp: -3, track: [] },   // an older server: no calOf — the RS41's 51
] });
ok(!!t && sondeLine(t.sondes[0]) === '19012345 · 5,000 m · +5.0 m/s', `a DFM's line: ${t && sondeLine(t.sondes[0])}`);
ok(!!t && t.sondes[0].temp === undefined && sondeTemp(t.sondes[0]) === 'calibrating (4 of 6 received)', `★ a DFM part-way through: ${t && sondeTemp(t.sondes[0])}`);
ok(!!t && sondeTemp(t.sondes[1]) === '−20.1 °C', `a DFM calibrated: ${t && sondeTemp(t.sondes[1])}`);
ok(!!t && t.sondes[2].temp === undefined && sondeTemp(t.sondes[2]) === 'temperature not decoded for this type' && sondeLine(t.sondes[2]).startsWith('903-2-24660'),
   `★ an M10's temperature is never shown (calOf 0): ${t && sondeTemp(t.sondes[2])}`);
ok(!!t && sondeLine(t.sondes[3]).startsWith('504-2-01234') && /M20 504-2-01234/.test(sondeCard(t.sondes[3])), 'an M20 (its type on the card)');
ok(!!t && t.sondes[4].calOf === 51 && sondeTemp(t.sondes[4]) === '−3.0 °C', 'an older server (no calOf) is an RS41');
{ // ★★ beta96 the frame SNR (S/N in the scan box) — only from a server that says snrv 2; each type its own scale
  const old = parseSondeReport({ type: 'sondes', sondes: [{ serial: 'S1', kind: 'RS41', snr: 5.4, track: [] }] });
  ok(!!old && old.sondes[0].snr === undefined, 'an older server\'s eye figure is not shown');
  const nw = parseSondeReport({ type: 'sondes', snrv: 2, sondes: [{ serial: 'S1', kind: 'RS41', snr: 12.5, track: [] }, { serial: 'M1', kind: 'M20', snr: 'x', track: [] },
    { serial: 'D1', kind: 'DFM', snr: 7, track: [] }] });
  ok(!!nw && nw.sondes[0].snr === 12.5 && nw.sondes[1].snr === undefined && nw.sondes[2].snr === 7, 'snrv 2: the number, bad ones dropped');
  ok(!!nw && sondeSnrMode(nw.sondes[0]) === 'rs41' && sondeSnrMode(nw.sondes[1]) === 'm20' && sondeSnrMode(nw.sondes[2]) === 'dfm', 'each type its scale');
  const rows = nw ? sondeTrackRows(nw, null) : [];
  ok(rows[0]?.snr === 12.5 && rows[0]?.snrMode === 'rs41' && rows[1]?.snrMode === undefined, 'the app\'s rows carry the chip');
}
{ // ★ b101 humidity, dew point, pressure — only beside a whole calibration, only plausible; held on the ground
  const r = parseSondeReport({ type: 'sondes', sondes: [
    { serial: 'S1', kind: 'RS41', cal: 51, calOf: 51, temp: -64.0, rh: 12.4, dew: -79.3, pres: 85.27, track: [] },
    { serial: 'S2', kind: 'RS41', cal: 30, calOf: 51, temp: -1, rh: 50, dew: -10, pres: 900, track: [] },
    { serial: 'S3', kind: 'RS41', cal: 51, calOf: 51, temp: 5, rh: 140, dew: 99, pres: 5000, track: [] },
    { serial: 'S4', kind: 'RS41', cal: 51, calOf: 51, ptuHeld: true, track: [] }] });
  ok(!!r && sondeWeather(r.sondes[0]) === '−64.0 °C · 12 %RH · dew point −79.3 °C · 85.3 hPa', `the weather line: ${r && sondeWeather(r.sondes[0])}`);
  ok(!!r && r.sondes[1].rh == null && r.sondes[1].pres == null, 'nothing before the calibration is whole');
  ok(!!r && r.sondes[2].rh == null && r.sondes[2].dew == null && r.sondes[2].pres == null, 'implausible values dropped');
  ok(!!r && sondeTemp(r.sondes[3]).startsWith('weather readings held until launch'), `held on the ground: ${r && sondeTemp(r.sondes[3])}`);
  ok(!!r && sondeCard(r.sondes[0]).includes('12 %RH') && sondeCard(r.sondes[0]).includes('85.3 hPa') && !sondeDetail(r.sondes[0]).includes('%RH'), 'the card carries the humidity and pressure; the row does not');
  ok(!!r && sondeDetail(r.sondes[3]) === '0.000 MHz · on the ground', `held: one short state (${r && sondeDetail(r.sondes[3])})`);
  ok(!!r && sondeDetail(r.sondes[1]) === '0.000 MHz · no GPS fix', `no fix (${r && sondeDetail(r.sondes[1])})`);
}
{ // ★ b101 the altitude colour: the aircraft scale unchanged to 40 000 ft, carried on above; trails and the burst
  let same = true;
  for (let ft = 0; ft <= 40000; ft += 500) if (sondeAltColour(ft * 0.3048) !== acAltColour(ft)) same = false;
  ok(same, 'the aircraft range is identical');
  ok(sondeAltColour(20000) !== sondeAltColour(12192) && sondeAltColour(35000) !== sondeAltColour(20000) && sondeAltColour(40000) === sondeAltColour(35000), 'it carries on to 35 km, then holds');
  ok(!/^hsl\((1[0-4]|[0-9])\b/.test(sondeAltColour(30000)), 'the top never wraps back to the ground\'s red');
  const r = parseSondeReport({ type: 'sondes', sondes: [
    { serial: 'S1', kind: 'RS41', lat: 50.3, lon: -5.1, alt: 15000, climb: -12, maxAlt: 17700, track: [[50, -5, 1000], [50.1, -5.05, 9000], [50.2, -5.08, 17700], [50.25, -5.09, 16000]] },
    { serial: 'S2', kind: 'RS41', lat: 51, lon: 0, alt: 100, track: [[51, 0, 100]] }] });
  const tr = sondeAllTrails(r, 'sd:');
  ok(tr.length === 1 && tr[0].key === 'sd:S1' && tr[0].pts.length === 5 && tr[0].cols.length === 4, 'every sonde with a line; the live position appended; a colour per segment');
  ok(tr[0].cols[0] === sondeAltColour(1000) && tr[0].cols[2] === sondeAltColour(17700), 'each segment its own altitude');
  const b = r ? sondeBurst(r.sondes[0]) : null;
  ok(!!b && b.lat === 50.2 && b.alt === 17700, 'the burst at the highest point');
  ok(!!r && sondeBurst(r.sondes[1]) === null, 'no burst for a climbing one');
}
{ // ★★ b101 THE CARD holds everything, grouped, nothing blank (Stuart 12-02)
  const r = parseSondeReport({ type: 'sondes', snrv: 2, sondes: [{ serial: 'Y1713001', kind: 'RS41', model: 'RS41-SGP', hz: 403501000, txHz: 403500000, age: 2, n: 254,
    cal: 51, calOf: 51, temp: -64, rh: 12, dew: -79.3, pres: 85.3, batt: 2.7, intT: 18, killTimer: 30600, flight: true, snr: 14.2, sats: 9, gpsTime: 1764635400,
    lat: 52.6, lon: -1.2, alt: 11000, climb: -10.3, speed: 21.5, heading: 92, maxAlt: 17717,
    track: [[52, -1, 300], [52.3, -1.1, 9000], [52.5, -1.18, 17717], [52.6, -1.2, 11000]] }] });
  const c = r ? sondeCard(r.sondes[0], { lat: 52.0, lon: -1.0 }) : '';
  for (const want of ['RS41-SGP Y1713001', 'POSITION &amp; MOTION', '52.60000, -1.20000', '11,000 m', '−10.3 m/s', '21.5 m/s towards 92° E', 'near 17,717 m', 'From here</span> 6',
    'WEATHER', '−64.0 °C', '12 %RH', '−79.3 °C', '85.3 hPa', 'unverified on air', 'SONDE', 'in flight', '2.7 V', '18 °C', '8 h 30 min', '9 satellites · 00:30:00 UTC',
    'RECEPTION', '403.501 MHz', '403.500 MHz', '14.2 dB SNR', '254 heard', '2 s ago'])
    ok(c.includes(want), `the card has ${want}`);
  ok(!c.includes('Calibration'), 'no calibration line once it is whole');
  const bare = parseSondeReport({ type: 'sondes', sondes: [{ serial: 'S9', kind: 'RS41', hz: 402e6, cal: 7, track: [] }] });
  const cb = bare ? sondeCard(bare.sondes[0]) : '';
  ok(!/Battery|Inside|Burst-kill|GPS<|Signal|Drift|From here|Altitude/.test(cb) && /7 of 51 received/.test(cb) && /no GPS fix yet/.test(cb), `a bare sonde: only what it has (${cb.replace(/<[^>]+>/g, ' ').replace(/\s+/g, ' ')})`);
}
{
  // ★★ b101 THE AIR & SEA MAP draws EVERY sonde's track at once (the web's allTrails), altitude-coloured; TRACKS hides them; bursts
  const r = parseSondeReport({ type: 'sondes', sondes: [
    { serial: 'A1', kind: 'RS41', hz: 403e6, lat: 52.6, lon: -1.2, alt: 11000, climb: -10, maxAlt: 17717, track: [[52, -1, 300], [52.3, -1.1, 9000], [52.5, -1.18, 17717], [52.6, -1.2, 11000]] },
    { serial: 'B2', kind: 'RS41', hz: 404e6, lat: 51.0, lon: 0.1, alt: 2000, climb: 5, track: [[50.9, 0.0, 500], [51.0, 0.1, 2000]] }] });
  const its = sondeTrackItems(r, null) as Array<{ key: string; _trk?: { pts: unknown[]; cols: string[] } }>;
  ok(its.length === 2 && its.every((x) => !!x._trk && x._trk.pts.length >= 2 && x._trk.cols.length === x._trk.pts.length - 1), 'every sonde carries its whole track, a colour a segment');
  ok(new Set(its[0]._trk!.cols).size > 1, 'coloured by altitude (more than one colour on a climbing track)');
  ok(/have\.sondetracks = nt/.test(scr) && /id === 'sondetracks' \? sdTracksChip/.test(scr) && /if \(id === 'sondetracks'\) \{ setSdTracksChip\(v\); return; \}/.test(scr), 'the app: a TRACKS chip beside SONDES that acts');
  ok(/_trk && on\('sondetracks'\) \? \{ _trk \}/.test(scr), 'TRACKS off: no tracks drawn');
  ok(/sondeBurst\(x\)/.test(scr) && /key: `sdb:\$\{x\.serial\}`/.test(scr), 'where a falling sonde burst: a star, as the web');
  ok(/allTrails:function\(\)\{var o=\[\];for\(var i=0;i<trkAll\.length;i\+\+\)/.test(map), 'the page draws every item\'s _trk at once');
}
console.log(fail ? `${fail} FAILED` : 'all passed');
process.exit(fail ? 1 : 0);
