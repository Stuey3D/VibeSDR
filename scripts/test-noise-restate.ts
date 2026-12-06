/**
 * test-noise-restate.ts — the listener's NOISE OPTIONS remembered and re-stated (src/services/noiseRestate.ts; used by the
 * web page's noiseRestateFrom and the app's onFmDsp). Stuart 12-05: "can all the noise options be remembered each time,
 * right now NB and I think Auto Notch might disable again between sessions".
 *
 * Proves:
 *   1. WHOSE IS IT (the shim's dispatch, local_sdr_shim.cpp): own pipeline / one-listener radio = everything; a shared dial
 *      on a b101+ server (sharedExtras present) = NR / notch / whistle / electric notch always, the blanker only with the
 *      owner's extras on; a shared dial with no sharedExtras (an older server) = nothing is re-stated.
 *   2. A NEW SESSION that starts at the server's default (NB off) gets the remembered ON once; the server's agreeing
 *      report sends nothing; a server that keeps disagreeing (refusing) is told again at most once per 5 s — never a ring.
 *   3. Never chosen on this device = the server's default stands (first-time users unchanged).
 *   4. reset() (a new connection) lets the value be said again at once.
 *   node --no-warnings scripts/test-noise-restate.ts
 */
import assert from 'node:assert';
import { listenerOwns, NoiseRestater, RESTATE_GAP_MS, type NoiseOpt } from '../src/services/noiseRestate.ts';

let pass = 0;
const ok = (m: string) => { console.log('  ✓ ' + m); pass++; };

// ── 1. ownership ───────────────────────────────────────────────────────────────────────────────────────────────────────
const all: NoiseOpt[] = ['nr', 'notch', 'hetNotch', 'mains', 'nbx'];
for (const o of all) assert.equal(listenerOwns(o, { sharedDial: false }), true, `own pipeline / one listener: ${o}`);
ok('locked range / one-listener radio: every option is the listener\'s');
for (const o of all) assert.equal(listenerOwns(o, { sharedDial: true, sharedExtras: true }), true, `extras on: ${o}`);
ok('shared dial, owner\'s extras ON: every option is the listener\'s (the blanker via the NB twin)');
for (const o of all) assert.equal(listenerOwns(o, { sharedDial: true, sharedExtras: false }), o !== 'nbx', `extras off: ${o}`);
ok('shared dial, owner\'s extras OFF: the blanker is the dial\'s — never re-stated; the rest still the listener\'s');
for (const o of all) assert.equal(listenerOwns(o, { sharedDial: true }), false, `older server: ${o}`);
ok('shared dial on an older server (no sharedExtras): nothing re-stated');

// ── 2. a reconnect, against a simulated server ─────────────────────────────────────────────────────────────────────────
{
  const r = new NoiseRestater();
  let srv = false, sent = 0, t = 0;
  // the server applies what it is sent and reports on every tick (a busy hwinfo stream: a retune, the 1 Hz extras)
  for (let i = 0; i < 200; i++, t += 250) {
    if (r.should('nbx', true, srv, t)) { sent++; srv = true; }
  }
  assert.equal(sent, 1); assert.equal(srv, true);
  ok('new session at the server default (NB off): the remembered ON is sent ONCE, then 200 agreeing reports send nothing');
}
{
  const r = new NoiseRestater();
  let sent = 0, t = 0;
  for (let i = 0; i < 400; i++, t += 250) if (r.should('nbx', true, false, t)) sent++;   // the server never takes it
  assert.equal(sent, Math.ceil((400 * 250) / RESTATE_GAP_MS));
  ok(`a server that keeps disagreeing: at most once per ${RESTATE_GAP_MS / 1000} s (${sent} in ${400 * 250 / 1000} s) — no ring`);
}
{
  const r = new NoiseRestater();
  assert.equal(r.should('nbx', null, false, 0), false);
  assert.equal(r.should('notch', undefined, true, 0), false);
  ok('never chosen on this device: nothing sent — the server\'s default stands (first-time users unchanged)');
}
{
  const r = new NoiseRestater();
  assert.equal(r.should('notch', true, false, 0), true);
  assert.equal(r.should('notch', true, false, 100), false);
  r.reset();
  assert.equal(r.should('notch', true, false, 200), true);
  assert.equal(r.should('hetNotch', true, false, 200), true, 'each option its own throttle');
  ok('reset() on a new connection: said again at once; each option throttled on its own');
}
{
  // a NEW choice (a press changed the remembered value) is not held back by the old one's throttle
  const r = new NoiseRestater();
  assert.equal(r.should('nbx', true, false, 0), true);
  assert.equal(r.should('nbx', false, true, 100), true);
  ok('a different remembered value is said at once (the throttle is per value)');
}
{
  // NR's compare with tolerance (the web's noiseRestateFrom): 1 % rounding is agreement
  const r = new NoiseRestater();
  const same = (a: unknown, b: unknown) => { const x = a as { pct: number }, y = b as { pct: number };
    return (x.pct > 0) === (y.pct > 0) && (x.pct <= 0 || Math.abs(x.pct - y.pct) <= 1); };
  assert.equal(r.should('nr', { pct: 40 }, { pct: 41 }, 0, same), false);
  assert.equal(r.should('nr', { pct: 40 }, { pct: 0 }, 0, same), true);
  ok('NR: a 1 % rounding difference is agreement; OFF against a remembered 40 % is re-stated');
}

console.log(`\ntest-noise-restate: ${pass} passed`);
