/**
 * ★★★ "MAP MIDI CONTROLS TO VIBESDR" — the learn wizard, the controls list and the rules, as plain logic (beta98,
 * Stuart 11-28). The web card (web/client/src/controllers.ts) and the app's card draw THIS; neither decides anything.
 *
 * THE WIZARD (Stuart's wording, both flows):
 *   A) default — buttons, encoders, one-direction moves:
 *      1 "Move a control or press a button on your device."  2 what it detected, in plain words ("Fader CC 3 moved up",
 *      "Button 5 pressed", "Encoder CC 2 turned right", "X axis +")  3 "Assign this to a VibeSDR action" (a searchable
 *      list by category: "Noise reduction: increase")  4 "Success: control mapped."  5 "Map the other direction" — the
 *      fader down → "Noise reduction: decrease", so a fader or encoder can be two step actions.
 *   B) with a TYPE first — Button · Encoder / wheel · Slider / knob · Joystick axis:
 *      slider: "Move the slider to its LOWEST position" → "Now move it to its HIGHEST position" (the range — a reversed
 *      or partial-travel fader is fitted) → "Choose the VibeSDR slider control to map" (continuous targets only) →
 *      "Done: the slider now drives … across its range." (with pick-up).
 *      encoder: "Turn it RIGHT" → "Now turn it LEFT" (its relative style — two's complement, offset 64, sign bit — or
 *      separate up / down CCs) → pick → done.
 *
 * THE RULES — every mapping is a plain IF … THEN … (WHEN …) line (ruleText): "IF Fader CC 3 moves up THEN Noise
 * reduction: increase", "IF Button 5 is pressed THEN Mode: USB", "IF Slider CC 7 moves THEN Squelch (whole range)",
 * "… WHEN SHIFT is held".
 *
 * THE CONTROLS LIST (Inventory) — every control the device has shown, as it is touched (or filled from a preset),
 * named readably, with its TYPE (button · up/down pair · encoder · slider · axis), a live light, and what it drives.
 * A wheel's two CCs are ONE row with ▲ / ▼.
 *
 * ★ PURE. Tested by scripts/test_controllers.ts.
 */
import type { Target, TargetRegistry } from './targets';
import { guessEncoding, guessAxisMode, relDelta, type CcEncoding, type AxisMode } from './inputs';
import { srcLabel, type Binding, type Captured, type CtlEngine, type DeviceProfile } from './engine';

export type CtlType = 'button' | 'updown' | 'encoder' | 'slider' | 'axis';
export const TYPE_WORDS: Record<CtlType, string> = {
  button: 'Button', updown: 'Encoder (separate up / down)', encoder: 'Encoder / wheel', slider: 'Slider / knob', axis: 'Joystick axis',
};

// ── What was detected ──────────────────────────────────────────────────────────────────────────────────────────────

export interface Detected {
  dev: string;
  src: string;
  src2?: string;
  type: CtlType;
  enc?: Binding['enc'];
  /** one-direction movement (flow A on a fader / encoder / axis): +1 up / right, −1 down / left */
  dir?: 1 | -1;
  lo?: number; hi?: number;
  words: string;
}

/** ★ What the user will read: the control by its kind, as the wizard and the list name it. */
export function controlName(src: string, type?: CtlType, src2?: string): string {
  const p = src.split(':');
  const ch = p[1] && p[0] !== 'btn' && p[0] !== 'key' && p[0] !== 'axis' && p[0] !== 'axes' && p[1] !== '1' ? ` · ch ${p[1]}` : '';
  const pair = src2 ? `${srcNum(src)}/${srcNum(src2)}` : srcNum(src);
  switch (p[0]) {
    case 'cc':
      if (type === 'updown') return `Wheel (CC ${pair})${ch}`;
      if (type === 'encoder') return `Encoder CC ${pair}${ch}`;
      if (type === 'slider') return `Fader CC ${pair}${ch}`;
      if (type === 'button') return `Button CC ${pair}${ch}`;
      return `CC ${pair}${ch}`;
    case 'note': return type === 'updown' ? `Wheel (Note ${pair})${ch}` : `Button (Note ${pair})${ch}`;
    case 'btn': return type === 'updown' && src2 ? `Buttons ${p[1]}/${src2.split(':')[1]}` : `Button ${p[1]}`;
    default: return srcLabel(src);
  }
}
function srcNum(s: string): string { const p = s.split(':'); return p[p.length - 1]; }

// ── The wizard ─────────────────────────────────────────────────────────────────────────────────────────────────────

export type WizStep = 'type' | 'move' | 'press' | 'right' | 'left' | 'low' | 'high' | 'axis' | 'assign' | 'done';

export const STEP_WORDS: Record<WizStep, string> = {
  type: 'Type of control',
  move: 'Move a control or press a button on your device.',
  press: 'Press the button.',
  right: 'Turn it to the RIGHT (clockwise) a few clicks.',
  left: 'Now turn it to the LEFT (anticlockwise) a few clicks.',
  low: 'Move the slider to its LOWEST position.',
  high: 'Now move it to its HIGHEST position.',
  axis: 'Turn the wheel or move the stick.',
  assign: 'Assign this to a VibeSDR action',
  done: 'Success: control mapped.',
};

