// test_settings_file.ts — ★★★ b100 EXPORT / IMPORT SETTINGS (src/utils/settingsFile.ts; Stuart 11-29: "a simple file to import
// and everything sets up including custom controller mapping too" · "NR, Auto Squelch etc are … specific to each server").
// Proves: the file carries the menu's listener settings, two personal ones, bookmarks and controller mappings — and nothing
// else (no NR, squelch, gain, hardware, password, whatever a page hands it); a damaged or foreign file is refused with words;
// the import ADDS controllers (same controller replaced, others kept, macros by id); store.html's personal-key list matches.
import fs from 'node:fs';
import path from 'node:path';
import { buildSettingsFile, parseSettingsFile, mergeCtlStores, settingsCountWords, PERSONAL_LS_KEYS, SETTINGS_KIND } from '../src/utils/settingsFile';
import type { CtlStore } from '../src/utils/controllers/engine';

let pass = 0, fail = 0;
const ok = (c: unknown, what: string) => { if (c) pass++; else fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };

const VIEW_KEYS = ['palette', 'wfBrightness', 'ctlBg', 'wheelAction', 'peakHold'];
const ctl: CtlStore = { v: 1, devices: { 'MIDI:Arturia BeatStep': { bindings: [{ src: 'cc:1:10', target: 'tune', enc: 'twos' } as any] } },
                        macros: [{ id: 'm1', name: 'Go 40 m', steps: [{ target: 'tune', op: 'set', v: 7074000 }] }] };

console.log('── export ──');
const text = buildSettingsFile({
  view: { palette: 'sonar', wfBrightness: 5, ctlBg: '#ff8800', peakHold: true, nr: 3, sqlAuto: true, gain: 296, adminPass: 'x', wheelAction: { evil: 1 } },
  viewKeys: VIEW_KEYS, ls: { 'vibe.padProfile': '8bitdo', 'vibe.mMeterMode': 'analogue', 'vibe.controllers': 'sneaky', 'vsAdminKickMinutes': '5' },
  bookmarks: [{ name: 'Volmet', frequency: 5450000, mode: 'usb' }], controllers: ctl, from: 'web page', now: new Date('2026-11-29T16:00:00Z'),
});
const f = JSON.parse(text);
ok(f.kind === SETTINGS_KIND && f.v === 1 && f.saved === '2026-11-29T16:00:00.000Z' && f.from === 'web page', 'kind, version, when, from');
ok(JSON.stringify(f.view) === JSON.stringify({ palette: 'sonar', wfBrightness: 5, ctlBg: '#ff8800', peakHold: true }), `only the menu's listener keys, plain values (${JSON.stringify(f.view)})`);
ok(!('nr' in f.view) && !('sqlAuto' in f.view) && !('gain' in f.view) && !text.includes('adminPass'), 'never NR, auto squelch, gain or a password');
ok(JSON.stringify(f.ls) === JSON.stringify({ 'vibe.padProfile': '8bitdo', 'vibe.mMeterMode': 'analogue' }), 'only the two personal keys');
ok(f.bookmarks.length === 1 && f.controllers.devices['MIDI:Arturia BeatStep'] && f.controllers.macros.length === 1, 'bookmarks and the controller mappings');
ok(typeof f.about === 'string' && /IMPORT SETTINGS/.test(f.about), 'the file says how to use it');
ok(JSON.parse(buildSettingsFile({ view: {}, viewKeys: VIEW_KEYS, controllers: { v: 1, devices: {}, macros: [] }, from: 'x' })).controllers === null, 'no mappings set up → controllers null');

console.log('── import ──');
const r = parseSettingsFile(text, VIEW_KEYS);
ok(r.ok && r.counts.view === 4 && r.counts.ls === 2 && r.counts.bookmarks === 1 && r.counts.controllers === 1 && r.counts.macros === 1, `read back whole (${JSON.stringify(r.ok && r.counts)})`);
ok(r.ok && settingsCountWords(r.counts) === '6 display and control settings · 1 bookmark · 1 controller mapping · 1 macro', `the words (${r.ok && settingsCountWords(r.counts)})`);
// a hand-edited file: extra keys and bad values dropped, the rest kept
const edited = JSON.stringify({ kind: SETTINGS_KIND, v: 1, view: { palette: 'x'.repeat(65), wfBrightness: Infinity, ctlBg: 'red', nr: 9 }, ls: { 'vibe.padProfile': '<script>' }, bookmarks: [1, null, { name: 'a', frequency: 1 }] });
const e = parseSettingsFile(edited, VIEW_KEYS);
ok(e.ok && JSON.stringify(e.file.view) === '{"ctlBg":"red"}' && !Object.keys(e.file.ls).length && e.file.bookmarks.length === 1, 'a hand-edited file: bad values, unknown keys and odd text dropped');
const bad = (t: string, re: RegExp, what: string) => { const x = parseSettingsFile(t, VIEW_KEYS); ok(!x.ok && re.test(x.why), `${what} → "${!x.ok && x.why}"`); };
bad('', /empty/, 'empty');
bad('not json', /not a VibeSDR settings file/, 'not JSON');
bad('{"kind":"vibesdr-controllers","v":1,"devices":{}}', /CONTROLLERS card/, 'a controller file');
bad(JSON.stringify({ kind: SETTINGS_KIND, v: 2, view: {} }), /newer VibeSDR/, 'a newer version');
bad(JSON.stringify({ kind: SETTINGS_KIND, v: 1, view: {}, controllers: { v: 1, devices: { d: { bindings: [{ src: 'rm -rf', target: 'x' }] } } } }), /damaged/, 'damaged mappings: nothing imported');
bad(JSON.stringify({ kind: SETTINGS_KIND, v: 1, view: { nr: 1 } }), /nothing in it/, 'nothing we carry');
bad('x'.repeat(2 * 1024 * 1024 + 1), /too big/, 'over 2 MB');

console.log('── the import adds controllers ──');
const here: CtlStore = { v: 1, devices: { 'MIDI:Arturia BeatStep': { bindings: [] }, 'keyboard': { bindings: [{ src: 'key:a', target: 'tune' } as any] } },
                         macros: [{ id: 'm1', name: 'old', steps: [] }, { id: 'm2', name: 'mine', steps: [] }] };
const m = mergeCtlStores(here, ctl);
ok(m.devices['MIDI:Arturia BeatStep'].bindings.length === 1 && m.devices.keyboard.bindings.length === 1, 'the same controller replaced, another kept');
ok(m.macros.length === 2 && m.macros.find((x) => x.id === 'm1')!.name === 'Go 40 m' && m.macros.some((x) => x.id === 'm2'), 'macros by id: replaced and kept');

console.log('── store.html keeps the same personal keys ──');
const store = fs.readFileSync(path.join(path.dirname(new URL(import.meta.url).pathname), '../directory/public/store.html'), 'utf8');
const mm = /LS_KEYS = (\[[^\]]*\])/.exec(store);
ok(!!mm && JSON.stringify(JSON.parse(mm[1].replace(/'/g, '"'))) === JSON.stringify([...PERSONAL_LS_KEYS]), `store.html LS_KEYS = settingsFile.ts PERSONAL_LS_KEYS (${mm && mm[1]})`);
ok(/CTL_MAX = 256 \* 1024/.test(store) && /o\.kind === 'vibesdr-controllers'/.test(store), 'store.html: the mappings capped and checked for their kind');

console.log(`test_settings_file: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
