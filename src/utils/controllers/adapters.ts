/**
 * ★★★ THE UNIVERSAL-REMOTE ADAPTERS (beta98, Stuart: "allow all functions to be assigned to all controls"). There is
 * no fixed pairing of control types to functions: ANY physical control drives ANY target, and this decides what that
 * means, with options the learn card shows:
 *
 *              │ button (note, key, pad)          │ knob / fader (abs 0…1)            │ encoder / wheel (rel ±n)
 *   ───────────┼──────────────────────────────────┼───────────────────────────────────┼──────────────────────────────
 *   step       │ up / down one (repeats when held)│ its MOVEMENT is steps (span)      │ n steps, accelerated
 *   level      │ up / down · set a value · toggle │ sets it — pick-up / jump /        │ nudges it (sens), accelerated
 *              │ between two values               │ relative takeover, curve          │
 *   toggle     │ flip · momentary · set on / off  │ a threshold (with hysteresis)     │ clockwise on, anticlockwise off
 *   press      │ press                            │ fires crossing upward             │ fires once per movement
 *   choice     │ next · prev · one given option   │ selects by position               │ next / prev
 *
 * ★ PURE. Tested by scripts/test_controllers.ts.
 */
import type { Target } from './targets';
import { Accel } from './inputs';

export type ButtonMode = 'auto' | 'up' | 'down' | 'set' | 'toggle' | 'momentary' | 'next' | 'prev' | 'press';
export type Takeover = 'pickup' | 'jump' | 'relative';
export type Curve = 'linear' | 'log' | 'exp';

export interface AdapterOpts {
  /** What a BUTTON does (auto: up for step / level, flip for toggle, press for press, next for choice). */
  mode?: ButtonMode;
  /** level 'set' / 'toggle': the value 0…1 (toggle: the first of the two). */
  value?: number;
  /** level 'toggle': the second value (default 0). */
  value2?: number;
  /** choice 'set': the option's label. */
  option?: string;
  /** How a knob takes over a level it does not match (default pickup — never a jump in volume). */
  takeover?: Takeover;
  curve?: Curve;
  /** Multiplier for relative movement (encoder → level, encoder → step). Default 1. */
  sens?: number;
  invert?: boolean;
  /** Event-rate acceleration on encoders (default on for step, off for choice). */
  accel?: boolean;
  /** ★ The rule's SPEED sliders (Stuart 11-28): `sens` is the base (steps per detent), this is how much a fast spin
   *  speeds up, 0…1 (default 1 — the full gearbox; 0 = none). */
  accelAmt?: number;
  /** A slider's recorded range (the wizard's LOWEST / HIGHEST): its raw 0…1 positions. lo > hi = fitted reversed. */
  lo?: number;
  hi?: number;
  /** abs → step: how many steps from one end of the knob to the other. Default 64. */
  span?: number;
}

export type In = { type: 'button'; down: boolean } | { type: 'abs'; v: number } | { type: 'rel'; d: number };

/** Per-binding memory (pick-up, thresholds, carried fractions, acceleration). */
export class AdapterState {
  picked = false;
  lastIn: number | null = null;
  lastSet: number | null = null;
  high = false;
  carry = 0;
  lastIndex = -1;
  accel = new Accel();
  /** A button bound to a repeating action is held: what to repeat (engine.tick). */
  repeat: (() => void) | null = null;
}

const PICK_NEAR = 0.04;

export function applyCurve(v: number, c: Curve | undefined): number {
  const x = Math.max(0, Math.min(1, v));
  return c === 'exp' ? x * x : c === 'log' ? Math.sqrt(x) : x;
}

const clamp01 = (v: number) => Math.max(0, Math.min(1, v));

/** The default button behaviour for a target's kind. */
export function defaultMode(t: Target): ButtonMode {
  switch (t.kind) {
    case 'step': case 'level': return 'up';
    case 'toggle': return 'toggle';
    case 'press': return 'press';
    case 'choice': return 'next';
  }
}

/** Repeating actions while a button is held (a tune / zoom / volume key). */
function repeats(t: Target, mode: ButtonMode): boolean {
  return (t.kind === 'step' || t.kind === 'level') && (mode === 'up' || mode === 'down');
}

/**
 * Drive `t` with one input. `now` ms (acceleration). Returns true if it acted (the learn card's "it did something").
 * The SHARED-DIAL GATE is the engine's job, before this is called.
 */
