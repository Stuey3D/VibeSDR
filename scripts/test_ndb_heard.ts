/* test_ndb_heard.ts — ★★ V12 12-12 THE NDB BEACONS HEARD on the AIR & SEA map (src/services/ndbHeard.ts). The server folds the
 * gallery's NDB day cards (vibeserver vibe_ndb_heard.h, pinned by vibeserver/test-ndb-heard.cpp) into ndb-heard.json; this is
 * the clients' half: the answer re-checked, the items (the live layer's beacon glyph, faded by age, never live), the LIST rows,
 * the status words ("N of M" when trimmed, the not-placed count), THIS SESSION, and the three pages wired (web asRender, app
 * airSeaTrk, the app's standalone map) with the live layer winning.
 *   npx tsx scripts/test_ndb_heard.ts
 */
import { readFileSync } from 'node:fs';
import { ndbHeardSanitise, ndbHeardCount, ndbHeardItems, ndbHeardRows, ndbHeardStatus, ndbHeardScoped, ndbHeardBars, ndbHeardKey } from '../src/services/ndbHeard';
import { composeAirSeaStandalone, newMsgFeed } from '../src/services/airSeaStandalone';

let pass = 0, fail = 0;
const ok = (c: unknown, what: string) => { if (c) pass++; else { fail++; console.log(`FAIL ${what}`); } };

const now = 1797037200;
// ★ the server's own answer shape (test-ndb-heard.cpp's one-card output, plus a second beacon)
const J = { now, since: 0, total: 3, shown: 2, unplaced: 1, doubted: 1, beacons: [
  { id: 'BHX', khz: 406.0, lat: 52.4545, lon: -1.7524, best: 12, km: 62, first: now - 50000, last: now - 600, name: 'Birmingham', cc: 'GB' },
  { id: 'OX', khz: 367.5, lat: 51.8369, lon: -1.32, best: 25, first: now - 90000, last: now - 80000, name: 'Oxford <b>', cc: 'GB' },
  { id: '', khz: 400, lat: 1, lon: 1, best: 1, first: 1, last: 2, name: 'no ident', cc: '' },
  { id: 'NUL', khz: 400, lat: 0, lon: 0, best: 1, first: 1, last: 2, name: 'null island', cc: '' },
  { id: 'BAD', khz: 400, lat: 95, lon: 1, best: 1, first: 1, last: 2, name: 'off the globe', cc: 'gb' },
] };

// ── the answer re-checked ──
ok(ndbHeardSanitise(null) === null && ndbHeardSanitise({}) === null && ndbHeardSanitise({ error: 'no such item' }) === null, 'not an answer → null (an older server)');
const r = ndbHeardSanitise(J)!;
ok(r && r.beacons.length === 2, `bad rows dropped (no ident, 0/0, off the globe): ${r?.beacons.length}`);
ok(r.beacons[0].name === 'Birmingham' && r.beacons[1].name === 'Oxford b', `text cleaned: "${r.beacons[1].name}"`);
ok(r.beacons[1].km === null && r.beacons[0].km === 62, 'km kept when sent');
ok(r.total === 3 && r.shown === 2, 'total / shown');
const empty = ndbHeardSanitise({ now, since: 0, total: 0, shown: 0, unplaced: 0, doubted: 0, beacons: [] })!;
ok(empty && ndbHeardCount(empty) === 0, 'an empty gallery: count 0 → no layer, no chip');
ok(ndbHeardCount(ndbHeardSanitise({ beacons: [J.beacons[0]], off: 1 })) === 0, 'owner switched NDB off → no layer');

