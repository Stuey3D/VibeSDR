// test-bench-defaults.mjs — EVERY DECODER'S DEFAULT comes from the benchmark (2026-10-31), and the owner can ALWAYS switch
// it back on (Stuart: "never hide any controls"). The server decides which switches start off (vibe_benchmark_more.h
// ruleFor → decoders.defaultOff); the setup page's REAL benchApplyDefaults applies that list against a DOM stand-in; the
// app's applyBench is checked to apply the same list. And every switch the rule can name must be on BOTH setup screens.
import fs from 'node:fs';

const src = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_setup_page.h', import.meta.url), 'utf8');
const app = fs.readFileSync(new URL('../src/screens/ServerModeScreen.tsx', import.meta.url), 'utf8');
const more = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_benchmark_more.h', import.meta.url), 'utf8');
const a = src.indexOf('function benchApplyDefaults()'), b = src.indexOf('async function benchLoad()');
let fail = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };
if (a < 0 || b < a) { console.log('   FAIL benchApplyDefaults was not found in the page'); process.exit(1); }

function run(bench, configured) {
  const boxes = {}, notes = [];
  const box = (m) => boxes[m] || (boxes[m] = { checked: true, disabled: false, dataset: { mode: m },
    parentElement: { appendChild: (n) => notes.push(n.textContent) }, dispatchEvent: () => {} });
  const document = {
    querySelector: (q) => { const m = /data-mode="([^"]+)"/.exec(q); return m ? box(m[1]) : null; },
    createElement: () => ({ style: {}, className: '', textContent: '' }),
  };
  // ★★ b101 MODE_SPLITS (DSC per band) is the page's own constant, read from it
  const splits = JSON.parse(/const MODE_SPLITS = (\[.*\]);/.exec(src)[1].replace(/(\w+):/g, '"$1":'));
  new Function('$', 'document', 'BENCH', 'cfg', 'Event', 'MODE_SPLITS', `${src.slice(a, b)}\nbenchApplyDefaults();`)(() => null, document, bench, { configured }, class { constructor(t) { this.type = t; } }, splits);
  return { boxes, notes };
}
const bench = {
  rows: [{ id: 'dec_dsc', label: 'Decoder: DSC (MF/HF)', pct: 78, grade: 'amber' }, { id: 'dec_ndb', label: 'Decoder: NDB beacons', pct: 120, grade: 'red' }],
  decoders: { recommend: 2, forUsers: 4, defaultOff: [{ switch: 'dsc', row: 'dec_dsc', pct: 78 }, { switch: 'ndb', row: 'dec_ndb', pct: 120 }], flagged: [] },
};
let r = run(bench, false);
ok(!r.boxes['dsc-hf'].checked && !r.boxes['dsc-vhf'].checked && !r.boxes.ndb.checked, 'a fresh box: each switch the server named starts OFF (dsc = DSC – HF and DSC – VHF, ndb)');
ok(r.notes.some((n) => /DSC \(MF\/HF\) is off: it measured 78% of a core here\. Tick it to offer it anyway\./.test(n)), `…with the reason beside it: "${r.notes[0]}"`);
ok(!r.boxes['dsc-hf'].disabled && !r.boxes['dsc-vhf'].disabled && !r.boxes.ndb.disabled, '…and stays an ordinary tick-box: offered, never hidden');
r = run(bench, true);
ok(Object.values(r.boxes).every((x) => x.checked) && r.notes.length === 0, 'an already-configured box is never changed');
r = run({ rows: [] }, false);
ok(Object.values(r.boxes).every((x) => x.checked), 'an older benchmark (no defaultOff): nothing changes');

ok(/j\.decoders\?\.defaultOff/.test(app) && /BLOCKABLE\.some\(\(m\) => m\.id === sw\)/.test(app),
   'ServerModeScreen.tsx applyBench applies the same list, and only for a switch it can show');
// ★ every switch the rule can name is on both screens (the app's list mirrors the page's)
const sws = new Set([...more.matchAll(/\{ "(?:dec|spot)_[a-z0-9]+",\s*\{ "([a-z0-9]+)",\s*(true|false)/g)].filter((m) => m[2] === 'true').map((m) => m[1]));
ok(sws.size >= 13 && !sws.has('rtty') && !sws.has('spots'), `the rule's primary switches were found, and none of the first eight's (${[...sws].join(', ')})`);
// ★ V12 2026-11-16 a switch whose decoder the phone's own server cannot run is on the setup page only — a switch in the app
//   would be dead (AGENTS.md). Each says why; when it is ported, it moves into the app and off this list (checked below).
//   ★ 2026-11-20 FreeDV and M17 moved into the app: the APK ships libcodec2.so (sdr-kit/build-codec2.sh).
//   ★ 2026-11-20 RADE V1 moved into the app: the APK links librade_vibe.a (sdr-kit/build-rade-android.sh). Nothing is left.
const NOT_IN_APP = {};
for (const sw of sws) {
  // ★★ b101 a switch split per band ("dsc") is on both screens as its bands ("dsc-hf", "dsc-vhf")
  const split = new RegExp(`const MODE_SPLITS = \\[.*\\{ id: "${sw}"`).test(src);
  const page = split ? ['hf', 'vhf'].every((b) => new RegExp(`\\{ id: "${sw}-${b}",`).test(src)) : new RegExp(`\\{ id: "${sw}",`).test(src);
  const inApp = split ? ['hf', 'vhf'].every((b) => new RegExp(`\\{ id: '${sw}-${b}',`).test(app)) : new RegExp(`\\{ id: '${sw}',`).test(app);
  if (NOT_IN_APP[sw]) ok(page && !inApp, `"${sw}" is on the setup page, not in the app: ${NOT_IN_APP[sw]}`);
  else ok(page && inApp, `"${sw}" is on the setup page and in the app`);
}
console.log(fail ? `\n${fail} FAILED` : '\nall passed');
process.exit(fail ? 1 : 0);