/** One entry in the assign list — a target with what a press / a movement of THIS control does to it. */
export interface Action {
  target: string;
  label: string;
  category: string;
  mode?: Binding['mode'];
  option?: string;
  value?: number;
  /** a rel one-direction input on a step target turns the other way (▼) */
  invert?: boolean;
}

interface Burst { dev: string; src: string; kind: 'midi' | 'button' | 'axes'; values: number[]; first: number; last: number;
                  type?: string; others: string[]; axes?: number[][] }

const QUIET_MS = 350, QUIET_SLIDER_MS = 600;

export class LearnWizard {
  step: WizStep = 'move';
  type: CtlType | null = null;
  detected: Detected | null = null;
  rule: Binding | null = null;
  /** The right turn (encoder flow) / the lowest position (slider flow), while the second half is awaited. */
  private first: Burst | null = null;
  private burst: Burst | null = null;
  private rest = new Map<string, number[]>();
  /** Told on every change of step (the card redraws). */
  onChange: (() => void) | null = null;

  constructor(private engine: CtlEngine, private registry: TargetRegistry) {}

  get active(): boolean { return this.engine.capture !== null; }

  /** Start: with no type, flow A ("Move a control…"); with one, flow B. `known` = a row tapped in the controls list. */
  begin(type: CtlType | null = null, known?: Detected) {
    this.type = type; this.detected = null; this.rule = null; this.first = null; this.burst = null; this.rest.clear();
    if (known) { this.detected = known; this.setStep('assign'); this.engine.capture = null; return; }
    this.engine.capture = (c) => this.feed(c);
    this.engine.captureTick = (now) => this.tick(now);
    this.setStep(type === null ? 'move' : type === 'button' ? 'press' : type === 'encoder' || type === 'updown' ? 'right'
      : type === 'slider' ? 'low' : 'axis');
  }
  /** The TYPE step (flow B), before begin(type). */
  chooseType() { this.cancel(); this.setStep('type'); }
  cancel() { this.engine.capture = null; this.first = null; this.burst = null; this.detected = null; this.setStep('move'); }
  private setStep(s: WizStep) { this.step = s; this.onChange?.(); }

  /** The words for the current step (with the detected control where there is one). */
  words(): string {
    if (this.step === 'assign' && this.detected?.type === 'slider' && this.detected.dir === undefined) return 'Choose the VibeSDR slider control to map';
    if (this.step === 'done' && this.rule && this.detected?.type === 'slider' && !this.rule.dir) {
      const t = this.registry.known(this.rule.target);
      return `Done: the slider now drives ${t?.label ?? this.rule.target} across its range.`;
    }
    return STEP_WORDS[this.step];
  }

  private feed(c: Captured) {
    const listening = ['move', 'press', 'right', 'left', 'low', 'high', 'axis'].includes(this.step);
    if (!listening) return;
    if (c.kind === 'axes') { this.feedAxes(c.dev, c.axes, c.t); return; }
    if (c.kind === 'button' && !c.down) return;
    if (c.kind === 'midi' && c.msg.type === 'note' && !c.msg.on) return;
    const value = c.kind === 'midi' ? ('value' in c.msg ? c.msg.value : c.msg.type === 'note' ? c.msg.vel : 0) : 1;
    const b = this.burst;
    if (b && b.dev === c.dev && b.src === c.src) { b.values.push(value); b.last = c.t; return; }
    if (b) { if (b.dev === c.dev && !b.others.includes(c.src)) b.others.push(c.src); b.last = c.t; return; }
    this.burst = { dev: c.dev, src: c.src, kind: c.kind === 'midi' ? 'midi' : 'button', values: [value], first: c.t, last: c.t,
                   type: c.kind === 'midi' ? c.msg.type : 'button', others: [] };
    // ★ a button is a button at once — no need to wait
    if (c.kind === 'button' || (c.kind === 'midi' && (c.msg.type === 'note' || c.msg.type === 'pc'))) {
      if (this.step === 'move' || this.step === 'press') { this.settle(); return; }
    }
  }

  private feedAxes(dev: string, axes: number[], t: number) {
    if (!this.rest.has(dev)) { this.rest.set(dev, axes.slice()); return; }
    const rest = this.rest.get(dev)!;
    const b = this.burst;
    if (!b) {
      let best = -1, far = 0.25;
      axes.forEach((v, i) => { const d = Math.abs(v - (rest[i] ?? 0)); if (d > far) { far = d; best = i; } });
      if (best < 0) return;
      this.burst = { dev, src: `axis:${best}`, kind: 'axes', values: [], first: t, last: t, others: [], axes: axes.map(() => []) };
    }
    const bb = this.burst!;
    if (bb.kind !== 'axes' || bb.dev !== dev) return;
    axes.forEach((v, i) => bb.axes![i]?.push(v));
    const i = +bb.src.split(':')[1];
    bb.values.push(axes[i] ?? 0);
    // ★ an axis is "moving" while it is away from rest or still changing
    const prev = bb.axes![i].length > 1 ? bb.axes![i][bb.axes![i].length - 2] : rest[i] ?? 0;
    if (Math.abs((axes[i] ?? 0) - prev) > 0.004 || Math.abs((axes[i] ?? 0) - (rest[i] ?? 0)) > 0.1) bb.last = t;
  }

