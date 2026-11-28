/**
 * ★★★ THE CONTROLLER ENGINE (beta98) — learn, bindings, layers, macros, lights; ONE for every input kind.
 *
 * A TV universal remote (Stuart 11-28): pick a function, move a control — done. Or move the control first, then pick.
 * Any control (MIDI note / CC / pitch bend / program change, a game controller's button or axis, a keyboard or TV
 * remote key, an HID joystick axis) can be bound to any target in the registry (targets.ts), through the adapters
 * (adapters.ts). The built-in keyboard / pad scheme (keyActions, gamepad.ts, padActions) stays the DEFAULT; a learnt
 * binding on a key or a pad button OVERRIDES it for that device (owns() says so — the caller then skips the default).
 *
 *   SHIFT / LAYERS   ctl:shift held = layer 1 for every control (a second function each); ctl:layer latches it.
 *                    A control with no layer-1 binding keeps its layer-0 one under shift.
 *   MANY DEVICES     each device has its own profile, keyed by its name; any number at once.
 *   MACROS           one button = a saved sequence (band + mode + filter + decoder …): macro:<id> targets.
 *   LIGHTS           every binding whose control is a note or CC gets its LED / ring sent from the TARGET's state —
 *                    including changes made elsewhere (the screen, another listener) — on change only (feedback()).
 *   SHARED DIAL      a `radio` target asks the host's gate first; a refusal is the host's ASK TO TUNE nudge and the
 *                    target is never touched. Macros go step by step through the same gate.
 *
 * ★ PURE (timers come from the host: tick(now)). Tested by scripts/test_controllers.ts.
 */
import { TargetRegistry, type Target } from './targets';
import { drive, defaultMode, releaseMomentary, AdapterState, type AdapterOpts, type In } from './adapters';
import { parseMidi, midiKey, relDelta, AxisKnob, type CcEncoding, type AxisMode, type MidiMsg } from './inputs';
import { checkTemplate, type OutputTemplate } from './output';
import { Inventory, type ControlRow } from './wizard';

// ── What is stored ─────────────────────────────────────────────────────────────────────────────────────────────────

export interface Binding extends AdapterOpts {
  /** The control: note:CH:N · cc:CH:N · pb:CH · pc:CH:N · at:CH · btn:N (pad) · key:NAME · axis:N · axes:N,M */
  src: string;
  /** incdec: the control that counts down (src counts up). */
  src2?: string;
  /** A CC's encoding (inputs.ts), or an axis's mode ('abs' = a fader on an axis). */
  enc?: CcEncoding | AxisMode | 'abs';
  /** 0 = the base layer, 1 = with SHIFT. */
  layer?: number;
  target: string;
  /** Lights for this control (default on where the control can show one). */
  led?: boolean;
  /** The learn card's own name for the control ("Big wheel"). */
  name?: string;
  /** ★★ ONE DIRECTION of a fader / knob / encoder / axis (Stuart's wizard: "the fader up → Noise reduction: increase",
   *  then "the fader down → … decrease"): this rule fires only on movement that way, and each bit of movement is one
   *  press of its action. Two rules on one control make it a pair of step actions. */
  dir?: 1 | -1;
  /** ★ IF … THEN … WHEN: the rule applies only while this holds — 'shift' (SHIFT held / latched; same as layer 1),
   *  'mode:usb', 'map' (a map is open), 'dab' … (the host's cond()). A rule with a WHEN beats one without. */
  when?: string;
}

export interface DeviceProfile {
  bindings: Binding[];
  output?: OutputTemplate | null;
  /** The preset it was started from. */
  preset?: string;
  /** Learn this device's keys / buttons only; the default scheme does the rest. */
  off?: boolean;
  /** ★ The controls list — every control the device has shown (wizard.ts Inventory), named, typed, paired. */
  controls?: ControlRow[];
  /** ★ Send the screen / lights (off by default, per device — never blocks input). */
  outputOn?: boolean;
  /** ★ Hide the on-screen controls this device covers while it drives (off by default). */
  hideControls?: boolean;
}

export interface MacroStep { target: string; op: 'press' | 'set' | 'step' | 'raw' | 'option'; v?: number; raw?: number | string; option?: string; wait?: number }
export interface Macro { id: string; name: string; steps: MacroStep[] }

export interface CtlStore { v: 1; devices: Record<string, DeviceProfile>; macros: Macro[] }

export const emptyStore = (): CtlStore => ({ v: 1, devices: {}, macros: [] });

// ── What comes in ──────────────────────────────────────────────────────────────────────────────────────────────────

export type RawIn =
  | { dev: string; midi: ArrayLike<number> }
  | { dev: string; button: string; down: boolean }          // 'btn:3', 'key:KeyQ' …
  | { dev: string; axes: number[] };                        // a whole joystick / pad frame

/** ★ What the learn wizard (wizard.ts) is handed while it listens: every input, raw, and nothing acts. */
export type Captured =
  | { dev: string; src: string; kind: 'midi'; msg: MidiMsg; t: number }
  | { dev: string; src: string; kind: 'button'; down: boolean; t: number }
  | { dev: string; src: ''; kind: 'axes'; axes: number[]; t: number };

