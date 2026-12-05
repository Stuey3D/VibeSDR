// test_bg_in_range_native.ts — ★★★ b101-setup-parity (Stuart 12-05: "The setup screens need full feature parity regardless if
// on the phone tv or web"). ONE RULE, TWO READERS for the phone's native Setup editors:
//   1. src/utils/bgInRange.ts (the phone's Decode everything in range) against the Setup page's own functions, lifted out of
//      vibe_setup_page.h — the same answers on the same inputs (flows, ticks, groups, stations, the band matrix, costs, advice);
//   2. src/utils/dabOwnStation.ts against the page's dabOwnText;
//   3. the native editor's wiring: BgInRangeSetup reads the plan from the ENGINE (getBgPlan → LocalSdrShim::bgPlanJson, the
//      planner GET /vibeserver/bgplan runs) and saves where the page saves (bgDecode everything / skip / famCentre / famRate).
//   npx tsx scripts/test_bg_in_range_native.ts
import fs from 'node:fs';
import * as N from '../src/utils/bgInRange';
import { dabOwnText } from '../src/utils/dabOwnStation';
// eslint-disable-next-line @typescript-eslint/no-var-requires
declare const require: any;

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; if (!c || process.env.VERBOSE) console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const read = (p: string) => fs.readFileSync(p, 'utf8');
const page = read('android/app/src/main/cpp/vibe_setup_page.h');

/** A page function by brace count (the one-line functions included — a lazy regex runs on into the next one). */
function grab(name: string): string {
  const m = new RegExp(`function ${name}\\([^)]*\\) \\{`).exec(page);
  if (!m) { ok(false, `the setup page has ${name}()`); return ''; }
  let depth = 0, q = '';
  for (let j = page.indexOf('{', m.index); j < page.length; j++) {
    const ch = page[j];
    if (q) { if (ch === '\\') { j++; continue; } if (ch === q) q = ''; continue; }
    if (ch === '/' && page[j + 1] === '/') { j = page.indexOf('\n', j); continue; }            // ★ a comment's apostrophe is not a quote
    if (ch === '/' && page[j + 1] === '*') { j = page.indexOf('*/', j + 2) + 1; continue; }
    if (ch === '"' || ch === "'" || ch === '`') q = ch;
    else if (ch === '{') depth++;
    else if (ch === '}' && --depth === 0) return page.slice(m.index, j + 1);
  }
  return '';
}
const konst = (name: string, open: string, close: string) => { const m = page.match(new RegExp(`const ${name} = \\${open}[\\s\\S]*?\\${close};`)); ok(!!m, `the setup page has ${name}`); return m ? m[0] : ''; };
const names = ['bgInRangeFlow', 'bgSkipHas', 'bgItemOn', 'bgItemSet', 'bgGroupSet', 'bgStationSet', 'bgGroupState', 'bgStationsOf',
  'bgLowEnd', 'bgAskAdviceText', 'bgPlanCost', 'bgBandRows', 'bgBandRowState', 'bgBandRowSet', 'bgAllSet', 'dabOwnText'];
const src = [konst('BG_FAM_ROWS', '{', '}'), konst('BG_MODE_FAMS', '[', ']'), konst('BG_FAM_NAMES', '{', '}'), konst('BG_BAND_ORDER', '[', ']'), ...names.map(grab)].join('\n');
// eslint-disable-next-line no-new-func
const P: any = new Function(`${src}\nreturn { ${names.join(', ')}, BG_FAM_ROWS, BG_MODE_FAMS, BG_FAM_NAMES, BG_BAND_ORDER };`)();
const same = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);

console.log('── 1. the constants ──');
for (const k of ['BG_FAM_ROWS', 'BG_MODE_FAMS', 'BG_FAM_NAMES', 'BG_BAND_ORDER']) ok(same(P[k], (N as any)[k]), `${k}: the phone's = the page's`);

