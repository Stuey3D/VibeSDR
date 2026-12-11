// test_fine_by_speed.ts — FINE BY SPEED (src/utils/fineBySpeed.ts, Stuart 12-11): moved slowly, the drum / stick / wheel
// steps a tenth of the step; at normal speed the step. Thresholds per sensitivity, hysteresis, OFF never fine, a flick's
// coast never fine, a new touch starts afresh, and the drum's whole px → decision path as SDRScreen uses it.
import { FineGate, FingerSpeed, DrumFine, FINE_ENTER, FINE_LEAVE, FINE_SENS, parseFineSens, fineSensOfIndex,
         type FineSens } from '../src/utils/fineBySpeed';
import { DetentRate, EncoderFine, tunesByTurning } from '../src/utils/controllers/encoderFine';

let fails = 0, n = 0;
const ok = (c: boolean, what: string) => { n++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fails++; };
console.log('test_fine_by_speed');

// ── The gate: per input, per sensitivity ──
for (const input of ['drum', 'stick', 'encoder'] as const) {
  for (const s of ['low', 'medium', 'high'] as const) {
    const e = FINE_ENTER[input][s];
    const g = new FineGate(input);
    ok(!g.feed(e * 1.01, s), `${input} ${s}: just above ${e} is not fine from cold`);
    ok(g.feed(e * 0.99, s), `${input} ${s}: just below ${e} is fine`);
    ok(g.feed(e * 1.5, s), `${input} ${s}: hysteresis — 1.5× still fine once fine`);
    ok(g.feed(e * FINE_LEAVE * 0.99, s), `${input} ${s}: …up to ${FINE_LEAVE}×`);
    ok(!g.feed(e * FINE_LEAVE * 1.01, s), `${input} ${s}: above ${FINE_LEAVE}× it is the step again`);
    ok(!g.feed(e * 1.5, s), `${input} ${s}: …and 1.5× stays normal coming down (no flicker at the line)`);
  }
  const off = new FineGate(input);
  ok(!off.feed(0, 'off') && !off.feed(0.0001, 'off'), `${input}: OFF is never fine, even dead slow`);
  ok(!off.feed(null, 'medium'), `${input}: no speed (a coast) is never fine`);
  ok(FINE_ENTER[input].low < FINE_ENTER[input].medium && FINE_ENTER[input].medium < FINE_ENTER[input].high, `${input}: HIGH counts more movement as slow than LOW`);
}
{
  const g = new FineGate('drum');
  g.feed(1, 'medium');
  ok(!g.feed(1, 'off'), 'switching to OFF mid-fine ends fine at once');
}
ok(parseFineSens('high') === 'high' && parseFineSens('nonsense') === 'medium' && parseFineSens(null) === 'medium', 'parse: unknown = MEDIUM (the default)');
ok(FINE_SENS.map((_, i) => fineSensOfIndex(i)).join() === 'off,low,medium,high' && fineSensOfIndex(undefined) === 'medium', "web seg indices 0…3");

// ── The finger's speed (DrumWheel) ──
{
  const f = new FingerSpeed();
  let v = 0;
  for (let i = 0; i < 60; i++) v = f.feed(0.4, 16);   // 0.4 px a frame = 25 px/s, for a second
  ok(Math.abs(v - 25) < 1.5, `a creeping finger settles on its speed (${v.toFixed(1)} ≈ 25 px/s)`);
  f.reset();
  for (let i = 0; i < 8; i++) v = f.feed(3.2, 16);    // 200 px/s for 128 ms
  ok(v > 100, `a brisk drag is well above every LEAVE line within ~130 ms (${v.toFixed(0)} px/s)`);
  f.reset();
  v = f.feed(1, 2000);                                  // held still 2 s, then a pixel
  ok(v < 1, `a finger held still then nudged reads as slow (${v.toFixed(2)} px/s)`);
}