export interface EngineHost {
  registry: TargetRegistry;
  /** ★ THE SHARED DIAL. false = locked: the host has already nudged (ASK TO TUNE) — the engine does nothing more. */
  gate(t: Target): boolean;
  /** A rule's WHEN ('mode:usb', 'map' …); 'shift' is the engine's own. Unknown = false. */
  cond?(when: string): boolean;
  /** Send bytes to a device's output port (lights, screen). */
  send?(dev: string, bytes: number[]): void;
  /** Saved whenever a binding or macro changes. */
  save?(s: CtlStore): void;
  /** The learn card's "what is this control?" line, the layer, macros. */
  notify?(e: EngineEvent): void;
}

export type EngineEvent =
  | { kind: 'input'; dev: string; src: string; label: string; bindings: Binding[]; acted: boolean }
  | { kind: 'layer'; layer: number }
  | { kind: 'macro'; id: string; step: number; done: boolean };

/** Engine targets: SHIFT, the layer latch, and every macro. */
export const SHIFT_ID = 'ctl:shift', LAYER_ID = 'ctl:layer';

const REPEAT_DELAY = 380, REPEAT_EVERY = 110;   // a held button repeats (the pad's figures, gamepad.ts)

export class CtlEngine {
  store: CtlStore;
  layer = 0;
  private latched = false;
  private shiftHeld = 0;
  private states = new Map<string, AdapterState>();       // dev|rule → adapter memory
  private knobs = new Map<string, AxisKnob>();             // dev|rule → axis knob
  private held = new Map<string, { b: Binding; dev: string; next: number }>();   // a repeating button
  private lastAbs = new Map<string, number>();             // dev|src → the last absolute position (direction rules)
  private lastAxes = new Map<string, number[]>();
  private ledLast = new Map<string, number>();
  /** ★ The learn wizard listening: every input goes to it and NOTHING acts (nor does the default scheme — owns()). */
  capture: ((c: Captured) => void) | null = null;
  /** The wizard's clock while it listens (its quiet-time detection) — run from tick(). */
  captureTick: ((now: number) => void) | null = null;
  /** The last time an input or a tick brought (a macro started from a press uses it, never a second clock). */
  private lastNow = 0;
  /** "What is this control?" — inputs are reported, never acted on. */
  identify = false;
  private macroRun: { m: Macro; i: number; at: number } | null = null;
  private unprovide: () => void;

  /** ★ The controls list (wizard.ts): every control each device has shown. */
  inventory: Inventory;

  constructor(public host: EngineHost, store?: CtlStore | null) {
    this.store = store && store.v === 1 ? store : emptyStore();
    this.inventory = new Inventory((dev) => this.profile(dev), () => this.host.save?.(this.store));
    this.unprovide = host.registry.provide(() => this.ownTargets());
  }
  dispose() { this.unprovide(); }

  // ── Profiles ────────────────────────────────────────────────────────────────────────────────────────────────────

  profile(dev: string): DeviceProfile {
    return this.store.devices[dev] ?? (this.store.devices[dev] = { bindings: [] });
  }
  hasProfile(dev: string): boolean { return !!this.store.devices[dev]?.bindings.length; }
  setProfile(dev: string, p: DeviceProfile) { this.store.devices[dev] = p; this.resetState(dev); this.changed(); }
  /** Add a rule; one already there for the same control, direction and WHEN is REPLACED (reassign). */
  setBinding(dev: string, b: Binding) {
    const p = this.profile(dev);
    p.bindings = p.bindings.filter((x) => !sameSlot(x, b));
    p.bindings.push(b);
    this.resetState(dev); this.changed();
  }
  removeBinding(dev: string, b: Binding) {
    const p = this.store.devices[dev];
    if (!p) return;
    p.bindings = p.bindings.filter((x) => x !== b && !(sameSlot(x, b) && x.target === b.target));
    this.resetState(dev); this.changed();
  }
  /** Every rule on one control (clear a control). */
  clearControl(dev: string, src: string) {
    const p = this.store.devices[dev];
    if (!p) return;
    p.bindings = p.bindings.filter((b) => b.src !== src && b.src2 !== src);
    this.resetState(dev); this.changed();
  }
  private resetState(dev: string) {
    for (const m of [this.states, this.knobs, this.ledLast, this.lastAbs] as Map<string, unknown>[])
      for (const k of [...m.keys()]) if (k.startsWith(dev + '|')) m.delete(k);
  }
  private changed() { this.host.registry.invalidate(); this.host.save?.(this.store); }

  /** Does a rule's WHEN hold now? */
  private holds(b: Binding): boolean {
    if ((b.layer ?? 0) && !this.layer) return false;
    if (!b.when) return true;
    if (b.when === 'shift') return this.layer > 0;
    try { return !!this.host.cond?.(b.when); } catch { return false; }
  }
  private spec(b: Binding): number { return ((b.layer ?? 0) ? 1 : 0) + (b.when ? 1 : 0); }

