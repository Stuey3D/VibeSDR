/**
 * test_am_parity.ts — ★★★ 12-14 the AMATEUR map's content at the web map's parity, in shared TS (src/utils/amCards.ts,
 * amateurMap.ts amSpotsIn / amRadioOk, amMsgs.ts amHeardBy): one entry per call, the STATS card's sections and TOTALS, RATE,
 * LAYERS, MAP CONTROLS' notes and clock, the empty map's words, the card's "heard by". Run: npx --no-install tsx scripts/test_am_parity.ts
 */
import { amSpotsIn, amRadioOk, amListRows, amSpotKey, amSnrTxt } from '../src/utils/amateurMap';
import { amStatsOf, amStatItem, amStatsSectionsWeb, amUnplaced, amListStatus, amRateRows, amLayerRows, amMapNotes, amClockText, amEmptyMapWords, pageRowsClean } from '../src/utils/amCards';
import { amHeardBy, amStationLines } from '../src/utils/amMsgs';
import { DIGI_STATS_JS, type DigiStatItem } from '../src/utils/digiMapStats';
import { clientMapRows } from '../src/utils/mapCeiling';

let pass = 0, fail = 0;
const ok = (c: boolean, m: string) => { if (c) { pass++; console.log('  ok  ', m); } else { fail++; console.log('  FAIL', m); } };
const eq = (a: unknown, b: unknown, m: string) => { const x = JSON.stringify(a), y = JSON.stringify(b); ok(x === y, x === y ? m : `${m}: ${x} ≠ ${y}`); };

const now = 1_764_000_000_000;
/* ── 15 one entry per callsign ── */
{
  const spots = [
    { call: 'G4BGD', mode: 'FT8', band: '20m', time: now - 1800e3, src: 1, count: 7, first: now - 86_000e3, bands: ['20m', '40m'], modes: ['FT8'], radios: ['a'], distKm: 500, country: 'England' },
    { call: 'G4BGD', mode: 'FT4', band: '15m', time: now - 60e3, snr: -3 },        // live, newer than the store's last: +1
    { call: 'G4BGD', mode: 'FT8', band: '20m', time: now - 3600e3 },               // live, older than the store's last: already counted
    { call: 'G4BGD', mode: 'FT8', band: '20m', time: now - 30e3, snr: 5 },         // live, newest: +1 and wins
    { call: 'K1ABC', mode: 'FT8', band: '20m', time: now - 120e3 },
    { call: 'K1ABC', mode: 'FT8', band: '20m', time: now - 90e3 },
  ];
  const m = amSpotsIn(spots, '24h', now);
  eq(m.map((x) => x.call), ['G4BGD', 'K1ABC'], 'one entry per call, newest first');
  const g = m[0];
  eq([g.mode, g.band, g.snr, g.time], ['FT8', '20m', 5, now - 30e3], 'the newest report wins the row');
  eq(g.count, 9, 'counts add up: the store\'s 7 + the 2 live reports since its last (the older one is already in it)');
  eq(g.bands, ['20m', '40m', '15m'], 'bands: the union');
  eq(g.modes, ['FT8', 'FT4'], 'modes: the union');
  eq([g.first, g.src, g.distKm, g.country, g.radios], [now - 86_000e3, 1, 500, 'England', ['a']], 'first heard the earliest; the store\'s origin, km, country and radios kept');
  eq(m[1].count, 2, 'a live-only station: its live reports');
  const rows = amListRows('spots', { spots }, '24h', now, () => '#fff');
  eq(rows.length, 2, 'the SPOTS list: each station once');
  eq([rows[0].key, rows[0].range, rows[0].gs], [amSpotKey('G4BGD', '20m', 'FT8'), '500 km', '+5 dB'], 'its row: the newest report\'s marker key, km and SNR beside it');
  eq([amSnrTxt(-12.4), amSnrTxt(0), amSnrTxt(null)], ['-12 dB', '0 dB', ''], 'SNR words');
}
/* ── 12 RADIO ── */
eq([amRadioOk(['a', 'b'], 'a'), amRadioOk(['b'], 'a'), amRadioOk([], 'a'), amRadioOk(undefined, 'a'), amRadioOk(['b'], '')], [true, false, true, true, true],
   'RADIO: the pick\'s stations; an untagged one under every radio; no pick = all');

