// test_dsc_coast.ts — ★★ V12 2026-11-30 the DSC COAST STATIONS layer's client rules (src/services/dscCoast.ts — the web
// client and the app both draw from them): the answer re-checked, a mast for every PLACED coast station heard (no count
// cap), every one listed (the unplaced "not placed"), its card (sender / addressee, frequencies, last calls, ships), the
// ships in those calls listed WITHOUT a position ("called Lyngby Radio"), the AIS ship's row carrying its coast call, the
// KEY, and the composition with the AIR & SEA map's layer ids.
//   npx tsx scripts/test_dsc_coast.ts
import { coastSanitise, coastItems, coastRows, coastShipRows, coastCard, coastStatus, coastLegendRows, coastShipIndex, coastName, COAST_COLOUR } from '../src/services/dscCoast';
import { shipRows, shipLegendRows, shipLayersPresent } from '../src/services/shippingMap';
import { liveOf, livePresent, SHIP_ID, LIVE_CHIP_COLOUR } from '../src/services/liveMaps';

let passes = 0, fails = 0;
const eq = (what: string, got: unknown, want: unknown) => {
  const ok = JSON.stringify(got) === JSON.stringify(want);
  ok ? passes++ : fails++;
  console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : `\n     got  ${JSON.stringify(got)}\n     want ${JSON.stringify(want)}`}`);
};
const yes = (what: string, c: boolean) => eq(what, c, true);

const now = 1764500000;
// the server's own answer (vibe_dsc_coast.h toJson), as test-dsc-coast builds it
const J = {
  now, since: 0, calls: 4, oldest: now - 4000, source: 'IMO GMDSS Master Plan',
  stations: [
    { mmsi: '002349480', country: 'United Kingdom', iso: 'GB', n: 1, sent: 0, recv: 1, first: now - 600, last: now - 600, khz: [8414.5],
      recent: [{ t: now - 600, khz: 8414.5, sent: 0, line: 'ROUTINE · to coast station 002349480 (United Kingdom) · from 235000111 (United Kingdom)' }], ships: [{ mmsi: '235000111', t: now - 600, n: 1, by: 0, country: 'United Kingdom' }] },
    { mmsi: '002191000', country: 'Denmark', iso: 'DK', name: 'Lyngby Radio', site: 'Varde (Tx)', lat: 55.657, lon: 8.6713, n: 1, sent: 0, recv: 1, first: now - 2000, last: now - 2000,
      khz: [12577.0], recent: [{ t: now - 2000, khz: 12577, sent: 0, line: 'SAFETY TEST · to coast station 002191000 (Denmark) · from 257123000 (Norway)' }], ships: [{ mmsi: '257123000', t: now - 2000, n: 1, by: 0, country: 'Norway' }] },
    { mmsi: '002241022', country: 'Spain', iso: 'ES', name: 'La Coruña CCR (Spain)', site: 'Trijueque (Tx)', lat: 40.7738, lon: -2.9845, n: 2, sent: 1, recv: 1, first: now - 4000, last: now - 3960,
      khz: [8414.5], recent: [{ t: now - 3960, khz: 8414.5, sent: 1, line: 'SAFETY TEST · to 374270000 (Panama) · from coast station 002241022 (Spain) · acknowledgement' },
                              { t: now - 4000, khz: 8414.5, sent: 0, line: 'SAFETY TEST · to coast station 002241022 (Spain) · from 374270000 (Panama) · acknowledgement requested' }],
      ships: [{ mmsi: '374270000', t: now - 3960, n: 2, by: 1, country: 'Panama' }] },
    { mmsi: 'x<script>', name: 'bad' },
  ],
  shipsAll: 3,
  ships: [
    { mmsi: '235000111', t: now - 600, n: 1, khz: 8414.5, coast: '002349480', by: 0, country: 'United Kingdom', coastName: 'coast station 002349480', coastCountry: 'United Kingdom', line: '…' },
    { mmsi: '257123000', t: now - 2000, n: 1, khz: 12577, coast: '002191000', by: 0, country: 'Norway', coastName: 'Lyngby Radio', coastCountry: 'Denmark', line: '…' },
    { mmsi: '374270000', t: now - 3960, n: 2, khz: 8414.5, coast: '002241022', by: 1, country: 'Panama', coastName: 'La Coruña CCR (Spain)', coastCountry: 'Spain', line: '…' },
  ],
};

console.log('── the answer ──');
const r = coastSanitise(J)!;
eq('3 coast stations (a bad MMSI dropped)', r.stations.map((s) => s.mmsi), ['002349480', '002191000', '002241022']);
eq('an unlisted one has no position', [r.stations[0].lat, r.stations[0].lon], [null, null]);
eq('3 ships, none with a position field', r.ships.map((s) => Object.keys(s).includes('lat')), [false, false, false]);
eq('an older server (404 body / junk) is no answer', [coastSanitise(null), coastSanitise({}), coastSanitise({ stations: 'x' })], [null, null, null]);

console.log('── the map: a mast per PLACED station ──');
const rx = { lat: 52.302, lon: -0.8528 };
const items = coastItems(r, rx, now, 'web');
eq('two masts (the unplaced one is in the list only)', items.map((i) => i.key), ['cs:002191000', 'cs:002241022']);
eq('placed where the lists put the DSC transmitter', [items[0].lat, items[0].lon], [55.657, 8.6713]);
eq('labelled with the station\'s name', items.map((i) => i._lb), ['Lyngby Radio', 'La Coruña CCR (Spain)']);
yes('the mast glyph in the DSC coast colour', items[0]._ic.html.includes(COAST_COLOUR));
yes('a station silent for over a day is faded', coastItems({ ...r, now: now + 2 * 86400 }, rx, now + 2 * 86400)[0]._ic.html.includes('opacity=".5"'));
const many = coastSanitise({ ...J, stations: Array.from({ length: 2000 }, (_, i) => ({ mmsi: String(2000000 + i).padStart(9, '0'), lat: 50, lon: (i % 360) - 180, n: 1, last: now })), ships: [] })!;
eq('2 000 stations heard: 2 000 masts (no count cap)', coastItems(many, rx, now).length, 2000);

console.log('── the card ──');
const card = coastCard(r.stations[2], rx, now);
yes('how it was heard: calling 1×, called 1×', card.includes('calling 1×') && card.includes('called 1×'));
yes('its site and frequency', card.includes('Trijueque (Tx)') && card.includes('8414.5 kHz'));
yes('its last calls, which way (← it sent, → to it)', card.includes('← SAFETY TEST · to 374270000') && card.includes('→ SAFETY TEST · to coast station 002241022'));
yes('the ship it worked, with which way', card.includes('374270000 (Panama) — called by it ×2'));
yes('the distance from the receiver in NM', /From here.*NM/.test(card));
yes('an unlisted station says it is not placed (never guessed)', coastCard(r.stations[0], rx, now).includes('listed, not placed'));
yes('escaped', !coastCard({ ...r.stations[2], recent: [{ t: now, khz: 8414.5, sent: false, line: '<img src=x>' }] }, rx, now).includes('<img'));

console.log('── the lists ──');
const rows = coastRows(r, rx, now);
eq('every station a row, newest first; the unplaced one "not placed"', rows.map((x) => [x.name, x.range || '', x.noPos]),
   [['Coast station 002349480 (United Kingdom)', 'not placed', true], ['Lyngby Radio', rows[1].range, false], ['La Coruña CCR (Spain)', rows[2].range, false]]);
yes('the row flag is the country\'s', rows[1].flag === '\u{1F1E9}\u{1F1F0}');
const srows = coastShipRows(r, now);
eq('ships in coast calls — no position, "called …" / "called by …"', srows.map((x) => [x.name, x.range, x.second]),
   [['MMSI 235000111', 'no position', 'United Kingdom · called coast station 002349480 · 8414.5 kHz'],
    ['MMSI 257123000', 'no position', 'Norway · called Lyngby Radio · 12577.0 kHz'],
    ['MMSI 374270000', 'no position', 'Panama · called by La Coruña CCR (Spain) · 8414.5 kHz · 2 calls']]);
eq('a ship row finds its coast station on the map', srows[1].key, 'cs:002191000');
eq('the status', coastStatus(r), '3 DSC coast stations (2 on the map) · 3 ships in their calls');
eq('coastName for an unlisted one', coastName({ name: '', mmsi: '003179000', country: 'MID 317' }), 'Coast station 003179000 (MID 317)');

console.log('── the AIS ship list carries its coast call ──');
const ais = { mmsi: 257123000, kind: 'A', seen: 30, age: 30, posAge: 30, count: 3, lat: 58.1, lon: 5.2, sog: 10, cog: 90, hdg: 90, name: 'NORSK' } as any;
const sr = shipRows([ais], rx, coastShipIndex(r));
yes('"DSC: called Lyngby Radio" on the AIS ship\'s row', sr[0].second.includes('DSC: called Lyngby Radio'));
yes('…and not on a ship without one', !shipRows([{ ...ais, mmsi: 235999999 }], rx, coastShipIndex(r))[0].second.includes('DSC:'));

console.log('── the layer on the AIR & SEA map ──');
eq('shipping "coast" is the AIR & SEA map\'s "dscst"', SHIP_ID.coast, 'dscst');
yes('it has a chip colour', !!LIVE_CHIP_COLOUR.dscst);
eq('DSC live: both layers present, even before anything is heard (HFDL\'s rule)', livePresent('airsea', {}, liveOf('dsc')), ['dsc', 'dscst']);
eq('stored coast stations on the ships map', shipLayersPresent({ ships: 1, dsc: 0, coast: 3, stations: 0, warnings: 0, weather: 0, aisMode: false }, 'ships'), ['ships', 'coast', 'areas']);
yes('the KEY has the mast', shipLegendRows(['coast']).some(([, w]) => /coast station heard/.test(w)) && coastLegendRows().length === 2);

console.log(`\ntest_dsc_coast: ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