  /** Call every ~50 ms while active: a burst that has gone quiet is settled. */
  tick(now: number) {
    const b = this.burst;
    if (!b) return;
    const quiet = this.step === 'low' || this.step === 'high' ? QUIET_SLIDER_MS : QUIET_MS;
    if (now - b.last >= quiet) this.settle();
  }

  private settle() {
    const b = this.burst!;
    this.burst = null;
    switch (this.step) {
      case 'move': case 'press': this.detect(b, this.step === 'press'); return;
      case 'right': this.first = b; this.setStep('left'); return;
      case 'left': this.encoderFrom(this.first!, b); return;
      case 'low': this.first = b; this.setStep('high'); return;
      case 'high': this.sliderFrom(this.first!, b); return;
      case 'axis': this.axisFrom(b); return;
    }
  }

  /** Flow A: one movement or press → what it was, and which way. */
  private detect(b: Burst, buttonOnly: boolean) {
    const name = (type: CtlType, src = b.src, src2?: string) => controlName(src, type, src2);
    if (b.kind === 'button' || b.type === 'note' || b.type === 'pc') {
      this.found({ dev: b.dev, src: b.src, type: 'button', words: `${name('button')} pressed` });
      return;
    }
    if (b.kind === 'axes') {
      const v = b.values;
      const i = +b.src.split(':')[1];
      const rest = this.rest.get(b.dev)?.[i] ?? 0;
      const peak = v.reduce((a, x) => (Math.abs(x - rest) > Math.abs(a - rest) ? x : a), rest);
      const dir: 1 | -1 = peak >= rest ? 1 : -1;
      const mode = guessAxisMode(v);
      this.found({ dev: b.dev, src: b.src, type: 'axis', enc: mode === 'position' ? 'abs' : mode, dir,
                   words: `${srcLabel(b.src).replace('Axis ', '')} axis ${dir > 0 ? '+' : '−'}` });
      return;
    }
    if (b.type === 'pb' || b.type === 'at') {
      const dir: 1 | -1 = b.values[b.values.length - 1] >= b.values[0] ? 1 : -1;
      this.found({ dev: b.dev, src: b.src, type: 'slider', enc: 'abs', dir, words: `${srcLabel(b.src)} moved ${dir > 0 ? 'up' : 'down'}` });
      return;
    }
    // a CC
    const enc = guessEncoding(b.values);
    if (enc === 'button' || buttonOnly) { this.found({ dev: b.dev, src: b.src, type: 'button', enc: 'button', words: `${name('button')} pressed` }); return; }
    if (enc === 'pulse') {
      this.found({ dev: b.dev, src: b.src, type: 'updown', enc: 'pulse', dir: 1, words: `${srcLabel(b.src)} + (one step each time it sends)` });
      return;
    }
    if (enc === 'twos' || enc === 'offset64' || enc === 'signbit') {
      const sum = b.values.reduce((a, x) => a + relDelta(x, enc), 0);
      const dir: 1 | -1 = sum >= 0 ? 1 : -1;
      this.found({ dev: b.dev, src: b.src, type: 'encoder', enc, dir, words: `${name('encoder')} turned ${dir > 0 ? 'right' : 'left'}` });
      return;
    }
    const dir: 1 | -1 = b.values[b.values.length - 1] >= b.values[0] ? 1 : -1;
    this.found({ dev: b.dev, src: b.src, type: 'slider', enc: 'abs', dir, words: `${name('slider')} moved ${dir > 0 ? 'up' : 'down'}` });
  }

  /** Flow B, encoder: right then left → its style. */
  private encoderFrom(r: Burst, l: Burst) {
    const dev = r.dev;
    if (r.src !== l.src) {
      // ★★ separate up / down controls (Sloper's Teensy: CC 35 ▲, CC 36 ▼; his pad buttons 9 / 7)
      const type: CtlType = 'updown';
      this.found({ dev, src: r.src, src2: l.src, type, enc: r.kind === 'button' ? undefined : 'incdec',
                   words: `${controlName(r.src, type, l.src)}: ${shortSrc(r.src)} right, ${shortSrc(l.src)} left` });
      return;
    }
    if (r.kind === 'axes') { this.axisFrom({ ...r, values: [...r.values, ...l.values], axes: r.axes!.map((a, i) => [...a, ...(l.axes?.[i] ?? [])]) }); return; }
    // one CC both ways: the style whose right is positive and left negative
    // ★ more than one style can read right as + and left as − (1 / 65 is sign-bit, but two's complement reads 65 as −63):
    //   the one with the SMALLEST steps is the real one — an encoder's click is ±1, not ±63
    let pick: 'twos' | 'offset64' | 'signbit' | null = null, best = Infinity;
    if (guessEncoding([...r.values, ...l.values]) !== 'abs' || r.values.concat(l.values).every((x) => x < 16 || x > 48))
      for (const enc of ['twos', 'offset64', 'signbit'] as const) {
        const dr = r.values.map((x) => relDelta(x, enc)), dl = l.values.map((x) => relDelta(x, enc));
        if (!(dr.every((x) => x > 0) && dl.every((x) => x < 0))) continue;
        const size = [...dr, ...dl].reduce((a, x) => a + Math.abs(x), 0);
        if (size < best) { best = size; pick = enc; }
      }
    if (pick) {
      this.found({ dev, src: r.src, type: 'encoder', enc: pick, words: `${controlName(r.src, 'encoder')} (${ENC_WORDS[pick]})` });
      return;
    }
    // an absolute knob turned both ways — its movement can still step (abs → step) or set a level
    this.found({ dev, src: r.src, type: 'slider', enc: 'abs', words: `${controlName(r.src, 'slider')} (absolute knob)` });
  }

