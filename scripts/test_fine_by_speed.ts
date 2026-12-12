// test_fine_by_speed.ts — FINE TUNING (src/utils/fineBySpeed.ts). ★★ 12-12 (Stuart, iPhone 633) nothing is fine by speed
// any more: a DOUBLE TAP on the drum toggles FINE (DrumTouch), latched across lifts while the thumb keeps coming back
// (FineLatch: on while touching, off DRUM_FINE_LIFT_MS after a lift), a SUSTAINED fast spin ends it (DrumFine), and the
// FINE key, SELECT and a MIDI FINE button drive the same state. The fine detent, the TEF grid and the FINE label stay.
import { FingerSpeed, DrumFine, DrumTouch, FineDetent, FineLatch, FINE_DETENT_PX, FINE_JITTER_PX, FINE_EXIT_MS, FINE_EXIT_DPS,
         DRUM_TAP_MAX_PX, DRUM_TAP_MAX_MS, DRUM_DOUBLE_TAP_MS, DRUM_FINE_LIFT_MS, FINE_KEY_MS,
         tunerFineStep, fineAltLabel, FINE_LABEL_MS, FINE_WORD, FINE_PULSE_HOLD_MS } from '../src/utils/fineBySpeed.ts';
import { fmdxTuneResHz, amSteps } from '../src/utils/fmdxBands.ts';
import { tefFmSteps } from '../src/utils/tefVibe.ts';
import { readFileSync } from 'fs';

let fails = 0, n = 0;
const ok = (c: boolean, what: string) => { n++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fails++; };
console.log('test_fine_by_speed');
const rd = (f: string) => readFileSync(new URL(f, import.meta.url), 'utf8');

// ── The finger's speed (DrumWheel) ──
{
  const f = new FingerSpeed();
  let v = 0;
  for (let i = 0; i < 60; i++) v = f.feed(0.4, 16);
  ok(Math.abs(v - 25) < 1.5, `a creeping finger settles on its speed (${v.toFixed(1)} ≈ 25 px/s)`);
  f.reset();
  for (let i = 0; i < 8; i++) v = f.feed(3.2, 16);
  ok(v > 100, `a brisk drag reaches speed within ~130 ms (${v.toFixed(0)} px/s)`);
}

