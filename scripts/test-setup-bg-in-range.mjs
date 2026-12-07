// test-setup-bg-in-range.mjs — ★★★ b101-bg-in-range DECODE EVERYTHING IN RANGE on the Setup page (Stuart 12-02).
// The page's own functions, lifted out of vibe_setup_page.h — no browser, no radio, silent:
//   1. the flow per radio: a locked range's centre + span read-only; a rate locked in the hardware section (or an Airspy
//      HF+) greyed at that rate; an unlocked radio's own centre / rate; an Icom shows nothing;
//   2. the question: run-or-wait only on a locked range, the in-range tick only on a shared / single radio; the low-end
//      advice from the benchmark;
//   3. the ticks: "Enable all" ticked only when every member is — untick one → header unticked, re-tick → ticked again;
//      header untick → all unticked (ONE "<group>:*" key), header tick → all ticked; a STATION's tick toggles its frequencies
//      and moves the header; a single member's own untick survives a group untick + re-tick… and the keys survive a
//      save/load (JSON) round trip;
//   4. the markup: groups by station where the members carry stations (HFDL, WEFAX), a frequency row with roles for shared
//      channels (NAVTEX, DSC — SOS-marked); the REAL planner's plan for an RTL at 2.4 MS/s on 6 MHz when its binary is built.
//   node scripts/test-setup-bg-in-range.mjs
import { readFileSync, existsSync } from 'node:fs';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
const root = new URL('..', import.meta.url).pathname;
const page = readFileSync(root + 'android/app/src/main/cpp/vibe_setup_page.h', 'utf8');
let fails = 0, passes = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); c ? passes++ : fails++; };
const grab = (name) => { const m = page.match(new RegExp(`function ${name}\\([^)]*\\) \\{[\\s\\S]*?\\n\\}`)); ok(!!m, `setup page has ${name}()`); return m ? m[0] : ''; };
const konst = (name, open, close) => { const m = page.match(new RegExp(`const ${name} = \\${open}[\\s\\S]*?\\${close};`)); ok(!!m, `setup page has ${name}`); return m ? m[0] : ''; };
const esc = page.match(/const bgEsc = [^\n]*\n/);
ok(!!esc, 'setup page has bgEsc');
const names = ['bgInRangeFlow', 'bgSkipHas', 'bgItemOn', 'bgItemSet', 'bgGroupSet', 'bgStationSet', 'bgGroupState', 'bgStationsOf',
  'bgLowEnd', 'bgAskAdviceText', 'bgPlanCost', 'bgGroupHtml', 'bgMigrateFamilies', 'bgBandRows', 'bgBandRowState', 'bgBandRowSet', 'bgAllSet', 'bgBandMatrixHtml'];
const src = [konst('BG_FAM_ROWS', '{', '}'), konst('BG_MODE_FAMS', '[', ']'), konst('BG_FAM_NAMES', '{', '}'), konst('BG_BAND_ORDER', '[', ']'), esc ? esc[0] : '', ...names.map(grab)].join('\n');
// eslint-disable-next-line no-new-func
const f = new Function(`${src}\nreturn { ${names.join(', ')} };`)();

console.log('── 1. the flow, per radio ──');
const lk = f.bgInRangeFlow({ driver: 'rx888', locked: true, lockFreqHz: 16200000, lockRate: 32400000, rate: 32400000 });
ok(lk.show && lk.centreRO && lk.centre === 16200000 && lk.rateRO && lk.rate === 32400000 && /locked range/.test(lk.rateWhy), 'locked range: centre and span shown read-only (the lock\'s)');
const rl = f.bgInRangeFlow({ driver: 'rtlsdr', locked: false, rate: 2400000, rateLock: true, famRate: 1024000, famCentre: 6000000 });
ok(rl.show && !rl.centreRO && rl.centre === 6000000 && rl.rateRO && rl.rate === 2400000 && /locked under This radio’s hardware/.test(rl.rateWhy),
   'rate locked in the hardware section: greyed at that rate (the stored famRate ignored)');