console.log('── 2. the flow, every kind of radio ──');
const flows = [
  { driver: 'rx888', locked: true, lockFreqHz: 16200000, lockRate: 32400000, rate: 32400000 },
  { driver: 'rtl', locked: false, rate: 2400000, rateLock: true, famRate: 1024000, famCentre: 6000000 },
  { driver: 'rtl', locked: false, rate: 2048000, famRate: 2400000, famCentre: 6000000 },
  { driver: 'rtl', locked: false, rate: 2048000 },
  { driver: 'airspyhf', locked: false, rate: 768000, famRate: 384000 },
  { driver: 'sdrplay', locked: false, rate: 8000000, rateFixed: true, famCentre: 14000000 },
  { driver: 'icom' }, {}, null,
];
for (const c of flows) ok(same(P.bgInRangeFlow(c), N.bgInRangeFlow(c)), `bgInRangeFlow(${JSON.stringify(c)})`);

console.log('── 3. the ticks, groups, stations, the band matrix ──');
const hfdl = { id: 'hfdl', name: 'HFDL', decoders: 4, vfos: 3, items: [
  { k: 'hfdl:8885', f: '8885 kHz', s: ['Al Muharraq'], in: true }, { k: 'hfdl:8927', f: '8927 kHz', s: ['San Francisco', 'Barrow'], in: true },
  { k: 'hfdl:8942', f: '8942 kHz', s: ['Shannon'], in: true }, { k: 'hfdl:13276', f: '13276 kHz', s: ['Shannon'], in: false }] };
const navtex = { id: 'navtex', name: 'NAVTEX', decoders: 2, vfos: 2, items: [
  { k: 'navtex:518', f: '518 kHz · International', in: true }, { k: 'navtex:490', f: '490 kHz · National', in: true }, { k: 'navtex:4209.5', f: '4209.5 kHz', in: false }] };
const ft8 = { id: 'ft8', name: 'FT8', decoders: 2, vfos: 2, items: [{ k: 'ft8:40m', f: '7 MHz · 40 m', l: 'FT8 40 m', in: true }, { k: 'ft8:20m', l: 'FT8 20 m', in: true }, { k: 'ft8:10m', l: 'FT8 10 m', in: false }] };
const cw = { id: 'cw', name: 'CW skimmer', decoders: 1, vfos: 0, items: [{ k: 'cw:40m', l: 'CW 40 m', in: true }] };
const cats = [hfdl, navtex, ft8, cw];
const skips: string[][] = [[], ['hfdl:8885'], ['hfdl:*'], ['band:*'], ['band:40m'], ['ft8:20m', 'navtex:*'], ['hfdl:8885', 'hfdl:8927', 'hfdl:8942']];
for (const s of skips) {
  for (const c of cats) {
    ok(same(P.bgGroupState(s, c), N.bgGroupState(s, c)), `bgGroupState ${c.id} skip=${s}`);
    for (const on of [true, false]) ok(same(P.bgGroupSet(s, c, on), N.bgGroupSet(s, c, on)), `bgGroupSet ${c.id} ${on} skip=${s}`);
    for (const it of c.items) {
      ok(P.bgItemOn(s, c, it) === N.bgItemOn(s, c, it), `bgItemOn ${it.k} skip=${s}`);
      for (const on of [true, false]) ok(same(P.bgItemSet(s, c, it.k, on), N.bgItemSet(s, c, it.k, on)), `bgItemSet ${it.k} ${on} skip=${s}`);
    }
    ok(same(P.bgStationsOf(c), N.bgStationsOf(c)), `bgStationsOf ${c.id}`);
    for (const st of N.bgStationsOf(c)) {
      ok(same(P.bgGroupState(s, c, st), N.bgGroupState(s, c, st)), `bgGroupState ${c.id}/${st} skip=${s}`);
      for (const on of [true, false]) ok(same(P.bgStationSet(s, c, st, on), N.bgStationSet(s, c, st, on)), `bgStationSet ${c.id}/${st} ${on}`);
    }
  }
  const mc = [ft8, cw];
  ok(same(P.bgBandRows(mc), N.bgBandRows(mc)), `bgBandRows skip=${s}`);
  for (const b of N.bgBandRows(mc)) {
    ok(same(P.bgBandRowState(s, mc, b), N.bgBandRowState(s, mc, b)), `bgBandRowState ${b} skip=${s}`);
    for (const on of [true, false]) ok(same(P.bgBandRowSet(s, mc, b, on), N.bgBandRowSet(s, mc, b, on)), `bgBandRowSet ${b} ${on} skip=${s}`);
  }
  for (const on of [true, false]) ok(same(P.bgAllSet(s, mc, on), N.bgAllSet(s, mc, on)), `bgAllSet ${on} skip=${s}`);
}

