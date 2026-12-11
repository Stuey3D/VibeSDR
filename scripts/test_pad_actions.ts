// Game controllers in the app (src/utils/padActions.ts) — Stuart's mapping, fed into the keyboard's own keys.
import { PadMapper, PAD_BIT, padKey, SWITCH_HOLD_MS, kbPadAction, type PadOut } from '../src/utils/padActions';
import { toHwKey } from '../src/utils/keyActions';

let fails = 0;
const ok = (c: boolean, what: string) => { console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fails++; };
const keys = (o: PadOut[]) => o.filter((x): x is { kind: 'down' | 'up'; key: string } => 'kind' in x).map((x) => `${x.kind}:${x.key}`).join(' ');
const action = (k: string | null) => (k ? toHwKey({ key: k })?.key ?? null : null);

console.log('test_pad_actions');

// ── Every button lands on the keyboard key Stuart's scheme gives it ──
const want: Record<string, [string | null, string | null]> = {   // button: [buttons profile, sticks profile]
  up: ['ArrowUp', 'ArrowUp'], down: ['ArrowDown', 'ArrowDown'], left: ['ArrowLeft', 'ArrowLeft'], right: ['ArrowRight', 'ArrowRight'],
  r1: ['Enter', 'PageDown'], l1: ['Back', 'PageUp'],   // ★★★ 11-30 two sticks: the shoulders page the map's LIST
  north: ['ZoomIn', null], south: ['ZoomOut', 'Enter'], west: ['TuneDown', null], east: ['TuneUp', 'Back'],
  start: [null, null], select: [null, null],
};
for (const [b, [bp, sp]] of Object.entries(want)) {
  ok(action(padKey(b as any, 'buttons')) === bp, `buttons: ${b} -> ${bp}`);
  ok(action(padKey(b as any, 'sticks')) === sp, `sticks: ${b} -> ${sp}`);
}

// ── Profile choice: sticks decide until START has chosen ──
{
  const m = new PadMapper(null);
  ok(m.profileOf(true) === 'sticks' && m.profileOf(false) === 'buttons', 'no choice: a pad with sticks gets sticks, one without gets buttons');
  m.setChosen('buttons');
  ok(m.profileOf(true) === 'buttons', 'a remembered choice wins over the pad');
}

// ── Press / release ──
{
  const m = new PadMapper(null);
  ok(keys(m.feed({ id: 'p', sticks: true, b: PAD_BIT.south }, 0)) === 'down:Enter', 'sticks: ✕ down is Enter down');
  ok(keys(m.feed({ id: 'p', sticks: true, b: 0 }, 50)) === 'up:Enter', '…and up is Enter up');
  ok(keys(m.feed({ id: 'p', sticks: true, b: PAD_BIT.right }, 60)) === 'down:ArrowRight', 'D-pad right');
  ok(keys(m.feed({ id: 'p', sticks: true, b: PAD_BIT.right }, 70)) === '', 'a repeat report of the same state sends nothing (PanelNav repeats a held key)');
  ok(keys(m.feed({ id: 'p', sticks: true, b: PAD_BIT.down }, 80)) === 'up:ArrowRight down:ArrowDown', 'a roll: up, then the new down');
  ok(keys(m.feed({ id: 'p', gone: true }, 90)) === 'up:ArrowDown', 'unplugged mid-press: the held key goes up');
  ok(keys(m.feed({ id: 'p', sticks: true, b: PAD_BIT.l1 }, 100)) === 'down:PageUp', '★★★ 11-30 sticks: L pages a list back (PageUp)');
}
{
  const m = new PadMapper(null);
  ok(keys(m.feed({ id: 'q', sticks: false, b: PAD_BIT.east }, 0)) === 'down:.', 'buttons: right face = tune up (held = the keys\' sweep)');
  ok(keys(m.feed({ id: 'q', sticks: false, b: PAD_BIT.east | PAD_BIT.r1 }, 10)) === 'down:Enter', 'buttons: R = Enter, with tune still held');
  ok(keys(m.feed({ id: 'q', sticks: false, b: 0 }, 20)) === 'up:. up:Enter', 'both released');
}

