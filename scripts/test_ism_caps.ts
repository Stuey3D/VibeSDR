/**
 * ★★★ 12-14 THE ISM GALLERY'S CAPS (src/utils/ismCaps.ts) and the SUSPECT POSITIONS (meshPlausible.ts meshMarkSuspects) —
 * the web client's ism.ts and the app's, one rule: a day card is read to the server's own 5000 rows (was 500), the merge
 * to this device's map ceiling (was 2000), and whatever is left out — the card's own "Not listed: N" or past a ceiling —
 * rides on the list as `notListed` for the status's "Not listed: N". A suspect position is "name ?", warned on its card,
 * never framed (_nofit) and never the furthest.
 *
 * Run: npx --no-install tsx scripts/test_ism_caps.ts
 */
import * as web from '../web/client/src/ism.ts';
import * as app from '../src/services/ism.ts';
import { ISM_CARD_ROWS, ismCardNotListed, ismNotListed, ismNotListedWords, ismMergeCeiling } from '../src/utils/ismCaps.ts';
import { setClientMapRows, MAP_ROWS } from '../src/utils/mapCeiling.ts';

let fails = 0, passes = 0;
const ok = (what: string, cond: boolean, got?: unknown) => {
  if (cond) { passes++; console.log(`  ok   ${what}`); return; }
  fails++; console.error(`  FAIL ${what}${got !== undefined ? `  (${JSON.stringify(got)})` : ''}`);
};

const D = 20393 * 86400;
const head = 'Each node, most recent first (last heard · first heard · times heard · heard by · network · type · name · id · position · hops · SNR dB · MHz):\n';
const row = (i: number) => `12:00:00 · 09:00:00 · 2× · live · MeshCore · repeater · R${i} · ${(0x10000000 + i).toString(16)} · ${(52 + (i % 100) / 1000).toFixed(6)}, ${(-1 - (i % 97) / 1000).toFixed(6)} · 1 · 5.0 · 869.618\n`;
const card = (n: number, notListed = 0) => 'LoRa nodes heard · 868 MHz SRD · 2025-11-01 (UTC)\nReceiver:     52.2405, -0.9027\n'
  + (notListed ? `Not listed:   ${notListed} (this card keeps the 5000 most recently heard)\n` : '') + '\n' + head
  + Array.from({ length: n }, (_, i) => row(i)).join('');

// ── a day card: every row to the server's own table ──
ok('ISM_CARD_ROWS is the server\'s kMaxNodes (5000)', ISM_CARD_ROWS === 5000);
for (const [name, m] of [['web', web], ['app', app]] as const) {
  const p = m.ismNodesParse(card(1200), D + 50000, D + 86000);
  ok(`${name}: a 1200-node card reads all 1200 (was cut at 500)`, p.nodes.length === 1200, p.nodes.length);
  ok(`${name}: …and says nothing is left out`, ismNotListed(p.nodes) === 0);
  const big = m.ismNodesParse(card(5003, 40), D + 50000, D + 86000);
  ok(`${name}: a card past 5000 reads 5000`, big.nodes.length === 5000, big.nodes.length);
  ok(`${name}: …Not listed = the card's own 40 + the 3 past the table`, ismNotListed(big.nodes) === 43, ismNotListed(big.nodes));
}
ok('the card\'s own line', ismCardNotListed('x\nNot listed:   17 (this card keeps the 5000 most recently heard)\n') === 17 && ismCardNotListed('nothing') === 0);
ok('the words', ismNotListedWords(1234) === 'Not listed: 1,234' && ismNotListedWords(0) === '');
ok('notListed is not enumerable (a JSON copy is the plain list)', !JSON.stringify(web.ismNodesParse(card(2, 5), D, D + 1).nodes).includes('notListed'));
ok('…a filter drops it (a new list)', ismNotListed(web.ismNodesParse(card(2, 5), D, D + 1).nodes.filter(() => true)) === 0);