  /** Flow B, slider: lowest then highest → the range. */
  private sliderFrom(lo: Burst, hi: Burst) {
    const norm = (b: Burst) => {
      const v = b.values[b.values.length - 1] ?? 0;
      return b.kind === 'axes' ? (v + 1) / 2 : b.type === 'pb' ? v / 16383 : v / 127;
    };
    if (lo.src !== hi.src) { this.first = null; this.setStep('low'); return; }   // ★ two different controls: start again
    const a = norm(lo), z = norm(hi);
    this.found({ dev: lo.dev, src: lo.src, type: 'slider', enc: 'abs', lo: +a.toFixed(4), hi: +z.toFixed(4),
                 words: `${lo.kind === 'axes' ? srcLabel(lo.src) : controlName(lo.src, 'slider')}: ${Math.round(a * 100)}% → ${Math.round(z * 100)}%${a > z ? ' (reversed)' : ''}` });
  }

  /** Flow B, axis: the frames → how it carries the wheel (Sloper's X / Y as a pair). */
  private axisFrom(b: Burst) {
    const i = +b.src.split(':')[1];
    const fr = b.axes ?? [];
    const span = (a: number[]) => (a.length ? Math.max(...a) - Math.min(...a) : 0);
    let j = -1, best = 0.6;
    fr.forEach((a, k) => { if (k !== i && span(a) > best) { best = span(a); j = k; } });
    const mode: AxisMode = guessAxisMode(fr[i] ?? b.values, j >= 0 ? fr[j] : undefined);
    if (j >= 0 && (mode === 'pair' || mode === 'delta')) {
      const [a, z] = i < j ? [i, j] : [j, i];
      this.found({ dev: b.dev, src: `axes:${a},${z}`, type: 'axis', enc: mode, words: `${srcLabel(`axes:${a},${z}`)} (${AXIS_WORDS[mode]})` });
      return;
    }
    const m = mode === 'pair' ? 'position' : mode;
    this.found({ dev: b.dev, src: `axis:${i}`, type: 'axis', enc: m, words: `${srcLabel(`axis:${i}`)} (${AXIS_WORDS[m]})` });
  }

  private found(d: Detected) {
    this.detected = d;
    this.engine.capture = null;
    this.engine.inventory.learnt(d);
    this.setStep('assign');
  }

  /** The assign list for what was detected, by category, searchable. */
  actions(q = ''): [string, Action[]][] {
    const d = this.detected;
    if (!d) return [];
    return groupActions(actionsFor(d, this.registry.search(q)));
  }

  /** Step 4: the rule is made. */
  assign(a: Action, when?: string) {
    const d = this.detected;
    if (!d) return;
    const b: Binding = { src: d.src, target: a.target };
    if (d.src2) b.src2 = d.src2;
    if (d.enc) b.enc = d.enc;
    if (d.dir && d.enc !== 'pulse' && !(d.type === 'encoder' && d.dir === undefined)) b.dir = d.dir;
    if (d.enc === 'pulse') delete b.dir;
    if (d.lo !== undefined) { b.lo = d.lo; b.hi = d.hi; }
    if (a.mode) b.mode = a.mode;
    if (a.option !== undefined) b.option = a.option;
    if (a.value !== undefined) b.value = a.value;
    if (a.invert) b.invert = true;
    if (when) b.when = when;
    // ★ pad buttons that are an up / down pair (9 / 7): two button rules — the pair stays one row in the list
    if (d.type === 'updown' && d.src.startsWith('btn:') && d.src2) {
      const up: Binding = { src: d.src, target: a.target, mode: 'up' }, dn: Binding = { src: d.src2, target: a.target, mode: 'down' };
      if (when) { up.when = when; dn.when = when; }
      this.engine.setBinding(d.dev, up); this.engine.setBinding(d.dev, dn);
      this.rule = up;
    } else {
      this.engine.setBinding(d.dev, b);
      this.rule = b;
    }
    this.setStep('done');
  }

  /** Step 5 (flow A): map the same control's other direction. */
  otherDirection() {
    const d = this.detected;
    if (!d || !d.dir) { this.begin(null); return; }
    this.detected = { ...d, dir: (d.dir === 1 ? -1 : 1) as 1 | -1, words: flipWords(d.words) };
    this.rule = null;
    this.setStep('assign');
  }
}