// ── ★★ THE WHOLE TOUCH MODEL, as DrumWheel + SDRScreen onVfoDelta drive it ──
//    A touch = down → moves (each through DrumTouch.move, then DrumFine.step with the latch) → lift (DrumTouch.end: a
//    double tap toggles; then FineLatch.lift). 500 Hz step; normal = 22 dp a step (the drag at its fastest).
// distances in the fine scenarios scale with the fine detent (was 4 dp; 12-12 the normal 22 dp) — same speeds, same clicks
const K = FINE_DETENT_PX / 4;
class Model {
  t = 0; touch = 0; hz = 7_100_000; pending = 0;
  latch = new FineLatch(); tap = new DrumTouch(); df = new DrumFine(); sp = new FingerSpeed();
  thumps = 0; ticks = 0; flashes = 0; kinds: string[] = [];
  private down = 0;
  step: number;
  constructor(step = 500) { this.step = step; }
  fine() { return this.latch.on(this.t); }
  touchDown() { this.touch++; this.down = this.t; this.sp.reset(); this.tap.begin(this.t); this.latch.touchDown(this.t); }
  move(dx: number, dtMs = 16) {
    this.t += dtMs;
    const pxS = this.sp.feed(dx, dtMs);
    const px = this.tap.move(dx, this.t);
    if (px) this.send(px, pxS);
  }
  private send(px: number, pxS: number) {
    const r = this.df.step(px, this.step >= 10 ? { pxS, touch: this.touch, heldMs: this.t - this.down } : undefined, this.fine());
    if (r.exit) this.latch.off();
    if (r.switched) this.pending = 0;
    if (r.fine) { if (r.clicks) { const fs = this.step / 10; this.hz = Math.round((Math.round(this.hz / fs) + r.clicks) * fs); this.kinds.push(`f${r.clicks}`); } return; }
    this.pending += (px * this.step) / 22;
    const k = Math.round(this.pending / this.step); if (!k) return;
    this.pending -= k * this.step; this.hz = Math.round((Math.round(this.hz / this.step) + k) * this.step); this.kinds.push(`n${k}`);
  }
  lift(dtMs = 16) {
    this.t += dtMs;
    const r = this.tap.end(this.t);
    if (r.flush) this.send(r.flush, 0);
    if (r.doubleTap) {
      if (this.fine()) { this.latch.off(); this.ticks++; }
      else if (this.step >= 10) { this.thumps++; this.flashes++; this.latch.drumOn(this.t); }
    }
    this.latch.lift(this.t);
  }
  wait(ms: number) { this.t += ms; }
  tapOnce(holdMs = 60) { this.touchDown(); this.move(0.5, holdMs / 2); this.lift(holdMs / 2); }
  doubleTap() { this.tapOnce(); this.wait(120); this.tapOnce(); }
  drag(dp: number, frames: number, dtMs = 16) { for (let i = 0; i < frames; i++) this.move(dp / frames, dtMs); }
  /** A drag: down, `dp` over `frames`, lift. */
  stroke(dp: number, frames: number, dtMs = 16) { this.touchDown(); this.drag(dp, frames, dtMs); this.lift(); }
  k() { const s = this.kinds.join(' '); this.kinds = []; return s; }
}
{
  // a slow drag is NEVER fine any more (the bug Stuart kept hitting)
  const m = new Model();
  m.touchDown(); m.wait(2000); m.drag(44, 60, 50); m.lift();   // held 2 s still, then crept 44 dp over 3 s
  ok(!m.fine() && m.k() === 'n1 n1', 'a SLOW drag (held still first, then crept) tunes at the step — never fine by itself');
  ok(m.thumps === 0, '…and no thump');
}
{
  // a double tap engages: one thump, the flash, FINE on; taps don't tune
  const m = new Model(); const hz0 = m.hz;
  m.doubleTap();
  ok(m.fine() && m.thumps === 1 && m.flashes === 1, 'a DOUBLE TAP turns FINE on: one thump, the drum flashes');
  ok(m.hz === hz0 && m.kinds.length === 0, 'the taps themselves never tune');
  // the step button's label comes from the screen's state (fineStep from fineOn) — the state is on
  m.wait(200); m.stroke(40 * K, Math.round(20 * K), 50);
  { const k = m.k(); ok(/^(f\d+ ?)+$/.test(k) && m.hz === 7_100_500 && m.fine(), `a slow ${40 * K} dp drag after the double tap = 10 fine clicks, 50 Hz each (${k}, ${m.hz})`); }
}
{
  // a single tap does nothing
  const m = new Model(); const hz0 = m.hz;
  m.tapOnce(); m.wait(1000);
  ok(!m.fine() && m.thumps === 0 && m.hz === hz0, 'a SINGLE tap does nothing: no FINE, no thump, no tune');
  m.tapOnce(); m.wait(DRUM_DOUBLE_TAP_MS + 50); m.tapOnce();
  ok(!m.fine(), `two taps further apart than ${DRUM_DOUBLE_TAP_MS} ms are not a double tap`);
  m.touchDown(); m.move(0.5, DRUM_TAP_MAX_MS + 100); m.lift(); m.wait(100); m.tapOnce();
  ok(!m.fine(), `a touch held longer than ${DRUM_TAP_MAX_MS} ms is not a tap`);
  m.touchDown(); m.move(DRUM_TAP_MAX_PX + 1, 30); m.lift(); m.wait(100); m.tapOnce();
  ok(!m.fine(), `a touch that moved ${DRUM_TAP_MAX_PX} dp or more is a drag, not a tap`);
}
{
  // FINE persists across lift and re-touch; resting the thumb never times out
  const m = new Model();
  m.doubleTap(); m.wait(500); const h0 = m.hz;
  m.touchDown(); m.drag(8 * K, Math.round(8 * K), 60);
  m.wait(30_000);                                       // ★ the thumb RESTS on the drum half a minute
  ok(m.fine(), 'resting the thumb on the drum (30 s): FINE stays on — no timeout while touching');
  m.drag(8 * K, Math.round(8 * K), 60); m.lift();
  ok(/^(f\d+ ?)+$/.test(m.k()) && m.hz - h0 === 200 && m.fine(), `${16 * K} dp in two drags = 4 fine clicks (+${m.hz - h0} Hz); lift: still FINE right after`);
  m.wait(DRUM_FINE_LIFT_MS - 200);
  m.touchDown();                                         // ★ re-touch inside the window cancels the timer
  m.wait(DRUM_FINE_LIFT_MS * 3);
  ok(m.fine(), `a re-touch within ${DRUM_FINE_LIFT_MS} ms of the lift keeps FINE on (and the thumb is on it again)`);
  const h1 = m.hz; m.drag(8 * K, Math.round(8 * K), 60); m.lift();
  ok(/^(f\d+ ?)+$/.test(m.k()) && m.hz - h1 === 100 && m.fine(), `the re-touch tunes fine (+${m.hz - h1} Hz for ${8 * K} dp)`);
  m.wait(DRUM_FINE_LIFT_MS + 10);
  ok(!m.fine(), `lifted and left: FINE ends ${DRUM_FINE_LIFT_MS} ms after the lift`);
  m.stroke(22, 4, 16);
  ok(m.k() === 'n1', '…and the next drag steps the step');
}
{
  // a reversal stays fine; a sustained fast spin exits and tunes at the step
  const m = new Model();
  m.doubleTap(); m.wait(200);
  const h0 = m.hz;
  m.touchDown(); m.drag(40 * K, Math.round(20 * K), 50); m.drag(-12 * K, Math.round(6 * K), 50);
  { const k = m.k(); ok(/^(f-?\d+ ?)+$/.test(k) && m.hz - h0 === 350 && m.fine(), `forward 10 clicks, back 3: all fine (+${m.hz - h0} Hz), still FINE (${k})`); }
  m.drag(30, 6, 16); m.drag(-30, 6, 16); m.drag(30, 6, 16);  // a brisk wobble — reverses inside FINE_EXIT_MS
  ok(m.fine(), `a brisk back-and-forth wobble never exits (a reversal restarts the ${FINE_EXIT_MS} ms run)`);
  m.k();
  m.drag(400, 25, 16);                                   // 1000 dp/s, 400 ms one way
  ok(!m.fine(), `a SUSTAINED fast spin (> ${FINE_EXIT_DPS} dp/s for ${FINE_EXIT_MS} ms one way) ends FINE`);
  const k = m.kinds.join(' ');
  ok(/n\d/.test(k) && /n\d+$/.test(k), `…and that same spin goes on at the step (${k})`);
  m.lift(); m.wait(100);
  m.stroke(10, 10, 60);
  ok(!m.fine(), 'and stays normal on the next touch');
}
{
  // a second double tap exits (a light tick)
  const m = new Model();
  m.doubleTap(); m.wait(400); m.doubleTap();
  ok(!m.fine() && m.ticks === 1 && m.thumps === 1, 'a SECOND double tap turns FINE off (one light tick, no thump)');
  m.wait(100); m.stroke(22, 4, 16);
  ok(m.k() === 'n1', 'normal steps after it');
}
{
  // the FINE key, SELECT and a MIDI FINE button are the SAME state as the drum
  const m = new Model();
  m.latch.key(m.t);
  ok(m.fine(), 'the FINE key turns it on…');
  m.wait(200); const h2 = m.hz; m.stroke(8 * K, Math.round(4 * K), 60);
  ok(/^(f\d+ ?)+$/.test(m.k()) && m.hz - h2 === 100, `…and the drum tunes fine under it (one state) (+${m.hz - h2} Hz)`);
  m.wait(200); m.doubleTap();
  ok(!m.fine() && m.ticks === 1, 'a double tap on the drum turns the KEY\'s FINE off');
  m.doubleTap(); m.wait(100);
  m.latch.key(m.t);
  ok(!m.fine(), 'the FINE key turns the DRUM\'s FINE off');
  const k = new FineLatch();
  k.key(0); ok(k.on(FINE_KEY_MS - 1) && !k.on(FINE_KEY_MS + 1), `the FINE key alone: on for ${FINE_KEY_MS} ms after its last fine press`);
  const k2 = new FineLatch(); k2.key(0); k2.keep(4000); ok(k2.on(8999) && !k2.on(9001), 'each fine press from the keys keeps it on another FINE_KEY_MS'); 
  const sel = new FineLatch();
  sel.latch(!sel.on(0)); ok(sel.on(10 * 60_000), 'SELECT (a toggle): on until SELECT again — no timer');
  sel.touchDown(1000); sel.lift(1100); ok(sel.on(60_000), '…a touch of the drum does not start a lift timer on SELECT\'s FINE');
  sel.latch(!sel.on(70_000)); ok(!sel.on(70_001), 'SELECT again: off');
  const midi = new FineLatch();
  midi.latch(true); ok(midi.on(1e9), 'a MIDI FINE button pressed (HOLD or TOGGLE): on');
  midi.latch(false); ok(!midi.on(0), 'released (HOLD) / pressed again (TOGGLE): off');
}
{
  // ask-before-tuning / locked dial and the step rule live in the screens: the double tap is refused there
  const sdr = rd('../src/screens/SDRScreen.tsx');
  ok(/if \(finger\?\.doubleTap\) \{[\s\S]{0,400}askLocked\(dialStateRef\.current\)[\s\S]{0,200}fineThump\(\);\s*fineRun\(\(l, n\) => l\.drumOn\(n\)\);\s*return 1;/.test(sdr),
    'SDR screen: the double tap never turns FINE on on an ask-before-tuning / locked dial; on = thump + drumOn + flash (return 1)');
  ok(sdr.includes('if (finger?.down) { fineRun((l, n) => l.touchDown(n)); return 0; }') && sdr.includes('if (finger?.lift) { fineRun((l, n) => l.lift(n)); return 0; }'),
    'SDR screen: the thumb down holds FINE, the lift starts the timer');
  ok(sdr.includes('navigation.isFocused() && fineOfferedRef.current) fineRun((x, n) => x.latch(!x.on(n)))'), 'SDR screen: SELECT toggles the same FINE');
  ok(sdr.includes('setFine: (on) => { if (fineOfferedRef.current || !on) fineRun((l) => l.latch(on)); }'), 'SDR screen: a MIDI FINE button drives the same FINE');
  ok(sdr.includes('fineStep={fineOffered && (fineOn || fineInd.on) ? step / 10 : null}'), 'SDR screen: FINE on → the step button alternates FINE ↔ the fine step');
  const ts = rd('../src/screens/TunerScreen.tsx');
  ok(ts.includes('if (finger?.down) { fineRun((l, n) => l.touchDown(n)); return 0; }') && ts.includes('fineThump(); fineRun((l, n) => l.drumOn(n));'), 'TEF screen: the same double tap + lift timer');
  ok(ts.includes('if (fineOfferedRef.current) fineRun((x, n) => x.latch(!x.on(n)));') && ts.includes('else openPadGuide();'), 'TEF screen: SELECT toggles FINE (the guide where no fine is offered)');
  const dw = rd('../src/components/DrumWheel.tsx');
  ok(/doubleTap: true \}\) === 1\) \{\s*flashSv\.value = 1;/.test(dw), 'DrumWheel: the drum flashes when the double tap turned FINE on');
  ok(/down: true \}\);/.test(dw) && /lift: true \}\);/.test(dw), 'DrumWheel: tells the screen when the thumb lands and lifts');
  for (const f of ['../src/components/MenuSheet.tsx', '../src/components/TefLookSheet.tsx', '../src/components/ControllersCard.tsx', '../web/client/index.html', '../web/client/src/controllers.ts']) {
    const s = rd(f);
    ok(!/label="SLOW (DRUM|STICK|WHEEL) = FINE"|<b>SLOW WHEEL = FINE<\/b>|<label>SLOW STICK = FINE<\/label>/.test(s), `${f.replace('../', '')}: no SLOW … = FINE setting`);
  }
}