export function drive(t: Target, ev: In, o: AdapterOpts, st: AdapterState, now: number): boolean {
  // ★ a slider's recorded range: its own LOWEST…HIGHEST is the whole range (a reversed or partial-travel fader)
  if (ev.type === 'abs' && o.lo !== undefined && o.hi !== undefined && Math.abs(o.hi - o.lo) > 0.02) {
    ev = { type: 'abs', v: Math.max(0, Math.min(1, (ev.v - o.lo) / (o.hi - o.lo))) };
  }
  if (ev.type === 'abs' && o.invert) ev = { type: 'abs', v: 1 - ev.v };
  if (ev.type === 'rel' && o.invert) ev = { type: 'rel', d: -ev.d };
  switch (t.kind) {
    case 'step': return driveStep(t, ev, o, st, now);
    case 'level': return driveLevel(t, ev, o, st, now);
    case 'toggle': return driveToggle(t, ev, o, st);
    case 'press': return drivePress(t, ev, o, st);
    case 'choice': return driveChoice(t, ev, o, st);
  }
}

function relSteps(ev: { d: number }, o: AdapterOpts, st: AdapterState, now: number, accelDefault: boolean): number {
  let d = ev.d;
  if (o.accel ?? accelDefault) d = st.accel.feed(d, now, o.accelAmt ?? 1);
  const f = d * (o.sens ?? 1) + st.carry;
  const n = f > 0 ? Math.floor(f) : Math.ceil(f);
  st.carry = f - n;
  return n;
}

function driveStep(t: Target, ev: In, o: AdapterOpts, st: AdapterState, now: number): boolean {
  if (!t.step) return false;
  if (ev.type === 'rel') { const n = relSteps(ev, o, st, now, true); if (n) t.step(n, true); return !!n; }
  if (ev.type === 'abs') {
    if (st.lastIn === null) { st.lastIn = ev.v; return false; }
    const f = (ev.v - st.lastIn) * (o.span ?? 64) + st.carry;
    st.lastIn = ev.v;
    const n = f > 0 ? Math.floor(f) : Math.ceil(f);
    st.carry = f - n;
    if (n) t.step(n, true);
    return !!n;
  }
  const mode = o.mode && o.mode !== 'auto' ? o.mode : 'up';
  if (!ev.down) { st.repeat = null; return false; }
  const n = mode === 'down' || mode === 'prev' ? -1 : 1;
  const f = () => t.step!(n);
  // ★★ BUTTONS PRESSED FAST TUNE FASTER (Sloper's wheel arrives as pad buttons 7 and 9): the press rate is the speed,
  //    through the rule's sensitivity and acceleration sliders — the first press of a turn is always one step.
  const k = o.accel === false ? n * (o.sens ?? 1) : st.accel.feed(n, now, o.accelAmt ?? 1) * (o.sens ?? 1) + st.carry;
  const whole = k > 0 ? Math.floor(k) : Math.ceil(k);
  st.carry = o.accel === false ? 0 : k - whole;
  if (whole) t.step!(whole);
  if (repeats(t, mode === 'prev' ? 'down' : mode === 'next' ? 'up' : mode)) st.repeat = f;
  return true;
}

function driveLevel(t: Target, ev: In, o: AdapterOpts, st: AdapterState, now: number): boolean {
  const cur = t.get?.();
  const set = (v: number) => { const x = clamp01(v); st.lastSet = x; t.set?.(x); };
  if (ev.type === 'rel') {
    if (cur === undefined) {
      if (t.step) { const n = relSteps(ev, o, st, now, true); if (n) t.step(n); return !!n; }
      return false;
    }
    let d = ev.d;
    if (o.accel ?? true) d = st.accel.feed(d, now, o.accelAmt ?? 1);
    set(cur + d * (o.sens ?? 1) / 50);
    return true;
  }
  if (ev.type === 'abs') {
    const v = applyCurve(ev.v, o.curve);
    const mode = o.takeover ?? 'pickup';
    const prev = st.lastIn;
    st.lastIn = v;
    if (mode === 'jump' || cur === undefined) { set(v); return true; }
    if (mode === 'relative') {
      if (prev === null) return false;
      set(cur + (v - prev) * (o.sens ?? 1));
      return true;
    }
    // ★★ PICK-UP (soft takeover): a knob that is not where the value is does nothing until it reaches it — turning a
    //    fader that sat at the top never blasts the volume. Lost again when the value is changed elsewhere (the
    //    screen, another control): the knob must come to it again.
    if (st.picked && st.lastSet !== null && Math.abs(cur - st.lastSet) > PICK_NEAR) st.picked = false;
    if (!st.picked) {
      const crossed = prev !== null && (prev - cur) * (v - cur) <= 0;
      if (Math.abs(v - cur) <= PICK_NEAR || crossed) st.picked = true;
      else return false;
    }
    set(v);
    return true;
  }
  // a button
  if (!ev.down) { st.repeat = null; return false; }
  const mode = o.mode && o.mode !== 'auto' ? o.mode : 'up';
  const per = 1 / Math.max(1, t.detents ?? 20);
  if (mode === 'set') { set(o.value ?? 1); return true; }
  if (mode === 'toggle') {
    const a = o.value ?? 1, b = o.value2 ?? 0;
    set(cur !== undefined && Math.abs(cur - a) < 0.02 ? b : a);
    return true;
  }
  if (mode === 'momentary') { set(o.value ?? 1); return true; }   // the up comes back through driveLevelUp (engine)
  if (cur === undefined) {
    if (t.step) { const n = mode === 'down' ? -1 : 1; const f = () => t.step!(n); f(); st.repeat = f; return true; }
    return false;
  }
  const dir = mode === 'down' || mode === 'prev' ? -1 : 1;
  const f = () => { const c = t.get?.() ?? 0; set(c + dir * per); };
  f();
  st.repeat = f;
  return true;
}

