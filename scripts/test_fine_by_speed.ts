// test_fine_by_speed.ts — FINE BY SPEED (src/utils/fineBySpeed.ts, Stuart 12-11): moved slowly, the drum / stick / wheel
// steps a tenth of the step; at normal speed the step. Thresholds per sensitivity, hysteresis, OFF never fine, a flick's
// coast never fine, a new touch starts afresh, and the drum's whole px → decision path as SDRScreen uses it.
import { FineGate, FingerSpeed, DrumFine, FineDetent, FINE_DETENT_PX, FINE_JITTER_PX, FINE_HOLD_MS, FINE_EXIT_MS, FINE_ENTER, FINE_LEAVE, FINE_SENS, parseFineSens, fineSensOfIndex,
         tunerFineStep, fineAltLabel, FineEngage, FINE_LABEL_MS, FINE_WORD, FINE_PULSE_HOLD_MS, type FineSens } from '../src/utils/fineBySpeed.ts';
import { fmdxTuneResHz, amSteps, fmdxBandOf } from '../src/utils/fmdxBands.ts';
import { tefFmSteps } from '../src/utils/tefVibe.ts';
import { readFileSync } from 'fs';
import { DetentRate, EncoderFine, tunesByTurning } from '../src/utils/controllers/encoderFine.ts';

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

// ── The drum's whole path, as SDRScreen onVfoDelta drives it (DrumFine.step: fine = FINE_DETENT_PX a click; normal =
//    22 px a step, the drag at its fastest — the screen's slow-end multiplier only adds travel), 500 Hz step ──
type Ev = { px: number; pxS?: number; touch?: number; heldMs?: number };
function drum(evs: Ev[], sens: FineSens, step = 500) {
  const d = new DrumFine();
  let hz = 7_100_000, pending = 0;
  const kinds: string[] = [];
  for (const e of evs) {
    const finger = e.pxS === undefined ? undefined : { pxS: e.pxS, touch: e.touch ?? 1, heldMs: e.heldMs };
    const r = d.step(e.px, step >= 10 ? finger : undefined, sens);
    if (r.switched) pending = 0;
    if (r.fine) {
      if (r.clicks) { const fs = step / 10; hz = Math.round((Math.round(hz / fs) + r.clicks) * fs); kinds.push(`f${r.clicks}`); }
      continue;
    }
    pending += (e.px * step) / 22;
    const k = Math.round(pending / step);
    if (!k) continue;
    pending -= k * step;
    hz = Math.round((Math.round(hz / step) + k) * step);
    kinds.push(`n${k}`);
  }
  return { hz, kinds: kinds.join(' ') };
}
{
  // 22 px of slow creep is now 5–6 fine clicks (4 px a click, the first after the 1.25 px backlash), not one
  const slow = drum(Array.from({ length: 5 }, () => ({ px: 22, pxS: 15 })), 'medium');
  ok(slow.kinds === 'f5 f6 f5 f6 f5' && slow.hz === 7_101_350, `finger crept along (15 px/s): 110 px = 27 fine 50 Hz clicks (${slow.kinds}, ${slow.hz})`);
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
  ok(hov.kinds === 'f5 f6 f5 f6 f5 n1 n1', `hysteresis: fine holds through 40–55 px/s, ends above 60, does not come back at 50 (${hov.kinds})`);
  // ★ no jump at the change: a half-built normal step is dropped, not paid out as five tenths
  const half = drum([{ px: 10, pxS: 150 }, { px: 22, pxS: 15 }], 'medium');
  ok(half.kinds === 'f5', `slowing mid-step: fine clicks only, the half-built 500 Hz step dropped (${half.kinds})`);
  // ★ a new touch starts afresh: lifted while fine, put down again at 45 px/s (between the lines) = normal
  const fresh = drum([{ px: 22, pxS: 15, touch: 1 }, { px: 22, pxS: 45, touch: 2 }], 'medium');
  ok(fresh.kinds === 'f5 n1', `a new touch is judged on its own speed (${fresh.kinds})`);
  // ★ HOLD TO ENTER FINE: not yet held FINE_HOLD_MS → normal, however slow
  const young = drum([{ px: 22, pxS: 5, heldMs: FINE_HOLD_MS - 1 }, { px: 22, pxS: 5, heldMs: FINE_HOLD_MS + 1 }], 'medium');
  ok(young.kinds === 'n1 f5', `a touch younger than ${FINE_HOLD_MS} ms tunes normally; held, it goes fine (${young.kinds})`);
}