// ── ★★ THE FINE DETENT ──
{
  ok(FINE_DETENT_PX === 22, `a fine click is ${FINE_DETENT_PX} dp of travel`);
  const det = new FineDetent();
  let c = 0;
  for (let i = 0; i < 400; i++) c += det.feed(i % 2 ? 2 : -2);
  ok(c === 0, `a still thumb jittering ±1 dp never clicks (${c})`);
  det.reset(); c = det.feed(FINE_DETENT_PX / 2 + FINE_JITTER_PX - 0.05); ok(c === 0 && det.feed(0.1) === 1, `the first click at ${FINE_DETENT_PX / 2 + FINE_JITTER_PX} dp`);
  det.reset(); c = 0;
  for (let i = 0; i < 10; i++) c += det.feed(FINE_DETENT_PX);
  ok(c === 10, `${10 * FINE_DETENT_PX} dp one way = 10 clicks — a whole step (${c})`);
  let back = 0; for (let i = 0; i < 10; i++) back += det.feed(-FINE_DETENT_PX);
  ok(back === -10, `reversing: ${10 * FINE_DETENT_PX} dp back = 10 clicks back (${back})`);
}

// ── ★★ THE TEF / FM-DX SCREEN's fine step: a tenth of the step, rounded up to what the receiver tunes ──
{
  const fm = fmdxTuneResHz('fm'), mw = fmdxTuneResHz('mw');
  const fmCase: Array<[number, number]> = [[1_000, 0], [10_000, 0], [50_000, 10_000], [100_000, 10_000], [1_000_000, 100_000]];
  for (const [st, want] of fmCase) ok(tunerFineStep(st, fm) === want, `FM step ${st / 1000} kHz → fine ${want ? want / 1000 + ' kHz' : 'none'}`);
  const amCase: Array<[number, number]> = [[1_000, 0], [5_000, 1_000], [9_000, 1_000], [10_000, 1_000]];
  for (const [st, want] of amCase) ok(tunerFineStep(st, mw) === want, `AM step ${st / 1000} kHz → fine ${want ? want / 1000 + ' kHz' : 'none'}`);
  for (const band of ['fm', 'mw', 'sw'] as const) {
    const res = fmdxTuneResHz(band);
    const ladder = band === 'fm' ? [1_000, 10_000, 50_000, 100_000, 1_000_000] : amSteps(band);
    ok(ladder.some((st) => tunerFineStep(st, res) > 0), `${band}: the ladder has a fine step`);
  }
  ok(tefFmSteps([1_000, 10_000, 50_000, 100_000, 1_000_000]).some((st) => tunerFineStep(st, fm) > 0), 'VibeServer TEF FM ladder: fine offered');
}

