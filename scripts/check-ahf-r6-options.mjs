// ★★ b100 THE AIRSPY HF+ R6 SPAN CHOICE — hardware's `ahf` → the setup page's Span list (vibe_setup_page.h ahfRateOptions),
// from fake hardware answers, no radio (docs/v12/AIRSPY-HF-R6.md). Older firmware and an offline radio get NO choice
// (AGENTS.md: a control that works on one firmware must not appear on the other); R6 gets Automatic + its offer, and a
// saved rate outside the offer reads as Automatic — exactly what the server does with it (vibe_airspyhf_fw.h chooseRate).
//   node scripts/check-ahf-r6-options.mjs
import { readFileSync } from 'node:fs';
const root = new URL('..', import.meta.url).pathname;
const page = readFileSync(root + 'android/app/src/main/cpp/vibe_setup_page.h', 'utf8');
const shim = readFileSync(root + 'android/app/src/main/cpp/local_sdr_shim.cpp', 'utf8');
let fails = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fails++; };
const m = page.match(/function ahfRateOptions\([^)]*\) \{[\s\S]*?\n\}/);
ok(!!m, 'setup page has ahfRateOptions()');
// eslint-disable-next-line no-new-func
const ahfRateOptions = new Function(`${m ? m[0] : ''}\nreturn ahfRateOptions;`)();

const r6 = { driver: 'airspyhf', rates: [1024000], ahf: { firmware: 'R6.0.0-CD', fwKnown: true, fwR6: true, rateNow: 1024000,
             rateOffer: [1475000, 1024000, 768000], rateOfferShown: [1180000, 819200, 614400], rateAuto: 1024000,
             ratePinned: false, autoValue: 912000 } };
let o = ahfRateOptions(r6, '912000');
ok(o && o.opts.length === 4 && o.opts[0].value === 912000 && /Automatic/.test(o.opts[0].label), 'R6: Automatic first, then the offer');
ok(o && o.want === '912000', 'a saved 912000 selects Automatic');
ok(o && /1180 kHz shown/.test(o.opts[1].label) && /819 kHz shown/.test(o.opts[2].label) && /614 kHz shown/.test(o.opts[3].label),
   'each option says the span the server says it shows');
ok(o && /1024 kS\/s on this machine/.test(o.opts[0].label), 'Automatic says what it picks here');
o = ahfRateOptions(r6, '1475000');
ok(o && o.want === '1475000', 'a saved 1475000 stays the owner\'s pick');
o = ahfRateOptions(r6, '2400000');
ok(o && o.want === '912000', 'a dongle\'s 2.4 M left in the config reads as Automatic');
o = ahfRateOptions(r6, '650000');
ok(o && o.want === '912000', 'a listed-but-not-offered 650 reads as Automatic');
ok(ahfRateOptions({ ...r6, ahf: { ...r6.ahf, fwR6: false, rateOffer: undefined } }, '912000') === null, 'old firmware: no choice drawn');
ok(ahfRateOptions({ ...r6, ahf: { ...r6.ahf, fwKnown: false, fwR6: false } }, '912000') === null, 'unreadable firmware: no choice drawn');
ok(ahfRateOptions({ ...r6, offline: true }, '912000') === null, 'radio not running: no choice (firmware unknown)');
ok(ahfRateOptions({ ...r6, driver: 'rtl' }, '912000') === null, 'another driver: never');
ok(ahfRateOptions({ driver: 'airspyhf', rates: [912000] }, '912000') === null, 'an older server with no ahf block: no choice');

// ★ every key the page reads is one the server writes (ahfFirmwareJson) — one shape, two ends
const fn = shim.match(/static std::string ahfFirmwareJson[\s\S]*?\n\}/);
ok(!!fn, 'the shim has ahfFirmwareJson()');
for (const k of ['firmware', 'fwKnown', 'fwR6', 'rateWhy', 'rateNow', 'shownHz', 'rateOffer', 'rateOfferShown', 'rateAuto', 'autoValue'])
  ok(!!fn && fn[0].includes(`\\"${k}\\"`), `server writes ${k}`);

if (fails) { console.log(`${fails} FAILED`); process.exit(1); }
console.log('all passed');
