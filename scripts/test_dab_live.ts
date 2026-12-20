// test_dab_live.ts — a DAB report redraws the panel, not the screen; a ticking figure does not restart a scrolling line.
// npx tsx scripts/test_dab_live.ts   (Stuart 12-20, the Moto G35)
import { readFileSync } from 'node:fs';
import { DabLive, dabScreenSame, SCREEN_KEYS } from '../src/services/dabLive';
import { marqueeHold, marqueeShape } from '../src/utils/marqueeHold';
import type { DabState } from '../src/services/dabTypes';
let pass = 0, fail = 0;
const ok = (c: boolean, m: string) => { if (c) pass++; else { fail++; console.log('  FAIL ' + m); } };
const mk = (o: Partial<DabState> = {}): DabState => ({ channel: '12B', centreHz: 225648000, label: 'BBC National DAB', eid: 0xce15, locked: true,
  nullDepthDb: 23.1, offsetHz: 8, offsetPpm: 0.04, carrierShift: 0, prs: 1, fibOk: 12, fibTotal: 12, fibRate: 0, frames: 100, sid: 0xc22a, bitrate: 0,
  protection: '', dls: 'Now playing', sfTried: 5, services: [{ sid: 0xc22a, label: '1Xtra', codec: 'MP2', subch: 1, dls: 'Now playing', dlsAge: 1 }],
  blockQ: { '12B': { g: 'good', mer: 22.1, fib: 0, t: 1000 } }, ...o });
const a = mk();
ok(dabScreenSame(a, mk({ frames: 148, nullDepthDb: 22.8, offsetHz: 9, cif: 3900, sfTried: 9, fibOk: 11,
  services: [{ ...a.services[0], dlsAge: 2 }], blockQ: { '12B': { g: 'good', mer: 22.3, fib: 0, t: 1001 } } })), 'the next report of the same programme: the screen is left alone');
for (const [w, o] of [['block', { channel: '11D' }], ['station', { sid: 1 }], ['ensemble', { label: 'x' }], ['live text', { dls: 'y' }], ['stereo', { stereo: true }],
  ['own station', { own: { on: true, n: 1, limit: 4 } }], ['block names', { blocks: { '11D': 'D1' } }], ['capture', { rfCentreHz: 2e8 }], ['a mark', { blockQ: { '12B': { g: 'bad', mer: 5, fib: 9, t: 1 } } }],
  ['decoding begins', { sfTried: 0 }], ['a service text', { services: [{ ...a.services[0], dls: 'z' }] }], ['the list', { services: [] }]] as [string, Partial<DabState>][])
  ok(!dabScreenSame(a, mk(o)), `the screen hears of: ${w}`);
ok(!dabScreenSame(a, null) && !dabScreenSame(null, a) && dabScreenSame(null, null), 'in and out of DAB');
const L = new DabLive(); let n = 0; const un = L.subscribe(() => n++);
L.publish(a); L.publish(a); L.publish(mk({ frames: 2 })); un(); L.publish(null);
ok(n === 2 && L.get() === null, 'the panel hears every new report, until it unsubscribes');
// ★ every field SDRScreen reads off dabState must be one that replaces it
const src = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
const read = new Set([...src.matchAll(/\bdabState[!?]?\.(\w+)/g)].map((m) => m[1]));
const known = new Set<string>([...SCREEN_KEYS, 'blockQ', 'sfTried', 'services']);
ok(read.size > 5 && [...read].every((k) => known.has(k)), `SDRScreen reads only fields dabScreenSame watches (${[...read].filter((k) => !known.has(k)).join(', ') || 'all ' + read.size})`);
// the marquee
const t = (db: string) => `17/02 · Daventry (Northants) · 9.6 kW · aerial 106 m above ground · ${db} dB`;
const run = { shape: marqueeShape(t('12.3')), over: 310 };
ok(marqueeHold(run, marqueeShape(t('\u20079.8')), 306), 'the dB ticks (12.3 → 9.8): the sweep goes on');
ok(marqueeHold(run, marqueeShape(t('-1.2')), 308), 'a sign appears: goes on');
ok(!marqueeHold(run, marqueeShape(t('12.3') + ' · ambiguous'), 400), 'new words: starts again');
ok(!marqueeHold({ shape: marqueeShape('Now: Human by The Killers'), over: 80 }, marqueeShape('Now: Work It by Missy Elliott'), 84), 'another song: starts again');
ok(!marqueeHold(run, run.shape, 200) && !marqueeHold(run, run.shape, 0) && !marqueeHold(null, run.shape, 300), 'the box changed size, the line fits, or nothing runs: decided afresh');
console.log(`test_dab_live: ${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
