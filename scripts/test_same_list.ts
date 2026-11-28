/** src/assets/sameList.ts — the satellite reminder timer must not re-render the screen with an unchanged list (b98). */
import { sameList } from '../src/assets/sameList.ts';
let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { if (c) pass++; else { fail++; console.log('FAIL', what); } };
const x = { k: 1 }, y = { k: 2 };
const a = [x, y];
ok(sameList(a, a), 'the same array');
ok(sameList(a, a.filter(() => true)), 'a filter that kept everything is the same list (the 1 s timer\'s case)');
ok(sameList([], [].filter(() => true)), 'two empty lists are the same (no reminders: the timer must not render)');
ok(!sameList(a, [x]), 'a dropped toast is a change');
ok(!sameList(a, [y, x]), 'a reorder is a change');
ok(!sameList(a, [x, { k: 2 }]), 'a rebuilt element (new identity, e.g. a new "why") is a change');
ok(!sameList([x], [y, x]), 'a new toast in front is a change');
ok(!sameList(null, []) && sameList(null, null), 'null handling');
console.log(`same_list: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
