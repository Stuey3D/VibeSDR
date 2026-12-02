/**
 * The open-source licence list (scripts/gen-licences.mjs, licence audit 12-02):
 *  - every generated output is current (gen-licences --check);
 *  - the app's list has what each platform ships, and nothing the iPhone shows names Android (App Review 2.3.10);
 *  - the Debian copyright file is well-formed DEP-5: one `Files: *` (VibeServer's own), every short licence name either
 *    carries its text inline or has a standalone License paragraph;
 *  - the web panel (licencesPanel.ts) builds its list on the first press, lazily, and shows a licence's full text.
 *
 * Run: node --no-warnings scripts/test_licences.ts   (run-tests.sh does)
 */
import { execFileSync } from 'node:child_process';
import { readFileSync, readdirSync } from 'node:fs';
import { JSDOM } from 'jsdom';
import { LICENCES as APP, LICENCE_TEXTS as APP_TEXTS } from '../src/utils/licences.generated.ts';
import { LICENCES as WEB, LICENCE_TEXTS as WEB_TEXTS } from '../web/client/src/generated/licencesWeb.ts';

let fails = 0, passes = 0;
const ok = (what: string, c: boolean) => { if (c) passes++; else { fails++; console.log('  FAIL ' + what); } };
const root = new URL('..', import.meta.url).pathname;

// ── current ──
let current = true;
try { execFileSync(process.execPath, [root + 'scripts/gen-licences.mjs', '--check'], { stdio: 'pipe' }); } catch (e) {
  current = false; console.log(String((e as { stderr?: Buffer }).stderr ?? e));
}
ok('every generated licence output is current', current);

// ── the app ──
const on = (p: 'apple' | 'android') => APP.filter((l) => l.on.includes(p)).map((l) => l.n);
const apple = on('apple'), android = on('android');
for (const n of ['VibeSDR', 'slowrx (SSTV decoding)', 'KissFFT', 'PFFFT (with FFTPACK)', 'ft8_lib', 'Opus (libopus)', 'pako', 'MapLibre GL JS', 'PMTiles', 'react-native', 'expo', 'Hermes JavaScript engine'])
  ok(`both apps list ${n}`, apple.includes(n) && android.includes(n));
for (const n of ['librtlsdr (Osmocom rtl-sdr)', 'libusb', 'Codec 2', 'FAAD2', 'OpenRSP', 'cloudflared'])
  ok(`Android lists ${n}, the iPhone app does not (it does not ship it)`, android.includes(n) && !apple.includes(n));
// ★ 12-02 (b101-local3): no WebSDR-NR entry — that NR no longer exists (vibedsp/voice_clean replaced it, b101-clean-nr).
ok('no WebSDR-NR entry: voice_clean replaced that NR', !APP.some((l) => /WebSDR-NR/.test(l.n)));
for (const l of APP.filter((x) => x.on.includes('apple'))) {
  const all = [l.n, l.c ?? '', l.note ?? '', ...l.t.map((i) => APP_TEXTS[i])].join('\n');
  if (/Android/.test(all)) ok(`iPhone list never names Android: ${l.n}`, false);
}
ok('every item has at least one text, and every text is used', APP.every((l) => l.t.length > 0)
   && APP_TEXTS.every((_, i) => APP.some((l) => l.t.includes(i))));
ok('no two app items share a name (the list keys on it)', new Set(APP.map((l) => l.n)).size === APP.length);
ok('the GPL is carried once however many use it', APP_TEXTS.filter((t) => /GNU GENERAL PUBLIC LICENSE\s+Version 3/.test(t)).length === 1);

// ── the web page ──
ok('the web list has the page’s own Opus decoder', WEB.some((l) => l.n === 'opus-decoder' && l.on.includes('web')));
ok('the web list has the server’s librtlsdr', WEB.some((l) => /librtlsdr/.test(l.n) && l.on.includes('server')));
ok('the web list carries no app-only framework', !WEB.some((l) => l.n === 'react-native'));