const un = f.bgInRangeFlow({ driver: 'rtlsdr', locked: false, rate: 2048000, famRate: 2400000, famCentre: 6000000 });
ok(!un.centreRO && !un.rateRO && un.rate === 2400000, 'unlocked, rate free: the owner\'s centre and the flow\'s own rate (2.4 MS/s)');
ok(f.bgInRangeFlow({ driver: 'rtlsdr', locked: false, rate: 2048000 }).rate === 2048000, '…no famRate yet: the radio\'s own rate');
const hf = f.bgInRangeFlow({ driver: 'airspyhf', locked: false, rate: 768000, famRate: 384000 });
ok(hf.rateRO && hf.rate === 768000 && /Airspy HF\+/.test(hf.rateWhy), 'Airspy HF+: rate greyed (background never changes it)');
ok(!f.bgInRangeFlow({ driver: 'icom' }).show, 'Icom: nothing drawn (one audio channel, no IQ)');

console.log('── 2. the question ──');
ok(lk.ask === 'locked' && un.ask === 'inrange' && rl.ask === 'inrange' && hf.ask === 'inrange', 'run-or-wait only on a locked range; the in-range tick on shared / single radios');
ok(/bgAskLocked"\)\.classList\.toggle\("hide", !locked\)/.test(page) && /bgAskInRange"\)\.classList\.toggle\("hide", locked\)/.test(page), 'the page draws one or the other, never both');
ok(/The decoders selected will use " \+ n \+ " VFO" \+ \(n === 1 \? "" : "s"\)\s*\+ "\. Run them while people are listening, or wait until listeners leave and use their slots\?"/.test(page),
   'the locked question in Stuart\'s words, N from the server\'s plan');
const bench = (o) => ({ rows: [{ id: 'dec_ft8', pct: 1, grade: 'green' }], ...o });
ok(f.bgLowEnd(null, null) === null && /Not measured yet/.test(f.bgAskAdviceText(f.bgLowEnd(null, null), 'locked')), 'no benchmark: says run it; waiting advised on a Pi-class box');
const pi = f.bgLowEnd(bench({ cores: 4, decoders: { recommend: 5 } }), null);
ok(pi.low && /waiting until listeners leave/.test(f.bgAskAdviceText(pi, 'locked')) && /saves CPU/.test(f.bgAskAdviceText(pi, 'locked')), 'a low-end box: waiting recommended, to save CPU');
ok(/leaving this unticked/.test(f.bgAskAdviceText(pi, 'inrange')), '…on a shared radio: leaving the in-range tick off');
ok(f.bgLowEnd(bench({ cores: 2 }), null).low && f.bgLowEnd(bench({ cores: 16, decoders: { recommend: 40 } }), { notRec: true }).low, '2 cores, or what is ticked is Not recommended: low-end');
ok(!f.bgLowEnd(bench({ cores: 16, decoders: { recommend: 40 } }), { notRec: false }).low, 'a 16-core box with room: either works');

console.log('── 3. the ticks ──');
const hfdl = { id: 'hfdl', name: 'HFDL', items: [
  { k: 'hfdl:8885', f: '8885 kHz', s: ['Al Muharraq'], in: true }, { k: 'hfdl:8927', f: '8927 kHz', s: ['San Francisco', 'Barrow', 'Agana (Guam)'], in: true },
  { k: 'hfdl:8942', f: '8942 kHz', s: ['Shannon'], in: true }, { k: 'hfdl:8977', f: '8977 kHz', s: ['Reykjavik'], in: true },
  { k: 'hfdl:21934', f: '21934 kHz', s: ['San Francisco'], in: false } ] };