// ── THE STEP BUTTON SAYS FINE ──
{
  ok(fineAltLabel('500Hz', null, 0) === '500Hz', 'not fine: the step label');
  const seq = [0, 1, 2, 3].map((p) => fineAltLabel('500Hz', '50Hz', p)).join(' ');
  ok(seq === `${FINE_WORD} 50Hz ${FINE_WORD} 50Hz`, `fine: FINE ↔ the fine step, starting on FINE (${seq})`);
  ok(FINE_LABEL_MS >= 700 && FINE_LABEL_MS <= 1000 && FINE_PULSE_HOLD_MS >= 800, 'label timings');
  const web = rd('../web/client/src/main.ts');
  ok(web.includes("fineArm(!fineActive(), true); },"), 'web: SELECT toggles a LATCHED FINE (no timer)');
  ok(web.includes('setFine: (on) => { if (fineOffered() || !on) fineArm(on, true); }'), 'web: a MIDI FINE button (hold / toggle) latches the same FINE');
  ok(/function fineArm[\s\S]{0,400}paintStepLabel\(\);/.test(web), 'web: FINE on shows FINE on the step button');
}

console.log(fails ? `test_fine_by_speed: ${fails}/${n} FAILED` : `test_fine_by_speed: all ${n} ok`);
process.exit(fails ? 1 : 0);
