/**
 * ★★★ 12-14 the mixed lists' SECTION HEADINGS (src/services/listSections.ts) — the app's TrackRow `sec` rows and the web's
 * words: a heading only where the list mixes layers, an empty layer's words under it, never counted.
 * Run: npx --no-install tsx scripts/test_list_sections.ts
 */
import { SEC_WORDS, secRow, secList, rowsCount, inOrder } from '../src/services/listSections.ts';
import { readFileSync } from 'node:fs';
let fails = 0, passes = 0;
const ok = (what: string, cond: boolean, got?: unknown) => { if (cond) { passes++; console.log(`  ok   ${what}`); } else { fails++; console.error(`  FAIL ${what} ${JSON.stringify(got)}`); } };
const r = (k: string) => ({ key: k, colour: '#fff', flag: '', name: k, second: '', sp: '', trend: 0 as const, range: '', brg: '', noPos: false, age: '', em: false });
ok('one layer alone: its rows as they are', JSON.stringify(secList(false, 'X', [r('a')])) === JSON.stringify([r('a')]));
const m = secList(true, SEC_WORDS.warnings, [r('a'), r('b')]);
ok('mixed: the heading first', m[0].sec === 'head' && m[0].name === 'WARNINGS' && m.length === 3);
ok('…an empty layer with words: heading + a note', secList(true, 'DSC', [], 'none yet').map((x) => x.sec).join() === 'head,note');
ok('…an empty layer without words: nothing', secList(true, 'DSC', []).length === 0);
ok('headings and notes are never counted', rowsCount([...m, secRow('FIX', 'note')]) === 2);
ok('a heading has no position (never focused on the map)', secRow('X').noPos === true);
ok('keys are unique per heading', secRow('A').key !== secRow('B').key && secRow('A').key !== secRow('A', 'note').key);
const web = readFileSync('web/client/src/main.ts', 'utf8');
for (const k of ['shipsNow', 'shipsStore', 'ships', 'dsc', 'coast', 'coastShips', 'navst', 'weather', 'warnings', 'ndbLive', 'ndbHeard', 'vorMem'] as const)
  ok(`the web uses SEC_WORDS.${k}`, web.includes(`SEC_WORDS.${k})`));
const chrome = readFileSync('src/components/MapChrome.tsx', 'utf8');
ok('MapChrome draws a sec row as a header, not a pressable', /r\.row\?\.sec \? <SecLine/.test(chrome) && /accessibilityRole="header"/.test(chrome));
ok('…and never counts it in the total', /rowsCount\(L\.rows\)/.test(chrome));
const ks = (a: Array<{ key: string }>) => a.map((x) => x.key).join();
ok('inOrder: live rows interleaved with the rest', ks(inOrder([{ key: 'adsb:1' }, { key: 'adsb:2' }, { key: 'a:x' }, { key: 'a:y' }], ['a:x', 'adsb:2', 'a:y', 'adsb:1'])) === 'a:x,adsb:2,a:y,adsb:1');
ok('…anything not named follows, nothing dropped', ks(inOrder([{ key: 'a' }, { key: 'b' }, { key: 'c' }], ['c'])) === 'c,a,b');
ok('…no order: as given', ks(inOrder([{ key: 'b' }, { key: 'a' }], undefined)) === 'b,a');
const scr = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
ok('the app offers NEAREST | LATEST with ADS-B live (no stale "web\'s rule")', /sort: tab === 'aircraft' \? asSort : null/.test(scr) && !/!adsbLiveHere \? asSort/.test(scr));
console.log(`\ntest_list_sections: ${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
