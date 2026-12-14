/**
 * ★★★ 12-14 the AIR & SEA / ISM parity helpers shared by the web and the app: the ISM map's TUNE rows (airSeaTune.ts
 * ismTuneRows — only with 2+ bands), the DV ID box's map items (dvsig.ts), and the app's wiring of them (source checks).
 * Run: npx --no-install tsx scripts/test_airsea_parity.ts
 */
import { ismTuneRows, ismTuneChip, tuneOffered, TUNE_GROUP_LABEL } from '../src/services/airSeaTune.ts';
import { dvsigMapItems, dvsigMapRows } from '../src/services/dvsig.ts';
import { asFurthestWords, asListNote } from '../src/services/airSeaCards.ts';
import { ISM_MAP_KEY } from '../src/services/ism.ts';
import { readFileSync } from 'node:fs';
let fails = 0, passes = 0;
const ok = (what: string, cond: boolean, got?: unknown) => { if (cond) { passes++; console.log(`  ok   ${what}`); } else { fails++; console.error(`  FAIL ${what} ${JSON.stringify(got)}`); } };

const bands = [{ id: '433', name: '433.92 MHz', region: 'EU' }, { id: '868', name: '868 MHz' }];
ok('one band (or none): no rows — no control that works on only one radio', ismTuneRows([bands[0]], '433').length === 0 && ismTuneRows(null, '').length === 0);
const r = ismTuneRows(bands, '868');
ok('two bands: a row each, ISM, the live one pressed', r.length === 2 && r.every((x) => x.name === 'ISM') && r[1].live && !r[0].live, r);
ok('…labelled with the region', r[0].freq === '433.92 MHz · EU');
ok('…the chip names the live band', ismTuneChip(r) === 'TUNE · ISM 868 MHz' && ismTuneChip(ismTuneRows(bands, '433')) === 'TUNE · ISM 433.92 MHz', ismTuneChip(r));
ok('…offered (a choice)', tuneOffered(r));
ok('…grouped ISM BAND', TUNE_GROUP_LABEL[r[0].group] === 'ISM BAND');

const st: any = { ids: true, amateur: true, log: [
  { sys: 'DMR', from: 'G4ABC', t1: 2000, gps: { lat: 52.3, lon: -0.9 } },
  { sys: 'DMR', from: 'G4ABC', t1: 1000, gps: { lat: 52.0, lon: -0.9 } },
  { sys: 'YSF', from: 'M0XYZ', t1: 1500, gps: { lat: 51.5, lon: -0.1 } },
  { sys: 'DMR', from: 'G0NOP', t1: 1700 } ] };
const it = dvsigMapItems(st);
ok('DV ID map: one pin per station, its newest position', it.length === 2 && it[0].lat === 52.3, it);
ok('…keys shared by pin and row', dvsigMapRows(st, null).map((x) => x.key).sort().join() === it.map((x) => x.key).sort().join());
ok('…ranged from the receiver in km', /km$/.test(dvsigMapRows(st, { lat: 52.24, lon: -0.9 })[0].range));
ok('…never off an amateur band', dvsigMapItems({ ...st, amateur: false }).length === 0);
ok('…labels escaped for the page', dvsigMapItems({ ids: true, amateur: true, log: [{ sys: 'DMR', from: '<b>', t1: 1, gps: { lat: 1, lon: 1 } }] } as any)[0]._lb.includes('&lt;b&gt;'));

const rx = { lat: 52.24, lon: -0.9 };
ok('furthest: the aircraft furthest from the receiver, NM and compass', asFurthestWords([{ lat: 52.3, lon: -0.9, _adsb: { flight: 'NEAR1' } }, { lat: 50.0, lon: 1.0, _adsb: { flight: 'RYR12K ' } }, { lat: 40, lon: 0 }], rx) === 'Furthest: RYR12K 152 NM SE',
   asFurthestWords([{ lat: 50.0, lon: 1.0, _adsb: { flight: 'RYR12K ' } }], rx));
ok('…nothing without a receiver or an aircraft', asFurthestWords([{ lat: 1, lon: 1, _adsb: {} }], null) === '' && asFurthestWords([{ lat: 1, lon: 1 }], rx) === '');
ok('list note: ships with no position and hidden sources', asListNote({ shipNoPos: 3, hidden: ['feed', 'r2'], names: { r2: 'Pi 500' } }) === '3 ships heard but not on the map yet (no position) · Hidden in MAP → SOURCES: the aircraft feeds, Pi 500');
ok('…one ship; nothing to say = empty', asListNote({ shipNoPos: 1, hidden: [], names: {} }).startsWith('1 ship heard') && asListNote({ shipNoPos: 0, hidden: [], names: {} }) === '');
ok('ISM key words describe what is drawn (no "Hollow")', ISM_MAP_KEY.every((r) => !/Hollow/.test(r.words)) && ISM_MAP_KEY.some((r) => /Fades/.test(r.words)));
const scr = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
const web = readFileSync('web/client/src/main.ts', 'utf8');
ok('app: the ISM map offers TUNE from ismTuneRows, picking through ismPickBand', /ismTuneRows\(ismCap\?\.ok \? ismCap\.bands : \[\], ismReport\?\.band\)/.test(scr) && /onPick: ismPickBand/.test(scr));
ok('app: the DV ID box has MAP', /<DvsigPanel[\s\S]{0,120}onMap=/.test(scr));
ok('app: openShipMap switches its layer on and saves it', /const want: ShipLayerId = focus === 'dsc' \? 'dsc'/.test(scr) && /lsv_ship_map_layers', JSON\.stringify\(nx\)\)[\s\S]{0,200}setShipFocus\(focus\)/.test(scr));
ok('app: no NAVTEX warnings cap', !/b\.last - a\.last\)\.slice\(0, 300\)/.test(scr));
ok('web: the ISM TUNE from the shared rows', /ismTuneRows\(ismCap\?\.bands, ismReport\?\.band\)/.test(web));
ok('app: chip counts from the reports (VOR heard, sondes)', /vmReportS\.heard/.test(scr) && /have\.sondes = sdReportS\.sondes\.length/.test(scr));
ok('app: the AIS safety strip whenever AIS is on', /safety: aisOn \? aisSafetyLines\(aisReportS\)/.test(scr));
ok('app: SONDES live keeps the time row', !/ranges: sdLive \? sdTrk\.ranges/.test(scr));
ok('app: the waterfall drawer on the gallery ISM map too', /specPauseOk && \(shownMap === 'airsea' \|\| shownMap === 'ism'\)/.test(scr));
ok('web: the NDB chip reads the real count', /id === 'ndb' && ndbOn \? ndbView\?\.count\(\) \?\? 0 : have\[id\]/.test(web));
console.log(`\ntest_airsea_parity: ${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
