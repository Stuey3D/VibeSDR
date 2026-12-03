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

// ★★★ b101 (Stuart 12-03) the master button is GREYED until the server tab is saved AND a radio is (or will be) set up
const g0 = src.indexOf('function serverDone('), g1 = src.indexOf('function noRadioStops(');
ok(g0 > 0 && g1 > g0, 'the first-setup gate helpers are in the page');
const H = new Function('cfg', 'radioList', '$', 'ANDROID', 'POCKET',
  `${src.slice(a, b)}\n${src.slice(g0, g1)}\nreturn {serverDone, firstSetup, applyGateWhy, firstSetupGuide, tabBadge};`);
const h = (cfg, list = cfg.radios, label = 'Save and start') =>
  H(cfg, () => list, (id) => (id === 'saveBtn' ? { textContent: label } : null), false, null);
{
  const fresh = { configured: false, radios: [rtl()] };
  const x = h(fresh);
  ok(!x.serverDone() && x.firstSetup(), 'a fresh box: the server tab is not done, first setup is on');
  ok(/^Save the server settings first/.test(x.applyGateWhy(x.serverDone(), fresh.radios, -1)), '…the master button is greyed: "Save the server settings first…"');
  ok(/^Save the server settings first/.test(x.applyGateWhy(x.serverDone(), fresh.radios, 0)), '…even from the radio\'s own tab (the server step comes first)');
  ok(/1\. SERVER tab.*2\. each radio.*3\. \u201cSave and start\u201d/.test(x.firstSetupGuide()), `…and the order is said: "${x.firstSetupGuide()}"`);
  const saved = { configured: false, serverSetUp: true, radios: [rtl()] };
  const y = h(saved);
  ok(y.serverDone(), '"Save server settings" done (serverSetUp): the server step is done');
  ok(y.applyGateWhy(true, saved.radios, -1) === 'Set up the RTLSDRBlog Blog V4 radio first \u2014 open its tab and press \u201cSave radio settings\u201d.',
     '…from the SERVER tab, still greyed: "Set up the RTLSDRBlog Blog V4 radio first — open its tab and press “Save radio settings”."');
  ok(y.applyGateWhy(true, saved.radios, 0) === '', '…on the radio\'s own tab it is live (that save sets the radio up)');
  ok(/SERVER tab[^·]*\u2713/.test(y.firstSetupGuide()) && !/radio\u2019s tab[^·]*\u2713/.test(y.firstSetupGuide()), '…the guide ticks step 1 only');
  const done = { configured: false, serverSetUp: true, radios: [rtl({ configured: true })] };
  ok(h(done).applyGateWhy(true, done.radios, -1) === '', 'server saved + radio saved: the master button is live from any tab');
  // Mac Ha's box: the machine flag set by an earlier Apply, the radio never set up
  const macha = { configured: true, radios: [rtl()] };
  const z = h(macha, macha.radios, 'Apply Changes');
  ok(z.firstSetup() && /RTLSDRBlog Blog V4 radio first/.test(z.applyGateWhy(z.serverDone(), macha.radios, -1)),
     'Mac Ha\'s state (applied, no radio set up): still first setup, greyed until the radio is saved');
  const live = { configured: true, radios: [rtl({ configured: true }), rtl({ serial: 'B' })] };
  const w = h(live, live.radios, 'Apply Changes');
  ok(!w.firstSetup() && w.applyGateWhy(w.serverDone(), live.radios, -1) === '' && w.firstSetupGuide() === '',
     'a server already set up behaves as now: no gate, no guide (an extra unset radio is only marked)');
  const none = { configured: false, serverSetUp: true, radios: [] };
  ok(h(none).applyGateWhy(true, [], -1) === '', 'no radios at all: the server step alone opens the button');
  ok(/NOT SET UP/.test(w.tabBadge('NOT SET UP')), 'the tab badge carries the word, not just a colour');
}
// ★ the page draws them: words on every radio tab, the gate painted with the panes, the server save button wired
ok(/tabBadge\(ready \? "SET UP" : "NOT SET UP"\)/.test(src), 'radio tabs say SET UP / NOT SET UP in words');
ok(/id="saveServerBtn"[^>]*>Save server settings</.test(src) && /id="applyWhy"/.test(src), 'the bar has "Save server settings" and the one-line reason');
const sv = src.slice(src.indexOf('$("saveServerBtn").onclick'), src.indexOf('$("saveRadioBtn").onclick'));
ok(/body\.serverSetUp = true;/.test(sv) && !/restart/.test(sv.replace(/VibeServer restarts/g, '').replace(/\/\/.*$/gm, '')),
   '"Save server settings" sends serverSetUp:true and never asks for a restart');
ok(/if \(why\) \{ paintApplyGate\(\); \$\("saveErr"\)\.textContent = why; return; \}/.test(src), 'the master button refuses while greyed, even if something re-enabled it');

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