console.log('── 4. costs and the advice ──');
const benches = [null, { rows: [] }, { cores: 4, rows: [{ id: 'dec_hfdl', pct: 30, grade: 'green' }, { id: 'dec_navtex', pct: 5, grade: 'green' }, { id: 'dec_ft8band', pct: 40, grade: 'amber' }], decoders: { recommend: 5 } },
                 { cores: 16, rows: [{ id: 'dec_hfdl', pct: 3, grade: 'green' }], decoders: { recommend: 40 } }, { cores: 2, rows: [{ id: 'dec_dsc', pct: 2, grade: 'none' }] }];
for (const b of benches) for (const slots of [0, 3, 12]) for (const vt of [undefined, 9]) {
  ok(same(P.bgPlanCost(cats, b, slots, vt), N.bgPlanCost(cats, b, slots, vt)), `bgPlanCost bench=${JSON.stringify(b)?.slice(0, 30)} slots=${slots} vfos=${vt}`);
  const cost = N.bgPlanCost(cats, b, slots, vt);
  for (const kind of ['locked', 'inrange']) ok(P.bgAskAdviceText(P.bgLowEnd(b, cost), kind) === N.bgAskAdviceText(N.bgLowEnd(b, cost), kind), `advice ${kind}`);
}

console.log('── 5. DAB own station\'s note ──');
for (const s of [-1, 0, 1]) for (const n of [0, 2, 8]) for (const lim of [1, 4, 8]) ok(P.dabOwnText(s, n, lim) === dabOwnText(s, n, lim), `dabOwnText(${s}, ${n}, ${lim})`);

console.log('── 5b. the Antenna ports card ──');
{
  const A = require('../src/utils/antennaPorts');
  const aSrc = ['const antPortRows = new WeakMap();', konst('AP_UNIT', '{', '}'), konst('AP_UNAME', '{', '}'),
    ...['antHz', 'antLegacyRows', 'antRowFromHz', 'antPortsState', 'antInUse', 'antAutoRowHz', 'antPortsCommit', 'antAutoMsg'].map(grab)].join('\n');
  // eslint-disable-next-line no-new-func
  const PA: any = new Function('$', `${aSrc}\nreturn { antRowFromHz, antPortsState, antInUse, antAutoRowHz, antPortsCommit, antAutoMsg };`)(
    (id: string) => (id === 'antAutoMsg' ? (globalThis as any).__msgEl : null));
  for (const [lo, hi, u] of [[87.5e6, 108e6, ''], [0, 1e12, ''], [3e9, 1e12, ''], [530e3, 1.7e6, ''], [144e6, 146e6, 'MHz'], [7e6, 7.3e6, 'kHz'], [1e9, 2e9, '']] as [number, number, string][])
    ok(same(PA.antRowFromHz(lo, hi, u, 'A'), A.antRowFromHz(lo, hi, u, 'A')), `antRowFromHz(${lo}, ${hi}, ${u})`);
  for (const row of [{ from: '87.5', to: '108', unit: 'MHz', port: 'A' }, { from: '0', to: '', unit: 'MHz', port: 'B' }, { from: '10', to: '5', unit: 'kHz', port: 'A' },
                     { from: 'x', to: '1', unit: 'MHz', port: 'A' }, { from: '1', to: '2', unit: 'THz', port: 'A' }])
    ok(same(PA.antAutoRowHz(row), A.antAutoRowHz(row)), `antAutoRowHz(${JSON.stringify(row)})`);
  const stored = ['', 'junk', '{"inUse":["A","B"],"default":"B","auto":true,"returnDefault":true,"rows":[{"lo":0,"hi":30000000,"unit":"MHz","port":"A"},{"lo":30000000,"hi":1000000000000,"port":"B"}]}',
                  '{"inUse":[],"default":"","auto":false,"returnDefault":false,"rows":[],"hfDual":true}', '{"auto":true,"rows":[{"lo":"x","hi":1,"port":"A"},{"lo":5,"hi":9,"port":3}]}'];
  for (const j of stored) {
    const r: any = { antennaPorts: j, antennaMap: '' };
    PA.antPortsState(r); PA.antPortsCommit(r);
    ok(r.antennaPorts === A.antPortsCollect({ ...A.antPortsParse(j), saved: true }), `antennaPorts round trip: ${j.slice(0, 40) || '(never set)'}`);
    for (const port of ['A', 'B', 'C']) ok(PA.antInUse(PA.antPortsState({ antennaPorts: j }), port) === A.antInUse(A.antPortsParse(j), port), `antInUse ${port} for ${j.slice(0, 30)}`);
  }
  const rowsCase = '{"inUse":[],"auto":true,"rows":[{"lo":0,"hi":30000000,"port":"A"},{"lo":20000000,"hi":40000000,"port":"B"}]}';
  const r2: any = { antennaPorts: rowsCase };
  const st2 = PA.antPortsState(r2); st2.rows.push({ from: '9', to: '3', unit: 'MHz', port: 'A' });
  (globalThis as any).__msgEl = { textContent: '', style: {} }; PA.antAutoMsg(r2);
  const mine = A.antPortsParse(rowsCase); mine.rows.push({ from: '9', to: '3', unit: 'MHz', port: 'A' });
  ok((globalThis as any).__msgEl.textContent === A.antAutoMsgText(mine) && /overlap/.test(A.antAutoMsgText(mine)), `antAutoMsg: "${A.antAutoMsgText(mine)}"`);
  const t = A.antToggleInUse(A.antPortsParse('{"default":"B"}'), ['A', 'B', 'C'], 'B', false);
  ok(same(t.inUse, ['A', 'C']) && t.def === '' && A.antToggleInUse(A.antPortsParse('{"inUse":["A"]}'), ['A', 'B'], 'A', false).inUse[0] === 'A',
     'a port untick: the default goes with it; the last port in use stays (the page\'s rule)');
}