// ── ★★ 12-11 THE FINE DETENT (build 625: "the click is still the same distance away … at most one fine tune click") ──
{
  ok(FINE_DETENT_PX <= 5 && FINE_DETENT_PX * 10 + FINE_JITTER_PX <= 50, `a fine click is ${FINE_DETENT_PX} dp of travel (was 22): ten of them (one whole step) in ${FINE_DETENT_PX * 10 + FINE_JITTER_PX} dp — one thumb's comfortable drag`);
  const det = new FineDetent();
  let c = 0;
  for (let i = 0; i < 400; i++) c += det.feed(i % 2 ? 2 : -2);       // ±1 dp around a point, 400 events
  ok(c === 0, `a still thumb jittering ±1 dp never clicks (${c})`);
  det.reset(); c = det.feed(2.2);                                       // rest so the jitter's crest is just short of a click…
  for (let i = 0; i < 200; i++) c += det.feed(i % 2 ? -2 : (i ? 2 : 1));  // …and jitter ±1 there
  ok(c === 0, `…not even resting at a detent's edge (${c})`);
  // wherever the thumb comes to rest after a forward move, its jitter adds at most the one click the arrival was
  // already within 1 dp of — and never a click back and forth
  let worst = 0, neg = false;
  for (let r = 0; r <= 8; r += 0.1) {
    det.reset(); const base = det.feed(r); let extra = det.feed(1);
    for (let i = 0; i < 200; i++) { const k = det.feed(i % 2 ? 2 : -2); extra += k; if (k < 0) neg = true; }
    worst = Math.max(worst, extra); void base;
  }
  ok(worst <= 1 && !neg, `resting anywhere after a move: jitter adds at most one click, never back and forth (${worst})`);
  det.reset(); c = det.feed(3.2); ok(c === 0 && det.feed(0.1) === 1, `the first click at ${FINE_DETENT_PX / 2 + FINE_JITTER_PX} dp (half a detent + the backlash)`);
  det.reset(); c = 0;
  for (let i = 0; i < 10; i++) c += det.feed(4);
  ok(c === 10, `40 dp one way = 10 clicks — a whole step (${c})`);
  let back = 0; for (let i = 0; i < 10; i++) back += det.feed(-4);
  ok(back === -10, `reversing: 40 dp back = 10 clicks back, to the notch it began in (${back})`);
}

