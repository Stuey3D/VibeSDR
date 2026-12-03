// test-shared-extras-default.mjs — ★★★ b101 a SHARED DIAL's optional extras YIELD, never the listener cap (Stuart 12-03).
// The benchmark measures the older apps' master NR stream and the NB twin beside the shared demodulation
// (vibe_benchmark.h "shared".extrasFit). The setup page's REAL benchApplyDefaults is run against a DOM stand-in:
//   • extrasFit false → the owner's "sharedExtras" switch starts OFF on unlocked radios, with the plain reason beside it,
//     still an ordinary tick-box (offered, never hidden); the listener limit is decided as before, untouched by it;
//   • extrasFit true → nothing changes; an already-configured box is never changed; an older benchmark changes nothing.
// And the server: the switch reaches the shim (config + main.cpp), and off means no master stream and no twin.
import fs from 'node:fs';
const src = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_setup_page.h', import.meta.url), 'utf8');
const shim = fs.readFileSync(new URL('../android/app/src/main/cpp/local_sdr_shim.cpp', import.meta.url), 'utf8');
const cfg = fs.readFileSync(new URL('../vibeserver/vibeserver_config.cpp', import.meta.url), 'utf8');
const main = fs.readFileSync(new URL('../vibeserver/main.cpp', import.meta.url), 'utf8');
const a = src.indexOf('function benchApplyDefaults()'), b = src.indexOf('async function benchLoad()');
const c0 = src.indexOf('function sharedCapLine(sh)'), c1 = src.indexOf('\n}\n', c0) + 3;
let fail = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };
function run(bench, configured, usersNow = 5) {
  const notes = [];
  const el = (id, extra = {}) => ({ id, checked: true, disabled: false, value: '', dataset: {}, classList: { toggle() {} },
    parentElement: { appendChild: (n) => notes.push(n.textContent) }, dispatchEvent: () => {}, ...extra });
  const els = { sharedExtras: el('sharedExtras'), users: el('users', { value: String(usersNow) }) };
  const radios = [{ mode: 'single' }, { mode: 'locked' }];
  const document = { querySelector: () => null, createElement: () => ({ style: {}, className: '', textContent: '' }) };
  new Function('$', 'document', 'BENCH', 'cfg', 'Event', 'radioList', 'radio', 'benchNote',
    `${src.slice(c0, c1)}\n${src.slice(a, b)}\nbenchApplyDefaults();`)(
    (id) => els[id] || null, document, bench, { configured }, class { constructor(t) { this.type = t; } },
    () => radios, () => radios[0], (e, t) => notes.push(`${e.id}: ${t}`));
  return { els, notes, radios };
}
const sh = (fit) => ({ basePct: fit ? 30 : 60, nbTwinSsbPct: 6, nbTwinWfmPct: 8, masterNrPct: 10, extrasFit: fit });
let r = run({ rows: [], lockedUsers: { nfm: 5, wfm: 5 }, network: { users: 8 }, shared: sh(false) }, false);
ok(!r.els.sharedExtras.checked && r.radios[0].sharedExtras === false, 'extras do not fit: the shared-dial extras start OFF on the unlocked radio');
ok(r.radios[1].sharedExtras === undefined, '…the locked-range radio is not touched (its listeners have their own DSP)');
ok(r.notes.some((n) => /^(sharedExtras: )?Off on this box: the older apps' shared noise reduction \(10\.0% of a core\) and the second noise blanker \(8\.0%\) would not fit/.test(n)), `…the plain line says why: "${r.notes.find((n) => /Off on this box/.test(n)) || ''}"`);
ok(!r.els.sharedExtras.disabled, '…an ordinary tick-box: offered, never hidden');
ok(r.els.users.value === '5', `the listener limit is NOT lowered by the extras (still ${r.els.users.value})`);
r = run({ rows: [], lockedUsers: { nfm: 5, wfm: 5 }, network: { users: 8 }, shared: sh(true) }, false);
ok(r.els.sharedExtras.checked && r.radios[0].sharedExtras === undefined && !r.notes.some((n) => /Off on this box/.test(n)), 'extras fit: nothing changes');
r = run({ rows: [], lockedUsers: { nfm: 5, wfm: 5 }, shared: sh(false) }, true);
ok(r.els.sharedExtras.checked, 'an already-configured box is never changed');
r = run({ rows: [], lockedUsers: { nfm: 5, wfm: 5 } }, false);
ok(r.els.sharedExtras.checked, 'an older benchmark (no "shared"): nothing changes');
ok(/B\("sharedExtras", c\.sharedExtras\)/.test(cfg) && /getBool\(s, "sharedExtras"/.test(cfg) && /setVibeServerSharedExtras\(next\.sharedExtras\)/.test(main),
   'the switch is saved, read and reaches the shim (startup and a live config change)');
ok(/w\.nr = !side && gNr && extras/.test(shim) && /w\.notch = !side && gNotch && extras/.test(shim), 'off: no older-app master NR / notch stream');
ok(/if \(!g_vsSharedExtras\.load\(std::memory_order_relaxed\)\) return false;   \/\/ ★ the owner's extras off: no twin/.test(shim), 'off: no NB twin (the blanker is the dial\'s, as before)');
console.log(fail ? `\n${fail} FAILED` : '\nall passed');
process.exit(fail ? 1 : 0);