let skip = [];
ok(f.bgGroupState(skip, hfdl).all && f.bgGroupState(skip, hfdl).nIn === 4, 'nothing unticked: "Enable all" ticked, 4 of 4 (the outside one not counted)');
skip = f.bgItemSet(skip, hfdl, 'hfdl:8977', false);
ok(!f.bgGroupState(skip, hfdl).all && f.bgGroupState(skip, hfdl).nOn === 3 && skip.join() === 'hfdl:8977', 'untick one (8977) → header unticked, 3 of 4');
skip = f.bgItemSet(skip, hfdl, 'hfdl:8977', true);
ok(f.bgGroupState(skip, hfdl).all && skip.length === 0, 're-tick it → header ticked again');
skip = f.bgGroupSet(skip, hfdl, false);
ok(skip.length === 4 && hfdl.items.filter((it) => it.in).every((it) => !f.bgItemOn(skip, hfdl, it)) && !f.bgGroupState(skip, hfdl).all
   && f.bgItemOn(skip, hfdl, hfdl.items[4]), 'header untick → every member IN RANGE unticked (the one outside keeps its own tick)');
skip = f.bgGroupSet(skip, hfdl, true);
ok(skip.length === 0 && hfdl.items.every((it) => f.bgItemOn(skip, hfdl, it)), 'header tick → every member ticked');
const allIn = { id: 'wefax', items: [{ k: 'wefax:4610', in: true }, { k: 'wefax:8040', in: true }] };
ok(f.bgGroupSet([], allIn, false).join() === 'wefax:*' && f.bgGroupSet(['wefax:*'], allIn, true).length === 0, 'every member in range: the group off is ONE key (wefax:*), and back');
// ★ a skip for a member that drops out of range is kept, and comes back as it was when the range widens again
let ks = f.bgItemSet([], hfdl, 'hfdl:21934', false);   // (unticked while it was in range)
ks = f.bgGroupSet(f.bgGroupSet(ks, hfdl, false), hfdl, true);
ok(ks.join() === 'hfdl:21934', 'a member now outside the range keeps its own untick through Enable all off / on (back as it was when the range widens)');
// ★ a member back on inside a group that is off as one key: the others stay off, one by one
skip = f.bgItemSet(['hfdl:*'], hfdl, 'hfdl:8942', true);
ok(f.bgItemOn(skip, hfdl, hfdl.items[2]) && !f.bgItemOn(skip, hfdl, hfdl.items[0]) && skip.indexOf('hfdl:*') < 0 && skip.length === 4, 'one member ticked inside a group off as one key: only that one on');
// ★ every member off one at a time collapses to the group key
skip = [];
for (const it of hfdl.items) skip = f.bgItemSet(skip, hfdl, it.k, false);
ok(skip.join() === 'hfdl:*', 'every member unticked one by one → stored as the one group key');
// ★ a STATION's own tick (Stuart's Guam case)
skip = f.bgStationSet([], hfdl, 'Agana (Guam)', false);
ok(skip.join() === 'hfdl:8927' && !f.bgGroupState(skip, hfdl, 'Agana (Guam)').all && !f.bgGroupState(skip, hfdl).all
   && f.bgGroupState(skip, hfdl, 'Shannon').all, 'station untick (Guam) → its frequencies off, its tick and the header unticked, Shannon untouched');
ok(!f.bgGroupState(skip, hfdl, 'San Francisco').all, '…a frequency Guam SHARES (8927 with San Francisco) is one decoder: San Francisco shows it off too');
skip = f.bgStationSet(skip, hfdl, 'Agana (Guam)', true);
ok(skip.length === 0 && f.bgGroupState(skip, hfdl).all, 'station re-tick → its frequencies on, the header ticked again');
// ★ a single member's own untick survives the group going off and on, and a save + load
skip = f.bgGroupSet(f.bgGroupSet(f.bgItemSet([], hfdl, 'hfdl:8977', false), hfdl, false), hfdl, true);
ok(skip.length === 0, 'header untick then tick: everything back on (Stuart: "ticking Enable all ticks every member")');
skip = f.bgItemSet([], hfdl, 'hfdl:8977', false);
skip.push('wefax:*');
const saved = JSON.parse(JSON.stringify({ on: true, everything: true, skip, famCentre: 6000000, famRate: 2400000, lockedWait: true }));
const back = f.bgMigrateFamilies(saved);
ok(back.everything && back.skip.join() === 'hfdl:8977,wefax:*' && !f.bgGroupState(back.skip, hfdl).all, 'persisted across a restart: the keys come back exactly, the header still unticked');
// ★ older b101 settings
const old = f.bgMigrateFamilies({ everything: false, families: ['dsc', 'band'], skip: ['band:40m'] });
ok(old.everything && old.skip.includes('hfdl:*') && !old.skip.includes('dsc:*') && !old.skip.includes('ft8:*') && old.skip.includes('ft8:40m') && old.skip.includes('cw:40m'),
   'an older b101 family pick (DSC + band, 40 m off) reads as the groups it meant');