// ── ★★ THE GESTURE, frame by frame: DrumWheel (FingerSpeed per event, a send every ≥25 ms, the lift's last movement
//    forced) → DrumFine.step → fine clicks / normal steps. Each frame is 16 ms; a 0 = no movement (no event fires). ──
function gesture(touches: number[][], sens: FineSens = 'medium') {
  const d = new DrumFine(); const sp = new FingerSpeed(); const eng = new FineEngage();
  let t = 0, lastSend = -1e9, normPend = 0, fine = 0, normal = 0, ticks = 0, touch = 0, thumps = 0, fwd = 0, back = 0;
  let labelAtHold: boolean | null = null, labelAtEnd = false, labelAtLift = false;
  // the screen: fine → engage (a thump the first time), a held finger at speed → release; the lift → release
  const engage = () => { if (eng.engage()) thumps++; };
  const send = (px: number, heldMs: number) => {
    const r = d.step(px, { pxS: sp.speed, touch, heldMs }, sens);
    if (r.switched) normPend = 0;
    if (r.fine) { engage(); fine += Math.abs(r.clicks); if (r.clicks > 0) fwd += r.clicks; else back -= r.clicks; if (r.clicks) ticks++; return; }
    eng.release();
    normPend += px / 22; const k = Math.round(normPend); normPend -= k; normal += Math.abs(k);
  };
  for (const frames of touches) {
    touch++; sp.reset(); let pending = 0; const t0 = t; let lastT = t; let held = false;
    for (const dx of frames) {
      t += 16;
      // ★★ DrumWheel's hold timer: FINE_HOLD_MS after touch-down, still touching → onDelta(0, …hold)
      if (!held && t - t0 >= FINE_HOLD_MS) {
        held = true;
        if (d.step(0, { pxS: sp.speed, touch, heldMs: t - t0 }, sens).fine) engage();
        labelAtHold = eng.on;
      }
      if (!dx) continue;
      sp.feed(dx, t - lastT); lastT = t;
      pending += dx;
      if (pending !== 0 && t - lastSend >= 25) { lastSend = t; send(pending, t - t0); pending = 0; }
    }
    if (pending) send(pending, t - t0);
    labelAtEnd = eng.on;
    eng.release(); labelAtLift = eng.on;   // the lift (onFinalize → lift)
    t += 500;
  }
  return { fine, normal, ticks, thumps, labelAtHold, labelAtEnd, labelAtLift, fwd, back };
}
const hold = (ms: number) => new Array(Math.round(ms / 16)).fill(0);
const lean = (pt: number, ms = 160) => { const n = Math.round(ms / 16); return new Array(n).fill(pt / n); };
// an engaging hold: comfortably past FINE_HOLD_MS (scenarios follow the constant, 12-12 150 → 1000 ms)
const HOLD_IN = FINE_HOLD_MS + 150;
{
  // thumb held, then leaned 2…6 dp, a pause between leans
  const leans = gesture([[...hold(HOLD_IN), ...lean(2), ...hold(200), ...lean(3), ...hold(200), ...lean(4), ...hold(200), ...lean(5), ...hold(200), ...lean(6)]]);
  ok(leans.fine >= 4 && leans.normal === 0 && leans.ticks === leans.fine, `held, then leans of 2–6 dp (20 dp): ${leans.fine} fine clicks, ${leans.ticks} haptic ticks, ${leans.normal} normal steps`);
  // ten fine clicks (a whole normal step) in one comfortable slow drag
  const ten = gesture([[...hold(HOLD_IN), ...lean(45, 1800)]]);
  ok(ten.fine >= 10 && ten.normal === 0, `held, then a slow 45 dp drag (25 dp/s): ${ten.fine} fine clicks — a whole step in one touch (before: 2)`);
  // a still, held thumb with ±1 dp of jitter for two seconds
  let pos = 0, seed = 7; const jit: number[] = [];
  for (let i = 0; i < 125; i++) { seed = (seed * 1103515245 + 12345) % 2147483648; const p = (seed / 2147483648) * 2 - 1; jit.push(p - pos); pos = p; }
  const still = gesture([[...hold(HOLD_IN), ...jit]]);
  ok(still.fine === 0 && still.normal === 0 && still.ticks === 0, `a still thumb, ±1 dp jitter for 2 s: no clicks (${still.fine} fine, ${still.normal} normal)`);
  // re-touch: fine on the first touch, then a re-touch dragged at a normal 120 dp/s → normal from its first movement
  const re = gesture([[...hold(HOLD_IN), ...lean(20, 800)], lean(60, 500)]);
  const reOnly = gesture([lean(60, 500)]);
  ok(re.fine === gesture([[...hold(HOLD_IN), ...lean(20, 800)]]).fine && reOnly.fine === 0 && reOnly.normal >= 2,
     `re-touch at a normal drag: NORMAL steps (${reOnly.normal}), no fine clicks paid out first (${reOnly.fine})`);
  // re-touch, hold, then slow again → fine again
  const reHold = gesture([[...hold(HOLD_IN), ...lean(20, 800)], [...hold(HOLD_IN), ...lean(20, 800)]]);
  ok(reHold.fine >= 8 && reHold.normal === 0, `re-touch, hold, creep: fine again (${reHold.fine} clicks over two touches)`);
  // a fast flick: 100 ms at 600 dp/s
  const flick = gesture([lean(60, 100)]);
  ok(flick.fine === 0 && flick.normal >= 2, `a fast flick: normal steps only (${flick.normal} steps, ${flick.fine} fine)`);
  // the setting scales the threshold: a 45 dp/s creep is fine on HIGH, the step on LOW
  const creep45 = [[...hold(HOLD_IN), ...lean(36, 800)]];
  const lo = gesture(creep45, 'low');
  ok(gesture(creep45, 'high').fine >= 7 && lo.fine <= 4 && lo.normal >= 1 && gesture(creep45, 'off').fine === 0,
     `SLOW DRUM = FINE: 45 dp/s stays fine on HIGH; on LOW it is fast — fine (engaged on the hold) ends after FINE_EXIT_MS (${lo.fine} clicks), then the step; OFF never`);
}