const ENC_WORDS: Record<string, string> = { twos: "two's complement", offset64: 'offset 64', signbit: 'sign bit' };
const AXIS_WORDS: Record<AxisMode, string> = { position: 'turns and holds', velocity: 'spring-back stick', delta: 'movement reports', pair: 'X and Y turn together' };
function shortSrc(s: string): string { const p = s.split(':'); return p[0] === 'cc' ? `CC ${p[2]}` : p[0] === 'note' ? `Note ${p[2]}` : p[0] === 'btn' ? `button ${p[1]}` : s; }
function flipWords(w: string): string {
  return w.replace(/\bup\b/, '\u0000').replace(/\bdown\b/, 'up').replace('\u0000', 'down')
    .replace(/\bright\b/, '\u0000').replace(/\bleft\b/, 'right').replace('\u0000', 'left')
    .replace(/ \+$/, ' −').replace(/ −$/, ' +');
}

// ── Actions: a target × what this control does to it ──────────────────────────────────────────────────────────────

const UP_DOWN: Record<string, [string, string]> = { zoom: ['in', 'out'] };
function upDown(t: Target): [string, string] {
  for (const [k, w] of Object.entries(UP_DOWN)) if (t.id === k || t.id.startsWith(k + ':')) return w;
  return t.kind === 'level' ? ['increase', 'decrease'] : ['up', 'down'];
}

/** What this kind of control can do to each target (Stuart's universal remote: anything to anything). */
export function actionsFor(d: Detected, targets: Target[]): Action[] {
  const out: Action[] = [];
  // a whole-range slider or knob: continuous targets (and lists by position) only
  const wholeRange = d.type === 'slider' && d.dir === undefined;
  // turned both ways (an encoder, an up / down pair, an axis knob): relative targets as one rule
  const both = !wholeRange && d.dir === undefined && d.type !== 'button';
  for (const t of targets) {
    const base = { target: t.id, category: t.category };
    if (wholeRange) {
      if (t.kind === 'level') out.push({ ...base, label: `${t.label} (whole range)` });
      else if (t.kind === 'choice') out.push({ ...base, label: `${t.label} (select by position)` });
      else if (t.kind === 'step') out.push({ ...base, label: `${t.label} (by how far it moves)` });
      continue;
    }
    if (both) {
      if (t.kind === 'step') out.push({ ...base, label: t.label });
      else if (t.kind === 'level') out.push({ ...base, label: `${t.label} (turn to adjust)` });
      else if (t.kind === 'choice') out.push({ ...base, label: `${t.label} (next / previous)` });
      else if (t.kind === 'toggle') out.push({ ...base, label: `${t.label} (right on, left off)` });
      continue;
    }
    // a press, or one direction of a movement: step actions
    const [u, dn] = upDown(t);
    const inv = d.enc === 'pulse';
    switch (t.kind) {
      case 'step': out.push({ ...base, label: `${t.label}: ${u}`, mode: 'up' }, { ...base, label: `${t.label}: ${dn}`, mode: 'down', invert: inv || undefined }); break;
      case 'level':
        out.push({ ...base, label: `${t.label}: ${u}`, mode: 'up' }, { ...base, label: `${t.label}: ${dn}`, mode: 'down', invert: inv || undefined });
        if (d.type === 'button') out.push({ ...base, label: `${t.label}: toggle full / off`, mode: 'toggle', value: 1 });
        break;
      case 'toggle':
        out.push({ ...base, label: `${t.label}: on / off`, mode: 'toggle' });
        if (d.type === 'button') out.push({ ...base, label: `${t.label}: while held`, mode: 'momentary' });
        out.push({ ...base, label: `${t.label}: on`, mode: 'set', value: 1 }, { ...base, label: `${t.label}: off`, mode: 'set', value: 0 });
        break;
      case 'press': out.push({ ...base, label: t.label, mode: 'press' }); break;
      case 'choice': {
        out.push({ ...base, label: `${t.label}: next`, mode: 'next' }, { ...base, label: `${t.label}: previous`, mode: 'prev' });
        for (const o of t.options?.() ?? []) out.push({ ...base, label: `${t.label}: ${o}`, mode: 'set', option: o });
        break;
      }
    }
  }
  // ★ an up / down action on a pulse control: the ▼ one turns the pulse round (invert); the ▲ one as it comes
  return out.map((a) => (a.invert === undefined ? (delete a.invert, a) : a));
}

export function groupActions(list: Action[]): [string, Action[]][] {
  const m = new Map<string, Action[]>();
  for (const a of list) { const l = m.get(a.category) ?? []; l.push(a); m.set(a.category, l); }
  return [...m.entries()];
}

// ── IF … THEN … WHEN … ─────────────────────────────────────────────────────────────────────────────────────────────

/** The control's part: "IF Fader CC 3 moves up", "IF Button 5 is pressed", "IF Slider CC 7 moves". */
export function triggerText(b: Binding, type?: CtlType, nameOf?: (b: Binding) => string | undefined): string {
  const k = b.src.split(':')[0];
  const ty: CtlType = type ?? typeOfBinding(b);
  const name = b.name ?? nameOf?.(b) ?? controlName(b.src, ty, b.src2);
  if (b.enc === 'pulse') return `IF ${name} sends`;
  if (ty === 'updown') return `IF ${name} turns`;
  if (k === 'btn' || k === 'key' || k === 'note' || k === 'pc' || b.enc === 'button') return `IF ${name} is pressed`;
  if (b.dir) {
    if (k === 'axis' || k === 'axes') return `IF ${name} moves ${b.dir > 0 ? '+' : '−'}`;
    if (ty === 'encoder') return `IF ${name} turns ${b.dir > 0 ? 'right' : 'left'}`;
    return `IF ${name} moves ${b.dir > 0 ? 'up' : 'down'}`;
  }
  if (ty === 'encoder' || ty === 'axis') return `IF ${name} turns`;
  return `IF ${name} moves`;
}

