// test_sat_tune.ts — ★★★ beta97 TUNING INSIDE A SATELLITE PASS, the clients' rules (src/services/satTune.ts, web + app):
// the satellite view's 500 Hz step (the listener's own step back on the way out, a step chosen meanwhile left alone), and
// where a waterfall tap puts the dial while the Doppler lock is live (the shift taken off, the snap kept inside the
// passband). The model end to end: tune +12.3 kHz into RS-44's passband mid-pass, the Doppler moves −3 kHz, the channel
// (dial + shift) stays on the signal. The server's half (a mode change keeps the lock) is scripts/test-server-sat.mjs.
// Silent. Run: npx tsx scripts/test_sat_tune.ts
import { SAT_STEP_HZ, SatStepKeeper, satAnchorCentreHz, satAnchorStale, satAnchorX, satFollowCentreHz, satViewMove, satClickDialHz, satPassbandOf, parseSpotVia, spotViaText, spotBandCell } from '../src/services/satTune';
import { satMarkerShiftHz, type SatReadout } from '../src/services/satellites';

let fail = 0, pass = 0;
const ok = (c: boolean, what: string) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (c) pass++; else fail++; };

console.log('── the satellite view\'s step ──');
{
  const k = new SatStepKeeper();
  ok(SAT_STEP_HZ === 500, 'the satellite step is 500 Hz');
  ok(k.enter(100000) === 500, 'in from WFM at 100 kHz → 500 Hz');
  ok(k.held === 100000, '…the listener\'s 100 kHz held');
  ok(k.enter(500) === null, 'a second enter (another pick) changes nothing');
  ok(k.leave(500) === 100000, 'out → 100 kHz back');
  ok(k.held === null && k.leave(100000) === null, 'out again: nothing to do');
}
{
  const k = new SatStepKeeper();
  k.enter(100000);
  // the listener picks 1 kHz in the step menu while in the view: the keeper is not asked again, so it stands
  ok(k.enter(1000) === null, 'a step the listener chose in the view stands (no re-imposed 500 Hz)');
  ok(k.leave(1000) === 100000, '…and leaving still puts their own 100 kHz back');
}
{
  const k = new SatStepKeeper();
  ok(k.enter(500) === null && k.held === 500, 'already on 500 Hz: nothing to set, 500 held');
  ok(k.leave(500) === null, '…and nothing to put back');
}

console.log('── a tap on the waterfall with the lock live ──');
const rs44 = { hz: 435610000, hiHz: 435670000 };
const pb = satPassbandOf(rs44);
ok(!!pb && pb.lo === 435610000 && pb.hi === 435670000, 'RS-44\'s transponder: a passband');
ok(satPassbandOf({ hz: 437800000 }) === null && satPassbandOf({ hz: 435605000, hiHz: 0 }) === null, 'an FM bird / a beacon: no passband');
{
  // mid-pass: the lock's shift −5 kHz (no follow) — the signal seen on the waterfall at 435.617300 RF
  const ro: SatReadout = { state: 'TRACK', offset: -5000 } as SatReadout;
  const shift = satMarkerShiftHz(ro);
  ok(shift === -5000, 'the marker shift is the lock\'s offset');
  const sigRf = 435617300;                     // = satellite frame 435.622300, 12.3 kHz into the passband
  const dial = satClickDialHz(sigRf, shift, 500, true, pb);
  ok(Math.abs(dial + shift - sigRf) <= 250, `the channel lands within 250 Hz of the tap (dial ${dial}, channel ${dial + shift})`);
  ok(dial - pb!.lo >= 12000 && dial - pb!.lo <= 12500, `…12.3 kHz into the passband in the satellite frame (+${dial - pb!.lo} Hz)`);
  ok(dial >= pb!.lo && dial <= pb!.hi, '…inside the passband: the server\'s nudge keeps the lock');
  // the Doppler moves −3 kHz: the dial (nominal) stays, the server's channel = dial + the new shift — the signal's RF moved with it
  const shift2 = shift - 3000, sigRf2 = sigRf - 3000;
  ok(Math.abs(dial + shift2 - sigRf2) <= 250, 'the Doppler moves −3 kHz: channel = centre + offset + Doppler, still on the signal');
  // before the fix: the RF sent as the dial → the channel a whole shift away
  ok(Math.abs(sigRf + shift - sigRf) === 5000, '(the old arithmetic put the channel 5 kHz off)');
  // the old step: 100 kHz snaps out of the passband — the cause Stuart found
  const old = satClickDialHz(sigRf, shift, 100000, true, null);
  ok(old < pb!.lo || old > pb!.hi, `(a 100 kHz step snapped the tap to ${old}, outside the passband)`);
}
{
  // the snap is clamped to the passband: a tap just inside an edge whose nearest 500 Hz grid point is outside
  const pbOdd = { lo: 435610200, hi: 435669800 };
  const d = satClickDialHz(435669780, 0, 500, true, pbOdd);   // nearest grid point 435.670000 — outside
  ok(d === pbOdd.hi, `a tap inside the top edge that would round out stays in (${d} = ${pbOdd.hi})`);
  const d2 = satClickDialHz(435610220, 0, 500, true, pbOdd);  // nearest grid point 435.610000 — outside
  ok(d2 === pbOdd.lo, `…and the bottom edge (${d2} = ${pbOdd.lo})`);
  // a 100 kHz step can never throw a tap inside out of it either
  const d3 = satClickDialHz(435640000, 0, 100000, true, pbOdd);
  ok(d3 >= pbOdd.lo && d3 <= pbOdd.hi, `…even on a 100 kHz step (${d3})`);
  // a tap OUTSIDE is the listener's own choice: not pulled in (the server ends the lock)
  ok(satClickDialHz(435700000, 0, 500, true, pbOdd) === 435700000, 'a tap outside the passband goes where it was asked');
}
{
  ok(satClickDialHz(96123456, 0, 100000, true, null) === 96100000, 'no lock (shift 0): the ordinary snapped tap');
  ok(satClickDialHz(96123456, 0, 100000, false, null) === 96123456, 'snap switched off: exactly where it lands');
  ok(satClickDialHz(435617300, NaN, 500, true, null) === 435617500, 'a junk shift is no shift');
  // the finder follows a station (+400 Hz): the dial already carries it, so the marker shift is offset − follow
  const ro: SatReadout = { state: 'TRACK', offset: -4600, follow: 400 } as SatReadout;
  ok(satMarkerShiftHz(ro) === -5000, 'with a follow the shift taken off is offset − follow');
  ok(satMarkerShiftHz({ state: 'OFF', offset: -5000 } as SatReadout) === 0, 'no live lock: no shift');
}