// ── the merge: this device's ceiling, never a fixed 2000 ──
setClientMapRows(MAP_ROWS.tiny);
ok('the merge ceiling is never below a full day card', ismMergeCeiling() === 5000, ismMergeCeiling());
setClientMapRows(MAP_ROWS.full);
ok('…and follows the device (32 768 on a full one)', ismMergeCeiling() === 32768);
for (const [name, m] of [['web', web], ['app', app]] as const) {
  setClientMapRows(MAP_ROWS.full);
  const a = m.ismNodesParse(card(3000), D, D + 86000).nodes, b = m.ismNodesParse(card(3000, 7), D - 86400, D + 86000).nodes;
  const mg = m.ismGalMerge([a, b], D + 86000);
  ok(`${name}: two days of 3000 merge to 3000 nodes (was cut at 2000)`, mg.length === 3000, mg.length);
  ok(`${name}: …Not listed carries the cards' own 7`, ismNotListed(mg) === 7, ismNotListed(mg));
  setClientMapRows(MAP_ROWS.tiny);   // 5000
  const many = [m.ismNodesParse(card(5000), D, D + 86000).nodes, m.ismNodesParse(card(5000).replace(/ R(\d+) · 1/g, ' S$1 · 2').replace(/ · 1[0-9a-f]{7} · /g, ' · - · '), D, D + 86000).nodes];
  const mg2 = m.ismGalMerge(many, D + 86000);
  ok(`${name}: past the ceiling the merge stops at it`, mg2.length === 5000, mg2.length);
  ok(`${name}: …and says how many it left out`, ismNotListed(mg2) === 5000, ismNotListed(mg2));
}
setClientMapRows(MAP_ROWS.full);
ok('web and app merge the same', JSON.stringify(web.ismGalMerge([web.ismNodesParse(card(50), D, D + 1).nodes], D + 1))
  === JSON.stringify(app.ismGalMerge([app.ismNodesParse(card(50), D, D + 1).nodes], D + 1)));

// ── the suspect positions: one function, both clients ──
const rx = { lat: 52.24, lon: -0.90 };
const mk = () => [
  { key: 'r1', kind: 'meshcore', make: '', model: '', name: 'Rep', long: 'Rep', line: '', node: 'aa11223344', ntype: 'repeater', lat: 52.20, lon: -0.95, hops: 0, direct: 1,
    freq: 869.618e6, level: -99, snr: 5, seen: 10, age: 100, count: 3 },
  // a joke: claims the North Pole, came in through Rep
  { key: 'n1', kind: 'meshcore', make: '', model: '', name: 'Santa', long: 'Santa', line: '', node: 'bb11223344', ntype: 'companion', lat: 80.0, lon: 0.0, hops: 1, relays: ['aa'],
    freq: 869.618e6, level: -99, snr: 5, seen: 10, age: 100, count: 3 },
  { key: 'n2', kind: 'meshcore', make: '', model: '', name: 'Near', long: 'Near', line: '', node: 'cc11223344', ntype: 'companion', lat: 52.25, lon: -0.97, hops: 1, relays: ['aa'],
    freq: 869.618e6, level: -99, snr: 5, seen: 10, age: 100, count: 3 },
];
const wd = mk() as any[], ad = mk() as any[];
web.ismMarkSuspects(wd, web.ismRouteKnown(wd, rx), rx);
app.ismMarkSuspects(ad, app.ismRouteKnown(ad, rx), rx);
ok('Santa is suspect on both, Near and Rep are not', [wd.map((d) => !!d._sus), ad.map((d) => !!d._sus)].every((v) => JSON.stringify(v) === '[false,true,false]'), [wd.map((d) => !!d._sus), ad.map((d) => !!d._sus)]);
ok('…never framed (_nofit)', ad[1]._nofit === true && ad[2]._nofit === undefined);
ok('…labelled "name ?" on both', app.ismMapLabel(ad[1]) === 'Santa ?' && web.ismMapLabel(wd[1]) === 'Santa ?');
ok('…its card warns, as the web\'s', /Location looks wrong/.test(app.ismMapCard(ad[1], rx)) && /Location looks wrong/.test(web.ismMapCard(wd[1], rx)));
ok('…the app\'s map item carries _nofit', app.ismMapItems({ devices: ad } as any, null, false, app.ismRouteKnown(ad, rx)).find((it) => it.key === 'n1')?._nofit === true);
ok('…never the furthest', !/Santa/.test(app.ismMapStatus({ devices: ad } as any, rx)));
ok('the gallery rows keep UTC (app)', / UTC/.test(app.ismGalRows(app.ismNodesParse(card(1), D, D + 1).nodes, rx)[0].second));

console.log(`\ntest_ism_caps: ${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