/** The action's part: "Noise reduction: increase", "Mode: USB", "Squelch (whole range)". */
export function actionText(b: Binding, t: Target | undefined): string {
  if (!t) return `${b.target} (not on this radio)`;
  const [u, dn] = upDown(t);
  const ty = typeOfBinding(b);
  const pressLike = b.dir !== undefined || ty === 'button' || b.enc === 'pulse';
  if (!pressLike) {
    if (ty === 'slider' && t.kind === 'level') return `${t.label} (whole range)`;
    if (ty === 'slider' && t.kind === 'choice') return `${t.label} (select by position)`;
    if (t.kind === 'level') return `${t.label} (turn to adjust)`;
    if (t.kind === 'choice') return `${t.label} (next / previous)`;
    return t.label;
  }
  const down = b.mode === 'down' || b.mode === 'prev' || (b.enc === 'pulse' && b.invert);
  switch (t.kind) {
    case 'step': return `${t.label}: ${down ? dn : u}`;
    case 'level':
      if (b.mode === 'set') return `${t.label}: set to ${Math.round((b.value ?? 1) * 100)}%`;
      if (b.mode === 'toggle') return `${t.label}: toggle full / off`;
      return `${t.label}: ${down ? dn : u}`;
    case 'toggle':
      if (b.mode === 'momentary') return `${t.label}: while held`;
      if (b.mode === 'set') return `${t.label}: ${(b.value ?? 1) >= 0.5 ? 'on' : 'off'}`;
      return `${t.label}: on / off`;
    case 'choice':
      if (b.mode === 'set') return `${t.label}: ${b.option ?? b.value}`;
      return `${t.label}: ${b.mode === 'prev' ? 'previous' : 'next'}`;
    default: return t.label;
  }
}

export function whenText(when: string | undefined, layer?: number): string {
  const w = when ?? (layer ? 'shift' : undefined);
  if (!w) return '';
  if (w === 'shift') return ' WHEN SHIFT is held';
  if (w === 'map') return ' WHEN a map is open';
  if (w.startsWith('mode:')) return ` WHEN mode is ${w.slice(5).toUpperCase()}`;
  return ` WHEN ${w}`;
}

/** ★ The whole rule, as the list shows it. */
export function ruleText(b: Binding, reg: TargetRegistry, nameOf?: (b: Binding) => string | undefined): string {
  return `${triggerText(b, undefined, nameOf)} THEN ${actionText(b, reg.known(b.target))}${whenText(b.when, b.layer)}`;
}

export function typeOfBinding(b: Binding): CtlType {
  const k = b.src.split(':')[0];
  if (b.enc === 'incdec' || b.enc === 'pulse' || (b.src2 && k === 'btn')) return 'updown';
  if (k === 'axis' || k === 'axes') return 'axis';
  if (k === 'btn' || k === 'key' || k === 'note' || k === 'pc' || b.enc === 'button') return 'button';
  if (b.enc === 'twos' || b.enc === 'offset64' || b.enc === 'signbit') return 'encoder';
  return 'slider';
}

/** The WHEN choices the card offers (plus the host's own). */
export const WHEN_CHOICES: [string, string][] = [['', 'always'], ['shift', 'SHIFT is held'], ['map', 'a map is open']];

// ── The controls list ──────────────────────────────────────────────────────────────────────────────────────────────

export interface ControlRow {
  src: string;
  src2?: string;
  type: CtlType;
  name?: string;
  enc?: CcEncoding | AxisMode | 'abs';
  /** ms of the last movement (the activity light) — not stored */
  seen?: number;
}

/**
 * ★ EVERY CONTROL THE DEVICE HAS SHOWN — touched, scanned, learnt, or from a preset. Kept in the device's profile
 * (profile.controls) so it survives; the type is refined as more of the control is seen, and two neighbouring CCs
 * that each only ever send one value are one wheel (▲ / ▼).
 */
export class Inventory {
  private hist = new Map<string, number[]>();
  private seen = new Map<string, number>();
  constructor(private profileOf: (dev: string) => DeviceProfile & { controls?: ControlRow[] }, private changed: () => void) {}

