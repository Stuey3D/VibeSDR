// test-setup-always-on.mjs — b101 "Let go after: Never — always on" on the Setup page (Stuart, 2026-12-04: "if we havent
// got it we need an always on button for radios"). The page's REAL code against a DOM stand-in:
//   · the choice is in the list, with its cost said in UK English;
//   · Always on and "Let another program use this radio" exclude each other — choosing one switches the other off;
//   · the note shows only while Always on is chosen, and on a phone (no release box) it does not mention the release;
//   · the save sends alwaysOn + a 15-minute grace (so the mode-leave wait and the held session are as on a 15-min radio)
//     and never releaseWhenIdle with it; the load turns alwaysOn back into the Never choice.
import fs from 'node:fs';

const src = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_setup_page.h', import.meta.url), 'utf8');
let fail = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };

ok(/<option value="never">Never — always on<\/option>/.test(src), 'the "Never — always on" choice is in Let go after');
ok(/Keeps the radio warm, so the waterfall is there at once for the first listener\. It costs a core\s+and a few watts around the clock\./.test(src),
   'its note says what it buys and what it costs');
ok(/cannot be combined with\s+<b>Let go after: Never — always on<\/b>/.test(src), 'the release box\'s own words say the two exclude each other');
ok(/releaseWhenIdle: \$\("releaseWhenIdle"\)\.checked && !alwaysOnChosen\(\)/.test(src)
   && /idleGrace: alwaysOnChosen\(\) \? 900 : parseFloat\(\$\("idleGrace"\)\.value\)/.test(src)
   && /alwaysOn: alwaysOnChosen\(\),/.test(src), '★★ the save: alwaysOn, a 900 s grace, and never the release with it');
ok(/\$\("idleGrace"\)\.value = r\.alwaysOn \? "never" :/.test(src), '★★ the load: alwaysOn reads back as Never');
ok(/alwaysOnExclusive\(t\)/.test(src.slice(src.indexOf('document.addEventListener("change"'))), 'both controls are wired to the rule');

// ── the functions themselves ──
const a = src.indexOf('function alwaysOnChosen()'), b = src.indexOf('function syncSpectroOffer()');
if (a < 0 || b < a) { console.log('   FAIL the Always on helpers were not found in the page'); process.exit(1); }
class El {
  constructor() { this.checked = false; this.value = ''; this.cls = new Set(); this.kids = [];
    this.classList = { toggle: (c, on) => (on ? this.cls.add(c) : this.cls.delete(c)), contains: (c) => this.cls.has(c) }; }
  querySelectorAll() { return this.kids; }
}
const sel = new El(); const OPTS = ['0', '30', '60', '300', '900', 'never'];
let v = '300'; Object.defineProperty(sel, 'value', { get: () => v, set: (x) => { v = OPTS.includes(x) ? x : ''; } });
sel.id = 'idleGrace';
const rel = new El(); rel.id = 'releaseWhenIdle';
const note = new El(); const relSpan = new El(); note.kids = [relSpan];
const els = { idleGrace: sel, releaseWhenIdle: rel, alwaysOnNote: note };
let spectroSyncs = 0, bgNotes = 0;
const mk = (android) => new Function('$', 'ANDROID', 'syncSpectroOffer', 'bgReleaseNote',
  `${src.slice(a, b)}\nreturn { alwaysOnChosen, alwaysOnSync, alwaysOnExclusive };`)(
  (id) => els[id], android, () => { spectroSyncs++; }, () => { bgNotes++; });
const L = mk(false);

v = '300'; L.alwaysOnSync();
ok(!L.alwaysOnChosen() && note.cls.has('hide'), '5 minutes: not Always on, no note');
rel.checked = true; v = 'never'; L.alwaysOnExclusive(sel);
ok(L.alwaysOnChosen() && !rel.checked, '★★★ choosing Never unticks "Let another program use this radio"');
ok(spectroSyncs === 1 && bgNotes === 1, '...and the spectrogram offer and the background line follow it');
ok(!note.cls.has('hide') && !relSpan.cls.has('hide'), 'the note shows, with the sentence about the release box');
rel.checked = true; L.alwaysOnExclusive(rel);
ok(v === '900' && rel.checked && !L.alwaysOnChosen(), '★★★ ticking the release puts Let go after back on 15 minutes');
ok(note.cls.has('hide'), '...and the note goes');
rel.checked = false; v = '60'; L.alwaysOnExclusive(sel);
ok(v === '60' && !rel.checked, 'other values are left exactly as chosen');

const P = mk(true);
v = 'never'; P.alwaysOnSync();
ok(!note.cls.has('hide') && relSpan.cls.has('hide'), 'on a phone the note shows WITHOUT the release sentence (a phone has no release box)');

console.log(fail ? `\n${fail} FAILED` : '\nall passed');
process.exit(fail ? 1 : 0);