console.log('── the dial beside the satellite box ──');
{
  ok(satAnchorX(1440, 560) === 1000, '1440 px with the box to x 560: the line belongs at 1000 (the uncovered middle)');
  ok(satAnchorX(390, 380) === null, 'a phone: no anchor');
  ok(satAnchorX(1440, 0) === null && satAnchorX(1440, 1200) === null, 'no box, or a box over most of the view: no anchor');
  // 100 kHz across 1440 px; line at 145.8615 MHz to sit at x 1000 → centre = line − (1000 − 720) · 100000/1440
  const c = satAnchorCentreHz(145861500, 100000, 1440, 1000);
  ok(c === Math.round(145861500 - 280 * 100000 / 1440), `the view centre that puts it there (${c})`);
  ok(!satAnchorStale(c, c + 400, 100000, 1440), 'a 400 Hz drift (≈6 px) leaves the view alone');
  ok(satAnchorStale(c, c + 700, 100000, 1440), 'a 700 Hz drift (≈10 px) moves it');
}

console.log('── ★★★ b100 the view and the line agree: LOCKED / FREE wins (Stuart 11-29, JO-97 on the XCover) ──');
{
  // The recording: 1200 px view, ~127 kHz span, the box to x 610 (anchor 905), USB on 145.869 with the lock's shift
  // +2.62 kHz (LISTEN 145.871 62), stepping DOWN 500 Hz a press. One step = the step's own follow (tune) and then the
  // once-a-second tick. Counted: how often the view moves, and whether it ever moves BACK (the tearing).
  const W = 1200, SPAN = 127000, COVER = 610, ax = satAnchorX(W, COVER)!, SHIFT = 2620;
  ok(ax === 905, `the recording's geometry: anchor x ${ax}`);
  type Run = { moves: number; reversals: number; centres: number[]; lineX: number[] };
  const px = (hz: number, c: number) => (hz - c) * (W / SPAN) + W / 2;
  function run(follow: (dial: number) => number | null, tick: (line: number, c: number) => number | null, steps: number, dop = 0): Run {
    let dial = 145869000, shift = SHIFT, c = satAnchorCentreHz(dial + shift, SPAN, W, ax);
    const r: Run = { moves: 0, reversals: 0, centres: [c], lineX: [] };
    let lastDir = 0;
    const move = (to: number | null) => {
      if (to == null || Math.abs(to - c) < 1) return;
      const d = Math.sign(to - c);
      if (lastDir && d !== lastDir) r.reversals++;
      lastDir = d; c = to; r.moves++; r.centres.push(c);
    };
    for (let k = 0; k < steps; k++) {
      dial -= 500; shift += dop;
      move(follow(dial));                 // the step's follow
      move(tick(dial + shift, c));        // the tick a second later
      r.lineX.push(px(dial + shift, c));
    }
    return r;
  }
  // ✗ beta98, as main.ts + spectrum.ts were: tune() centred the DIAL (LOCKED); the tick held the line beside the box
  //   whatever LOCKED/FREE said (satAnchorStale → satAnchorCentreHz).
  const b98Tick = (line: number, c: number) => { const w = satAnchorCentreHz(line, SPAN, W, ax); return satAnchorStale(c, w, SPAN, W) ? w : null; };
  const b98 = run((d) => d, b98Tick, 4);
  ok(b98.reversals >= 7, `REPRODUCED beta98 LOCKED: 4 steps = ${b98.moves} view moves, ${b98.reversals} of them BACK the way it came (the fight)`);
  // ✓ b100 LOCKED: the step's follow lands where the tick wants it
  const lockFollow = (d: number) => satFollowCentreHz(d + SHIFT, SPAN, W, ax);
  const lockTick = (line: number, c: number) => satViewMove({ locked: true, lineHz: line, centreHz: c, spanHz: SPAN, viewW: W, anchorX: ax, coverRightPx: COVER });
  const b100L = run(lockFollow, lockTick, 4);
  ok(b100L.reversals === 0 && b100L.moves === 4, `b100 LOCKED: one move per step, all the same way (${b100L.moves} moves, ${b100L.reversals} back)`);
  ok(b100L.lineX.every((x) => Math.abs(x - ax) <= 1), `…the line stays at the anchor x ${ax} (${b100L.lineX.map((x) => x.toFixed(0)).join(', ')})`);
  // ✓ b100 FREE: the view stays put, the line moves
  const freeTick = (line: number, c: number) => satViewMove({ locked: false, lineHz: line, centreHz: c, spanHz: SPAN, viewW: W, anchorX: ax, coverRightPx: COVER });
  const b100F = run(() => null, freeTick, 4);
  ok(b100F.moves === 0, `b100 FREE: 4 steps, the view never moves (${b100F.moves} moves)`);
  ok(b100F.lineX[3] < b100F.lineX[0] - 10, `…the line walks left instead (${b100F.lineX.map((x) => x.toFixed(0)).join(' → ')})`);
  // FREE with the Doppler on top: the line is let go until it nears the box edge, then the view rides it, never back
  const b100FD = run(() => null, freeTick, 60, -100);
  ok(b100FD.moves > 0 && b100FD.reversals === 0, `b100 FREE, 60 steps + Doppler: the view rides the edge (${b100FD.moves} moves, ${b100FD.reversals} back)`);
  ok(b100FD.lineX.every((x) => x >= COVER), `…and the line is never under the box (min x ${Math.min(...b100FD.lineX).toFixed(0)})`);
  // LOCKED with only the Doppler: the view follows in small steps, all one way
  {
    let c = satAnchorCentreHz(145871620, SPAN, W, ax), moves = 0, back = 0, last = 0, maxJump = 0;
    for (let t = 1; t <= 60; t++) {
      const line = 145871620 - 40 * t;   // −40 Hz/s
      const to = lockTick(line, c);
      if (to != null) { const d = Math.sign(to - c); if (last && d !== last) back++; last = d; maxJump = Math.max(maxJump, Math.abs(to - c) * W / SPAN); c = to; moves++; }
    }
    ok(moves > 0 && back === 0 && maxJump < 12, `b100 LOCKED, Doppler only: ${moves} eased moves, ${back} back, the largest ${maxJump.toFixed(1)} px`);
  }
  // the edges of FREE
  {
    const c = 145870000;
    const m = (x: number, locked = false, anchor: number | null = ax) =>
      satViewMove({ locked, lineHz: c + (x - W / 2) * SPAN / W, centreHz: c, spanHz: SPAN, viewW: W, anchorX: anchor, coverRightPx: anchor != null ? COVER : 0 });
    ok(m(900) === null && m(650) === null && m(1150) === null, 'FREE: anywhere comfortably in sight, the view stays');
    ok(m(400) === satFollowCentreHz(c + (400 - W / 2) * SPAN / W, SPAN, W, ax), 'FREE: a line under the box is brought back beside it, once');
    ok(m(-50, false, null) != null && m(30, false, null) != null && m(300, false, null) === null, 'FREE, no box (minimised / phone): only the view\'s own edges count');
    const r = m(1190)!;
    ok(r != null && Math.abs((c + (1190 - W / 2) * SPAN / W - r) * (W / SPAN) + W / 2 - (W - Math.max(24, (W - COVER) * 0.08))) < 1, 'FREE: at the right edge the view rides the line, held just inside it');
    ok(m(905, true) === null && m(600, true) != null, 'LOCKED: the line belongs at the anchor; at the dial-centre (x 600) it is moved');
    ok(m(600, true, null) === null && m(700, true, null) != null, 'LOCKED, no anchor: the line belongs in the middle');
  }
}

console.log('── spots via a satellite ──');
{
  ok(parseSpotVia('JO-97') === 'JO-97' && parseSpotVia(undefined) === '' && parseSpotVia(42) === '', 'via parsed: a name, else nothing');
  ok(parseSpotVia('JO-97"<script>') === 'JO-97script', 'off the wire: no quotes or angle brackets');
  ok(parseSpotVia('X'.repeat(80)).length === 24, '…and bounded');
  ok(spotViaText('JO-97') === 'via JO-97' && spotViaText('') === '' && spotViaText(undefined) === '', '"via JO-97", else nothing');
  ok(spotBandCell('2m', 'JO-97') === 'JO-97' && spotBandCell('2m', undefined) === '2m', 'the band column shows the bird, not "2m"');
}

console.log(`\n  ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