  rows(dev: string): ControlRow[] {
    return (this.profileOf(dev).controls ?? []).map((r) => ({ ...r, seen: this.seen.get(`${dev}|${r.src}`) ?? (r.src2 ? this.seen.get(`${dev}|${r.src2}`) : undefined) }));
  }
  /** The row a control belongs to (its pair's, for a wheel's second CC). */
  rowOf(dev: string, src: string): ControlRow | undefined {
    return (this.profileOf(dev).controls ?? []).find((r) => r.src === src || r.src2 === src);
  }
  /** One input seen. `kind`: the MIDI message type, 'button', or 'axis'. Returns the row. */
  note(dev: string, src: string, kind: string, value: number, t: number): ControlRow {
    const k = `${dev}|${src}`;
    this.seen.set(k, t);
    const h = this.hist.get(k) ?? [];
    h.push(value); if (h.length > 24) h.shift();
    this.hist.set(k, h);
    const p = this.profileOf(dev);
    const list = p.controls ?? (p.controls = []);
    let row = list.find((r) => r.src === src || r.src2 === src);
    const type: CtlType = kind === 'note' || kind === 'pc' || kind === 'button' ? 'button'
      : kind === 'axis' ? 'axis' : kind === 'pb' || kind === 'at' ? 'slider' : ccType(h);
    // ★ a CC's encoding goes with its row — a suggested layout or a tapped row must read it the same way
    const enc = kind === 'cc' ? (type === 'slider' ? 'abs' : guessEncoding(h)) : kind === 'pb' || kind === 'at' ? 'abs' : undefined;
    if (!row) {
      row = { src, type };
      if (enc) row.enc = enc;
      list.push(row);
      this.pairUp(dev, row);
      this.changed();
    } else if (!row.src2 && kind === 'cc' && h.length >= 3 && !row.name && (row.type !== type || row.enc !== enc)) {
      row.type = type; if (enc) row.enc = enc; this.pairUp(dev, row); this.changed();
    }
    return row;
  }
  /** The wizard's verdict is the best there is. */
  learnt(d: Detected) {
    const p = this.profileOf(d.dev);
    const list = p.controls ?? (p.controls = []);
    p.controls = list.filter((r) => r.src !== d.src && r.src !== d.src2 && r.src2 !== d.src && (!d.src2 || r.src2 !== d.src2));
    const keep = list.find((r) => r.src === d.src && r.name);
    p.controls.push({ src: d.src, src2: d.src2, type: d.type, enc: d.enc, ...(keep?.name ? { name: keep.name } : {}) });
    this.changed();
  }
  rename(dev: string, src: string, name: string) {
    const r = this.rowOf(dev, src);
    if (r) { if (name.trim()) r.name = name.trim().slice(0, 40); else delete r.name; this.changed(); }
  }
  forget(dev: string, src: string) {
    const p = this.profileOf(dev);
    p.controls = (p.controls ?? []).filter((r) => r.src !== src && r.src2 !== src);
    this.changed();
  }
  /** Lit while it moved in the last `ms`. */
  active(dev: string, r: ControlRow, now: number, ms = 300): boolean {
    const a = this.seen.get(`${dev}|${r.src}`) ?? -1e9, b = r.src2 ? this.seen.get(`${dev}|${r.src2}`) ?? -1e9 : -1e9;
    return now - Math.max(a, b) < ms;
  }
  /** ★ two neighbouring CCs (or notes) that each only ever send one value: one wheel, ▲ the lower number… unless the
   *  preset or the wizard said otherwise. */
  private pairUp(dev: string, row: ControlRow) {
    if (row.type !== 'updown' || row.src2) return;
    const m = /^(cc|note):(\d+):(\d+)$/.exec(row.src);
    if (!m) return;
    const p = this.profileOf(dev);
    const list = p.controls ?? [];
    const mate = list.find((r) => r !== row && !r.src2 && r.type === 'updown' && (() => {
      const q = /^(cc|note):(\d+):(\d+)$/.exec(r.src);
      return !!q && q[1] === m[1] && q[2] === m[2] && Math.abs(+q[3] - +m[3]) === 1;
    })());
    if (!mate) return;
    const [a, b] = +mate.src.split(':')[2] < +m[3] ? [mate, row] : [row, mate];
    a.src2 = b.src;
    a.enc = 'incdec';
    p.controls = list.filter((r) => r !== b);
  }
}

function ccType(h: number[]): CtlType {
  const e = guessEncoding(h);
  if (e === 'button') return 'button';
  if (e === 'pulse') return 'updown';
  if (e === 'twos' || e === 'offset64' || e === 'signbit') return h.length >= 3 ? 'encoder' : 'slider';
  return 'slider';
}

/** The row's words: "Wheel (CC 35/36) — Encoder (separate up / down) → Tune (step)". */
export function rowTargets(engine: CtlEngine, reg: TargetRegistry, dev: string, r: ControlRow): string {
  const rules = (engine.store.devices[dev]?.bindings ?? []).filter((b) => b.src === r.src || b.src === r.src2 || b.src2 === r.src);
  if (!rules.length) return 'not mapped';
  return rules.map((b) => `${b.dir ? (b.dir > 0 ? '▲ ' : '▼ ') : b.src === r.src2 ? '▼ ' : r.src2 && b.src === r.src && !b.src2 ? '▲ ' : ''}${actionText(b, reg.known(b.target))}${whenText(b.when, b.layer)}`).join(' · ');
}

/** ★ Plain words (Stuart: no "CC 35" unless ADVANCED is open): "Wheel A", "Slider 2", "Button 5", numbered by kind in
 *  the order the controls were found. Shared by the web card and the app's. */
export function plainControlName(rows: ControlRow[], r: ControlRow): string {
  const kind = (x: ControlRow) => x.type === 'button' ? 'Button' : x.type === 'slider' ? 'Slider' : x.type === 'axis' ? 'Joystick' : 'Wheel';
  const same = rows.filter((x) => kind(x) === kind(r));
  const i = Math.max(0, same.findIndex((x) => x.src === r.src));
  return kind(r) === 'Wheel' ? `Wheel ${String.fromCharCode(65 + i)}` : `${kind(r)} ${i + 1}`;
}

