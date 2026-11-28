/**
 * ★★★ PHYSICAL CONTROLS → ONE INPUT SHAPE (beta98). Every input kind the learn card takes — a MIDI note, a MIDI CC (a
 * knob, a fader, a relative encoder in any of the common styles), pitch bend (many jog wheels), a game controller's
 * button or axis, an HID joystick's X / Y (Sloper's controller enumerates as Keyboard / Mouse / Joystick and turns X / Y
 * with its wheel), a keyboard key, a TV remote's key — is reduced here to one of three:
 *
 *   button   down / up                                   (a note, a key, a pad button, a CC used as a button)
 *   abs      a position 0…1                              (a knob, a fader, pitch bend, a joystick axis held)
 *   rel      a signed movement in detents                (an endless encoder, a jog wheel, an axis as a wheel)
 *
 * A CC's VALUE does not say which of those it is — an absolute knob and a two's-complement encoder both send CC 16 —
 * so the raw message is kept (ccRaw) and the BINDING's `enc` decodes it (decodeCC). Learn guesses `enc` from what the
 * control sent (guessEncoding).
 *
 * ★ PURE. Tested by scripts/test_controllers.ts.
 */

// ── MIDI messages ──────────────────────────────────────────────────────────────────────────────────────────────────

export type MidiMsg =
  | { type: 'note'; ch: number; num: number; vel: number; on: boolean }
  | { type: 'cc'; ch: number; num: number; value: number }
  | { type: 'pb'; ch: number; value: number }          // pitch bend, 0…16383 (8192 = centre)
  | { type: 'pc'; ch: number; num: number }            // program change: a button on many pads
  | { type: 'at'; ch: number; value: number }          // channel pressure
  | { type: 'sysex'; data: number[] };

/** One MIDI message (a Web MIDI MIDIMessageEvent.data, or what CoreMIDI / android.media.midi deliver — one message
 *  per call; running status already resolved by every one of those APIs). null = not something a control sends. */
export function parseMidi(d: ArrayLike<number>): MidiMsg | null {
  if (!d || d.length < 1) return null;
  const s = d[0] & 0xff;
  if (s === 0xf0) return { type: 'sysex', data: Array.from(d as ArrayLike<number>) };
  if (s < 0x80 || s >= 0xf0) return null;              // data byte without status, or realtime / system common
  const hi = s & 0xf0, ch = s & 0x0f;
  const a = (d[1] ?? 0) & 0x7f, b = (d[2] ?? 0) & 0x7f;
  switch (hi) {
    case 0x90: return { type: 'note', ch, num: a, vel: b, on: b > 0 };   // ★ Note On velocity 0 IS a Note Off
    case 0x80: return { type: 'note', ch, num: a, vel: b, on: false };
    case 0xb0: return { type: 'cc', ch, num: a, value: b };
    case 0xe0: return { type: 'pb', ch, value: a | (b << 7) };
    case 0xc0: return { type: 'pc', ch, num: a };
    case 0xd0: return { type: 'at', ch, value: a };
    default: return null;                                // poly aftertouch — not a control
  }
}

/** The control's KEY — what a binding stores. Channels are 1-based in the key (as every MIDI monitor prints them). */
export function midiKey(m: MidiMsg): string | null {
  switch (m.type) {
    case 'note': return `note:${m.ch + 1}:${m.num}`;
    case 'cc': return `cc:${m.ch + 1}:${m.num}`;
    case 'pb': return `pb:${m.ch + 1}`;
    case 'pc': return `pc:${m.ch + 1}:${m.num}`;
    case 'at': return `at:${m.ch + 1}`;
    default: return null;
  }
}

// ── Relative encoders ──────────────────────────────────────────────────────────────────────────────────────────────