// ── The drum's whole path, as SDRScreen onVfoDelta drives it (22 px a detent, 500 Hz step) ──
type Ev = { px: number; pxS?: number; touch?: number };
function drum(evs: Ev[], sens: FineSens, step = 500) {
  const d = new DrumFine();
  let hz = 7_100_000, pending = 0;
  const kinds: string[] = [];
  for (const e of evs) {
    const finger = e.pxS === undefined ? undefined : { pxS: e.pxS, touch: e.touch ?? 1 };
    const r = d.feed(step >= 10 ? finger : undefined, sens);
    if (r.switched) pending = 0;
    const s = r.fine ? step / 10 : step;
    pending += (e.px * s) / 22;
    const k = Math.round(pending / s);
    if (!k) continue;
    pending -= k * s;
    hz = Math.round((Math.round(hz / s) + k) * s);
    kinds.push(`${r.fine ? 'f' : 'n'}${k}`);
  }
  return { hz, kinds: kinds.join(' ') };
}
{
  const slow = drum(Array.from({ length: 5 }, () => ({ px: 22, pxS: 15 })), 'medium');
  ok(slow.kinds === 'f1 f1 f1 f1 f1' && slow.hz === 7_100_250, `finger crept along (15 px/s): five detents = five 50 Hz steps (${slow.kinds}, ${slow.hz})`);
  const norm = drum(Array.from({ length: 5 }, () => ({ px: 22, pxS: 150 })), 'medium');
  ok(norm.kinds === 'n1 n1 n1 n1 n1' && norm.hz === 7_102_500, `a normal drag (150 px/s): the 500 Hz step (${norm.kinds})`);
  const off = drum(Array.from({ length: 5 }, () => ({ px: 22, pxS: 15 })), 'off');
  ok(!off.kinds.includes('f'), 'OFF: the creeping finger steps the step');
  const coast = drum(Array.from({ length: 5 }, () => ({ px: 22 })), 'medium');
  ok(!coast.kinds.includes('f'), 'a flick coasting (no finger) is never fine, however slowly it dies away');
  const tiny = drum(Array.from({ length: 5 }, () => ({ px: 22, pxS: 15 })), 'medium', 5);
  ok(!tiny.kinds.includes('f'), 'a 5 Hz step has no tenth worth stepping: never fine');
  // ★ hovering at the line: 25 → 40 → 25 → 45 → 70 px/s (MEDIUM enter 30, leave 60)
  const hov = drum([15, 40, 25, 45, 55, 70, 50].map((pxS) => ({ px: 22, pxS })), 'medium');
  ok(hov.kinds === 'f1 f1 f1 f1 f1 n1 n1', `hysteresis: fine holds through 40–55 px/s, ends above 60, does not come back at 50 (${hov.kinds})`);
  // ★ no jump at the change: a half-built normal step is dropped, not paid out as five tenths
  const half = drum([{ px: 10, pxS: 150 }, { px: 22, pxS: 15 }], 'medium');
  ok(half.kinds === 'f1', `slowing mid-step: one 50 Hz step, not a lurch (${half.kinds})`);
  // ★ a new touch starts afresh: lifted while fine, put down again at 45 px/s (between the lines) = normal
  const fresh = drum([{ px: 22, pxS: 15, touch: 1 }, { px: 22, pxS: 45, touch: 2 }], 'medium');
  ok(fresh.kinds === 'f1 n1', `a new touch is judged on its own speed (${fresh.kinds})`);
  // ★ the size change in Hz/s at the line is gentle, not tenfold: 30 px/s fine = 30/22×50 Hz/s; normal at the drum's
  //   slow end is 88 px a step (SDRScreen VFO_FINE_MULT 4 × 22) = 30/88×500 Hz/s
  const fineRate = 30 / 22 * 50, normRate = 30 / 88 * 500;
  ok(normRate / fineRate < 3, `crossing the line changes the tuning rate ~${(normRate / fineRate).toFixed(1)}× (not 10×) — it feels like slowing, not a gear change`);
}

// ── The encoder's detent rate ──
{
  const r = new DetentRate();
  ok(r.feed(1, 0) === 0, 'the first click of a turn is slow (rate 0) — a lone click is fine');
  ok(Math.abs(r.feed(1, 500) - 2) < 0.01, 'two clicks half a second apart: 2 / s');
  r.feed(1, 600);
  ok(r.rate > 5, `then a click 100 ms later lifts the rate (${r.rate.toFixed(1)} / s)`);
  ok(r.feed(1, 600 + 2000) === 0, 'a pause of 2 s: the next click starts afresh');
  ok(Math.abs(r.feed(4, 2650) - 80) < 0.01, 'a burst of 4 detents in one message counts as 4');
  const seq = (gaps: number[], sens: FineSens) => { const e = new EncoderFine(); let t = 10_000; return gaps.map((g) => { t += g; return e.feed(1, t, sens) ? 'f' : 'n'; }).join(''); };
  ok(seq([0, 400, 400, 400], 'medium') === 'ffff', 'click … click … (2.5 / s) on MEDIUM: all fine');
  ok(seq([5000, 50, 50, 50, 50], 'medium') === 'fnnnn', 'a brisk turn (20 / s): only its very first click is fine');
  ok(seq([5000, 400, 400, 100, 100, 100], 'medium') === 'ffffnn', 'speeding up mid-turn to 10 / s: the step from the second quick click (smoothing)');
  ok(seq([5000, 200, 200, 200], 'low') === 'fnnn', 'LOW: 5 / s is already normal (LOW = only the slowest)');
  ok(seq([5000, 200, 200, 200], 'medium') === 'ffff', 'MEDIUM: 5 / s stays fine once fine (hysteresis: fine ends above 8 / s)');
  ok(seq([5000, 200, 200, 200], 'high') === 'ffff', 'HIGH: 5 / s is still fine');
  ok(seq([5000, 400, 400], 'off') === 'nnn', 'OFF: never fine');
}

// ── Which controller rules turn the dial (the card's row is shown only for these) ──
ok(tunesByTurning({ src: 'cc:1:16', enc: 'twos', target: 'tune' }), 'a relative CC on Tune turns');
ok(tunesByTurning({ src: 'cc:11:1', enc: 'abs', target: 'tune' }), 'a knob (absolute CC) on Tune turns');
ok(tunesByTurning({ src: 'axis:0', target: 'tune' }), 'an axis on Tune turns');
ok(tunesByTurning({ src: 'note:1:5', src2: 'note:1:6', enc: 'incdec', target: 'tune' } as any), "a DJ jog's notes (incdec) turn");
ok(!tunesByTurning({ src: 'note:10:40', target: 'tune' }), 'a pad (note) on Tune is a button');
ok(!tunesByTurning({ src: 'btn:7', target: 'tune' }) && !tunesByTurning({ src: 'key:Period', target: 'tune' }), 'pad buttons and keys are buttons');
ok(!tunesByTurning({ src: 'cc:1:16', enc: 'twos', target: 'tune:fine' }), 'tune:fine keeps its fixed scale — not this setting');

console.log(`\n${n - fails}/${n} passed`);
if (fails) { console.log(`${fails} FAILED`); process.exit(1); }