/** The wizard's detected control in plain words: "A slider moved up.", "A button pressed.", "A wheel turned right." */
export function plainDetected(d: Detected): string {
  const kind = d.type === 'button' ? 'A button' : d.type === 'updown' ? 'A wheel' : d.type === 'encoder' ? 'A knob' : d.type === 'slider' ? 'A slider' : 'A joystick';
  const how = d.dir ? (d.type === 'slider' ? (d.dir > 0 ? ' moved up' : ' moved down') : d.type === 'axis' ? (d.dir > 0 ? ' moved +' : ' moved −') : d.dir > 0 ? ' turned right' : ' turned left')
    : d.type === 'button' ? ' pressed' : d.type === 'slider' && d.lo !== undefined ? `, from ${Math.round(d.lo * 100)}% to ${Math.round((d.hi ?? 1) * 100)}%` : '';
  return `${kind}${how}.`;
}

// ── Plug and play ──────────────────────────────────────────────────────────────────────────────────────────────────

/** ★ "What should it do?" — the short list first (Stuart: easy to set up); "More…" opens everything. Ids the host
 *  registers (targets that are absent on this page / radio are simply left out). */
export const QUICK_TARGETS = ['tune', 'tune:coarse', 'zoom', 'audio:volume', 'audio:squelch', 'noise:nr', 'mode', 'audio:mute', 'vfo:fine'];
/** ★★ 12-12 a FINE button's two behaviours are BOTH on the short list (Stuart: the user chooses HOLD or TOGGLE) —
 *  "FINE tuning: on / off" (press on, press off) and "FINE tuning: while held". */
const QUICK_HOLD = new Set(['vfo:fine']);

export function quickActions(d: Detected, reg: TargetRegistry): Action[] {
  const ts = QUICK_TARGETS.map((id) => reg.get(id)).filter((t): t is Target => !!t);
  // ★ SHORT: the plain up / down, next / previous, on / off of each — every mode by name, "toggle full / off", "while
  //   held" and the rest are one tap away under MORE…
  return actionsFor(d, ts).filter((a) => !(a.mode === 'set' && a.option !== undefined) && (a.mode !== 'momentary' || QUICK_HOLD.has(a.target))
    && !(a.mode === 'toggle' && a.value !== undefined) && !(a.mode === 'set' && a.value !== undefined));
}

/**
 * ★★ A SUGGESTED LAYOUT for a controller nobody has set up (Stuart: "plug and play where we can"). From the controls
 * it has shown (the scan — "move every control once"), in the order they were found:
 *   wheels / encoders / up-down pairs / axis knobs → Tune, then Zoom, then Tune fast
 *   sliders / knobs                                → Volume, Squelch, Noise reduction, then the waterfall's contrast
 *   buttons                                        → Mode next, Mute, VFO A/B, Step next, Menu, Back, Enter, bookmarks
 * Only targets that exist here are used. "Try it, or set it up yourself" — anything wrong is fixed by touching that
 * control and picking again.
 */
export function suggestLayout(rows: ControlRow[], reg: TargetRegistry): Binding[] {
  const wheels = ['tune', 'zoom', 'tune:coarse', 'tune:fine'];
  const faders = ['audio:volume', 'audio:squelch', 'noise:nr', 'wf:contrast', 'wf:bright'];
  const buttons: [string, Binding['mode']?][] = [['mode', 'next'], ['audio:mute'], ['vfo:swap'], ['vfo:fine'], ['step', 'next'], ['nav:menu'],
    ['nav:back'], ['nav:enter'], ['bookmark:step', 'up'], ['bookmark:step', 'down']];
  const have = (id: string) => !!reg.get(id);
  const w = wheels.filter(have), f = faders.filter(have), b = buttons.filter(([id]) => have(id));
  const out: Binding[] = [];
  for (const r of rows) {
    if (r.type === 'encoder' || r.type === 'updown' || r.type === 'axis') {
      const t = w.shift(); if (!t) continue;
      if (r.type === 'updown' && r.src.startsWith('btn:') && r.src2) { out.push({ src: r.src, target: t, mode: 'up' }, { src: r.src2, target: t, mode: 'down' }); continue; }
      const x: Binding = { src: r.src, target: t };
      if (r.src2) x.src2 = r.src2;
      if (r.enc) x.enc = r.enc; else if (r.type === 'updown') x.enc = r.src2 ? 'incdec' : 'pulse';
      out.push(x);
    } else if (r.type === 'slider') {
      const t = f.shift(); if (!t) continue;
      out.push({ src: r.src, target: t, enc: r.src.startsWith('axis') ? 'abs' : r.enc === 'abs' || !r.enc ? 'abs' : r.enc });
    } else if (r.type === 'button') {
      const t = b.shift(); if (!t) continue;
      const x: Binding = { src: r.src, target: t[0] };
      if (t[1]) x.mode = t[1];
      if (r.enc === 'button') x.enc = 'button';
      out.push(x);
    }
  }
  return out;
}