/**
 * How a CC's value is read.
 *   abs       an absolute 7-bit knob / fader (0…127)
 *   twos      two's complement: 1…63 = +1…+63, 127…65 = −1…−63 (0x01 / 0x7F) — Behringer "Relative 1", Mackie V-Pots
 *             in some modes, most DJ jog wheels
 *   offset64  binary offset: 65 = +1, 63 = −1 (0x41 / 0x3F) — "Relative 2", Akai, Arturia, many NI
 *   signbit   sign-magnitude: 1…63 = +n, 65…127 = −(v−64) (0x01 / 0x41) — "Relative 3", Mackie Control V-Pots
 *   incdec    two controls: one CC says +1, the other −1 (binding.src2) — EVERY arrival is a step, whatever its value
 *   pulse     one CC that means one direction only (SDR Console's "Tune ▲" on its own CC, Sloper's Teensy): every
 *             arrival is a step; the rule's `invert` makes it the ▼ one
 *   button    a CC used as a button: > 63 down, ≤ 63 up (a pad that sends CC 127 / 0)
 */
export type CcEncoding = 'abs' | 'twos' | 'offset64' | 'signbit' | 'incdec' | 'pulse' | 'button';
export const CC_ENCODINGS: CcEncoding[] = ['abs', 'twos', 'offset64', 'signbit', 'incdec', 'pulse', 'button'];

export function relDelta(value: number, enc: 'twos' | 'offset64' | 'signbit'): number {
  const v = value & 0x7f;
  switch (enc) {
    case 'twos': return v === 0 ? 0 : v < 64 ? v : v - 128;
    case 'offset64': return v - 64;
    case 'signbit': return (v & 0x3f) * (v & 0x40 ? -1 : 1);
  }
}

/**
 * ★ LEARN GUESSES THE ENCODING from what the control sent while it was moved (the values in order). An absolute knob
 * sweeps through many values and holds the last; an encoder repeats a few values clustered at its "+1" and "−1".
 *   {1, 127} (and small / large)           → twos
 *   {63, 65} (all near 64)                  → offset64
 *   {1, 65} (small and just over 64)        → signbit
 *   only 127 and 0, alternating             → button
 *   anything else that moves                → abs
 * With only one direction seen the guess can be ambiguous (an encoder turned one way sends only 1s: twos AND signbit);
 * twos is the commoner, and the card lets the user change it.
 */
export function guessEncoding(values: number[]): CcEncoding {
  const v = values.map((x) => x & 0x7f);
  if (!v.length) return 'abs';
  const set = new Set(v);
  if ([...set].every((x) => x === 0 || x === 127) && set.size <= 2 && v.length >= 1) {
    // ★ a pad: 127 then 0 — an absolute knob never jumps 0 ↔ 127 with nothing between
    if (set.has(127) && (set.has(0) || v.length <= 2)) return 'button';
  }
  // ★ one CC that only ever repeats one value that is not an encoder's ±1 (127 / 64 / 100…): a one-direction pulse —
  //   SDR Console's "Tune ▲" style, Sloper's Teensy (an encoder turned one way sends 1 / 65 / 63 repeatedly instead)
  if (set.size === 1 && v.length >= 2 && ![1, 63, 65].includes(v[0])) return 'pulse';
  const near64 = v.every((x) => x >= 48 && x <= 80 && x !== 64);
  const small = (x: number) => x >= 1 && x <= 15;
  const large = (x: number) => x >= 113 && x <= 127;
  const over64 = (x: number) => x >= 65 && x <= 79;
  // An encoder repeats: few distinct values relative to the count.
  const repeats = v.length >= 3 && set.size <= Math.max(3, Math.ceil(v.length / 3));
  if (near64 && repeats) return 'offset64';
  if (v.every((x) => small(x) || large(x)) && (repeats || v.length <= 2)) return 'twos';
  if (v.every((x) => small(x) || over64(x)) && (repeats || v.length <= 2)) return 'signbit';
  return 'abs';
}

// ── Acceleration ───────────────────────────────────────────────────────────────────────────────────────────────────

