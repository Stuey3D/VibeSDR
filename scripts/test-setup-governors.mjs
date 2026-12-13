// ★★★ THE GOVERNOR MENU OFFERS ONLY WHAT THIS MACHINE HAS (2026-10-19) — vibe_setup_page.h govOffer().
// The Lenovo's intel_pstate offers performance and powersave; the menu offered schedutil, the save "worked",
// vibeserver-governor rightly refused it, and the page showed Schedutil over "Currently: performance".
// Runs the page's REAL govOffer against a <select> stand-in that behaves as a browser's does (setting a value no option
// has leaves it blank) — options are REMOVED, never hidden, because Safari offers a hidden <option> anyway.
import fs from 'node:fs';

const src = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_setup_page.h', import.meta.url), 'utf8');
// ★ b101 (117718433 / 3b0d315d7) the heat rule's functions now sit between the declaration and govOffer — matched apart
const decl = /let govHw = null, govAll = null;\n/.test(src);
const body = src.match(/\nfunction govOffer\(\) \{[\s\S]*?\n\}\n/);
const fn = decl && body ? [`let govHw = null, govAll = null;${body[0]}`] : null;
if (!fn) { console.log('   FAIL govOffer not found in the page'); process.exit(1); }
let fail = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };

const PAGE = [['performance', 'Full speed'], ['ondemand', 'On demand'], ['schedutil', 'Schedutil'],
              ['powersave', "Processor's own scaling"], ['default', 'Leave the system setting alone']];
function select(saved) {
  const sel = { options: [], _v: '', style: { display: '' } };   // ★ 103-2: $('govRow') too — the row is hidden where there is no governor
  const mk = (value, text) => ({ value, textContent: text, remove() { sel.options = sel.options.filter((o) => o !== this); } });
  sel.options = PAGE.map(([v, t]) => mk(v, t));
  Object.defineProperty(sel, 'innerHTML', { set() { sel.options = []; } });
  Object.defineProperty(sel, 'value', { get() { return sel._v; }, set(v) { sel._v = sel.options.some((o) => o.value === v) ? v : ''; } });
  sel.appendChild = (o) => { o.remove = function () { sel.options = sel.options.filter((x) => x !== this); }; sel.options.push(o); };
  sel.value = saved;
  return sel;
}
function run(hw, saved) {
  const sel = select(saved);
  const ctx = { $: () => sel, document: { createElement: () => ({ value: '', textContent: '' }) } };
  new Function('$', 'document', 'hw', `${fn[0]}\ngovHw = hw; govOffer();`)(ctx.$, ctx.document, hw);
  return { values: sel.options.map((o) => o.value), labels: sel.options.map((o) => o.textContent), value: sel.value, hidden: sel.style.display === 'none' };
}

const lenovo = { governors: 'performance powersave', cpuFreqDriver: 'intel_pstate' };
let r = run(lenovo, 'performance');
ok(JSON.stringify(r.values) === JSON.stringify(['performance', 'powersave', 'default']),
   `intel_pstate: full speed, the processor's own scaling, leave alone (${r.values.join(', ')})`);
r = run(lenovo, 'schedutil');
ok(r.value === 'schedutil' && r.labels.some((l) => l === 'Schedutil — not available on this processor'),
   `a saved schedutil it cannot do stays chosen and is marked (${r.labels.find((l) => l.startsWith('Schedutil'))})`);
ok(!r.values.includes('ondemand'), '…and on demand, which it does not have, is not offered');

const pi = { governors: 'conservative ondemand userspace powersave performance schedutil', cpuFreqDriver: 'cpufreq-dt' };
r = run(pi, 'performance');
ok(JSON.stringify(r.values) === JSON.stringify(['performance', 'ondemand', 'schedutil', 'default']),
   `a Pi: the three it has, and NOT powersave — on a Pi that pins the minimum clock (${r.values.join(', ')})`);

// ★ 103-2 (f69f0b8a1): no governor list (a Mac, any box without cpufreq) = no row — every entry was a dead control
r = run({}, 'performance');
ok(r.hidden, 'no governor list (no cpufreq — a Mac): the CPU governor row is not shown');
ok(!run(lenovo, 'performance').hidden && !run(pi, 'performance').hidden, '…and a machine with governors keeps it');

const amd = { governors: 'performance powersave', cpuFreqDriver: 'amd-pstate-epp' };
ok(run(amd, 'performance').values.includes('powersave'), 'amd-pstate: the processor\'s own scaling is offered too');

// ★★★ b104 (Stuart 12-13 on the M1 Air: the row was still there) — govOffer hid it, then renderHw's container line set it
//     back to "" on any machine that is not a container. The row starts hidden, and nothing but govOffer may show it.
ok(/<label id="govRow" style="display:none">/.test(src), 'the CPU governor row starts hidden (shown only once the machine names its governors)');
ok(!/row\.style\.display = inBox \? "none" : ""/.test(src), 'the container check only hides the row, never re-shows it');

console.log(fail ? `\n${fail} FAILED` : '\nall good');
process.exit(fail ? 1 : 0);