  /** ★ The rules that act on a control NOW: per direction, the most specific one whose WHEN holds (a SHIFT rule beats
   *  the plain one while SHIFT is held; a control with no SHIFT rule keeps its plain one). */
  rulesFor(dev: string, src: string): Binding[] {
    const p = this.store.devices[dev];
    if (!p || p.off) return [];
    const best = new Map<string, Binding>();
    for (const b of p.bindings) {
      if (b.src !== src && b.src2 !== src) continue;
      if (!this.holds(b)) continue;
      const k = String(b.dir ?? 0);
      const cur = best.get(k);
      if (!cur || this.spec(b) > this.spec(cur)) best.set(k, b);
    }
    return [...best.values()];
  }
  /** ★ A learnt rule owns this key / pad button: the default scheme must not ALSO act on it. The wizard owns them all. */
  owns(dev: string, src: string): boolean {
    if (this.capture || this.identify) return true;
    return this.rulesFor(dev, src).length > 0;
  }
  /** Axes with a rule on this device (the pad's stick-rotate jog then leaves them alone). */
  boundAxes(dev: string): Set<number> {
    const s = new Set<number>();
    for (const b of this.store.devices[dev]?.bindings ?? []) for (const i of axesOf(b.src) ?? []) if (i !== undefined) s.add(i);
    return s;
  }

  // ── Input ───────────────────────────────────────────────────────────────────────────────────────────────────────

  /** Feed one input. Returns true if it was used (a rule, the wizard, identify). */
  input(r: RawIn, now: number): boolean {
    this.lastNow = now;
    if ('midi' in r) {
      const m = parseMidi(r.midi);
      if (!m || m.type === 'sysex') return false;
      const src = midiKey(m)!;
      if (m.type !== 'note' || m.on) this.inventory.note(r.dev, src, m.type, m.type === 'cc' || m.type === 'pb' || m.type === 'at' ? m.value : m.type === 'note' ? m.vel : 1, now);
      if (this.capture) { this.capture({ dev: r.dev, src, kind: 'midi', msg: m, t: now }); return true; }
      return this.run(r.dev, src, (b) => this.midiEvent(m, b, src), now);
    }
    if ('button' in r) {
      // ★ a keyboard's keys join the list only while learning / scanning — typing is not a controller
      if (r.down && (!r.button.startsWith('key:') || this.capture || this.identify || this.rulesFor(r.dev, r.button).length)) this.inventory.note(r.dev, r.button, 'button', 1, now);
      if (this.capture) { this.capture({ dev: r.dev, src: r.button, kind: 'button', down: r.down, t: now }); return true; }
      return this.run(r.dev, r.button, () => ({ type: 'button', down: r.down }), now, !r.down);
    }
    return this.axesIn(r.dev, r.axes, now);
  }

  private run(dev: string, src: string, evOf: (b: Binding) => In | null, now: number, release = false): boolean {
    const rules = this.rulesFor(dev, src);
    // ★ a release goes to every rule on the control (SHIFT let go while a key was held must still stop its repeat)
    const all = release ? (this.store.devices[dev]?.bindings ?? []).filter((b) => b.src === src || b.src2 === src) : rules;
    if (this.identify || !all.length) {
      if (!release) this.tell(dev, src, rules, false);
      return all.length > 0 || this.identify;
    }
    let acted = false;
    for (const b of all) { const ev = evOf(b); if (ev) acted = this.fire(dev, b, ev, now) || acted; }
    if (!release) this.tell(dev, src, rules, acted);
    return true;
  }

  /** A MIDI message as the rule reads it. */
  private midiEvent(m: MidiMsg, b: Binding, src: string): In | null {
    switch (m.type) {
      case 'note':
        // ★ an encoder that sends a NOTE per click each way (some DJ jogs): a press is a step
        if (b.enc === 'incdec' || b.enc === 'pulse') return m.on ? { type: 'rel', d: b.enc === 'incdec' && src === b.src2 ? -1 : 1 } : null;
        return { type: 'button', down: m.on };
      case 'pc': return { type: 'button', down: true };
      case 'pb': return { type: 'abs', v: m.value / 16383 };
      case 'at': return { type: 'abs', v: m.value / 127 };
      case 'cc': {
        const enc = (b.enc ?? 'abs') as CcEncoding;
        // ★★ SEPARATE CCs PER DIRECTION (Sloper's Teensy, SDR Console's "Tune ▲ / ▼"): EVERY arrival is a step that way —
        //    whatever the value (his are "Range 0–127"); a small value 2…16 is the count of steps (a fast-spin burst).
        if (enc === 'incdec' || enc === 'pulse') {
          const n = m.value >= 2 && m.value <= 16 ? m.value : 1;
          return { type: 'rel', d: enc === 'incdec' && src === b.src2 ? -n : n };
        }
        if (enc === 'button') return { type: 'button', down: m.value > 63 };
        if (enc === 'twos' || enc === 'offset64' || enc === 'signbit') { const d = relDelta(m.value, enc); return d ? { type: 'rel', d } : null; }
        return { type: 'abs', v: m.value / 127 };
      }
    }
    return null;
  }