/**
 * ★ A FAST SPIN TUNES FASTER, LIKE A FLICK OF THE DRUM. From the event rate: detents arriving close together are
 * multiplied. Smoothed (fast to speed up, slower to calm down) so one late message in a fast spin does not drop a
 * whole gear, and a pause resets it at once — the first detent of a new turn is always ONE step (landing on a station
 * is never overshot). Encoders that already send bigger numbers when turned fast (v = 3) keep that, times the gear.
 */
export class Accel {
  private last = -1e9;
  private rate = 0;          // smoothed detents per second
  constructor(private maxGear = 10) {}
  /** `amount` 0…1 — the rule's ACCELERATION slider: 0 = none (every detent one step), 1 = the full gearbox. */
  feed(d: number, t: number, amount = 1): number {
    if (!d) return 0;
    const dt = t - this.last;
    this.last = t;
    if (dt > 250) { this.rate = 0; return d; }                  // ★ a pause: one detent is one step
    const inst = Math.abs(d) * 1000 / Math.max(2, dt);
    this.rate += (inst - this.rate) * (inst > this.rate ? 0.5 : 0.25);
    const g = 1 + (gearFor(this.rate, this.maxGear) - 1) * Math.max(0, Math.min(1, amount));
    return Math.round(d * g) || Math.sign(d);
  }
  reset() { this.last = -1e9; this.rate = 0; }
}
/** Detents per second → multiplier: slow (< 12/s) 1×, a steady turn (~30/s) 2×, a spin (~60/s) 4×, a flick 8–10×. */
export function gearFor(rate: number, maxGear = 10): number {
  if (rate < 12) return 1;
  if (rate < 25) return 1.5;
  if (rate < 40) return 2;
  if (rate < 60) return 3;
  if (rate < 90) return 5;
  if (rate < 140) return 7;
  return maxGear;
}

// ── Joystick / HID axes as a tuning knob ────────────────────────────────────────────────────────────────────────────

/**
 * ★★ A JOYSTICK AXIS AS A KNOB (beta98; Sloper's controller is an HID Keyboard / Mouse / Joystick and its wheel moves
 * X / Y). The deliberate stick-ROTATE gesture (gamepadNav Jog) stays the default for a real pad; this is learnt, per
 * axis, in the Controllers card. Four ways an axis can carry a wheel:
 *
 *   position   the axis HOLDS where the wheel left it (an absolute pot, or an endless wheel reported as a position that
 *              wraps): movement = the change in position, wrap-around (−1 → +1) unfolded. → rel detents.
 *   velocity   a sprung axis: deflection is a RATE (a joystick pushed and held tunes steadily, further = faster), with
 *              a dead zone.
 *   delta      the axis reports MOVEMENT and falls back to 0 (a wheel / mouse-like HID report as a joystick axis): each
 *              non-zero reading is that much movement. Both X and Y can be bound as a pair: the wheel's two quadrature
 *              axes summed (pairSign says which way Y counts).
 *   pair       X and Y trace a circle as the wheel turns (a quadrature-style pair, or the stick rotated): the ANGLE's
 *              change is the movement, as the jog wheel does.
 *
 * Output is detents (signed), to go through the same adapters as an encoder (acceleration included).
 */
export type AxisMode = 'position' | 'velocity' | 'delta' | 'pair';
export const AXIS_MODES: AxisMode[] = ['position', 'velocity', 'delta', 'pair'];

export interface AxisKnobOpts {
  mode: AxisMode;
  /** Axis units (0…2 span) per detent. position default 0.04 (50 detents end to end); delta default 0.02. */
  per?: number;
  /** velocity / pair: the dead zone (0…1). Default 0.15. */
  dead?: number;
  /** velocity: detents per second at full deflection. Default 25. */
  maxRate?: number;
  /** pair: degrees per detent. Default 20. */
  degPer?: number;
  /** delta pair: −1 when the second axis counts the other way. */
  pairSign?: number;
}

export class AxisKnob {
  private last: number | null = null;
  private acc = 0;
  private lastT = -1;
  private lastAng: number | null = null;
  constructor(public o: AxisKnobOpts) {}
  reset() { this.last = null; this.acc = 0; this.lastT = -1; this.lastAng = null; }

