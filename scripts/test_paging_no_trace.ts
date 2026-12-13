// test_paging_no_trace.ts — ★★★ b104 (Stuart 12-13): a listener PAGE is not offered to sees NO trace of it, on the web page and
// in the app. Paging is "Off / Admin only / Everybody" on a server; the server's per-socket hwinfo offer (paging + pagingModes)
// is the ONLY thing that draws anything. Pinned against the sources (test-server-paging.mjs pins the server's side live):
//   • web: index.html and the tutorial never name it; the PAGE key exists only via pagingKeySync, made only for a non-empty
//     modes list from hwinfo, removed (and the decoder stopped) when it empties; the hint/title only inside the box;
//   • app: ModeSelector draws PAGE only for pagingAvail; SDRScreen's pagingAvail = a VibeServer AND pagingModes non-empty;
//     the modes come from hwinfo (only `paging: true` with a list) or the phone's own vibeserver.json (only when `paging`);
//     the tour's mode card names PAGE only when pagingModes is non-empty;
//   • neither client gets the owner's "who sees it" tokens (hwinfo's `blocked` leaves them out — vsOwnerChoiceToken).
import fs from 'node:fs';
const read = (p: string) => fs.readFileSync(p, 'utf8');
let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : (fail++, console.log(`   FAIL ${what}`)); };
const TRACE = /paging|pocsag|\bpagers?\b/i;   // ★ \bpager: not the gallery's #galPager / #dxPager ids

const html = read('web/client/index.html'), tut = read('web/client/src/tutorial.ts'), main = read('web/client/src/main.ts');
ok(!TRACE.test(html), 'web index.html: no paging anywhere (no greyed key, no row)');
ok(!TRACE.test(tut), 'web tutorial: never names paging');
const sync = main.match(/function pagingKeySync\([^]*?\n\}/)?.[0] ?? '';
ok(!!sync && /modes\.length/.test(sync) && /remove\(\)/.test(sync) && /stopDecoder/.test(sync), 'web: pagingKeySync makes the key only for a non-empty list, removes it and stops PAGE when it empties');
ok((main.match(/dataset\.dec = 'paging'/g) ?? []).length === 1 && sync.includes("dataset.dec = 'paging'") && /onPagingModes: \(m: unknown\) => \{ pagingKeySync\(parsePagingModes\(m\)\); \}/.test(main),
   'web: the key’s only source is hwinfo’s offer');
ok(/id === 'paging' && !pagingModesWeb\.length/.test(main), 'web: the Paging band group hides without an offer');
const spec = read('web/client/src/spectrum.ts');
ok(/onPagingModes/.test(spec), 'web: spectrum.ts hands hwinfo’s paging offer up');

const sel = read('src/components/ModeSelector.tsx'), sdr = read('src/screens/SDRScreen.tsx'), wsc = read('src/services/VibeServerWsClient.ts');
ok(/const pagingShown = !!decoderControls\?\.pagingAvail;/.test(sel) && /case 'paging': return pagingShown \?/.test(sel), 'app: ModeSelector draws PAGE only for pagingAvail');
ok(/pagingAvail: !!\(client\.current as any\)\?\.isVibe && pagingModes\.length > 0/.test(sdr), 'app: pagingAvail = a VibeServer that offered modes');
ok(/onPagingModes\?\.\(msg\.paging === true && Array\.isArray\(msg\.pagingModes\) \? msg\.pagingModes : \[\]\)/.test(wsc), 'app: hwinfo without an offer empties the modes (sign-out / Off takes the key away)');
ok(/pagingModes\.length > 0 \? ' It also holds PAGE/.test(sdr) && !/Platform\.OS === 'android' \? ' With a radio plugged into this phone it also holds PAGE/.test(sdr), 'app tour: PAGE named only where it is offered');

const shim = read('android/app/src/main/cpp/local_sdr_shim.cpp');
ok(/!vsOwnerChoiceToken\(tok\)/.test(shim) && /vsPagingRunGroup\(\) \}/.test(shim), 'server: hwinfo’s `blocked` leaves out every Off / Admin only / Everybody token, paging’s included');

console.log(`${fail ? 'FAIL' : 'ok  '} paging no trace (web + app): ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