/* ── 10 STATS: amStatsOf = the pages' digiStats, number for number ── */
const items: DigiStatItem[] = [
  { call: 'VK2XY', grid: 'QF56', country: 'Australia', band: '20m', mode: 'FT8', fam: 'FT8', snr: -18, km: 16900, lat: -33.5, lon: 151, t: now - 100e3 },
  { call: 'K1ABC', grid: 'FN42', country: 'United States', band: '20m', mode: 'FT8', fam: 'FT8', snr: -10, km: 5200, lat: 42.5, lon: -71, t: now - 50e3 },
  { call: 'DL1AA', grid: 'JO62', country: 'Germany', band: '40m', mode: 'FT4', fam: 'FT4', snr: 2, km: 900, lat: 52.5, lon: 13, t: now - 10e3 },
  { call: 'G0XYZ', grid: 'IO91', country: 'England', band: '40m', mode: 'WSPR', fam: 'WSPR', snr: -25, km: 80, lat: 51.5, lon: -1, t: now - 10e3 },
  { call: 'EA1ZZ', grid: 'IN73', country: 'Spain', band: '15m', mode: 'FT8', fam: 'FT8', snr: null, km: null, lat: 43.5, lon: -5, t: now - 400e3 },
];
const me = { lat: 51.8, lon: -1.3 };
{
  // eslint-disable-next-line no-new-func
  const digiStats = new Function(DIGI_STATS_JS + '\nreturn digiStats;')() as (i: unknown, m: unknown) => unknown;
  eq(amStatsOf(items, me), digiStats(items, me), 'amStatsOf = digiStats (the pages\' text) — with a receiver');
  eq(amStatsOf(items, null), digiStats(items, null), '…and without');
  eq(amStatsOf([], me), digiStats([], me), '…and empty');
  const it = amStatItem({ call: 'X1', grid: 'IO91', country: 'England', band: '20m', mode: 'ft8', snr: 3, distKm: 80.6, time: now }, (m) => m.toUpperCase(), () => ({ lat: 51.5, lon: -1 }));
  eq([it.mode, it.fam, it.km, it.lat], ['FT8', 'FT8', 81, 51.5], 'a merged spot as a stat item');
}
{
  const st = amStatsOf(items, me);
  const tot = { srvOk: true, total: 900, drawn: 500, trunc: true, decodesToday: 12345, falseToday: 3, notKeptToday: 2, spotsSent: 4567,
                unplaced: { all: 9, none: 2, by: { a: 4 } } };
  const secs = amStatsSectionsWeb(st, items, { totals: tot, unplaced: amUnplaced(tot, 'a'), radioPick: 'a',
    aprs: [{ key: 'G4ABC-9', call: 'G4ABC-9', symName: 'Car', km: 12, age: 60 }, { key: 'MB7', call: 'MB7', km: 40, age: 600 }] });
  eq(secs.map((x) => x.mode), ['SUMMARY', 'FT8', 'FT4', 'WSPR', 'BANDS', 'RANGE', 'COUNTRIES', 'APRS'], 'sections: the web\'s');
  const sum = secs[0].rows;
  eq(sum.map((r) => r.label), ['LATEST', 'FURTHEST', 'CLOSEST', 'RAREST', 'ON THE MAP', 'SENT', 'NO LOCATOR', 'TODAY', 'FALSE', 'NOT KEPT', 'DRAWN'], 'SUMMARY with the TOTALS');
  eq(sum.find((r) => r.label === 'NO LOCATOR')?.value, '6', 'NO LOCATOR under the RADIO pick: its own + the untagged');
  eq(sum.find((r) => r.label === 'DRAWN')?.value, '500 / 900', 'DRAWN n / M');
  ok(/every radio on this server/.test(sum.find((r) => r.label === 'SENT')!.name), 'SENT says it is the server\'s with a RADIO pick');
  eq(sum.find((r) => r.label === 'FURTHEST')?.key, 'spot:VK2XY', 'a station\'s row key opens its card (spot:CALL)');
  eq(secs[1].rows.map((r) => [r.label, r.value]), [['NEWEST', 'K1ABC'], ['FURTHEST', '16,900 km'], ['STATIONS', '3']], 'a mode: newest, furthest, stations');
  eq(secs[4].rows.map((r) => r.label), ['20m', '40m'], 'BANDS: the furthest on each, furthest first (a band with no distance left out)');
  ok(secs[5].rows.some((r) => / km$/.test(r.label)) && secs[5].rows.some((r) => r.label === 'BEARING N'), 'RANGE: distance bands and bearings');
  eq(secs[7].rows.map((r) => [r.label, r.value, r.key]), [['STATIONS', '2', ''], ['NEWEST', 'G4ABC-9', 'aprs:G4ABC-9'], ['FURTHEST', '40 km', 'aprs:MB7']], 'APRS');
  const many = Array.from({ length: 20 }, (_, i) => ({ ...items[0], call: `C${i}`, country: `Land${i}` }));
  eq(amStatsSectionsWeb(amStatsOf(many, me), many).find((x) => x.mode === 'COUNTRIES')!.rows.length, 12, 'COUNTRIES: the top 12');
  eq(amStatsSectionsWeb(amStatsOf([], me), [], {}).map((x) => x.mode), ['SUMMARY'], 'nothing heard: ON THE MAP 0 only');
  eq(amUnplaced(null, ''), 0, 'no totals: none unplaced');
}
/* ── 4 the LIST's status ── */
eq(amListStatus(12, 3, ['Heard in the last 24 hours', '']), '12 stations on the map · 3 heard without a locator · Heard in the last 24 hours', 'status: N on the map · M without a locator');
eq(amListStatus(1, 0, []), '1 station on the map', 'status: one, none unplaced');
/* ── 11 RATE ── */
{
  const sp = [
    { call: 'A1', mode: 'FT8', time: now - 10e3 }, { call: 'A2', mode: 'FT8', time: now - 20e3 }, { call: 'A3', mode: 'FT4', time: now - 30e3 },
    { call: 'OLD', mode: 'FT8', time: now - 600e3 },
    { call: 'A1', mode: 'FT8', time: now - 5e3, src: 1, radios: ['me'] },          // the store's copy of a live one: not counted again
    { call: 'S1', mode: 'FT8', time: now - 50e3, src: 1, radios: ['r2'] },
    { call: 'S2', mode: 'FT8', time: now - 50e3, src: 1, radios: [] },
    { call: 'S3', mode: 'FT8', time: now - 900e3, src: 1, radios: ['r2'] },        // out of the 5 minutes
  ];
  const r = amRateRows(sp, { nowMs: now, mine: 'me', radios: [{ id: 'me', name: 'RX888' }, { id: 'r2', name: 'RSP1B' }], famOf: (m) => m });
  eq(r.map((x) => [x.name, x.mine === true]), [['FT8', true], ['FT4', true], ['RSP1B', false], ['Background decoding', false]], 'RATE: this radio\'s live by mode, then the others');
  eq(r[0].rate, '<1/min', 'RATE in its own unit (2 in 5 min: under 1 a minute)');
  ok(r.every((x) => x.live), 'every row live (the chip shows)');
  eq(amRateRows([{ call: 'S', mode: 'FT8', time: now - 10e3, src: 1 }], { nowMs: now, mine: '', famOf: (m) => m }).filter((x) => x.mine).length, 0, 'the store\'s rows are never this radio\'s');
}
/* ── 27 LAYERS ── */
{
  const a = amLayerRows({ spots: 3, aprs: 0, mesh: 0, beacons: 0 }, { live: '', opened: '', store: true });
  eq([a.rows.map((x) => x.id), a.chip], [['spots'], false], 'SPOTS alone: no chip (never a dead key)');
  const b = amLayerRows({ spots: 0, aprs: 2, mesh: 0, beacons: 0 }, { live: '', opened: 'aprs', store: false });
  eq([b.rows.map((x) => x.id), b.chip], [['aprs'], true], 'one layer that is not SPOTS: the chip');
  const c = amLayerRows({ spots: 4, aprs: 0, mesh: 1, beacons: 0 }, { live: 'mesh', opened: '', store: true });
  eq(c.rows.map((x) => [x.id, x.live]), [['mesh', true], ['spots', false]], 'the live layer first');
  ok(/FT8, FT4, WSPR/.test(c.rows[1].words) && /MeshCore/.test(c.rows[0].words), 'each layer its own words');
}
/* ── 28 MAP CONTROLS ── */
eq(amMapNotes({ othersOff: true, sessionT0: 1_764_000_000 }), 'Only this radio’s own decodes · Only what was first heard since 16:00 UTC (this session)', 'notes');
eq(amMapNotes({ othersOff: false, sessionT0: 0 }), '', 'no notes');
eq(amClockText(now, () => 'LOCAL'), 'UTC 24 Nov 16:00:00 · LOCAL', 'the clock (with its UTC date, 12-18)');
eq(amEmptyMapWords(0, { windowWords: 'the last 24 hours', srvOk: false, aprsOnly: false }), 'No stations with a locator in the last 24 hours yet — leave DIGITAL SPOTS running.', 'the empty map');
eq(amEmptyMapWords(0, { windowWords: 'the last hour', srvOk: true, aprsOnly: true }), 'No APRS station with a position in the last hour — leave the APRS decoder running.', 'the empty map, APRS only');
eq(amEmptyMapWords(3, { windowWords: 'x', srvOk: true, aprsOnly: false }), '', 'something on the map: no note');
/* ── 24 the card ── */
{
  const R = [{ id: 'a', name: 'RX888' }, { id: 'b', name: 'RSP1B' }, { id: 'c', name: 'V4' }];
  eq([amHeardBy(['a', 'b'], R), amHeardBy(['a', 'b', 'c'], R), amHeardBy(['a'], R), amHeardBy(['a', 'b'], null)],
     ['Heard by RX888 and RSP1B', 'Heard by RX888, RSP1B and V4', '', ''], 'heard by: two or more radios, named');
  const L = amStationLines('G4BGD', { call: 'G4BGD', mode: 'FT8', band: '20m', timeMs: now - 60e3, count: 9, src: 1, radios: ['a', 'b'] }, { me: null, nowMs: now, radios: R });
  ok(L.some((l) => /heard 9×/.test(l.text)), 'the card: heard N×');
  ok(L.some((l) => l.text === 'Heard by background decoding · Heard by RX888 and RSP1B'), 'the card: who heard it, and which radios');
}
/* ── 26 no fixed cap ── */
eq(pageRowsClean(Array.from({ length: 1000 }, (_, i) => ({ key: `k${i}`, name: `N${i}`, t: i }))).length, Math.min(1000, clientMapRows()), 'pageRowsClean: the device ceiling, not 300');

console.log(`\ntest_am_parity: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