  /** One frame. x (and y for pair / a delta pair): −1…1. t ms. Returns whole detents (the rest is carried). */
  feed(x: number, t: number, y = 0): number {
    const o = this.o;
    const dead = o.dead ?? 0.15;
    let move = 0;
    switch (o.mode) {
      case 'position': {
        if (this.last === null) { this.last = x; return 0; }
        let dx = x - this.last;
        // ★ An endless wheel reported as a wrapping position: a jump of more than one full half-span is the wrap.
        if (dx > 1) dx -= 2; else if (dx < -1) dx += 2;
        this.last = x;
        move = dx / (o.per ?? 0.04);
        break;
      }
      case 'velocity': {
        const dt = this.lastT < 0 ? 0 : Math.min(100, t - this.lastT);
        this.lastT = t;
        const a = Math.abs(x);
        if (a <= dead) { this.acc = 0; return 0; }
        const k = (a - dead) / (1 - dead);
        move = Math.sign(x) * k * k * (o.maxRate ?? 25) * dt / 1000;   // ★ squared: fine near the centre
        break;
      }
      case 'delta': {
        const s = x + (o.pairSign ?? 1) * y;
        if (Math.abs(s) < 0.01) return this.take(0);
        move = s / (o.per ?? 0.02);
        break;
      }
      case 'pair': {
        if (Math.hypot(x, y) < Math.max(dead, 0.3)) { this.lastAng = null; return this.take(0); }
        const ang = Math.atan2(y, x) * 180 / Math.PI;
        if (this.lastAng === null) { this.lastAng = ang; return 0; }
        let da = ang - this.lastAng;
        if (da > 180) da -= 360; else if (da < -180) da += 360;
        this.lastAng = ang;
        // ★ y is DOWN (the Gamepad API): a clockwise turn is a positive angle change.
        move = da / (o.degPer ?? 20);
        break;
      }
    }
    return this.take(move);
  }
  private take(move: number): number {
    this.acc += move;
    // ★ a hair of tolerance: 0.3 / 0.1 is 2.9999… in floating point, and must count as 3
    const n = this.acc > 0 ? Math.floor(this.acc + 1e-9) : Math.ceil(this.acc - 1e-9);
    this.acc -= n;
    return n;
  }
}

/**
 * ★ LEARN GUESSES HOW AN AXIS CARRIES ITS WHEEL from a few hundred ms of frames while the user turns it:
 *   two axes both swinging, out of step         → pair
 *   values that keep returning to ~0 between    → delta (a movement report) — or velocity if they stay out for long
 *   a value that moves and holds                → position
 * `xs` / `ys`: the frames of the axis (and its partner).
 */
export function guessAxisMode(xs: number[], ys?: number[]): AxisMode {
  const span = (a: number[]) => (a.length ? Math.max(...a) - Math.min(...a) : 0);
  const sx = span(xs), sy = ys ? span(ys) : 0;
  if (ys && sx > 0.8 && sy > 0.8) {
    // ★ both swing widely: a circle (pair), unless the two move together (one wheel on two quadrature axes = delta pair)
    const zeroish = (a: number[]) => a.filter((v) => Math.abs(v) < 0.05).length / a.length;
    if (zeroish(xs) < 0.3 && zeroish(ys) < 0.3) return 'pair';
  }
  const back = xs.filter((v) => Math.abs(v) < 0.05).length / Math.max(1, xs.length);
  const out = xs.filter((v) => Math.abs(v) >= 0.05);
  if (back > 0.3 && out.length) {
    // long runs away from zero = a sprung stick held over (velocity); short blips = a movement report (delta)
    let run = 0, maxRun = 0;
    for (const v of xs) { run = Math.abs(v) >= 0.05 ? run + 1 : 0; maxRun = Math.max(maxRun, run); }
    return maxRun > 12 ? 'velocity' : 'delta';
  }
  return 'position';
}
