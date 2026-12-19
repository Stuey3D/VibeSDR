// The time limit on a radio's line is that RADIO's (Stuart, 2026-12-19: 60 minutes on the B210, "the directory says 30").
//   node directory/scripts/test-radio-limit.mjs
import { readFileSync } from 'node:fs';
import { capRadio } from '../src/index.js';
let pass = 0, fail = 0;
const ok = (c, m) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${m}`); };
const html = readFileSync(new URL('../public/index.html', import.meta.url), 'utf8');
const m = html.match(/ {2}const limit = [^\n]*\n[^\n]*minute limit`\);\n/);
ok(!!m, 'the page\'s limit lines are found');
const line = new Function('r', 's', `const bits = [];\n${m ? m[0] : ''}\nreturn bits.join();`);
const s = { limitMin: 30 };
ok(line(capRadio({ id: 'a', limitMin: 60 }), s) === '60 minute limit', '★ a radio set to 60 on a machine set to 30 reads 60');
ok(line(capRadio({ id: 'a', limitMin: 0 }), s) === '', '★ a radio with no limit shows none, not the machine\'s');
ok(line(capRadio({ id: 'a' }), s) === '30 minute limit', 'an older server: the machine\'s limit, as before');
ok(line(capRadio({ id: 'a' }), null) === '' && line({ limitMin: 45 }, null) === '45 minute limit', 'no server object: no crash');
console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
