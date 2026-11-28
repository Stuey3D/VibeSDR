// test_sat_decoders.ts — ★★★ beta98 SATELLITES IS THE ONE-STOP SHOP (Stuart 11-28: "it should all be handled by the one-stop-shop
// SATELLITES button"; src/services/satDecoders.ts). The satellite decoders (METEOR LRPT, FUNcube, ORBCOMM, the transponder
// finder) are in NO decoder menu — the web page's DECODERS panel, the app's ModeSelector / MenuSheet, the handheld's table —
// a shared room's one is never followed into a decoder box, and an older way in goes to SATELLITES (web: satOpenFor; app: the
// decoder box never shows one). SSTV stays a general decoder (HF / VHF, the ISS is a SATELLITES pick of it).
import fs from 'node:fs';
import path from 'node:path';
import { SAT_ONLY_DECODERS, decoderEntry, satOnlyDecoder, satRedirectNote } from '../src/services/satDecoders';
import { sharedDecoderKey } from '../src/services/sharedDecoders';

let fail = 0;
const ok = (c: boolean, what: string) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };
const root = path.join(__dirname, '..');
const rd = (p: string) => fs.readFileSync(path.join(root, p), 'utf8');

console.log('── the rule ──');
ok(SAT_ONLY_DECODERS.join() === 'lrpt,fctlm,orbcomm,xpdr', `the satellite-only decoders: ${SAT_ONLY_DECODERS.join(', ')}`);
for (const d of SAT_ONLY_DECODERS) ok(decoderEntry(d) === 'satellites' && !!satRedirectNote(d), `${d} → SATELLITES ("${satRedirectNote(d)}")`);
for (const d of ['sstv', 'wefax', 'rtty', 'aprs', 'navtex', 'cw']) ok(decoderEntry(d) === 'decoder' && !satOnlyDecoder(d) && satRedirectNote(d) === null, `${d} keeps its decoder box`);
ok(!satOnlyDecoder(null) && !satOnlyDecoder(''), 'nothing is nothing');

console.log('── a shared room running one is not followed into a decoder box ──');
for (const d of SAT_ONLY_DECODERS) ok(sharedDecoderKey(d) === null, `room ${d} → no decoder box`);
ok(sharedDecoderKey('sstv') === 'sstv' && sharedDecoderKey('aprs') === 'aprs', 'other decoders still followed');

console.log('── no decoder menu lists one ──');
const html = rd('web/client/index.html');
const panel = html.slice(html.indexOf('id="decodersPanel"'), html.indexOf('id="decodersPanel"') + 60000);
const webKeys = [...panel.matchAll(/data-dec="([a-z0-9]+)"/g)].map((m) => m[1]);
ok(webKeys.length > 10 && webKeys.every((k) => !satOnlyDecoder(k)), `the web DECODERS panel (${webKeys.length} keys): none of them`);
const main = rd('web/client/src/main.ts');
ok(/decoderEntry\(b\.dataset\.dec\) === 'satellites'\) \{ satOpenFor/.test(main), 'web: a satellite decoder key from anywhere older opens SATELLITES (satOpenFor)');
ok(!/decCst|data-dec="lrpt"\]'\) as HTMLElement/.test(main), 'web: no decoder-box constellation card, no METEOR key upkeep');
const ms = rd('src/components/ModeSelector.tsx');
const decId = (ms.match(/type DecId = ([^;]+);/) || [])[1] || '';
ok(!!decId && SAT_ONLY_DECODERS.every((d) => !decId.includes(`'${d}'`)), 'app ModeSelector: its decoder keys (DecId) hold none of them');
const sheet = rd('src/components/MenuSheet.tsx');
ok(SAT_ONLY_DECODERS.every((d) => !new RegExp(`onDecToggle\\?:[^\\n]*'${d}'`).test(sheet)), 'app MenuSheet: the decoder toggle takes none of them');
const scr = rd('src/screens/SDRScreen.tsx');
ok(/satOnlyDecoder\(activeDecoder\) \? null : activeDecoder/.test(scr), 'app: the decoder box never shows one');
ok(!/DecoderPanel[\s\S]{0,4000}onConstellation=/.test(scr.slice(scr.indexOf('<DecoderPanel'), scr.indexOf('<DecoderPanel') + 4000)), 'app: no constellation card in the decoder box');
const hh = rd('handheld-ui/src/dec_state.h');
ok(SAT_ONLY_DECODERS.every((d) => !hh.includes(`{"${d}",`)), 'handheld: its decoder table holds none of them');

console.log(fail ? `\n${fail} FAILED` : '\nall passed');
process.exit(fail ? 1 : 0);