  private axesIn(dev: string, axes: number[], now: number): boolean {
    const prev = this.lastAxes.get(dev);
    this.lastAxes.set(dev, axes.slice());
    // ★ an axis that really moved is a control the list should show (never drift)
    if (prev) axes.forEach((v, i) => { if (Math.abs(v - (prev[i] ?? 0)) > 0.2) this.inventory.note(dev, `axis:${i}`, 'axis', v, now); });
    if (this.capture) { this.capture({ dev, src: '', kind: 'axes', axes: axes.slice(), t: now }); return true; }
    const p = this.store.devices[dev];
    if (!p || p.off) return false;
    let used = false;
    const srcs = new Set(p.bindings.map((b) => b.src).filter((s) => axesOf(s)));
    for (const src of srcs) {
      const [i, j] = axesOf(src)!;
      const x = axes[i] ?? 0, y = j !== undefined ? axes[j] ?? 0 : 0;
      for (const b of this.rulesFor(dev, src)) {
        if (b.enc === 'abs') {
          if (prev && Math.abs((prev[i] ?? 0) - x) < 0.004) continue;   // ★ only a real change
          used = this.fire(dev, b, { type: 'abs', v: (x + 1) / 2 }, now) || used;
          continue;
        }
        const k = `${dev}|${ruleKey(b)}`;
        let kn = this.knobs.get(k);
        if (!kn) { kn = new AxisKnob({ mode: (b.enc as AxisMode) || 'position' }); this.knobs.set(k, kn); }
        const d = kn.feed(x, now, y);
        if (d) used = this.fire(dev, b, { type: 'rel', d }, now) || used;
      }
    }
    return used;
  }

  /** Drive a rule's target with one input, through the gate. */
  private fire(dev: string, b: Binding, ev: In, now: number): boolean {
    // the engine's own: SHIFT (held) and the layer latch
    if (b.target === SHIFT_ID || b.target === LAYER_ID) {
      const down = ev.type === 'button' ? ev.down : ev.type === 'abs' ? ev.v > 0.5 : ev.d > 0;
      if (b.target === SHIFT_ID) this.shiftHeld = Math.max(0, this.shiftHeld + (down ? 1 : -1));
      else if (down) this.latched = !this.latched;
      this.setLayer(this.shiftHeld > 0 || this.latched ? 1 : 0);
      return true;
    }
    const t = this.host.registry.get(b.target);
    const key = `${dev}|${ruleKey(b)}`;
    let st = this.states.get(key);
    if (!st) { st = new AdapterState(); this.states.set(key, st); }
    if (ev.type === 'button' && !ev.down) {
      this.held.delete(key);
      st.repeat = null;
      if (t) { releaseMomentary(t, b, st); if (t.kind === 'toggle' && b.mode === 'momentary') this.gated(t, () => drive(t, ev, b, st!, now)); }
      return false;
    }
    if (!t) return false;                 // ★ not on this radio / page now: inert, never an error
    // ★★ A DIRECTION RULE: only movement that way, each bit of it one press of the rule's action.
    if (b.dir) {
      let m = 0;
      if (ev.type === 'rel') m = Math.sign(ev.d) === b.dir ? Math.abs(ev.d) : 0;
      else if (ev.type === 'abs') {
        const k = `${dev}|abs|${b.src}|${b.dir}`;
        const last = this.lastAbs.get(k);
        this.lastAbs.set(k, ev.v);
        if (last === undefined) return false;
        const f = (ev.v - last) * (b.span ?? 64) * b.dir + st.carry;
        if (f <= 0) { st.carry = Math.max(0, f); return false; }   // ★ the other way: that is the other rule's
        m = Math.floor(f); st.carry = f - m;
      } else m = 1;
      if (!m) return false;
      const down = b.mode === 'down' || b.mode === 'prev' ? -1 : 1;
      let acted = false;
      this.gated(t, () => {
        if (t.kind === 'press' || t.kind === 'toggle') {
          // ★ a press per movement — but never a machine-gun: one per 250 ms of continuous movement
          if (now - (st!.lastIn ?? -1e9) < 250) { st!.lastIn = now; return; }
          st!.lastIn = now;
          acted = drive(t, { type: 'button', down: true }, { ...b, dir: undefined } as AdapterOpts, st!, now);
          return;
        }
        acted = drive(t, { type: 'rel', d: down * m }, { ...b, mode: undefined, invert: false }, st!, now);
      });
      if (acted) this.recordStep(t);
      return acted;
    }
    let acted = false;
    this.gated(t, () => { acted = drive(t, ev, { ...b, mode: b.mode ?? defaultMode(t) }, st!, now); });
    if (acted) this.recordStep(t);
    if (st.repeat && ev.type === 'button') this.held.set(key, { b, dev, next: now + REPEAT_DELAY });
    return acted;
  }

  /** ★★ THE SHARED DIAL: a radio target only through the host's gate. */
  private gated(t: Target, f: () => void) {
    if (t.radio && !this.host.gate(t)) return;
    f();
  }

