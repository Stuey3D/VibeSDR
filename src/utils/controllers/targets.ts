/**
 * ★★★ THE TARGET REGISTRY — every function a controller can be assigned to (beta98, Stuart 11-28: "learn mode should
 * work like a TV universal remote and allow all functions to be assigned to all controls"; "expand it far beyond our
 * controller support").
 *
 * ONE list of targets, for every input kind (MIDI, game controller buttons and axes, keyboard keys, a TV remote's keys,
 * an HID joystick axis). The UI REGISTERS its controls here — so a control added to the receiver is learnable with no
 * code in the controller layer, and a control the current radio does not have (an RSP's IF gain on an RTL) is simply
 * not listed (AGENTS.md: "a control that only works on one radio should not be there").
 *
 *   register(target)      one target the host knows by name (tune, zoom, volume, squelch, mode = USB …)
 *   provide(fn)           a PROVIDER: a function returning targets on demand — the web page's DOM scan (every slider,
 *                         drop-down, toggle and seg group on the page), the mode list, the bookmark slots, the macros.
 *                         Asked again each time, so the list follows what the page shows NOW.
 *
 * Five kinds — the universal-remote adapters (adapters.ts) turn ANY physical control into any of them:
 *   step     a relative action with no position: tune by n steps, zoom by n. (Encoder → n; knob → its movement; key → ±1.)
 *   level    a continuous value 0…1: volume, squelch, NR, a gain, waterfall contrast. (Knob → set; encoder → nudge;
 *            button → up / down / set a value / toggle between two.)
 *   toggle   on / off with a readable state: mute, AGC, a decoder. (Button → flip or momentary; knob → threshold.)
 *   press    a one-shot with no state: enter, back, swap VFO, open DECODERS, a macro. (Knob → fires crossing upward.)
 *   choice   one of a list: mode, band, step size. (Encoder → next / prev; fader → select by position; button → next,
 *            prev, or one given option.)
 *
 * ★ PURE — no DOM, no React Native. Shared by the web page (web/client/src/controllers.ts) and the app.
 * ★ `radio: true` marks a target that changes what OTHER listeners hear (the dial, the mode, a gain, the shared DSP).
 *   The engine asks the host's gate before acting on one (THE SHARED-DIAL CONTRACT: a MIDI tune on a locked dial is an
 *   ASK TO TUNE nudge, never a tune). Never bypassed: see engine.ts act().
 */
export type TargetKind = 'step' | 'level' | 'toggle' | 'press' | 'choice';

export interface Target {
  id: string;
  label: string;
  /** For the learn card's grouping ('TUNING', 'AUDIO', 'RECEIVER', 'WATERFALL', 'DECODERS', 'MACROS' …). */
  category: string;
  kind: TargetKind;
  /** Changes the radio for everybody on it — the host's gate is asked first (the shared dial). */
  radio?: boolean;
  /** Still present and usable now (a radio-specific row hidden, a decoder not offered: false). Default true. */
  available?(): boolean;
  /** step: move by n (signed, already accelerated). `turned` = it came from an encoder, a knob or an axis turned (not a
   *  button) — ★★ 12-11 the 'tune' target steps fine when one is turned SLOWLY (fineBySpeed EncoderFine). */
  step?(n: number, turned?: boolean): void;
  /** level 0…1; toggle 1 / 0; choice the index. undefined = cannot be read (no LED, no pick-up). */
  get?(): number | undefined;
  /** level 0…1; toggle 1 / 0; choice the index. */
  set?(v: number): void;
  /** choice: the option labels, in order. */
  options?(): string[];
  /** press (and a toggle that is flipped by pressing it). */
  press?(): void;
  /** level: how many button presses cross the range (a button bound to volume UP). Default 20. */
  detents?: number;
  /** A raw value in the control's own units, for macros (Hz for the dial, the mode's name …). */
  setRaw?(v: number | string): void;
  getRaw?(): number | string | undefined;
  /** Extra words the learn card's search matches ('noise reduction' for NR). */
  keywords?: string;
  /** Never offered in the lists (a macro-only target: the dial's frequency) — get() still finds it. */
  hidden?: boolean;
}

export type Provider = () => Target[];