// ── HOLD START switches, never a tap ──
{
  const saved: string[] = [];
  const m = new PadMapper(null, (p) => saved.push(p));
  m.feed({ id: 'p', sticks: true, b: PAD_BIT.start }, 1000);
  ok(m.nextDeadline() === 1000 + SWITCH_HOLD_MS, 'START down: a deadline is armed');
  m.feed({ id: 'p', sticks: true, b: 0 }, 1300);
  ok(m.nextDeadline() === null && saved.length === 0 && m.tick(5000).length === 0, 'a TAP of START switches nothing');
  m.feed({ id: 'p', sticks: true, b: PAD_BIT.start | PAD_BIT.south }, 2000);   // ✕ held as well (Enter down)
  ok(m.tick(2000 + SWITCH_HOLD_MS - 1).length === 0, 'not before the hold time');
  const o = m.tick(2000 + SWITCH_HOLD_MS);
  const n = o.find((x) => 'notice' in x) as any;
  ok(!!n && n.profile === 'buttons' && /hold START to switch back/.test(n.notice), 'held: switches to buttons, the notice says how to switch back');
  ok(keys(o) === 'up:Enter', 'a button held across the switch goes up as what it went down as');
  ok(saved.join() === 'buttons', 'the choice is saved');
  ok(m.tick(9999).length === 0 && m.nextDeadline() === null, 'once per hold');
  ok(keys(m.feed({ id: 'p', sticks: true, b: PAD_BIT.start }, 10000)) === '', 'releasing ✕ after the switch sends nothing more');
  m.feed({ id: 'p', sticks: true, b: 0 }, 10100);
  ok(keys(m.feed({ id: 'p', sticks: true, b: PAD_BIT.south }, 10200)) === 'down:-', 'now ✕ (bottom) is zoom out, by position');
  m.feed({ id: 'p', sticks: true, b: 0 }, 10300);
  m.feed({ id: 'p', sticks: true, b: PAD_BIT.start }, 11000);
  const back = m.tick(11000 + SWITCH_HOLD_MS).find((x) => 'notice' in x) as any;
  ok(back?.profile === 'sticks' && saved.join() === 'buttons,sticks', 'held again: back to sticks');
}

// ── The jog wheels ──
{
  const m = new PadMapper('sticks');
  // ★ A ticking clock: 5° every 16 ms is ~310 °/s, a NORMAL turn (gamepadNav's jog follows the speed — a frozen clock
  //   reads as an infinitely fast spin).
  let clock = 1000;
  const ring = (stick: 'l' | 'r', fromDeg: number, toDeg: number, step = 5) => {
    const out: PadOut[] = [];
    const s = Math.sign(toDeg - fromDeg);
    for (let a = fromDeg; s > 0 ? a <= toDeg : a >= toDeg; a += s * step) {
      const x = Math.cos(a * Math.PI / 180), y = Math.sin(a * Math.PI / 180);   // y DOWN: growing angle = clockwise
      clock += 16;
      out.push(...m.feed(stick === 'l' ? { id: 'j', sticks: true, lx: x, ly: y } : { id: 'j', sticks: true, rx: x, ry: y }, clock));
    }
    m.feed({ id: 'j', sticks: true }, (clock += 16));   // back to the middle
    return keys(out);
  };
  const cw = ring('l', 0, 90);
  ok(cw === 'down:. up:. down:. up:. down:. up:.', `left stick clockwise a quarter turn = three tune-up taps (got ${cw})`);
  const acw = ring('l', 90, 0);
  ok(acw === 'down:, up:, down:, up:, down:, up:,', `anticlockwise = tune down (got ${acw})`);
  const z = ring('r', 0, 90);
  ok(z === 'down:+ up:+ down:+ up:+', `right stick clockwise = zoom in (got ${z})`);
  const wrap = ring('l', 150, 210);
  ok(wrap === 'down:. up:. down:. up:.', `passing through west is not a 360° jump (got ${wrap})`);
  ok(keys(m.feed({ id: 'j', sticks: true, lx: 0.2, ly: 0.1 }, 0)) === '', 'a stick near the middle never drifts the dial');
  const mb = new PadMapper('buttons');
  let out: PadOut[] = [];
  for (let a = 0; a <= 180; a += 5) out = out.concat(mb.feed({ id: 'k', sticks: true, lx: Math.cos(a * Math.PI / 180), ly: Math.sin(a * Math.PI / 180) }, 0));
  ok(keys(out) === '', 'buttons profile: the sticks do nothing');
}

