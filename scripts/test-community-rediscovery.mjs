// test-community-rediscovery.mjs — b101 (Stuart 12-01: Vlaardingen had AIS on, 754 ships, "nothing on the map right now").
// The community map asked a single-radio server only for the layers its LISTING named (up to ~20 min stale). askFor now asks
// every switched-on layer once per LIST_SEC (rediscovery) and the listing's list in between. Silent, no browser.
import { createRequire } from 'node:module';
const require = createRequire(import.meta.url);
const CM = require('../directory/public/community-map.js');
let pass = 0, fail = 0;
const ok = (c, w) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${w}`); c ? pass++ : fail++; };
const want = ['adsb', 'ais', 'navtex'];
const s = { id: 'vld', layers: ['adsb'] };
const t0 = 1_000_000_000;
const first = CM.askFor(s, s, want, t0);
ok(first.includes('ais') && first.includes('adsb') && first.includes('navtex'), `first ask: every switched-on layer (${first})`);
CM.noteResult(s, true, t0, first);
const soon = CM.askFor(s, s, want, t0 + 61_000);
ok(soon.join() === 'adsb', `a minute later: only the listing's fast layers (${soon})`);
s.layers = [...new Set([...s.layers, 'ais'])];   // the page keeps what the server answered (community-map.html)
CM.noteResult(s, true, t0 + 61_000, soon);
const later = CM.askFor(s, s, want, t0 + 122_000);
ok(later.includes('ais') && later.includes('adsb') && !later.includes('navtex'), `once AIS answered, it is asked every minute (${later})`);
const again = CM.askFor(s, s, want, t0 + CM.LIST_SEC * 1000 + 1000);
ok(again.includes('navtex'), `after LIST_SEC: everything asked again (${again})`);
const r = { id: 'r1' };   // a radio before its first answer: everything, as before
ok(CM.askFor(r, s, want, t0).length === 3, 'a radio with no answer yet: every layer, as before');
console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