export class TargetRegistry {
  private fixed = new Map<string, Target>();
  private providers = new Set<Provider>();
  private cache: Map<string, Target> | null = null;
  private cacheAt = 0;
  /** ms a provider scan is reused for (a burst of MIDI messages must not rescan the page 200 times a second). */
  constructor(private now: () => number = () => Date.now(), private cacheMs = 500) {}

  register(t: Target): () => void {
    this.fixed.set(t.id, t);
    this.cache = null;
    return () => { if (this.fixed.get(t.id) === t) { this.fixed.delete(t.id); this.cache = null; } };
  }
  provide(p: Provider): () => void {
    this.providers.add(p);
    this.cache = null;
    return () => { this.providers.delete(p); this.cache = null; };
  }
  /** Forget the provider scan (a panel opened, the radio changed). */
  invalidate() { this.cache = null; }

  private all(): Map<string, Target> {
    const t = this.now();
    if (this.cache && t - this.cacheAt < this.cacheMs) return this.cache;
    const m = new Map<string, Target>();
    for (const p of this.providers) {
      let list: Target[] = [];
      try { list = p(); } catch { /* a provider's fault never takes the rest down */ }
      for (const x of list) if (x && x.id && !m.has(x.id)) m.set(x.id, x);
    }
    // ★ Named targets win over a scanned copy of the same id.
    for (const [k, v] of this.fixed) m.set(k, v);
    this.cache = m; this.cacheAt = t;
    return m;
  }

  /** The target by id, or undefined if it is unknown or not available now. */
  get(id: string): Target | undefined {
    let t = this.all().get(id);
    if (!t) { this.cache = null; t = this.all().get(id); }   // ★ a control that appeared since the last scan
    return t && isAvailable(t) ? t : undefined;
  }
  /** Known at all (available or not) — a binding to a hidden control is kept, and shown as "not on this radio". */
  known(id: string): Target | undefined { return this.all().get(id); }

  /** Every available target, in category then label order. */
  list(): Target[] {
    return [...this.all().values()].filter((t) => !t.hidden && isAvailable(t))
      .sort((a, b) => catRank(a.category) - catRank(b.category) || a.category.localeCompare(b.category) || a.label.localeCompare(b.label));
  }
  /** The learn card's search: every word must match the label, category, id or keywords. */
  search(q: string): Target[] {
    const words = q.toLowerCase().split(/\s+/).filter(Boolean);
    if (!words.length) return this.list();
    return this.list().filter((t) => {
      const hay = `${t.label} ${t.category} ${t.id} ${t.keywords ?? ''}`.toLowerCase();
      return words.every((w) => hay.includes(w));
    });
  }
  byCategory(q = ''): [string, Target[]][] {
    const out = new Map<string, Target[]>();
    for (const t of this.search(q)) { const l = out.get(t.category) ?? []; l.push(t); out.set(t.category, l); }
    return [...out.entries()];
  }
}

function isAvailable(t: Target): boolean {
  try { return t.available ? t.available() !== false : true; } catch { return false; }
}

/** The learn card lists the everyday groups first. */
const CAT_ORDER = ['TUNING', 'AUDIO', 'MODE', 'VFO', 'NAVIGATION', 'BOOKMARKS', 'RECEIVER', 'FILTER', 'NOISE', 'WATERFALL',
                   'SPECTRUM', 'DECODERS', 'MAP', 'PANELS', 'MACROS', 'CONTROLLER'];
function catRank(c: string): number { const i = CAT_ORDER.indexOf(c); return i < 0 ? CAT_ORDER.length : i; }

/** A level target's value from a raw range (a slider's min / max / step). */
export function normOf(v: number, min: number, max: number): number {
  return max > min ? Math.max(0, Math.min(1, (v - min) / (max - min))) : 0;
}
/** …and back, snapped to the range's step. */
export function rawOf(n: number, min: number, max: number, step = 0): number {
  const v = min + Math.max(0, Math.min(1, n)) * (max - min);
  if (!(step > 0)) return v;
  const s = Math.round((v - min) / step) * step + min;
  // ★ Fix float dust (0.1 steps): as many decimals as the step has.
  const dec = (String(step).split('.')[1] ?? '').length;
  return Math.max(min, Math.min(max, +s.toFixed(dec)));
}