// ── SELECT: the controller guide (2026-10-19) — once per press, with the profile in use; never a keyboard key ──
{
  const m = new PadMapper(null);
  ok(m.current() === 'sticks', 'no pad and no choice: the guide opens on two sticks');
  let o = m.feed({ id: 's', sticks: true, b: PAD_BIT.select }, 0);
  const g = o.find((x) => 'guide' in x) as any;
  ok(!!g && g.profile === 'sticks' && keys(o) === '', 'SELECT on a two-stick pad: the guide, on sticks, and no key');
  o = m.feed({ id: 's', sticks: true, b: PAD_BIT.select }, 50);
  ok(!o.some((x) => 'guide' in x), 'held: once per press, not repeated');
  m.feed({ id: 's', sticks: true, b: 0 }, 100);
  o = m.feed({ id: 's', sticks: true, b: PAD_BIT.select }, 150);
  ok(o.some((x) => 'guide' in x), 'pressed again: again (the guide toggles)');
  const mb = new PadMapper('buttons');
  ok(mb.current() === 'buttons', 'no pad, buttons chosen: the guide opens on buttons');
  const gb = mb.feed({ id: 't', sticks: true, b: PAD_BIT.select }, 0).find((x) => 'guide' in x) as any;
  ok(gb?.profile === 'buttons' && mb.current() === 'buttons', 'a remembered choice decides the tab');
}

// ★★★ THE CONTROLLER KEYBOARD'S BUTTONS (Stuart, decided 2026-10-20).
{
  ok(kbPadAction('west', 'sticks', 'qwerty') === 'backspace' && kbPadAction('north', 'sticks', 'qwerty') === 'space'
     && kbPadAction('l1', 'sticks', 'qwerty') === 'shift' && kbPadAction('r1', 'sticks', 'qwerty') === 'symbols',
     'stick pads: west ⌫, north space, L1 shift, R1 symbols');
  ok(kbPadAction('l1', 'sticks', 'numeric') === 'unit' && kbPadAction('r1', 'sticks', 'numeric') === 'unit' && kbPadAction('north', 'sticks', 'numeric') === null,
     'stick pads on the numeric pad: L1 / R1 switch kHz / MHz; no space');
  ok((['west', 'north', 'l1', 'r1', 'south', 'east'] as const).every((b) => kbPadAction(b, 'buttons', 'qwerty') === null),
     'no-stick pads: no spare button — on-screen keys only (enter / back stay R1 / L1)');
  ok(padKey('south', 'sticks') === 'Enter' && padKey('east', 'sticks') === 'Escape' && padKey('r1', 'buttons') === 'Enter' && padKey('l1', 'buttons') === 'Escape',
     'enter and back stay each profile\'s own');
  const m = new PadMapper('sticks');
  const press = (b: number, t: number) => m.feed({ id: 'p', sticks: true, b }, t);
  press(0, 0);
  m.setKeyboardOpen(true);
  let o = press(PAD_BIT.west, 10);
  ok(o.some((x) => 'kbButton' in x && x.kbButton === 'west'), 'open: west reports a keyboard button');
  press(0, 20);
  o = [...press(PAD_BIT.start, 100), ...press(0, 300)];
  ok(o.some((x) => 'kbSubmit' in x), 'open: a START TAP submits');
  o = [...press(PAD_BIT.start, 1000), ...m.tick(1000 + SWITCH_HOLD_MS + 50), ...press(0, 1000 + SWITCH_HOLD_MS + 100)];
  ok(!o.some((x) => 'notice' in x) && !o.some((x) => 'kbSubmit' in x), 'open: HOLD START neither switches the controls nor submits');
  m.setKeyboardOpen(false);
  o = press(PAD_BIT.west, 5000);
  ok(!o.some((x) => 'kbButton' in x), 'closed: west means nothing again on a stick pad');
  press(0, 5010);
  o = [...press(PAD_BIT.start, 6000), ...press(0, 6100)];
  ok(!o.some((x) => 'kbSubmit' in x), 'closed: a START tap does not submit');
  // ★★ V12 VFO A/B — the pad's swap, as on the web page: a START TAP (keyboard closed), △ on a stick pad.
  ok(o.some((x) => 'swapVfo' in x), 'closed: a START TAP swaps VFO A/B');
  o = [...press(PAD_BIT.start, 7000), ...m.tick(7000 + SWITCH_HOLD_MS + 10)];
  ok(o.some((x) => 'notice' in x), 'closed: HOLD START still switches the controls');
  ok(!o.some((x) => 'swapVfo' in x), 'closed: HOLD START does not swap VFO A/B');
  // (the hold above switched that pad to buttons — a fresh stick pad for △)
  const m3 = new PadMapper('sticks');
  const p3 = (b: number, t: number) => m3.feed({ id: 's', sticks: true, b }, t);
  p3(0, 0);
  o = p3(PAD_BIT.north, 10);
  ok(o.some((x) => 'swapVfo' in x), 'stick pad: △ (north) swaps VFO A/B');
  p3(0, 20);
  m3.setKeyboardOpen(true);
  o = p3(PAD_BIT.north, 30);
  ok(!o.some((x) => 'swapVfo' in x) && o.some((x) => 'kbButton' in x), 'keyboard open: △ is space, never a swap');
  const mb2 = new PadMapper('buttons');
  const o2 = mb2.feed({ id: 'b', sticks: false, b: PAD_BIT.north }, 0);
  ok(!o2.some((x) => 'swapVfo' in x) && o2.some((x) => 'key' in x && x.key === '+'), 'button pad: north stays zoom in');
}