// ── the Debian copyright file ──
const dep5 = readFileSync(root + 'vibeserver/licences/copyright', 'utf8');
const paras = dep5.trimEnd().split(/\n\n/);
ok('DEP-5 header first', /^Format: https:\/\/www\.debian\.org\/doc\/packaging-manuals\/copyright-format\/1\.0\//.test(paras[0]));
ok('exactly one `Files: *`, and it is VibeServer’s own, first', paras.filter((p) => /^Files: \*$/m.test(p)).length === 1
   && /^Files: \*\nCopyright: Copyright \(C\) 2026 Stuart Carr/.test(paras[1]));
const standalone = new Set(paras.filter((p) => p.startsWith('License: ')).map((p) => p.split('\n')[0].slice(9)));
for (const p of paras.filter((x) => x.startsWith('Files: '))) {
  const lic = p.split('\n').findIndex((l) => l.startsWith('License: '));
  const lines = p.split('\n');
  const head = p.split('\n')[0];
  ok(`${head}: has Copyright and License`, /\nCopyright: /.test(p) && lic > 0);
  const inline = lic >= 0 && lic < lines.length - 1 && /^ /.test(lines[lic + 1]) && !/^ Installed here/.test(lines[lic + 1]);
  const names = lic >= 0 ? lines[lic].slice(9).split(' and ') : [];
  ok(`${head}: every licence has its text (${names.join(', ')})`, inline || names.every((n) => standalone.has(n)));
}
ok('every continuation line is indented (DEP-5)', dep5.split('\n').every((l) => l === '' || /^[A-Z][\w-]*: /.test(l) || /^ /.test(l)));
const files = readdirSync(root + 'vibeserver/licences');
for (const f of ['copyright', 'LICENSE.librtlsdr', 'LICENSE.libusb', 'LICENSE.kissfft', 'LICENSE.pffft', 'LICENSE.ft8_lib',
                 'LICENSE.libairspy', 'LICENSE.libairspyhf', 'LICENSE.libhackrf', 'LICENSE.opus', 'LICENSE.ncurses', 'LICENSE.slowrx'])
  ok(`the package carries ${f}`, files.includes(f));
ok('the doc dir has no APPSTORE-EXCEPTION (apps only)', !files.some((f) => /APPSTORE/i.test(f)) && !/App Store/i.test(dep5));
const cmake = readFileSync(root + 'vibeserver/CMakeLists.txt', 'utf8');
ok('CMake installs VibeServer’s LICENSE and the licences directory into the doc dir',
   /install\(FILES "\$\{CMAKE_CURRENT_SOURCE_DIR\}\/\.\.\/LICENSE" DESTINATION share\/doc\/vibeserver\)/.test(cmake)
   && /install\(DIRECTORY "\$\{CMAKE_CURRENT_SOURCE_DIR\}\/licences\/" DESTINATION share\/doc\/vibeserver\)/.test(cmake));
ok('the Mac app copies them into Resources', /vibeserver\/licences\//.test(readFileSync(root + 'vibeserver/mac/build-app.sh', 'utf8')));

// ── the web panel, in a DOM ──
const dom = new JSDOM('<!doctype html><button id="k"></button><div id="box" hidden></div>');
(globalThis as Record<string, unknown>).document = dom.window.document;
const { toggleLicences } = await import('../web/client/src/licencesPanel.ts');
const box = dom.window.document.getElementById('box')!;
ok('nothing is built before the first press', box.children.length === 0);
toggleLicences(box);
const rows = box.querySelectorAll('details.licItem');
ok('the first press shows the list', !box.hidden && rows.length === WEB.filter((l) => l.on.includes('web')).length + WEB.filter((l) => l.on.includes('server')).length);
const first = rows[0] as HTMLDetailsElement;
ok('a closed row carries no licence text yet', first.querySelectorAll('pre').length === 0);
first.open = true; first.dispatchEvent(new dom.window.Event('toggle'));
const pre = first.querySelector('pre');
ok('opening a row shows its full text', !!pre && pre.textContent === WEB_TEXTS[WEB.filter((l) => l.on.includes('web'))[0].t[0]]);
toggleLicences(box);
ok('the second press hides it, and does not build it twice', box.hidden && box.querySelectorAll('details.licItem').length === rows.length);

console.log(`${fails ? 'FAIL' : 'ok'}  licences: ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