ok(/if \(bgModel\.famRate > 0 && !flowNow\.rateRO\) out\.famRate/.test(page) && /if \(bgModel\.lockedWait && flowNow\.ask === "locked"\) out\.lockedWait = true;/.test(page),
   'the save: famRate only where the rate is free, lockedWait only on a locked range');

console.log('── 3b. amateur band skimming: the matrix ──');
const mk = (id, name, bands) => ({ id, name, items: bands.map((b) => ({ k: id + ':' + b, l: name + ' ' + b, f: b.replace('m', ' m') + ' · x MHz', in: true })) });
const mcats = [mk('ft8', 'FT8', ['40m', '60m', '80m']), mk('ft4', 'FT4', ['40m', '80m']), mk('cw', 'CW skimmer', ['40m', '60m', '80m'])];
ok(f.bgBandRows(mcats).join() === '80m,60m,40m', 'rows = the bands in range, in frequency order (80, 60, 40 m)');
let ms = f.bgGroupSet([], mcats[0], false);
ok(['40m', '60m', '80m'].every((b) => !f.bgItemOn(ms, mcats[0], { k: 'ft8:' + b })) && f.bgItemOn(ms, mcats[1], { k: 'ft4:40m' }), 'column master (FT8 "All") unticked → FT8 off on every band, FT4 untouched');
ms = f.bgGroupSet(ms, mcats[0], true);
ok(ms.length === 0, 'column master ticked → FT8 back on every band');
ms = f.bgItemSet([], mcats[0], 'ft8:60m', false);
ok(!f.bgGroupState(ms, mcats[0]).all && f.bgGroupState(ms, mcats[2]).all, 'one band\'s FT8 off → the FT8 column master unticks (CW\'s stays ticked)');
ok(!f.bgBandRowState(ms, mcats, '60m').all && f.bgBandRowState(ms, mcats, '40m').all, '…and the 60 m row\'s box unticks; 40 m\'s stays');
ms = f.bgBandRowSet(ms, mcats, '40m', false);
ok(!f.bgItemOn(ms, mcats[0], { k: 'ft8:40m' }) && !f.bgItemOn(ms, mcats[1], { k: 'ft4:40m' }) && !f.bgItemOn(ms, mcats[2], { k: 'cw:40m' }), 'band row (40 m) unticked → every mode on 40 m off');
ms = f.bgBandRowSet(ms, mcats, '40m', true);
ok(f.bgBandRowState(ms, mcats, '40m').all && !f.bgGroupState(ms, mcats[0]).all, 'band row re-ticked → 40 m back; FT8 60 m still off (its own tick kept)');
ok(f.bgAllSet([], mcats, false).join() === 'ft8:*,ft4:*,cw:*' && f.bgAllSet(['ft8:60m'], mcats, true).length === 0, 'Enable all on the matrix: every mode on every band, one key a mode');
const mh = f.bgBandMatrixHtml(mcats, ['ft8:60m'], true, '');
ok(/<b>Amateur band skimming<\/b><span class="famCnt">· 7 of 8<\/span>/.test(mh) && /<th title="FT8"><span>FT8<\/span><\/th><th title="FT4"><span>FT4<\/span><\/th><th title="CW skimmer"><span>CW<\/span><\/th>/.test(mh),
   'matrix header: "Amateur band skimming · 7 of 8", short vertical column heads FT8 / FT4 / CW, the full name as the title');
