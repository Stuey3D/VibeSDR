/**
 * The About screen's one-line headlines (src/components/aboutHeadline.ts, 2026-12-14) over EVERY VERSION_HISTORY entry,
 * as Android and as iOS see it (platformCopy): none empty, none longer than HEADLINE_MAX, each one the start of its own
 * paragraph's words (only the case may change — the screen re-cases, it never rewords), and the trimmed screen's shape:
 * ten in WHAT'S NEW, ALL CHANGES a FlatList, nothing drawn for a shut section.
 *
 * Run: node --no-warnings scripts/test_about_headline.ts   (run-tests.sh does)
 */
import { readFileSync } from 'node:fs';
import { buildCaseMap, headlineOf, isCaps, HEADLINE_MAX } from '../src/components/aboutHeadline.ts';
import { platformCopy } from '../src/services/platformCopy.ts';

let fails = 0, passes = 0;
const ok = (what: string, c: boolean) => { if (c) passes++; else { fails++; console.log('  FAIL ' + what); } };

const src = readFileSync(new URL('../src/components/AboutOverlay.tsx', import.meta.url), 'utf8');
// The array literal itself, evaluated: it is plain strings (PAGING_LAW_NOTICE is appended at the END of one entry,
// so a stand-in cannot change a headline).
const at = src.indexOf('const VERSION_HISTORY');
const open = src.indexOf('= [', at) + 2, close = src.indexOf('\n];', open) + 2;
const history = new Function('PAGING_LAW_NOTICE', 'return ' + src.slice(open, close))('NOTICE.') as { v: string; detail: string }[];
ok(`VERSION_HISTORY read (${history.length} entries)`, history.length >= 400);

const cases = buildCaseMap(history.map((h) => h.detail));
const words = (s: string) => s.toLowerCase().replace(/…$/, '').match(/[\p{L}\p{N}]+/gu)?.join(' ') ?? '';
for (const os of ['android', 'ios']) {
  for (const [i, h] of history.entries()) {
    const detail = platformCopy(h.detail, os);
    if (!detail) continue;                                   // an Android-only note: not listed on iOS (as before)
    const head = headlineOf(detail, cases);
    const tag = `${os} #${i} ${h.v} "${head.slice(0, 50)}"`;
    ok(`${tag}: not empty`, head.trim().length >= 4);
    ok(`${tag}: at most ${HEADLINE_MAX} chars (${head.length})`, head.length <= HEADLINE_MAX);
    ok(`${tag}: the paragraph's own opening words`, words(detail).startsWith(words(head)));
    // A capitals headline comes out in sentence case. (Capitals INSIDE a sentence-case line are the author's
    // emphasis — "run SEVERAL RADIOS BEHIND ONE ADDRESS" — and stay.)
    // A line that is still mostly capitals may only be made of names the text writes that way ("VOR, ILS and 406 MHz").
    const shouted = isCaps(head) ? (head.match(/\p{L}[\p{L}\p{N}\u2011\-]+/gu) ?? [])
      .filter((w) => !/\p{Ll}/u.test(w) && !/\d/.test(w) && cases.get(w.toLowerCase()) !== w) : [];
    ok(`${tag}: not left in capitals (${shouted.join(' ')})`, shouted.length === 0);
  }
}

// The screen's shape (static, like the other About tests).
ok('WHAT\'S NEW lists the newest 10', /const WHATS_NEW_COUNT = 10;/.test(src) && /history\.slice\(0, WHATS_NEW_COUNT\)/.test(src));
ok('ALL CHANGES is a FlatList whose data is empty while shut', /<FlatList[\s\S]*?data=\{rows\}/.test(src) && /if \(!allOpen\) return \[\];/.test(src));
ok('no ScrollView around the FlatList (that would draw every row)', !/<ScrollView\b/.test(src));
ok('rows say whether they are open', (src.match(/accessibilityState=\{\{ expanded: open \}\}/g) ?? []).length >= 3);
for (const k of ['sec:hl', 'sec:future', 'sec:lim', 'sec:credits', 'sec:licence', 'sec:privacy'])
  ok(`section ${k} is drawn only when opened`, src.includes(`open.has('${k}') &&`));

console.log(`${fails ? 'FAIL' : 'ok'}  about headlines: ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