  private setLayer(l: number) {
    if (l === this.layer) return;
    this.layer = l;
    this.host.notify?.({ kind: 'layer', layer: l });
  }

  private tell(dev: string, src: string, bindings: Binding[], acted: boolean) {
    this.host.notify?.({ kind: 'input', dev, src, label: bindings[0]?.name ?? srcLabel(src), bindings, acted });
  }

  /** The clock: held buttons repeat, a macro takes its next step. Call every ~50 ms while busy() — not otherwise. */
  tick(now: number) {
    this.lastNow = now;
    if (this.capture) this.captureTick?.(now);
    for (const [k, h] of this.held) {
      if (now < h.next) continue;
      const st = this.states.get(k);
      const t = this.host.registry.get(h.b.target);
      if (!st?.repeat || !t) { this.held.delete(k); continue; }
      h.next = now + REPEAT_EVERY;
      this.gated(t, () => st.repeat!());
    }
    if (this.macroRun && now >= this.macroRun.at) this.macroStep(now);
  }
  busy(): boolean { return this.held.size > 0 || !!this.macroRun || !!this.capture; }

  // ── Macros ──────────────────────────────────────────────────────────────────────────────────────────────────────

  // ── Recording a macro from what the controls DO (the app has no page to click; the web page records clicks too) ──
  private rec: MacroStep[] | null = null;
  /** Start recording: every action a rule then performs becomes a step, as its RESULT (the mode it chose, the level it
   *  set), so playing it back lands in the same state however the controls were moved. `first` = the starting steps
   *  (the dial and the mode as they are now). */
  recordStart(first: MacroStep[] = []) { this.rec = first.slice(); }
  recordStop(): MacroStep[] { const r = this.rec ?? []; this.rec = null; return r; }
  get recordingSteps(): number | null { return this.rec ? this.rec.length : null; }
  /** Add a step by hand (the web page's clicks on its own controls). */
  recordPush(s: MacroStep) { this.rec?.push(s); }
  private recordStep(t: Target) {
    if (!this.rec || t.id.startsWith('macro:') || t.id === SHIFT_ID || t.id === LAYER_ID) return;
    const last = this.rec[this.rec.length - 1];
    let s: MacroStep | null = null;
    switch (t.kind) {
      case 'choice': { const i = t.get?.() ?? -1; const o = t.options?.()[i]; if (o !== undefined) s = { target: t.id, op: 'option', option: o }; break; }
      case 'level': case 'toggle': { const v = t.get?.(); if (v !== undefined) s = { target: t.id, op: 'set', v: +v.toFixed(3) }; else if (t.kind === 'toggle') s = { target: t.id, op: 'press' }; break; }
      case 'step': {
        // ★ a tune: the dial where it ended (raw), if the target can say — never forty single steps
        const raw = t.getRaw?.();
        if (raw !== undefined) s = { target: t.id, op: 'raw', raw }; else s = { target: t.id, op: 'step', v: 1 };
        break;
      }
      default: s = { target: t.id, op: 'press' };
    }
    if (!s) return;
    // ★ the same control moved again replaces its step (a fader swept = one step, its final value)
    if (last && last.target === s.target && last.op === s.op && s.op !== 'press' && s.op !== 'step') this.rec[this.rec.length - 1] = s;
    else if (this.rec.length < 64) this.rec.push(s);
  }

  saveMacro(m: Macro) {
    const i = this.store.macros.findIndex((x) => x.id === m.id);
    if (i >= 0) this.store.macros[i] = m; else this.store.macros.push(m);
    this.changed();
  }
  deleteMacro(id: string) { this.store.macros = this.store.macros.filter((m) => m.id !== id); this.changed(); }
  runMacro(id: string, now: number) {
    const m = this.store.macros.find((x) => x.id === id);
    if (!m || !m.steps.length) return;
    this.macroRun = { m, i: 0, at: now };
    this.macroStep(now);
  }
  get macroRunning(): string | null { return this.macroRun?.m.id ?? null; }

  private macroStep(now: number) {
    const r = this.macroRun!;
    while (r.i < r.m.steps.length && now >= r.at) {
      const s = r.m.steps[r.i++];
      const t = this.host.registry.get(s.target);
      if (t) this.gated(t, () => runStep(t, s));
      this.host.notify?.({ kind: 'macro', id: r.m.id, step: r.i, done: r.i >= r.m.steps.length });
      // ★ each step settles before the next (a mode change, a band change): 120 ms, or the step's own wait
      r.at = now + (s.wait ?? 120);
    }
    if (r.i >= r.m.steps.length) this.macroRun = null;
  }