ok(!/data-mcol="q65"/.test(f.bgBandMatrixHtml([...mcats, { id: 'q65', name: 'Q65', items: [{ k: 'q65:2m', in: false }] }], [], true, '')), 'a mode with no band in range has no column at all');
ok(/\.bandMx th,\.bandMx td\{[^}]*width:30px/.test(page) && !/\.bandMx\{[^}]*overflow-x/.test(page), 'fixed narrow columns, no sideways-scroll container');
ok(/<tr class="mxAll"><th>All<\/th><td><input type="checkbox" data-mcol="ft8"[^>]*><\/td><td><input type="checkbox" data-mcol="ft4"[^>]* checked>/.test(mh), 'the All row: FT8 unticked (60 m off), FT4 ticked');
ok(/data-brow="60m">60 m<\/label><\/th><td><input type="checkbox" data-item="ft8:60m"[^>]*><\/td><td class="mxNone"><\/td>/.test(mh), '60 m row: FT8 box unticked, no FT4 there (an empty cell)');
ok(!/depth/i.test(mh), 'no depth control in the list (depth is each decoder\'s own, load-managed)');

console.log('── 4. the markup ──');
const hh = f.bgGroupHtml(hfdl, ['hfdl:8977'], true, '');
ok(/<b>HFDL<\/b><span class="famCnt">· 3 of 4<\/span>/.test(hh) && /Enable all <input type="checkbox" data-grp="hfdl">/.test(hh), 'header: "HFDL · 3 of 4   Enable all [ ]" (unticked: one member off)');
ok(/data-st="Reykjavik"[^>]*><b>Reykjavik<\/b>/.test(hh) && !/data-st="Reykjavik"[^>]* checked/.test(hh) && /data-st="Shannon"[^>]* checked/.test(hh), 'station layout: each station its own tick (Reykjavik off, Shannon on)');
ok(/<div class="famFreqs"><label><input type="checkbox" data-item="hfdl:8977"[^>]*><span>8977 kHz<\/span>/.test(hh), '…its frequencies in a row beneath, published frequency only');
ok(!/21934/.test(hh) && !/outside/.test(hh), 'members outside the range are not drawn at all');
ok(/Enable all <input type="checkbox" data-grp="hfdl" checked>/.test(f.bgGroupHtml(hfdl, [], false, '')) && /famGrpBody hide/.test(f.bgGroupHtml(hfdl, [], false, '')), 'all ticked: header ticked; collapsed when closed');
const nav = { id: 'navtex', name: 'NAVTEX', items: [{ k: 'navtex:518', f: '518 kHz · International', in: true }, { k: 'navtex:490', f: '490 kHz · National', in: true }] };
const nh = f.bgGroupHtml(nav, [], true, '');
ok(!/data-st=/.test(nh) && /518 kHz · International/.test(nh) && /490 kHz · National/.test(nh), 'NAVTEX (shared channels): a frequency row with roles, no stations');
const dsc = { id: 'dsc', name: 'DSC', items: [{ k: 'dsc:2187.5', f: '2187.5 kHz · Distress &amp; safety', sos: true, in: true }] };
ok(/class="sosTag">SOS</.test(f.bgGroupHtml(dsc, [], true, '')), 'DSC distress & safety channels carry the SOS mark');
ok(/<b>Decode everything in range<\/b>/.test(page) && /id="bgFamCentreRO"/.test(page) && /id="bgFamRate"/.test(page) && /id="bgLockedWait"/.test(page), 'the flow\'s controls are in the markup');

