// test-setup-no-radio.mjs — "APPLY" MUST NOT RESTART A MACHINE INTO NOTHING (Mac Ha's PineA64, 2026-12-03).
// A fresh install whose only radio was never saved on its own tab: Apply on the SERVER tab set the machine "configured"
// but no radio, so the server came back still "not set up" (effectiveFor = machine AND radio), GET / still served the
// setup page, the page waited two minutes for a `configured` that never came, then "Open the receiver" led back to the
// sign-in — for ever. The page's REAL saveLeavesNoRadio decides when the master save is refused (and which tab it opens);
// the gate and waitBack's early answer are checked to be wired in.
//   node scripts/test-setup-no-radio.mjs
import fs from 'node:fs';

const src = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_setup_page.h', import.meta.url), 'utf8');
let fail = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };

const a = src.indexOf('function saveLeavesNoRadio('), b = src.indexOf('function noRadioStops(');
if (a < 0 || b < a) { console.log('   FAIL saveLeavesNoRadio was not found in the page'); process.exit(1); }
const saveLeavesNoRadio = new Function(`${src.slice(a, b)}\nreturn saveLeavesNoRadio;`)();

const rtl = (o = {}) => Object.assign({ serial: '00000001', driver: 'rtlsdr', label: 'RTLSDRBlog Blog V4', enabled: true, configured: false }, o);

// Mac Ha's box: one RTL, never saved on its tab, Apply pressed on the SERVER tab (curRadio -1)
ok(saveLeavesNoRadio([rtl()], -1) === 0, 'one radio never set up, saved from the SERVER tab: refused, and its tab (0) is opened');
ok(saveLeavesNoRadio([rtl()], 0) === -1, '…the same save from that radio\'s own tab goes ahead (the tab marks it set up)');
ok(saveLeavesNoRadio([rtl({ configured: true })], -1) === -1, 'a radio already set up: the SERVER tab save goes ahead');
ok(saveLeavesNoRadio([], -1) === -1, 'no radios at all (finished before the dongle arrives): not refused');
ok(saveLeavesNoRadio([rtl({ enabled: false })], -1) === -1, 'only a switched-off radio: not refused (nothing was meant to be on air)');
ok(saveLeavesNoRadio([rtl({ enabled: false }), rtl({ serial: 'B' })], -1) === 1, 'a switched-off radio is skipped: the first ENABLED unset one is opened');
ok(saveLeavesNoRadio([rtl(), rtl({ serial: 'B', configured: true })], -1) === -1,
   'two radios, one set up: not refused — the other is still "said, not refused" (marked red, the rest go on air)');
ok(saveLeavesNoRadio([rtl(), rtl({ serial: 'B' })], 1) === -1, 'two unset radios, saved from the second\'s tab: goes ahead (that one goes on air)');
ok(saveLeavesNoRadio(undefined, -1) === -1, 'no list (a page still loading): not refused');

// ★ wired in: the master gate (not on a phone or a pocket box), and waitBack stops waiting on a NEW instance saying not set up
const gate = src.slice(src.indexOf('function secSaveStops('), src.indexOf('let secPending'));
ok(/if \(master && !ANDROID && !POCKET\) \{\s*const k = saveLeavesNoRadio\(list, curRadio\);\s*if \(k >= 0\) return stop\(k, "radio:sdr-display-name"/.test(gate),
   'secSaveStops refuses the master save with it, opening that radio\'s tab red');
ok(src.indexOf('if (secSaveStops(true)) return;') > 0 && src.indexOf('if (secSaveStops(true)) return;') < src.indexOf('const probe = saveBody();'),
   '…before the b101 dry-run question is even asked');
const wb = src.slice(src.indexOf('const waitBack = async () => {'), src.indexOf('waitBack();'));
ok(/if \(j\.instance && isNew && j\.configured === false && !POCKET\) \{[\s\S]*?No radio is set up yet[\s\S]*?return;\s*\}/.test(wb)
   && !/No radio is set up yet[^}]*gotoRx/.test(wb),
   'waitBack: a NEW instance that says configured:false is answered at once, with no "Open the receiver" link');

console.log(fail ? `\n${fail} FAILED` : '\nall passed');
process.exit(fail ? 1 : 0);