console.log('── 6. the native editor\'s wiring ──');
const ed = read('src/components/BgInRangeSetup.tsx'), bg = read('src/components/BackgroundDecodingSetup.tsx'), vs = read('src/services/vibeServer.ts');
const shim = read('android/app/src/main/cpp/local_sdr_shim.cpp'), jni = read('android/app/src/main/cpp/vibe_localsdr_jni.cpp');
const mod = read('android/app/src/main/java/com/vibesdr/app/VibeLocalSdrModule.kt');
ok(/getBgPlan\(flow\.centre, flow\.rate, skip/.test(ed) && /export async function getBgPlan/.test(vs) && /Local\.bgPlan\(/.test(vs), 'the plan comes from the engine (getBgPlan → the bridge)');
ok(/@ReactMethod\s+fun bgPlan/.test(mod) && jni.includes('nativeBgPlan') && /LocalSdrShim::bgPlanJson[\s\S]{0,1200}vibe::bg::everything::planFromQuery/.test(shim),
   '…which is the planner GET /vibeserver/bgplan runs (planFromQuery), no copy in the app');
for (const k of ['everything', 'skip', 'famCentre', 'famRate']) ok(new RegExp(`k\\.${k} =`).test(ed), `the editor saves ${k} where the page does (bgDecode, BgModel.keep)`);
ok(/for \(const k of \['everything', 'families', 'skip', 'famCentre', 'famRate'/.test(read('src/services/bgDecode.ts')), 'services/bgDecode reads and writes them back whole');
ok(/<BgInRangeSetup /.test(bg) && /p\.driver !== 'icom'/.test(bg), 'drawn inside Background Decoding, never on an Icom');
ok(/rateOptions=\{rateOptionsAll\.filter/.test(read('src/screens/ServerModeScreen.tsx')), 'the screen hands it the radio\'s own rates');
// the heat rule on Android holds heavy work by the same reading it sheds on
ok(/inline bool heatDefersHeavyWork[\s\S]{0,900}vibethermal::ruleReading\(/.test(read('android/app/src/main/cpp/vibe_admin.h')),
   'vibe_admin heatDefersHeavyWork judges the owner\'s rule by vibethermal::ruleReading (sensor, else Android\'s thermal status)');

console.log(fail ? `   ${pass} passed, ${fail} FAILED` : `   all ${pass} passed`);
process.exit(fail ? 1 : 0);