  private ownTargets(): Target[] {
    const out: Target[] = [
      { id: SHIFT_ID, label: 'SHIFT (hold for every control\'s second function)', category: 'CONTROLLER', kind: 'press',
        press: () => {}, get: () => (this.layer ? 1 : 0), keywords: 'layer second function modifier' },
      { id: LAYER_ID, label: 'SHIFT LOCK (second functions on / off)', category: 'CONTROLLER', kind: 'press',
        press: () => {}, get: () => (this.latched ? 1 : 0), keywords: 'layer latch' },
    ];
    for (const m of this.store.macros) {
      out.push({ id: `macro:${m.id}`, label: m.name, category: 'MACROS', kind: 'press', keywords: 'macro sequence preset',
                 press: () => this.runMacro(m.id, this.lastNow), get: () => (this.macroRun?.m.id === m.id ? 1 : 0) });
    }
    return out;
  }

  // ── Lights ──────────────────────────────────────────────────────────────────────────────────────────────────────

  /**
   * ★★ THE LIGHTS FOLLOW THE STATE — wherever it changed. For each rule on a note or CC: a toggle's LED on / off, a
   * level's value on a knob's ring (a CC back to the same number), a choice's 'set' button lit while that option is
   * chosen, SHIFT lit while held. Only changes are returned; resetFeedback() makes the next call resend everything (a
   * controller just plugged in).
   */
  feedback(dev: string): number[][] {
    const p = this.store.devices[dev];
    if (!p || p.off) return [];
    const out: number[][] = [];
    const seen = new Set<string>();
    for (const b of p.bindings) {
      if (b.led === false || b.dir || seen.has(b.src)) continue;
      const m = /^(note|cc):(\d+):(\d+)$/.exec(b.src);
      if (!m) continue;
      // the rule acting now on this control (SHIFT moves the lights to the second functions)
      const now = this.rulesFor(dev, b.src).find((x) => !x.dir);
      if (now !== b) continue;
      seen.add(b.src);
      const t = this.host.registry.get(b.target) ?? (b.target === SHIFT_ID || b.target === LAYER_ID ? this.host.registry.known(b.target) : undefined);
      if (!t) continue;
      const v = t.get?.();
      if (v === undefined) continue;
      let val: number;
      if (t.kind === 'choice') {
        if (b.mode !== 'set') continue;
        const opts = t.options?.() ?? [];
        const want = b.option !== undefined ? opts.findIndex((x) => x.toLowerCase() === b.option!.toLowerCase()) : Math.round(b.value ?? 0);
        val = v === want ? 127 : 0;
      } else if (t.kind === 'level') {
        if (m[1] === 'note') { val = v > 0.01 ? 127 : 0; }
        else if (b.enc && b.enc !== 'abs') continue;            // ★ a relative encoder's ring: not every one takes a value back
        else val = Math.round(Math.max(0, Math.min(1, v)) * 127);
      } else if (t.kind === 'step') continue;
      else val = v >= 0.5 ? 127 : 0;
      const k = `${dev}|${b.src}`;
      if (this.ledLast.get(k) === val) continue;
      this.ledLast.set(k, val);
      const ch = (+m[2] - 1) & 15, num = +m[3] & 0x7f;
      out.push(m[1] === 'note' ? (val ? [0x90 | ch, num, val] : [0x80 | ch, num, 0]) : [0xb0 | ch, num, val]);
    }
    return out;
  }
  resetFeedback(dev?: string) {
    if (!dev) { this.ledLast.clear(); return; }
    for (const k of [...this.ledLast.keys()]) if (k.startsWith(dev + '|')) this.ledLast.delete(k);
  }
}

function axesOf(src: string): [number, number?] | null {
  const one = /^axis:(\d+)$/.exec(src);
  if (one) return [+one[1]];
  const two = /^axes:(\d+),(\d+)$/.exec(src);
  return two ? [+two[1], +two[2]] : null;
}
const ruleKey = (b: Binding) => `${b.src}|${b.dir ?? 0}|${b.layer ?? 0}|${b.when ?? ''}`;
/** Same control, same direction, same WHEN: one rule replaces the other (reassign). */
function sameSlot(a: Binding, b: Binding): boolean {
  return a.src === b.src && (a.dir ?? 0) === (b.dir ?? 0) && (a.layer ?? 0) === (b.layer ?? 0) && (a.when ?? '') === (b.when ?? '');
}

function runStep(t: Target, s: MacroStep) {
  switch (s.op) {
    case 'press': if (t.press) t.press(); else if (t.kind === 'toggle' && t.set) t.set((t.get?.() ?? 0) >= 0.5 ? 0 : 1); break;
    case 'set': t.set?.(Math.max(0, Math.min(1, s.v ?? 0))); break;
    case 'step': t.step?.(Math.round(s.v ?? 1)); break;
    case 'raw': if (s.raw !== undefined) t.setRaw?.(s.raw); break;
    case 'option': {
      const opts = t.options?.() ?? [];
      const i = opts.findIndex((x) => x.toLowerCase() === String(s.option ?? '').toLowerCase());
      if (i >= 0) t.set?.(i);
      break;
    }
  }
}