// ── the items and rows ──
const rx = { lat: 52.0, lon: -0.8 };
const it = ndbHeardItems(r, rx, now);
ok(it.length === 2 && it[0].key === ndbHeardKey(r.beacons[0]) && it[0].key === 'ndbh:BHX@406.0', `keys: ${it[0]?.key}`);
ok(it[0]._lb === 'BHX' && /#ffb000/.test(it[0]._ic.html) && it[0]._ic.w === 34, 'the live layer’s amber beacon glyph, 34 × 18');
ok(!/opacity/.test(it[0]._ic.html) && /opacity:0\.\d/.test(it[1]._ic.html), 'faded by age (10 min fresh, 22 h faint)');
ok(/Birmingham/.test(it[0]._cd) && /406\.0 kHz/.test(it[0]._cd) && /NM/.test(it[0]._cd) && /Best SNR 12 dB/.test(it[0]._cd) && /First heard/.test(it[0]._cd) && /flag/.test(it[0]._cd), 'card: name, kHz, NM, best, first/last, flag');
ok(!/<b>Oxford <b>/.test(it[1]._cd), 'card escaped');
ok(ndbHeardBars(12) === 2 && ndbHeardBars(25) === 3 && ndbHeardBars(5) === 1 && ndbHeardBars(-99) === 0, 'bars: the live layer’s rule');
const rows = ndbHeardRows(r, rx, now);
ok(rows.length === 2 && rows[0].name === 'BHX' && /406\.0 kHz NDB/.test(rows[0].second) && /NM$/.test(rows[0].range) && rows[0].brg !== '', 'rows: ident, kHz, NM, bearing');
ok(ndbHeardRows(r, null, now)[0].range === '33 NM', `no receiver: the card's own distance (62 km): ${ndbHeardRows(r, null, now)[0].range}`);

// ── the status words ──
ok(ndbHeardStatus(r) === '2 of 3 NDB beacons heard (2 more not placed)', `status: ${ndbHeardStatus(r)}`);
ok(ndbHeardStatus(empty) === '', 'no status when empty');

// ── THIS SESSION ──
const s = ndbHeardScoped(r, now - 3600)!;
ok(s.beacons.length === 1 && s.beacons[0].id === 'BHX', 'THIS SESSION: only beacons heard since it began');
ok(ndbHeardScoped(r, 0) === r, 'no session: the answer as it came');

// ── the standalone map (no radio) draws them, under NAVAIDS, with the chip ──
const base = { shared: null, shipStore: null, dscGal: [], navReport: null, navWarnRep: null, navMetRep: null, navRange: 'all', sdStored: [], vmStored: [],
  avLayers: { adsb: true, acars: true, vdl2: true, hfdl: true, adsc: true, stations: true, airports: true } as any, shipLayers: {} as any,
  rx, view: null, picked: null, opened: null, sort: 'nearest' as const, msgKey: '', clock: '', nowMs: now * 1000 };
const h = { setPicked: () => {}, setSort: () => {}, setMsgKey: () => {}, setAvLayers: () => {}, setShipLayers: () => {}, setNavRange: () => {}, onView: () => {}, cardText: async () => ({ ok: true, text: '' }) };
const without = composeAirSeaStandalone(base as any, h as any, newMsgFeed());
ok(!without.present.includes('ndb'), 'standalone, nothing heard: no NDB chip (no dead key)');
const withN = composeAirSeaStandalone({ ...base, ndbHeard: r } as any, h as any, newMsgFeed());
ok(withN.present.includes('ndb') && withN.items.some((x: any) => x.key === 'ndbh:BHX@406.0') && (withN.tabHave.navaids ?? 0) === 2, 'standalone: chip, items, NAVAIDS rows');
ok(!!withN.ranges, 'standalone: the time window is drawn for them');

// ── the pages wired (source checks): the live layer wins ──
const main = readFileSync('web/client/src/main.ts', 'utf8');
ok(/ndb-heard\.json\?since=\$\{navSince\(range\)\}/.test(main), 'web: fetched with the map’s window, in navFetchAll (the 30 s maritime poll)');
ok(/const ndbHR = ndbOn \? null : ndbHeardScoped\(ndbHeardLast, sc\.t0\)/.test(main), 'web: not drawn while NDB mode runs (the live layer wins)');
ok(/asSec\(SEC_WORDS\.ndbHeard\)/.test(main) && /NDB BEACONS \u2014 HEARD BY THIS SERVER/.test(readFileSync('src/services/listSections.ts', 'utf8')) && /NDB_HEARD_LEGEND/.test(main), 'web: NAVAIDS rows + the KEY');
const app = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
ok(/navGet\('ndb-heard\.json', rng, ndbHeardSanitise\)/.test(app), 'app: fetched in the maritime poll');
ok(/const ndbMemR = ndbLive \? null : ndbHeardScoped\(ndbHeardRep, asSc\.t0\)/.test(app), 'app: not drawn while NDB is live on the map');
const scr = readFileSync('src/screens/AirSeaScreen.tsx', 'utf8');
ok(/ndb-heard\.json\?since=\$\{since\}/.test(scr), 'app standalone: fetched');

console.log(`test_ndb_heard: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