// ── ★★ 12-11 THE TEF / FM-DX SCREEN's DRUM: a tenth of the step, rounded up to what the receiver tunes ──
{
  const fm = fmdxTuneResHz('fm'), mw = fmdxTuneResHz('mw'), sw = fmdxTuneResHz('sw');
  ok(fm === 10_000 && mw === 1_000 && sw === 1_000, 'receiver grid: FM 10 kHz (the TEF lands on 10 kHz), AM 1 kHz (T<kHz>)');
  const fmCase: Array<[number, number]> = [[1_000, 0], [10_000, 0], [50_000, 10_000], [100_000, 10_000], [1_000_000, 100_000]];
  for (const [st, want] of fmCase) ok(tunerFineStep(st, fm) === want, `FM step ${st / 1000} kHz → fine ${want ? want / 1000 + ' kHz' : 'none'}`);
  const amCase: Array<[number, number]> = [[1_000, 0], [5_000, 1_000], [9_000, 1_000], [10_000, 1_000]];
  for (const [st, want] of amCase) ok(tunerFineStep(st, mw) === want, `AM step ${st / 1000} kHz → fine ${want ? want / 1000 + ' kHz' : 'none'}`);
  ok(tunerFineStep(5, 1) === 0 && tunerFineStep(500, 0) === 0, 'under 10 Hz, or no grid: no fine');
  // every fine step lands on the receiver's grid and is finer than the step — nothing that "tunes nowhere"
  for (const band of ['fm', 'mw', 'sw'] as const) {
    const res = fmdxTuneResHz(band);
    const ladder = band === 'fm' ? [1_000, 10_000, 50_000, 100_000, 1_000_000] : amSteps(band);
    for (const st of ladder) { const f = tunerFineStep(st, res); if (f) ok(f % res === 0 && f < st, `${band} ${st}: fine ${f} on the ${res} grid, under the step`); }
    ok(ladder.some((st) => tunerFineStep(st, res) > 0), `${band}: the ladder has a fine step (the SLOW DRUM row is offered)`);
  }
  ok(tefFmSteps([1_000, 10_000, 50_000, 100_000, 1_000_000]).some((st) => tunerFineStep(st, fm) > 0), 'VibeServer TEF FM ladder: fine offered');
  // the whole drum path as TunerScreen onVfoDelta drives it (22 px a detent), FM 100 kHz, finger crept along
  const tef = (startHz: number, step: number, evs: Ev[], sens: FineSens) => {
    const d = new DrumFine(); let hz = startHz, pending = 0; const out: number[] = [];
    for (const e of evs) {
      const fs = tunerFineStep(step, fmdxTuneResHz(fmdxBandOf(hz)));
      const finger = e.pxS === undefined ? undefined : { pxS: e.pxS, touch: 1 };
      const r = d.step(e.px, fs ? finger : undefined, sens);
      if (r.switched) pending = 0;
      if (r.fine) { if (r.clicks) { hz = Math.round(hz / fs) * fs + r.clicks * fs; out.push(hz); } continue; }
      pending += (e.px * step) / 22;
      const k = Math.round(pending / step); if (!k) continue;
      pending -= k * step;
      hz = Math.round(hz / step) * step + k * step; out.push(hz);
    }
    return out;
  };
  const crept = tef(96_100_000, 100_000, [{ px: 5.25, pxS: 15 }, { px: 4, pxS: 15 }, { px: 4, pxS: 15 }], 'medium');
  ok(crept.join() === '96110000,96120000,96130000', `FM 100 kHz, crept: one 10 kHz step per 4 dp fine click (${crept.join()})`);
  const off10 = tef(96_100_000, 100_000, Array.from({ length: 2 }, () => ({ px: 22, pxS: 15 })), 'off');
  ok(off10.join() === '96200000,96300000', 'OFF: the creeping finger steps 100 kHz');
  const mwC = tef(909_000, 9_000, [{ px: 5.25, pxS: 15 }, { px: 4, pxS: 15 }, { px: 4, pxS: 15 }], 'medium');
  ok(mwC.join() === '910000,911000,912000', `MW 9 kHz, crept: 1 kHz a click (${mwC.join()})`);
  const fm10 = tef(96_100_000, 10_000, Array.from({ length: 2 }, () => ({ px: 22, pxS: 15 })), 'medium');
  ok(fm10.join() === '96110000,96120000', 'FM 10 kHz step: no finer grid — the creeping finger steps 10 kHz');
  // the screen is wired: the drum's finger reaches the fine path, the row is in the MENU
  const ts = readFileSync(new URL('../src/screens/TunerScreen.tsx', import.meta.url), 'utf8');
  ok(/onVfoDelta = useCallback\(\(pxDelta: number, finger\?: DrumFinger\)/.test(ts) && ts.includes('tunerFineStep(s, fmdxTuneResHz('), 'TunerScreen onVfoDelta takes the finger and uses tunerFineStep');
  ok(ts.includes("'vibe.drumFine'") && /drumFineOffered \? \{ drumFine: drumFineSens, onDrumFine \}/.test(ts), 'TunerScreen: the same device setting, in the MENU only where offered');
  const ls = readFileSync(new URL('../src/components/TefLookSheet.tsx', import.meta.url), 'utf8');
  ok(ls.includes('SLOW DRUM = FINE') && ls.includes('!!onDrumFine &&'), 'TefLookSheet draws SLOW DRUM = FINE only when handed it');
}

// ── ★★ 12-11 FINE ENGAGES ON THE HOLD (Stuart, build 628: "it needs to show anytime I am holding the drum regardless of if
//    i am moving my thumb, to show it has switched ready") ──
{
  const still = gesture([hold(HOLD_IN + 300)]);
  ok(still.labelAtHold === true && still.thumps === 1 && still.labelAtEnd && !still.labelAtLift && still.fine === 0 && still.normal === 0,
     `held perfectly still: fine engages at ${FINE_HOLD_MS} ms — ONE thump, the step button alternates — and goes on lift (thumps ${still.thumps}, label ${still.labelAtHold}/${still.labelAtLift})`);
  const lbl = [0, 1, 2].map((p) => fineAltLabel('500Hz', still.labelAtEnd ? '50Hz' : null, p)).join(' ');
  ok(lbl === 'FINE 50Hz FINE', `…the label while held still: ${lbl}`);
  const holdFast = gesture([[...hold(HOLD_IN + 100), ...lean(160, 600)]]);
  ok(holdFast.thumps === 1 && holdFast.labelAtHold === true && holdFast.labelAtEnd === false && holdFast.normal >= 2,
     `held, then a fast move: thumped at the hold, then NORMAL steps (${holdFast.normal}) and the label back to the step`);
  const flick = gesture([lean(60, 100)]);
  ok(flick.thumps === 0 && flick.labelAtHold === null && flick.fine === 0 && flick.normal >= 2, `a quick flick (lifted inside ${FINE_HOLD_MS} ms): normal, no thump, no label`);
  const dragOn = gesture([lean(0.2 * (FINE_HOLD_MS + 300), FINE_HOLD_MS + 300)]);
  ok(dragOn.thumps === 0 && dragOn.labelAtHold === false && dragOn.fine === 0, 'a brisk drag still moving at the hold: never fine, no thump');
  // ★★ iOS 631: "move backwards for an over tune and it goes back to the normal step rate" — fine holds for the touch
  const fwdBack = gesture([[...hold(HOLD_IN), ...lean(41, 1600), ...hold(150), ...lean(-13.5, 300)]]);
  ok(fwdBack.fwd === 10 && fwdBack.back === 3 && fwdBack.normal === 0 && fwdBack.labelAtEnd, `slow forward 10 clicks, then back 3 (a 53 dp/s over-tune), no lift: all fine (${fwdBack.fwd} up, ${fwdBack.back} back, ${fwdBack.normal} normal)`);
  const backQuick = gesture([[...hold(HOLD_IN), ...lean(41.25, 1600), ...lean(-12, 100)]]);
  ok(backQuick.normal === 0 && backQuick.labelAtEnd, `…even a brisk 120 dp/s reversal straight off the forward drag (shorter than FINE_EXIT_MS): still fine (${backQuick.fine} fine, ${backQuick.normal} normal)`);
  const wob: number[] = []; for (let i = 0; i < 60; i++) wob.push(i % 4 < 2 ? 2.5 : -2.5);   // ±2.5 dp every frame (~150 dp/s) for 1 s
  const wobble = gesture([[...hold(HOLD_IN), ...lean(6, 300), ...wob]]);
  ok(wobble.normal === 0 && wobble.labelAtEnd && wobble.ticks <= 2, `a rapid back-and-forth wobble about a detent: stays fine, no exit, no runaway ticking (${wobble.ticks} ticks, ${wobble.normal} normal)`);
  const spin = gesture([[...hold(HOLD_IN), ...lean(300, 800)]]);
  ok(spin.normal >= 6 && !spin.labelAtEnd, `a sustained fast spin (375 dp/s) leaves fine after ${FINE_EXIT_MS} ms: normal steps (${spin.normal}), label back`);
  const twice = gesture([hold(HOLD_IN + 100), hold(HOLD_IN + 100)]);
  ok(twice.thumps === 2, `each hold thumps once (two holds: ${twice.thumps})`);
  const holdLeans = gesture([[...hold(HOLD_IN), ...lean(4), ...hold(200), ...lean(4), ...hold(200), ...lean(4)]]);
  ok(holdLeans.thumps === 1 && holdLeans.fine >= 2, `held, then leans: one thump (at the hold), then fine clicks (${holdLeans.fine})`);
  ok(new FineEngage().engage() === true && (() => { const e = new FineEngage(); e.engage(); return !e.engage() && e.release() && !e.release() && e.engage(); })(),
     'FineEngage: true exactly on entering (the thump), once per engagement');
  const ch = readFileSync(new URL('../src/components/controlHaptics.ts', import.meta.url), 'utf8');
  const dw = readFileSync(new URL('../src/components/DrumWheel.tsx', import.meta.url), 'utf8');
  ok(/holdTimer\.current = setTimeout\([\s\S]{0,260}hold: true \}\);\s*\}, FINE_HOLD_MS\)/.test(dw) && /onFinalize\(\(\) => \{\s*touching\.current = false;\s*clearHold\(\);/.test(dw),
     'DrumWheel: a hold timer per touch (FINE_HOLD_MS), cancelled on lift');
  ok(ch.includes('export function thumpQuiet') && (dw.match(/thumpQuiet\(\)/g) || []).length === 2, 'the drum’s ticks hold off while the thump plays (nothing masks it)');
  const fi = readFileSync(new URL('../src/components/fineIndicator.ts', import.meta.url), 'utf8');
  ok(/if \(core\.engage\(\)\) \{ fineThump\(\);/.test(fi), 'the thump fires before the label’s re-render');
  const sdr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
  const tsx = readFileSync(new URL('../src/screens/TunerScreen.tsx', import.meta.url), 'utf8');
  ok(sdr.includes('if (finger?.hold) {') && /if \(finger\?\.hold\) \{[\s\S]{0,400}askLocked\(dialStateRef\.current\)/.test(sdr), 'SDR screen engages on the hold (never on a locked / ask-first dial — no nudge)');
  ok(tsx.includes('if (finger?.hold) {'), 'TEF screen engages on the hold');
}

// ── ★★ 12-11 THE STEP BUTTON SAYS FINE + the THUMP (Stuart) ──
{
  ok(fineAltLabel('500Hz', null, 0) === '500Hz' && fineAltLabel('500Hz', null, 3) === '500Hz', 'not fine: the step label, whatever the tick');
  const seq = [0, 1, 2, 3].map((p) => fineAltLabel('500Hz', '50Hz', p)).join(' ');
  ok(seq === `${FINE_WORD} 50Hz ${FINE_WORD} 50Hz`, `fine: FINE ↔ the fine step, starting on FINE (${seq})`);
  ok(FINE_LABEL_MS >= 700 && FINE_LABEL_MS <= 1000, `one word per ${FINE_LABEL_MS} ms — readable, clearly active`);
  ok(FINE_PULSE_HOLD_MS >= 800 && FINE_PULSE_HOLD_MS <= 2000, `a stick / wheel / MIDI fine step keeps the label ${FINE_PULSE_HOLD_MS} ms`);
  const rd = (f: string) => readFileSync(new URL(f, import.meta.url), 'utf8');
  const cb = rd('../src/components/ControlsBar.tsx');
  ok(/useFineAltLabel\(useMemo\(\(\) => formatStep\(step\), \[step\]\), fineStep \? formatStep\(fineStep\) : null\)/.test(cb), 'app ControlsBar: the step button alternates through the SAME formatter as the step (units match)');
  const fi = rd('../src/components/fineIndicator.ts');
  ok(fi.includes('ImpactFeedbackStyle.Heavy') && /if \(!getControlHaptics\(\)\) return;/.test(fi), 'the thump is a Heavy impact (the fine click is Light), and the HAPTICS setting rules it');
  ok(/if \(core\.engage\(\)\) \{ fineThump\(\); onRef\.current = true; setOn\(true\); \}/.test(fi), 'the thump fires once, on ENTERING fine');
  const sdr = rd('../src/screens/SDRScreen.tsx');
  ok(sdr.includes('fineStep={fineOffered && (fineOn || fineInd.on) ? step / 10 : null}'), 'SDR screen: the FINE key latched OR fine by use → the step button says FINE');
  ok(sdr.includes('if (finger?.lift) { fineInd.release(); return; }') && sdr.includes('if (df.fine) fineInd.engage();'), 'SDR screen: the drum engages fine, its lift ends it');
  ok(sdr.includes('else if (fine) fineInd.engage(FINE_PULSE_HOLD_MS);'), 'SDR screen: a stick / wheel / MIDI / Shift fine step engages it (no release: a hold time)');
  const ts = rd('../src/screens/TunerScreen.tsx');
  // ★★ 12-12 the FINE key latched counts too (tefFineHz = tunerFineStep(step, fmdxTuneResHz(fmdxBandOf(displayFreq))))
  ok(ts.includes('const tefFineHz = tunerFineStep(step, fmdxTuneResHz(fmdxBandOf(displayFreq)));')
    && ts.includes('fineStep={fineInd.on || (fineOn && fineOffered) ? tefFineHz || null : null}'), 'TEF screen: FINE ↔ the TEF’s finest step (FINE ↔ 10k on FM 100 kHz), the drum or the FINE key');
  const dw = rd('../src/components/DrumWheel.tsx');
  ok(/if \(type === 'vfo'\) onDelta\(0, \{[^}]*lift: true \}\)/.test(dw), 'DrumWheel tells the tune drum’s screen when the finger lifts');
  const web = rd('../web/client/src/main.ts');
  ok(web.includes('stepLabel:  () => stepLabelNow(),') && !web.includes("setText(document.getElementById('mStep'), formatStep(step))"), 'web: every #mStep writer goes through the FINE label (the card’s 4 Hz poll too)');
  ok(web.includes('else fineShowPulse();') && web.includes('if (fineOffered()) fineShowPulse();'), 'web: Shift / pad stick / slow wheel (fineNudge) and a MIDI tune:fine wheel show FINE');
  ok(/function fineArm[\s\S]{0,300}paintStepLabel\(\);/.test(web), 'web: the FINE key latched shows it, and its end clears it');
  ok(web.includes('if (fineActive()) fineNudge(e.deltaY < 0 ? 1 : -1);'), 'web: the mouse wheel honours the FINE key as the arrows do');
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
