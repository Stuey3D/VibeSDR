/**
 * FREQUENCY AT POINTER, the shared half (src/utils/pointerFreq.ts — b101 audit 12-05: the web has had it since 10-16, the
 * app gets it for a mouse/trackpad on iPad, Mac and Android).
 *
 * Proves:
 *   • the reading is the frequency card's plain one in each unit ("6185.500 kHz"; MHz with the 100/10 Hz digits, never "00");
 *   • placement: below-right of the tip, flipped near the right and bottom edges, never off the left/top;
 *   • the bookmark half: "name +N more", '' over none;
 *   • wiring (source checks): the web's card and label use these; the app's waterfall is MOUSE ONLY, hidden while a button
 *     is down, reads the tap's own arithmetic (wfTapTarget), and the menu offers the switch beside WHEEL only once a
 *     mouse has been seen.
 *
 * Run: node --no-warnings scripts/test_pointer_freq.ts   (run-tests.sh does)
 */
import { readFileSync } from 'node:fs';
import { pointerBookmarkText, pointerFreqParts, pointerFreqText, pointerTagPlace, PTR_FREQ_PREF } from '../src/utils/pointerFreq.ts';

let fails = 0;
const ok = (c: boolean, what: string) => { if (!c) fails++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const js = (x: unknown) => JSON.stringify(x);

console.log('── the reading');
ok(js(pointerFreqText(6_185_500, 'khz')) === js({ main: '6185.500', fine: '', unit: 'kHz' }), '6185.500 kHz');
ok(js(pointerFreqText(6_185_500, 'hz')) === js({ main: '6185500', fine: '', unit: 'Hz' }), '6185500 Hz');
ok(js(pointerFreqText(6_185_550, 'mhz')) === js({ main: '6.185', fine: '55', unit: 'MHz' }), 'MHz: 6.185 + 55 (100 Hz, 10 Hz)');
ok(pointerFreqText(6_185_000, 'mhz').fine === '' && pointerFreqParts(6_185_000, 'mhz').fine === '00', 'the card keeps "00", the label drops it');
ok(pointerFreqText(198_000, 'mhz').main === '0.198', 'LW in MHz: 0.198');

console.log('── where it sits');
ok(js(pointerTagPlace(100, 100, 800, 400, 120, 20)) === js({ x: 114, y: 118 }), 'below-right of the tip');
ok(pointerTagPlace(750, 100, 800, 400, 120, 20).x === 750 - 14 - 120, 'flipped left near the right edge');
ok(pointerTagPlace(100, 390, 800, 400, 120, 20).y === 390 - 8 - 20, 'flipped up near the bottom');
ok(pointerTagPlace(5, 5, 60, 30, 120, 40).x === 2 && pointerTagPlace(5, 5, 60, 30, 120, 40).y === 2, 'never off the left/top on a tiny view');
ok(js(pointerTagPlace(100, 100, 800, 400, 0, 0)) === js({ x: 114, y: 118 }), 'unmeasured: just the gap');

console.log('── the bookmark half');
ok(pointerBookmarkText('', 3) === '', 'over no bookmark: nothing');
ok(pointerBookmarkText('BBC WS', 0) === 'BBC WS' && pointerBookmarkText('BBC WS', 2) === 'BBC WS +2 more', '"name", "name +2 more"');
ok(PTR_FREQ_PREF === 'ptrFreq', 'the web\'s pref key');

console.log('── wiring');
const web = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
const wv = readFileSync(new URL('../src/components/WaterfallView.tsx', import.meta.url), 'utf8');
const sdr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
const menu = readFileSync(new URL('../src/components/MenuSheet.tsx', import.meta.url), 'utf8');
ok(/return pointerFreqParts\(hz, freqUnit\)/.test(web) && /pointerTagPlace\(x, y, W, H, lw, lh\)/.test(web), 'web: the card reading and the label placement are these');
ok(/n\.pointerType !== 'mouse'/.test(wv) && /if \(n\.buttons\) \{ ptrStop\(\); return; \}/.test(wv), 'app: mouse only, hidden while a button is down');
ok(/onTapTune\?\.\(Math\.round\(hzAtXY\(e\.x, e\.y\)\)\)/.test(wv) && /ptrTarget\(Math\.round\(hzAtXY\(p\.x, p\.y\)\)\)/.test(wv), 'app: the tap and the label read the same x→Hz');
ok(/ptrTarget=\{wfTapTarget\}/.test(sdr) && /const t = wfTapTarget\(hz\);/.test(sdr), 'app: the label and the tap share the snap and bounds (wfTapTarget)');
ok(/onPtrFreq=\{mouseSeen \? onPtrFreq : undefined\}/.test(sdr) && /\{!!onPtrFreq && \(\s*<SelectorRow label="FREQUENCY AT POINTER"/.test(menu), 'app: the switch beside WHEEL, only once a mouse is seen');
ok(menu.indexOf('label="WHEEL"') < menu.indexOf('label="FREQUENCY AT POINTER"'), 'app: after WHEEL, as on the web (MOUSE)');

console.log(fails ? `\n✗ ${fails} failed` : '\n✓ all passed');
process.exit(fails ? 1 : 0);