/** A control's name for people: "CC 16 · ch 1", "Note 36 · ch 10", "Button 3", "Axis X", "Key Q". */
export function srcLabel(src: string): string {
  const p = src.split(':');
  switch (p[0]) {
    case 'note': return `Note ${p[2]} · ch ${p[1]}`;
    case 'cc': return `CC ${p[2]} · ch ${p[1]}`;
    case 'pb': return `Pitch bend · ch ${p[1]}`;
    case 'pc': return `Program ${p[2]} · ch ${p[1]}`;
    case 'at': return `Pressure · ch ${p[1]}`;
    case 'btn': return `Button ${p[1]}`;
    case 'key': return `Key ${p.slice(1).join(':').replace(/^Key/, '')}`;
    case 'axis': return `Axis ${axisName(+p[1])}`;
    case 'axes': { const [a, b] = p[1].split(',').map(Number); return `Axes ${axisName(a)}+${axisName(b)}`; }
    default: return src;
  }
}
const axisName = (i: number) => ['X', 'Y', 'Z', 'Rx', 'Ry', 'Rz'][i] ?? String(i);

// ── Import / export ────────────────────────────────────────────────────────────────────────────────────────────────

/** The file a profile is shared as (Sloper's profile for his controller). */
export interface ProfileFile { kind: 'vibesdr-controller'; v: 1; device?: string; match?: string; name?: string; notes?: string;
                               profile: DeviceProfile; macros?: Macro[] }

export function exportProfile(store: CtlStore, dev: string): string {
  const p = store.devices[dev] ?? { bindings: [] };
  const used = new Set(p.bindings.map((b) => b.target).filter((t) => t.startsWith('macro:')).map((t) => t.slice(6)));
  const f: ProfileFile = { kind: 'vibesdr-controller', v: 1, device: dev, profile: p,
                           macros: store.macros.filter((m) => used.has(m.id)) };
  return JSON.stringify(f, null, 2);
}
export function exportAll(store: CtlStore): string { return JSON.stringify({ kind: 'vibesdr-controllers', ...store }, null, 2); }