// ── ★★ 12-11 FINE BY SPEED: the left stick turned SLOWLY = fine taps (the `fine` flag → HwKeyEvent.shift) ──
{
  // degPerFrame at 16 ms frames: 0.6° = 37.5 °/s (slow, below MEDIUM's 60), 5° = 312 °/s (a normal turn)
  const turn = (m: PadMapper, from: number, to: number, degPerFrame: number, t0: number) => {
    const out: PadOut[] = [];
    let clock = t0;
    const s = Math.sign(to - from);
    for (let a = from; s > 0 ? a <= to : a >= to; a += s * degPerFrame) {
      clock += 16;
      out.push(...m.feed({ id: 'f', sticks: true, lx: Math.cos(a * Math.PI / 180), ly: Math.sin(a * Math.PI / 180) }, clock));
    }
    return { out, clock };
  };
  const taps = (o: PadOut[]) => o.filter((x): x is { kind: 'down'; key: string; fine?: true } => 'kind' in x && x.kind === 'down');
  {
    const m = new PadMapper('sticks');
    const slow = taps(turn(m, 0, 90, 0.6, 0).out);
    ok(slow.length >= 1 && slow.every((x) => x.fine === true && x.key === '.'), `a slow quarter turn: fine tune-up taps (${slow.length}, all fine)`);
    const up = turn(new PadMapper('sticks'), 0, 90, 0.6, 0).out.filter((x) => 'kind' in x && x.kind === 'up');
    ok(up.every((x) => 'fine' in x && x.fine === true), 'its key-ups carry fine too (the screen clears kbFine on up)');
    const e = toHwKey({ key: '.', pad: true, shift: true });
    ok(e?.key === 'TuneUp' && e.shift === true, 'a fine tap reaches the screen as TuneUp with shift (SDRScreen kbFineRef)');
  }
  {
    const m = new PadMapper('sticks');
    m.feed({ id: 'f', sticks: true }, 0);
    const fast = taps(turn(m, 0, 90, 5, 100).out);
    ok(fast.length === 3 && fast.every((x) => !x.fine), `a normal quarter turn: three ordinary taps (${fast.length})`);
  }
  {
    const m = new PadMapper('sticks');
    m.setFineSens('off');
    const slow = taps(turn(m, 0, 90, 0.6, 0).out);
    ok(slow.length >= 1 && slow.every((x) => !x.fine), 'OFF: a slow turn steps the step');
  }
  {
    const m = new PadMapper('sticks');
    m.setFineSens('low');                                     // LOW: fine below 30 °/s
    const mid = taps(turn(m, 0, 90, 0.6, 0).out);            // 37.5 °/s
    ok(mid.length >= 1 && mid.every((x) => !x.fine), 'LOW: 37 °/s is not slow enough');
    const m2 = new PadMapper('sticks');
    m2.setFineSens('high');                                   // HIGH: fine below 100 °/s
    const brisk = taps(turn(m2, 0, 90, 1.4, 0).out);         // 87.5 °/s
    ok(brisk.length >= 1 && brisk.every((x) => x.fine === true), 'HIGH: 87 °/s still counts as slow');
  }
  {
    // slow, then speeding up without letting go: fine, then ordinary — and never back and forth
    const m = new PadMapper('sticks');
    const a = turn(m, 0, 60, 0.6, 0);
    const b = turn(m, 61, 300, 5, a.clock);
    const seq = taps([...a.out, ...b.out]).map((x) => (x.fine ? 'f' : 'n')).join('');
    ok(/^f+n+$/.test(seq), `slow then brisk in one turn: fine, then the step, no flicker (${seq})`);
  }
  {
    const m = new PadMapper('buttons');
    const o = m.feed({ id: 'b', sticks: false, b: PAD_BIT.east }, 0);
    ok(o.every((x) => !('fine' in x)), 'a tune BUTTON is never fine (only a turned stick)');
  }
}
console.log(fails ? `test_pad_actions: ${fails} FAILED` : 'test_pad_actions: all ok');
process.exit(fails ? 1 : 0);
