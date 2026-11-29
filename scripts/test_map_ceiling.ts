// test_map_ceiling.ts — ★★★ beta98-2 THE CLIENTS' MAP CEILING (src/utils/mapCeiling.ts) and THE BUSY DAY through the
// shared parsers (Stuart 11-29: "any limits like that on any map need to be removed so that if on a strong day loads come
// in such as aircraft etc then they need to display"): 3 000 aircraft, 2 000 ships, 1 500 APRS stations, 400 DSC pins and
// 6 000 spots-map calls all kept on a 1 GB phone; lists that draw fewer rows SAY so ("N of M"). Pure, silent.
import { MAP_ROWS, mapClassOfBytes, mapRowsFromDeviceClass, cutRows, listMoreWords, shownOfWords, setClientMapRows, clientMapRows } from '../src/utils/mapCeiling';
import { sharedSanitise } from '../src/services/aviationMap';
import { parseAvReport } from '../src/services/aviation';
import { aisSanitise, aprsSanitise } from '../src/services/tracks';
import { storedRowsMax, STORED_ROWS_MAX } from '../src/services/storedLayers';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; if (!c) console.log(`  FAIL ${what}`); };
const GB = 1024 ** 3;

// ── the classes ──
ok(mapClassOfBytes(1 * GB) === 'tiny' && mapClassOfBytes(512 * 1024 ** 2) === 'tiny', '≤ 1 GB (the 32-bit phones, 512 MB boards) = tiny');
ok(mapClassOfBytes(2 * GB) === 'small' && mapClassOfBytes(4 * GB) === 'medium' && mapClassOfBytes(8 * GB) === 'full', '2 / 4 / 8 GB');
ok(mapClassOfBytes(null) === 'tiny' && mapClassOfBytes(8 * GB, true) === 'tiny', 'unknown or Android low-RAM = tiny');
ok(mapRowsFromDeviceClass({ totalMemoryBytes: 6 * GB }) === MAP_ROWS.full && mapRowsFromDeviceClass(undefined) === MAP_ROWS.tiny, 'the app: from deviceClass()');
ok(MAP_ROWS.tiny === 4096 && MAP_ROWS.medium === 16384 && MAP_ROWS.full === 32768, 'the rows: 4 096 … 32 768 (medium = the server\'s own hard ceiling)');
ok(clientMapRows() === MAP_ROWS.tiny, 'before the host says: the tiny class');
setClientMapRows(10); ok(clientMapRows() === 1024, 'bounded below (1 024)');
setClientMapRows(1e9); ok(clientMapRows() === MAP_ROWS.full, 'bounded above');

// ── words ──
ok(listMoreWords(300, 3000, 'aircraft') === 'Showing the first 300 of 3,000 aircraft — every one is on the map', `list words: ${listMoreWords(300, 3000, 'aircraft')}`);
ok(listMoreWords(300, 300, 'aircraft') === '' && listMoreWords(12, 5, 'x') === '', 'nothing cut: no words');
ok(listMoreWords(300, 900, 'messages', false) === 'Showing the first 300 of 900 messages', 'a list that is not a map layer');
ok(shownOfWords(4096, 5000, 'aircraft') === '4,096 of 5,000 aircraft shown', 'a report cut before the map');
const c = cutRows([1, 2, 3, 4, 5], 3); ok(c.rows.length === 3 && c.total === 5, 'cutRows knows its total');

// ── ★★★ THE BUSY DAY on a 1 GB phone (tiny: 4 096 a report) ──
setClientMapRows(mapRowsFromDeviceClass({ totalMemoryBytes: 1 * GB }));
const now = 1764072000;
const aircraft = Array.from({ length: 3000 }, (_, i) => ({ key: (0x700000 + i).toString(16).toUpperCase(), icao: (0x700000 + i).toString(16).toUpperCase(), flight: `BAW${i}`, lat: 35 + (i % 60) * 0.4, lon: -10 + Math.floor(i / 60) * 0.6,
  alt: 36000, src: ['ADS-B'], srcAge: { 'ADS-B': i % 200 }, age: i % 200, n: 10 }));
const sh = sharedSanitise({ now, count: 3000, aircraft, stations: [] });
ok(!!sh && sh.aircraft.length === 3000, `aircraft.json: 3 000 aircraft → ${sh?.aircraft.length} kept (it stopped at 2 048)`);
const av = parseAvReport({ type: 'avdata', aircraft: aircraft.map((a) => ({ ...a, reg: '', label: 'H1' })) });
ok(!!av && av.aircraft.length === 3000, `the datalink report: 3 000 → ${av?.aircraft.length} (it stopped at 2 000)`);
const vessels = Array.from({ length: 2000 }, (_, i) => ({ mmsi: 235000000 + i, kind: 'A', name: `SHIP ${i}`, lat: 49 + (i % 50) * 0.2, lon: -6 + Math.floor(i / 50) * 0.3, sog: 12, cog: 231, seen: i % 60, age: 100, posAge: 3, count: 5 }));
const ais = aisSanitise({ type: 'ais', vessels });
ok(!!ais && ais.vessels.length === 2000, `the AIS report: 2 000 ships → ${ais?.vessels.length} (it stopped at 1 500)`);
const stations = Array.from({ length: 1500 }, (_, i) => ({ key: `M${i}-9`, from: `M${i}-9`, kind: 'station', lat: 50 + (i % 40) * 0.1, lon: -4 + Math.floor(i / 40) * 0.1, age: i, last: now - i }));
const ap = aprsSanitise({ stations });
ok(!!ap && ap.stations.length === 1500, `the APRS list: 1 500 stations → ${ap?.stations.length} (it stopped at 600)`);
ok(storedRowsMax() === 4096 && storedRowsMax() >= STORED_ROWS_MAX, `stored sondes / VOR rows: ${storedRowsMax()} (it stopped at 300)`);
// past the ceiling a report IS cut — and the words say so
const huge = sharedSanitise({ now, aircraft: Array.from({ length: 5000 }, (_, i) => ({ ...aircraft[i % 3000], key: (0x800000 + i).toString(16).toUpperCase(), icao: (0x800000 + i).toString(16).toUpperCase() })), stations: [] });
ok(!!huge && huge.aircraft.length === 4096 && shownOfWords(huge.aircraft.length, 5000, 'aircraft') === '4,096 of 5,000 aircraft shown', 'past a 1 GB phone\'s ceiling: 4 096 kept, and SAID');

console.log(`test_map_ceiling: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