const SRC_RE = /^(note:\d{1,2}:\d{1,3}|cc:\d{1,2}:\d{1,3}|pb:\d{1,2}|pc:\d{1,2}:\d{1,3}|at:\d{1,2}|btn:\d{1,3}|key:[\w.,\-+=<>/\\;'\[\]`#]{1,24}|axis:\d{1,2}|axes:\d{1,2},\d{1,2})$/;
const ENC = new Set(['abs', 'twos', 'offset64', 'signbit', 'incdec', 'pulse', 'button', 'position', 'velocity', 'delta', 'pair']);
const MODES = new Set(['auto', 'up', 'down', 'set', 'toggle', 'momentary', 'next', 'prev', 'press']);

export function checkBinding(x: unknown): Binding | null {
  if (!x || typeof x !== 'object') return null;
  const r = x as Record<string, unknown>;
  if (typeof r.src !== 'string' || !SRC_RE.test(r.src)) return null;
  if (typeof r.target !== 'string' || !/^[\w:.#\-|= /]{1,120}$/.test(r.target)) return null;
  const b: Binding = { src: r.src, target: r.target };
  if (typeof r.src2 === 'string') { if (!SRC_RE.test(r.src2)) return null; b.src2 = r.src2; }
  if (r.enc !== undefined) { if (!ENC.has(r.enc as string)) return null; b.enc = r.enc as Binding['enc']; }
  if (r.layer !== undefined) { if (r.layer !== 0 && r.layer !== 1) return null; if (r.layer) b.layer = 1; }
  if (r.mode !== undefined) { if (!MODES.has(r.mode as string)) return null; b.mode = r.mode as Binding['mode']; }
  if (r.dir !== undefined) { if (r.dir !== 1 && r.dir !== -1) return null; b.dir = r.dir; }
  if (r.when !== undefined) { if (typeof r.when !== 'string' || !/^[\w:.\-]{1,40}$/.test(r.when)) return null; b.when = r.when; }
  for (const k of ['value', 'value2', 'sens', 'span', 'accelAmt', 'lo', 'hi'] as const) {
    if (r[k] !== undefined) { if (typeof r[k] !== 'number' || !Number.isFinite(r[k])) return null; (b as any)[k] = r[k]; }
  }
  if (r.takeover !== undefined) { if (!['pickup', 'jump', 'relative'].includes(r.takeover as string)) return null; b.takeover = r.takeover as Binding['takeover']; }
  if (r.curve !== undefined) { if (!['linear', 'log', 'exp'].includes(r.curve as string)) return null; b.curve = r.curve as Binding['curve']; }
  for (const k of ['invert', 'accel', 'led'] as const) if (typeof r[k] === 'boolean') (b as any)[k] = r[k];
  if (typeof r.option === 'string') b.option = r.option.slice(0, 40);
  if (typeof r.name === 'string') b.name = r.name.slice(0, 40);
  return b;
}

export function checkProfile(x: unknown): DeviceProfile | null {
  if (!x || typeof x !== 'object') return null;
  const r = x as Record<string, any>;
  if (!Array.isArray(r.bindings) || r.bindings.length > 512) return null;
  const bindings: Binding[] = [];
  for (const b of r.bindings) { const c = checkBinding(b); if (!c) return null; bindings.push(c); }
  const p: DeviceProfile = { bindings };
  if (r.output !== undefined && r.output !== null) { const t = checkTemplate(r.output); if (!t) return null; p.output = t; }
  if (typeof r.preset === 'string') p.preset = r.preset.slice(0, 60);
  if (r.off === true) p.off = true;
  if (r.outputOn === true) p.outputOn = true;
  if (r.hideControls === true) p.hideControls = true;
  if (Array.isArray(r.controls) && r.controls.length <= 256) {
    const rows: ControlRow[] = [];
    for (const c of r.controls) {
      if (!c || typeof c !== 'object' || typeof c.src !== 'string' || !SRC_RE.test(c.src)) continue;
      if (!['button', 'updown', 'encoder', 'slider', 'axis'].includes(c.type)) continue;
      const row: ControlRow = { src: c.src, type: c.type };
      if (typeof c.src2 === 'string' && SRC_RE.test(c.src2)) row.src2 = c.src2;
      if (typeof c.name === 'string') row.name = c.name.slice(0, 40);
      if (typeof c.enc === 'string' && ENC.has(c.enc)) row.enc = c.enc;
      rows.push(row);
    }
    p.controls = rows;
  }
  return p;
}

export function checkMacro(x: unknown): Macro | null {
  if (!x || typeof x !== 'object') return null;
  const r = x as Record<string, unknown>;
  if (typeof r.id !== 'string' || !/^[\w-]{1,40}$/.test(r.id) || typeof r.name !== 'string' || !Array.isArray(r.steps) || r.steps.length > 64) return null;
  const steps: MacroStep[] = [];
  for (const s of r.steps) {
    if (!s || typeof s !== 'object') return null;
    const q = s as Record<string, unknown>;
    if (typeof q.target !== 'string' || q.target.length > 120 || !['press', 'set', 'step', 'raw', 'option'].includes(q.op as string)) return null;
    const st: MacroStep = { target: q.target, op: q.op as MacroStep['op'] };
    if (typeof q.v === 'number' && Number.isFinite(q.v)) st.v = q.v;
    if (typeof q.raw === 'number' || typeof q.raw === 'string') st.raw = typeof q.raw === 'string' ? q.raw.slice(0, 40) : q.raw;
    if (typeof q.option === 'string') st.option = q.option.slice(0, 40);
    if (typeof q.wait === 'number' && q.wait >= 0 && q.wait <= 10000) st.wait = q.wait;
    steps.push(st);
  }
  return { id: r.id, name: r.name.slice(0, 40), steps };
}

export type Imported =
  | { kind: 'profile'; device?: string; match?: string; name?: string; notes?: string; profile: DeviceProfile; macros: Macro[] }
  | { kind: 'all'; store: CtlStore };

/** Read a shared file: one controller's profile (or a preset), or everything. null = not ours / not valid. */
export function importJson(text: string): Imported | null {
  let x: any;
  try { x = JSON.parse(text); } catch { return null; }
  if (!x || typeof x !== 'object' || text.length > 512 * 1024) return null;
  const macrosOf = (a: unknown): Macro[] | null => {
    if (a === undefined) return [];
    if (!Array.isArray(a) || a.length > 200) return null;
    const out: Macro[] = [];
    for (const m of a) { const c = checkMacro(m); if (!c) return null; out.push(c); }
    return out;
  };
  if (x.kind === 'vibesdr-controller') {
    const p = checkProfile(x.profile);
    const macros = macrosOf(x.macros);
    if (!p || !macros) return null;
    return { kind: 'profile', device: typeof x.device === 'string' ? x.device.slice(0, 120) : undefined,
             match: typeof x.match === 'string' ? x.match.slice(0, 200) : undefined,
             name: typeof x.name === 'string' ? x.name.slice(0, 80) : undefined,
             notes: typeof x.notes === 'string' ? x.notes.slice(0, 4000) : undefined, profile: p, macros };
  }
  if (x.kind === 'vibesdr-controllers' && x.v === 1 && x.devices && typeof x.devices === 'object') {
    const store = emptyStore();
    const names = Object.keys(x.devices);
    if (names.length > 64) return null;
    for (const n of names) { const p = checkProfile(x.devices[n]); if (!p) return null; store.devices[n.slice(0, 120)] = p; }
    const macros = macrosOf(x.macros);
    if (!macros) return null;
    store.macros = macros;
    return { kind: 'all', store };
  }
  return null;
}

/** Read the saved store (localStorage / app storage); anything unreadable is a fresh one. */
export function loadStore(text: string | null | undefined): CtlStore {
  if (!text) return emptyStore();
  let r: Imported | null = null;
  try { r = importJson(text.includes('"kind"') ? text : JSON.stringify({ kind: 'vibesdr-controllers', ...JSON.parse(text) })); } catch { r = null; }
  return r?.kind === 'all' ? r.store : emptyStore();
}
export function saveStoreText(s: CtlStore): string { return JSON.stringify({ kind: 'vibesdr-controllers', ...s }); }