function driveToggle(t: Target, ev: In, o: AdapterOpts, st: AdapterState): boolean {
  const cur = t.get?.();
  const setOn = (on: boolean) => {
    if (t.set) { t.set(on ? 1 : 0); return true; }
    // ★ a toggle that can only be pressed: press only when it is not already that way (or cannot be read)
    if (cur === undefined || (cur >= 0.5) !== on) { t.press?.(); return true; }
    return false;
  };
  if (ev.type === 'abs') {
    // ★ a knob / fader on a toggle: a threshold with hysteresis, so a fader resting at the middle never chatters
    if (!st.high && ev.v > 0.6) { st.high = true; return setOn(true); }
    if (st.high && ev.v < 0.4) { st.high = false; return setOn(false); }
    if (st.lastIn === null) { st.high = ev.v > 0.5; }
    st.lastIn = ev.v;
    return false;
  }
  if (ev.type === 'rel') return ev.d ? setOn(ev.d > 0) : false;
  const mode = o.mode && o.mode !== 'auto' ? o.mode : 'toggle';
  if (mode === 'momentary') return setOn(ev.down);
  if (!ev.down) return false;
  if (mode === 'set') return setOn((o.value ?? 1) >= 0.5);
  if (t.set && cur !== undefined) { t.set(cur >= 0.5 ? 0 : 1); return true; }
  t.press?.();
  return true;
}

function drivePress(t: Target, ev: In, _o: AdapterOpts, st: AdapterState): boolean {
  if (!t.press) return false;
  if (ev.type === 'button') { if (ev.down) { t.press(); return true; } return false; }
  if (ev.type === 'rel') { if (ev.d) { t.press(); return true; } return false; }
  // abs: fires once crossing upward through 0.6, re-arms below 0.4
  if (!st.high && ev.v > 0.6) { st.high = true; if (st.lastIn !== null) { st.lastIn = ev.v; t.press(); return true; } }
  else if (st.high && ev.v < 0.4) st.high = false;
  if (st.lastIn === null) st.high = ev.v > 0.6;
  st.lastIn = ev.v;
  return false;
}

function driveChoice(t: Target, ev: In, o: AdapterOpts, st: AdapterState): boolean {
  const opts = t.options?.() ?? [];
  const n = opts.length;
  if (!n || !t.set) return false;
  const cur = t.get?.() ?? -1;
  const pick = (i: number) => { if (i === cur) return false; t.set!(i); st.lastIndex = i; return true; };
  if (ev.type === 'abs') {
    // ★ a fader on a list selects by position — each option a band of the travel
    const i = Math.min(n - 1, Math.floor(ev.v * n));
    if (i === st.lastIndex) return false;
    st.lastIndex = i;
    return pick(i);
  }
  if (ev.type === 'rel') {
    // ★ one option per detent, clamped at the ends (no accel unless asked: a mode list is short)
    const f = (o.accel ? st.accel.feed(ev.d, Date.now(), o.accelAmt ?? 1) : ev.d) * (o.sens ?? 1) + st.carry;
    const k = f > 0 ? Math.floor(f) : Math.ceil(f);
    st.carry = f - k;
    if (!k) return false;
    return pick(Math.max(0, Math.min(n - 1, (cur < 0 ? 0 : cur) + k)));
  }
  if (!ev.down) return false;
  const mode = o.mode && o.mode !== 'auto' ? o.mode : 'next';
  if (mode === 'set') {
    const i = o.option !== undefined ? opts.findIndex((x) => x.toLowerCase() === String(o.option).toLowerCase()) : Math.round(o.value ?? 0);
    return i >= 0 && i < n ? pick(i) || true : false;
  }
  // buttons wrap round, as the mode key does
  const dir = mode === 'prev' || mode === 'down' ? -1 : 1;
  return pick(((cur < 0 ? (dir > 0 ? -1 : 0) : cur) + dir + n) % n);
}

/** A level 'momentary' button let go: back to value2 (default 0). */
export function releaseMomentary(t: Target, o: AdapterOpts, st: AdapterState) {
  if (t.kind === 'level' && o.mode === 'momentary') { const v = o.value2 ?? 0; st.lastSet = v; t.set?.(v); }
}
