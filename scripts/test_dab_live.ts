// test_dab_live.ts — a DAB report redraws the panel, not the screen; a ticking figure does not restart a scrolling line.
// npx tsx scripts/test_dab_live.ts   (Stuart 12-20, the Moto G35)
import { readFileSync } from 'node:fs';
import { DabLive, dabScreenSame, sameForService, sameServiceShown, SCREEN_KEYS } from '../src/services/dabLive';
import { marqueeAt, marqueeHold, marqueeRuns, marqueeShape } from '../src/utils/marqueeHold';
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
// another station's text is the panel's business; its row's, not its neighbours'
const two = (dls: string) => [{ ...a.services[0] }, { sid: 2, label: 'B', codec: 'DAB+', subch: 5, dls }];
ok(dabScreenSame(mk({ services: two('x') }), mk({ services: two('y') })), "another station's live text leaves the screen alone");
const sb = two('x')[1], ds = mk({ services: two('x') });
ok(!sameServiceShown(sb, two('y')[1]) && sameServiceShown(sb, { ...sb, dlsAge: 9 }), 'its own row hears of it, not of its age');
ok(sameForService(ds, mk({ frames: 999 }), sb) && !sameForService(ds, mk({ frames: 999 }), ds.services[0]), 'a report: an untuned row stands, the tuned row follows');
for (const [w, o] of [['tuned to it', { sid: 2 }], ['ensemble id (logo)', { eid: 7 }], ['country (logo)', { ecc: 0xe1 }],
  ['an announcement on it', { announce: [{ cluster: 1, types: ['Traffic'], subChId: 5, on: '', alarm: false }] }],
  ['a listener on it', { own: { on: true, n: 1, limit: 4 }, playing: [{ sid: 2, n: 1 }] }]] as [string, Partial<DabState>][])
  ok(!sameForService(ds, mk(o), sb), `an untuned row hears of: ${w}`);
ok(sameForService(ds, mk({ announce: [{ cluster: 1, types: ['Traffic'], subChId: 9, on: '', alarm: false }] }), sb), "not of another station's announcement");
// the sweep: continuous, reaches both ends, never outside the line
{ let prev = 0, lo = 0, jump = 0; for (let t = 0; t < 60000; t += 16) { const x = marqueeAt(t, 310); lo = Math.min(lo, x); jump = Math.max(jump, Math.abs(x - prev)); prev = x; if (x > 0) jump = 99; }
  ok(lo === -310 && jump < 0.7, `the sweep reaches its end (${lo}) and never jumps (${jump.toFixed(2)} dp a frame)`); }
// the frames it moves on, against a trace capped at 30 on either phase: the window is drawn on 30 frames a second, not 60
for (const [panel, cap, want] of [[60, 30, 30], [60, 60, 60], [120, 60, 60], [120, 30, 30], [120, 0, 60], [90, 30, 30]] as const) for (const phase of [0, 1]) for (const order of [0, 1]) {
  const v = 1000 / panel, every = Math.max(1, Math.round(panel / (cap || panel))); let last = 0, trace = 0, win = 0, txt = 0;
  for (let i = 1000; i < 1000 + panel * 20; i++) {
    const ts = i * v, tr = i % every === phase % every; if (tr && order) trace = ts;
    const m = marqueeRuns(ts, last, cap, trace); if (m) { last = ts; txt++; } if (tr && !order) trace = ts; if (m || tr) win++;
  }
  ok(Math.abs(txt / 20 - want) < 1 && win / 20 < Math.max(want, panel / every) + 1, `${panel} Hz, cap ${cap}: text ${txt / 20}/s, window ${win / 20}/s`);
}
{ let last = 0, n = 0; for (let i = 1; i < 1200; i++) { const ts = i * 1000 / 60; if (marqueeRuns(ts, last, 30, 100)) { last = ts; n++; } } ok(Math.abs(n / 20 - 30) < 1, `a stopped trace does not stop the text (${n / 20}/s)`); }
console.log(`test_dab_live: ${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