// ★ the REAL planner (test-bg-everything VIBE_EV_PLANQ), when run-tests built it
const EVBIN = process.env.VIBE_EV_BIN || path.join(process.env.TMPDIR || '/tmp', 'vibeserver-tests/test-bg-everything');
if (existsSync(EVBIN)) {
  const out = execFileSync(EVBIN, [], { env: { ...process.env, VIBE_EV_PLANQ: 'GET /vibeserver/bgplan?centre=6000000&rate=2400000&all=1&skip=hfdl%3A*,wspr%3A40m HTTP/1.1' } }).toString();
  const plan = JSON.parse(out).plan;
  const cat = (id) => plan.cats.find((c) => c.id === id);
  const inK = (c) => c.items.filter((it) => it.in).map((it) => it.k);
  ok(['ft8', 'ft4', 'js8', 'wspr', 'cw', 'rttyham'].every((id) => inK(cat(id)).includes(id + ':40m')), 'real planner, RTL 2.4 MS/s @ 6 MHz: 40 m FT8, FT4, JS8, WSPR, CW, RTTY in range');
  const draw = f.bgBandMatrixHtml(plan.cats.filter((c) => f.bgBandRows([c]).length && ['ft8','ft4','wspr','fst4','js8','ft2','jtty','psk','q65','msk144','cw','rttyham'].includes(c.id)), [], true, '');
  ok(/data-brow="40m"/.test(draw) && !/data-brow="160m"/.test(draw) && !/data-brow="20m"/.test(draw), 'RTL 2.4 MS/s @ 6 MHz: a 40 m row, no 160 m or 20 m rows');
  ok(!cat('navtex').items.some((it) => it.in) && !f.bgGroupHtml(cat('dsc'), [], true, '').includes('518'), '…no NAVTEX (518 kHz is outside): its group is not drawn at all');
  ok(cat('hfdl').items.every((it) => it.off) && cat('hfdl').decoders === 0 && cat('wspr').items.find((it) => it.k === 'wspr:40m').off, '…hfdl:* and wspr:40m switched off by the server too');
  ok(f.bgStationsOf(cat('hfdl')).includes('Shannon') && f.bgStationsOf(cat('dsc')).length === 0, '…HFDL drawn by station, DSC by frequency');
  ok(Number(plan.vfos) > 0 && Array.isArray(plan.whole), `…the plan says its own VFO total (${plan.vfos})`);
} else console.log('   (the real planner check not run — build test-bg-everything with run-tests first)');

console.log('── 5. the master switch ──');
const at = (x) => page.indexOf(x);
ok(at('id="bgOn"') > at('<h2>Background decoding</h2>') && at('id="bgOn"') < at('id="bgKindRow"') && at('id="bgBody"') < at('id="bgKindRow"'),
   '"Background Decoding" is the master at the TOP of the card, above the Manual / whole-radio choice');
const body = page.slice(at('<div id="bgBody">'), at('<!-- /bgBody -->'));
ok(['id="bgKindRow"', 'id="bgEvBox"', 'id="bgEvAsk"', 'id="bgWait"', 'id="bgWholeBox"', 'id="hwBg"', 'id="bgProfiles"'].every((x) => body.includes(x)),
   'everything else sits under it: kind, RF centre / rate / list, the question, the wait, whole-radio modes, the manual profiles');
ok(/function bgMasterPaint\(\) \{[\s\S]*?\$\("bgBody"\)\.classList\.toggle\("hide", !on\)/.test(page), 'off: the body is folded away');
// ★ b103: off, the header names a running DX Scanner ("Background Decoding off · DX Scanner on") — else plain "Off"
ok(/if \(!secC\("bgOn"\)\) return (dx \? [^:]+: )?"Off";/.test(page) && /"On \\u00b7 Decode everything in range"/.test(page), 'the section header follows it: Off / On · …');
ok((page.match(/make your radios work while the server is idle/g) || []).length === 1 && (page.match(/When the last (user|listener) leaves/g) || []).length === 1,
   'no duplicated wording: one headline, one wait sentence');
ok(/!j\.on && j\.master !== true\) bgModel\.on = true;/.test(page) && /out\.master = true;/.test(page), 'a b101 setting (everything / families, switch off) loads ON; the save marks the new shape');

console.log(`\n${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
