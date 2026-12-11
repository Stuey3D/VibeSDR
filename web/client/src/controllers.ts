/**
 * ★★★ CONTROLLERS ON THE WEB PAGE (beta98) — MIDI (Web MIDI), game controllers' buttons and axes, keyboard and TV-remote
 * keys, HID joysticks, all through ONE learn card and ONE engine (src/utils/controllers/). Stuart, 11-28: "learn mode
 * should work like a TV universal remote and allow all functions to be assigned to all controls" — "I want ours to be
 * easy to set up and use" — "plug and play where we can; where we can't, a 5-minute setup".
 *
 *  PLUG IN   a known device (a preset matches its name — Sloper's "Teensy MIDI", any Mackie surface, an X-Touch Mini)
 *            just works, no setup. An unknown one: "New controller found: X. Set it up?" → move every control once →
 *            "Here's a suggested layout. Try it, or set it up yourself."
 *  MAP       "Move a control" → "What should it do?" (a short list first; More… is everything, searchable, by
 *            category) → "Success: control mapped." → the other direction. Touch a control in the list to see / change
 *            it. The type / range steps and everything else (sensitivity, SHIFT / WHEN, macros, the screen, import /
 *            export) sit under ADVANCED, off the main path.
 *  TARGETS   the receiver's named actions (main.ts registers them: tune ×4 speeds, zoom, volume, squelch, mode, step,
 *            VFO A/B, the D-pad actions …) PLUS every control the page draws — each slider, drop-down, toggle and seg
 *            group with an id is learnable automatically (domTargets), so a new control needs no code here and a
 *            control the radio does not have (hidden) is simply not offered.
 *  SHARED    every radio target asks the gate (main.ts: the dial locked → the ASK TO TUNE nudge, nothing sent); the
 *  DIAL      tune targets go through main.ts nudge() → SpectrumClient.tune(), the one eased, gated tune path.
 *
 * ★ Safari has no Web MIDI: nothing MIDI is drawn there (no dead control) — pads and keys still learn.
 * ★ Nothing runs without a controller: no MIDI request until the card asks (or the browser already granted it), no
 *   timers until something moves, the output pump only for a device whose screen / lights are switched ON.
 */
import { TargetRegistry, normOf, rawOf, type Target } from '../../../src/utils/controllers/targets';
import { CtlEngine, loadStore, saveStoreText, exportProfile, exportAll, importJson, srcLabel, type Binding, type CtlStore, type EngineEvent } from '../../../src/utils/controllers/engine';
import { mergeCtlStores } from '../../../src/utils/settingsFile';   // ★★ b100 the settings file's import adds
import { LearnWizard, ruleText as ruleTextRaw, quickActions, suggestLayout, controlName, rowTargets, typeOfBinding, TYPE_WORDS, WHEN_CHOICES, plainControlName, plainDetected,
         type Action, type ControlRow, type CtlType, type Detected } from '../../../src/utils/controllers/wizard';
import { OutputPump, VIBESDR_DISPLAY, MACKIE_LCD, deriveLines, type OutputState, type OutputTemplate } from '../../../src/utils/controllers/output';
import { PRESETS, presetFor, presetProfile } from '../../../src/utils/controllers/presets';
import { setPadExtension, padAct, noteControllerDrive, noteHandInput, onDriveInput, pushBack } from './gamepad';
import type { KeyAction } from '../../../src/utils/keyActions';
import { FINE_SENS, FINE_SENS_LABEL, parseFineSens, type FineSens } from '../../../src/utils/fineBySpeed';
import { EncoderFine, tunesByTurning } from '../../../src/utils/controllers/encoderFine';

/** What the receiver gives the controller layer (main.ts). */
export interface CtlReceiver {
  /** n steps of the step × scale (0.1 fine, 1, 10 fast, 100) — through main.ts nudge(), the gated, eased tune path.
   *  ★★ 12-11 fine = the 'tune' wheel turned slowly: a tenth of the step ON THE FINE GRID (main.ts fineNudge), where offered. */
  tune(n: number, scale: number, fine?: boolean): void;
  zoom(n: number): void;
  volume(): number; setVolume(v: number): void;
  muted(): boolean; setMuted(on: boolean): void;
  /** 0…1 over the squelch bar's scale; 0 = off. */
  squelch(): number; setSquelch(v: number): void;
  modes(): string[]; mode(): string; setMode(m: string): void;
  steps(): number[]; step(): number; setStep(hz: number): void; stepLabel(hz: number): string;
  swapVfo(): void; abOn(): boolean;
  /** ★★ 12-11 the FINE key (main.ts fineArm): offered here, on now, turn on / off. */
  fineOffered(): boolean; fineOn(): boolean; setFine(on: boolean): void;
  freq(): number; setFreq(hz: number): void;
  openFreqEntry(): void;
  openMenu(): void;
  /** ★ THE SHARED DIAL: true = go ahead; false = locked (the ASK TO TUNE nudge has been shown). */
  dialFree(): boolean;
  /** An element whose change is heard by everybody on the radio (index.html's shielded controls). */
  isRadioEl(el: Element): boolean;
  /** A rule's WHEN (map open, DAB …). */
  cond(when: string): boolean;
  /** For the controller's screen. */
  outputState(): OutputState;
  /** ★★ Phase 2 BOOKMARKS: the listener's list as the bookmarks card shows it (this browser's, then the receiver's). */
  bookmarks(): CtlBookmark[];
  tuneBookmark(b: CtlBookmark): void;
  /** Save what is playing now as a bookmark in this browser (the card's ADD). */
  storeBookmark(): void;
  /** Open / close the card as a panel (main.ts PANELS). */
  togglePanel(id: string): void;
  isPanelOpen(id: string): boolean;
}

export interface CtlBookmark { name: string; frequency: number; mode?: string; sid?: number; bwLo?: number | null; bwHi?: number | null }

const STORE_KEY = 'vibe.controllers';
const MIDI_WANTED = 'vibe.midiWanted';
const CARD = 'ctlCard';

let R: CtlReceiver | null = null;
export const registry = new TargetRegistry(() => performance.now());
let engine: CtlEngine;
let wizard: LearnWizard;
let midi: MIDIAccess | null = null;
const midiSupported = typeof navigator !== 'undefined' && typeof (navigator as any).requestMIDIAccess === 'function';
const pumps = new Map<string, OutputPump>();
let tickTimer: ReturnType<typeof setInterval> | null = null;
let outTimer: ReturnType<typeof setInterval> | null = null;
let selDev: string | null = null;
let advanced = false;
let moreList = false;
let search = '';
let lastInput: { dev: string; src: string; text: string; at: number } | null = null;
const undo: string[] = [];
let scanning: string | null = null;      // the device being scanned ("move every control once")
let suggestFor: string | null = null;
const offered = new Set<string>();      // devices already asked "Set it up?" this session
/** A macro being recorded: its id and name; the steps are the engine's (engine.recordStart — page clicks AND controller actions). */
let recording: { id: string; name: string } | null = null;

// ── Store ─────────────────────────────────────────────────────────────────────────────────────────────────────────

function readStore(): CtlStore {
  try { return loadStore(localStorage.getItem(STORE_KEY)); } catch { return loadStore(null); }
}
function writeStore(s: CtlStore) {
  try { localStorage.setItem(STORE_KEY, saveStoreText(s)); } catch { /* private window: this session only */ }
}
/* ★★ b100 SAVE FOR ALL AND THE SETTINGS FILE (portable.ts, src/utils/settingsFile.ts — Stuart 11-29: "all mapped midi
 *  controls need to transfer too"). The mappings as the store keeps them, and a way in for ones that came from elsewhere. */
/** Every mapping and macro now (the engine's, or what is saved before the engine starts). */
export function ctlStoreNow(): CtlStore { return engine ? engine.store : readStore(); }
/** Put in mappings from the all-servers store or a settings file: `merge` adds them (a controller in them replaces the
 *  same controller here), else they replace what is here. UNDO brings back what was here. Saved, and in use at once. */
export function ctlStoreAdopt(s: CtlStore, merge: boolean): void {
  if (!engine) { writeStore(merge ? mergeCtlStores(readStore(), s) : s); return; }
  snapshot();
  engine.store = merge ? mergeCtlStores(engine.store, s) : s;
  writeStore(engine.store);
  registry.invalidate();
  pumps.clear();
  startOutput();
  render();
}
/** The store's saved text was written under us (portable.ts adoptExtras at load): read it again. */
export function ctlStoreReload(): void { if (engine) { engine.store = readStore(); registry.invalidate(); pumps.clear(); startOutput(); render(); } }

/** Before every change the user makes: one level of undo each (up to 20). */
function snapshot() { undo.push(saveStoreText(engine.store)); if (undo.length > 20) undo.shift(); }

/* ★★ b100 page diet (Stuart 11-29): the card's CSS travels with this file instead of every first visit's page (it was
 *  index.html's; moved verbatim). In the document before the card is ever made, so its open transition is unchanged. */
const CTL_CSS = `/* ── ★★★ beta98 THE CONTROLLERS CARD (controllers.ts) — a panel like the guide: back, Escape and a click away close it ── */
#ctlCard {
  position: fixed; top: 50%; left: 50%; z-index: 110;
  width: min(96vw, 760px); max-height: 92vh; max-height: 92dvh; overflow-y: auto; scrollbar-gutter: stable;
  background: var(--ov-panel98, rgba(8,6,2,0.98)); border: 1px solid var(--btn-border);
  border-radius: 12px; padding: 12px 16px 16px; box-sizing: border-box;
  box-shadow: var(--ov-panel-shadow, 0 24px 60px rgba(0,0,0,0.7), 0 0 0 100vmax rgba(0,0,0,0.55));
  transform: translate(-50%, -48%) scale(0.97); opacity: 0; visibility: hidden;
  transition: opacity .14s ease-out, transform .14s ease-out, visibility .14s;
  color: var(--text, #e9dcc6); font-size: 14px; line-height: 1.45;
}
#ctlCard.open { opacity: 1; visibility: visible; transform: translate(-50%, -50%) scale(1); }
#ctlCard .ctlHead { display: flex; justify-content: space-between; align-items: center; color: var(--amber); letter-spacing: .14em; font-weight: 700; }
#ctlCard h3 { margin: 4px 0 6px; color: var(--amber); font-size: 15px; letter-spacing: .06em; }
#ctlCard h4 { margin: 8px 0 4px; color: var(--dim, #8d8173); font-size: 12px; letter-spacing: .1em; }
#ctlCard .ctlSub { margin-top: 14px; font-size: 12px; letter-spacing: .14em; color: var(--dim, #8d8173); }
#ctlCard .ctlBox { border: 1px solid var(--bar-border, rgba(255,180,60,0.25)); border-radius: 10px; padding: 10px 12px; margin: 10px 0; }
#ctlCard .ctlBox p { margin: 4px 0 8px; }
#ctlCard .ctlDim { color: var(--dim, #8d8173); font-size: 13px; }
#ctlCard .ctlOk { color: #7cff9b; font-weight: 700; }
#ctlCard .ctlStep { font-size: 16px; font-weight: 700; }
#ctlCard .ctlDet { color: #7cff9b; }
#ctlCard .ctlBar, #ctlCard .ctlActs, #ctlCard .ctlDevs { display: flex; flex-wrap: wrap; gap: 6px; margin: 8px 0; }
#ctlCard .ctlLast { min-height: 1.4em; margin: 4px 0; color: #7cff9b; font-size: 13px; }
#ctlCard .ctlRows { display: flex; flex-direction: column; gap: 4px; }
#ctlCard .ctlRow { display: grid; grid-template-columns: 14px minmax(0, 1fr) auto; grid-template-areas: "led name type" "led to to";
  gap: 0 8px; align-items: center; text-align: left; background: transparent; color: inherit; font: inherit;
  border: 1px solid var(--bar-border, rgba(255,180,60,0.25)); border-radius: 8px; padding: 6px 10px; cursor: pointer; }
#ctlCard .ctlRow:hover { border-color: var(--amber); }
#ctlCard .ctlLed { grid-area: led; width: 10px; height: 10px; border-radius: 50%; background: #3a332b; transition: background .08s; }
#ctlCard .ctlRow.ctlLive { border-color: #7cff9b; }
#ctlCard .ctlRow.ctlLive .ctlLed { background: #7cff9b; box-shadow: 0 0 8px #7cff9b; }
#ctlCard .ctlName { grid-area: name; font-weight: 700; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
#ctlCard .ctlType { grid-area: type; color: var(--dim, #8d8173); font-size: 12px; }
#ctlCard .ctlTo { grid-area: to; color: var(--dim, #8d8173); font-size: 13px; overflow-wrap: anywhere; }
#ctlCard .ctlRule { border-top: 1px solid var(--bar-border, rgba(255,180,60,0.2)); padding: 6px 0; }
#ctlCard .ctlRuleKeys { display: flex; gap: 6px; margin-top: 4px; }
#ctlCard .ctlSl { display: flex; align-items: center; gap: 8px; font-size: 12px; color: var(--dim, #8d8173); margin: 4px 0; }
#ctlCard .ctlSl input[type=range] { flex: 1; min-width: 0; }
#ctlCard .ctlAdvTg { margin-top: 14px; }
#ctlCard .ctlAdv .seg, #ctlCard .ctlWiz .seg { display: flex; flex-wrap: wrap; gap: 6px; justify-content: flex-start; }
#ctlCard .ctlRules { padding-left: 18px; margin: 6px 0 10px; }
#ctlCard input[type=search], #ctlCard input:not([type]) , #ctlCard select { background: var(--well, #1a1713); color: inherit; border: 1px solid var(--btn-border);
  border-radius: 6px; padding: 6px 8px; font: inherit; max-width: 100%; box-sizing: border-box; }
#ctlCard input[type=search] { width: 100%; }
#ctlCard .ctlHelp { margin-top: 14px; padding-top: 8px; border-top: 1px solid var(--bar-border, rgba(255,180,60,0.2)); color: var(--dim, #8d8173); font-size: 12px; }
#ctlToast { position: fixed; left: 50%; bottom: 24px; transform: translateX(-50%); z-index: 9600; max-width: min(92vw, 560px);
  background: var(--ov-warn, rgba(40,10,0,0.94)); color: #ffb833; border: 1px solid rgba(255,120,0,0.6); border-radius: 8px;
  padding: 8px 14px; font: 13px ui-monospace, monospace; text-align: center; display: flex; gap: 8px; align-items: center; flex-wrap: wrap; justify-content: center; }
@media (max-width: 520px) { #ctlCard { padding: 10px 12px 14px; } #ctlCard .ctlRow { grid-template-areas: "led name name" "led type type" "led to to"; } }
`;
function injectCss() {
  if (document.getElementById('ctlCss')) return;
  const st = document.createElement('style'); st.id = 'ctlCss'; st.textContent = CTL_CSS; document.head.appendChild(st);
}

// ── Init ──────────────────────────────────────────────────────────────────────────────────────────────────────────

export function initControllers(r: CtlReceiver): void {
  R = r;
  injectCss();
  registerNamed(r);
  registry.provide(domTargets);
  engine = new CtlEngine({
    registry,
    gate: (t) => r.dialFree(),
    cond: (w) => r.cond(w),
    send: (dev, bytes) => sendTo(dev, bytes),
    save: (s) => writeStore(s),
    notify: (e) => onEngine(e),
  }, readStore());
  wizard = new LearnWizard(engine, registry);
  wizard.onChange = () => { kick(); render(); };
  setPadExtension({ frame: padFrame, key: keyIn });
  initHide();
  window.addEventListener('keyup', (e) => { if (!R || typing(e.target)) return; const src = keySrc(e); if (engine.owns('keyboard', src)) engine.input({ dev: 'keyboard', button: src, down: false }, performance.now()); }, true);
  // ★ recording a macro: the page's own controls, as they are pressed
  document.addEventListener('click', recordClick, true);
  document.addEventListener('change', recordChange, true);
  // ★ the browser already granted MIDI to this page (or the user connected before): connect quietly, no prompt
  if (midiSupported) {
    let wanted = false;
    try { wanted = localStorage.getItem(MIDI_WANTED) === '1'; } catch { /* no storage */ }
    const p = (navigator as any).permissions?.query?.({ name: 'midi' });
    if (p && typeof p.then === 'function') p.then((st: PermissionStatus) => { if (st.state === 'granted' || wanted) void connectMidi(false); }).catch(() => { if (wanted) void connectMidi(false); });
    else if (wanted) void connectMidi(false);
  }
}

export function openControllers(): void {
  if (!R) return;
  ensureCard();
  if (!R.isPanelOpen(CARD)) R.togglePanel(CARD);
  render();
}

/** The engine's clock runs only while something is busy (a held key, a macro, the wizard listening). */
function kick() {
  if (tickTimer || !engine.busy()) return;
  tickTimer = setInterval(() => {
    engine.tick(performance.now());
    if (scanning || engine.capture || isOpen()) render(true);
    if (!engine.busy()) { clearInterval(tickTimer!); tickTimer = null; }
  }, 50);
}

// ── The named targets (the receiver's own actions) ──────────────────────────────────────────────────────────────

/* ★★ 12-11 FINE BY SPEED (Stuart): a wheel or knob on 'Tune' turned SLOWLY — click … click — steps a tenth of the step;
 *  turned at speed it steps the step. Only 'tune' (tune:fine / coarse / x100 keep their scale), only a control TURNED
 *  (never a button). How slow counts: the card's SLOW WHEEL = FINE, one setting for every controller in this browser. */
const WHEEL_FINE_KEY = 'vibe.wheelFine';
let wheelFine: FineSens | null = null;
function wheelFineSens(): FineSens {
  if (wheelFine === null) { try { wheelFine = parseFineSens(localStorage.getItem(WHEEL_FINE_KEY)); } catch { wheelFine = parseFineSens(null); } }
  return wheelFine;
}
function setWheelFine(v: FineSens) { wheelFine = v; try { localStorage.setItem(WHEEL_FINE_KEY, v); } catch { /* private window */ } }
const encFine = new EncoderFine();

function registerNamed(r: CtlReceiver) {
  const T = (t: Target) => registry.register(t);
  const tune = (id: string, label: string, scale: number, kw: string) => T({ id, label, category: 'TUNING', kind: 'step', radio: true,
    step: (n, turned) => {
      noteControllerDrive();
      const fine = id === 'tune' && !!turned && encFine.feed(n, performance.now(), wheelFineSens());
      r.tune(n, scale, fine);
    }, keywords: `tuning frequency dial wheel ${kw}`,
    setRaw: (v) => r.setFreq(+v), getRaw: () => r.freq() });
  tune('tune', 'Tune', 1, 'vfo');
  tune('tune:fine', 'Tune fine (step ÷ 10)', 0.1, 'slow');
  tune('tune:coarse', 'Tune fast (step × 10)', 10, 'coarse');
  tune('tune:x100', 'Tune very fast (step × 100)', 100, 'coarse');
  T({ id: 'freq:set', label: 'Frequency (macros)', category: 'TUNING', kind: 'press', radio: true, press: () => {}, hidden: true,
      setRaw: (v) => r.setFreq(+v), getRaw: () => r.freq() });
  T({ id: 'freq:entry', label: 'Type a frequency', category: 'TUNING', kind: 'press', press: () => r.openFreqEntry(), keywords: 'keypad entry' });
  T({ id: 'zoom', label: 'Zoom', category: 'TUNING', kind: 'step', step: (n) => { noteControllerDrive(); r.zoom(n); }, keywords: 'span waterfall' });
  T({ id: 'audio:volume', label: 'Volume', category: 'AUDIO', kind: 'level', get: () => r.volume(), set: (v) => r.setVolume(v), keywords: 'loudness' });
  T({ id: 'audio:mute', label: 'Mute', category: 'AUDIO', kind: 'toggle', get: () => (r.muted() ? 1 : 0), set: (v) => r.setMuted(v >= 0.5), keywords: 'silence' });
  T({ id: 'audio:squelch', label: 'Squelch', category: 'AUDIO', kind: 'level', get: () => r.squelch(), set: (v) => r.setSquelch(v), keywords: 'sql gate' });
  T({ id: 'mode', label: 'Mode', category: 'MODE', kind: 'choice', radio: true, options: () => r.modes().map((m) => m.toUpperCase()),
      get: () => r.modes().indexOf(r.mode()), set: (i) => { const m = r.modes()[i]; if (m) r.setMode(m); },
      setRaw: (v) => r.setMode(String(v).toLowerCase()), getRaw: () => r.mode(), keywords: 'demodulator am fm usb lsb cw' });
  T({ id: 'step', label: 'Step size', category: 'TUNING', kind: 'choice', options: () => r.steps().map((s) => r.stepLabel(s)),
      get: () => r.steps().indexOf(r.step()), set: (i) => { const s = r.steps()[i]; if (s) r.setStep(s); }, keywords: 'tuning step' });
  T({ id: 'vfo:swap', label: 'Swap VFO A / B', category: 'VFO', kind: 'press', available: () => r.abOn(), press: () => r.swapVfo(), keywords: 'split ab' });
  // ★★ 12-11 the FINE key as a BUTTON (Stuart: "a midi controller without rotary encoders") — tune:fine is the encoder's
  T({ id: 'vfo:fine', label: 'FINE tuning (on / off)', category: 'TUNING', kind: 'toggle', available: () => r.fineOffered(),
      get: () => (r.fineOn() ? 1 : 0), set: (v) => r.setFine(v >= 0.5), keywords: 'fine slow step tenth' });
  const nav = (a: KeyAction, label: string) => T({ id: `nav:${a === 'enter' || a === 'back' ? a : a}`, label, category: 'NAVIGATION', kind: 'press',
    press: () => { noteControllerDrive(); padAct(a); }, keywords: 'highlight dpad cursor' });
  nav('up', 'Highlight up'); nav('down', 'Highlight down'); nav('left', 'Highlight left'); nav('right', 'Highlight right');
  nav('enter', 'Enter (select)'); nav('back', 'Back (close)');
  T({ id: 'nav:menu', label: 'Open the menu', category: 'NAVIGATION', kind: 'press', press: () => r.openMenu(), keywords: 'settings' });
  // ★★ Phase 2 BOOKMARKS: next / previous by frequency from the dial, recall a slot (its place in the list), store
  const bms = () => r.bookmarks();
  const byFreq = () => bms().slice().sort((a, b) => a.frequency - b.frequency);
  T({ id: 'bookmark:step', label: 'Bookmark (next / previous)', category: 'BOOKMARKS', kind: 'step', radio: true,
      available: () => bms().length > 0, keywords: 'memory memories station preset',
      step: (n) => {
        const list = byFreq(); if (!list.length) return;
        const f = r.freq();
        // ★ from the dial, not from a remembered index: the next one above (or below) where you are now
        let i = n > 0 ? list.findIndex((b) => b.frequency > f + 1) : (() => { let k = -1; list.forEach((b, j) => { if (b.frequency < f - 1) k = j; }); return k; })();
        if (i < 0) i = n > 0 ? 0 : list.length - 1;                      // wrap round, as the mode key does
        i = Math.max(0, Math.min(list.length - 1, i + (n > 0 ? n - 1 : n + 1)));
        r.tuneBookmark(list[i]);
      } });
  T({ id: 'bookmark', label: 'Bookmark', category: 'BOOKMARKS', kind: 'choice', radio: true, available: () => bms().length > 0,
      options: () => bms().map((b) => b.name), keywords: 'memory recall station',
      get: () => { const f = r.freq(); return bms().findIndex((b) => Math.abs(b.frequency - f) < 2); },
      set: (i) => { const b = bms()[i]; if (b) r.tuneBookmark(b); } });
  for (let n = 1; n <= 12; n++) {
    T({ id: `bookmark:slot${n}`, get label() { const b = bms()[n - 1]; return `Bookmark ${n}${b ? ` (${b.name})` : ''}`; }, category: 'BOOKMARKS', kind: 'press', radio: true,
        available: () => bms().length >= n, keywords: `memory recall slot ${n}`, press: () => { const b = bms()[n - 1]; if (b) r.tuneBookmark(b); },
        get: () => { const b = bms()[n - 1]; return b && Math.abs(b.frequency - r.freq()) < 2 ? 1 : 0; } });
  }
  T({ id: 'bookmark:store', label: 'Store a bookmark (what is playing now)', category: 'BOOKMARKS', kind: 'press', press: () => r.storeBookmark(), keywords: 'memory save add' });
  // ★ well-known names for the page's own controls (the short list and presets use these; the DOM scan has them too)
  alias('noise:nr', 'nr', 'Noise reduction', 'NOISE', 'nr denoise');
  alias('wf:contrast', 'contrast', 'Waterfall contrast', 'WATERFALL', 'levels');
  alias('wf:bright', 'bright', 'Waterfall brightness', 'WATERFALL', 'levels');
}

/** A stable name for a page control (by its element id): same behaviour as the scanned one. */
function alias(id: string, elId: string, label: string, category: string, keywords: string) {
  registry.register({ id, label, category, kind: 'level', keywords,
    available: () => { const el = document.getElementById(elId); return !!el && domAvailable(el); },
    get: () => { const el = document.getElementById(elId) as HTMLInputElement | null; return el ? normOf(+el.value, +el.min || 0, el.max === '' ? 100 : +el.max) : undefined; },
    set: (v) => { const el = document.getElementById(elId) as HTMLInputElement | null; if (el) setRange(el, v); },
    get radio() { const el = document.getElementById(elId); return !!el && !!R?.isRadioEl(el); } });
}

// ── Every control the page draws ────────────────────────────────────────────────────────────────────────────────

const SKIP = '#ctlCard, #adminPanel, #splash, #audioGate, #padGuide, #gpToast, [data-gpskip], #pkb';
const PANEL_CAT: Record<string, string> = { audioPanel: 'AUDIO', decodersPanel: 'DECODERS', recordingsPanel: 'RECORDINGS', bookmarksPanel: 'BOOKMARKS',
  freqPanel: 'TUNING', chatPanel: 'PANELS', galleryPanel: 'DECODERS', dxLogPanel: 'DECODERS', mModeMenu: 'MODE' };

function domAvailable(el: Element): boolean {
  if ((el as HTMLButtonElement).disabled) return false;
  return !el.closest('[hidden]') && !el.closest(SKIP);
}
function textOf(el: Element | null | undefined): string { return (el?.textContent ?? '').replace(/\s+/g, ' ').trim(); }
function labelFor(el: HTMLElement): string {
  const own = el.id ? document.querySelector(`label[for="${CSS.escape(el.id)}"]`) : null;
  const row = el.closest('.mrow');
  const rowLab = textOf(own) || textOf(row?.querySelector('label'));
  const self = el.getAttribute('aria-label') || (el instanceof HTMLButtonElement ? textOf(el) : '') || el.title || '';
  const s = rowLab && self && rowLab.toLowerCase() !== self.toLowerCase() ? `${rowLab}: ${self}` : rowLab || self || el.id;
  return s.length > 60 ? s.slice(0, 57) + '…' : s;
}
function categoryOf(el: HTMLElement): string {
  const panel = el.closest<HTMLElement>('[id]:is(#menu, #audioPanel, #decodersPanel, #recordingsPanel, #bookmarksPanel, #freqPanel, #chatPanel, #galleryPanel, #dxLogPanel, #mModeMenu)');
  if (panel && PANEL_CAT[panel.id]) return PANEL_CAT[panel.id];
  if (panel?.id === 'menu') {
    // the menu's section heading: the nearest h2 before the row
    let n: Element | null = el.closest('.mrow') ?? el;
    while (n && n.parentElement !== panel) n = n.parentElement;
    for (let p = n?.previousElementSibling; p; p = p.previousElementSibling) if (p.tagName === 'H2') return textOf(p).toUpperCase().slice(0, 24);
    return 'RECEIVER';
  }
  return 'PANELS';
}
function setRange(el: HTMLInputElement, v: number) {
  const min = el.min === '' ? 0 : +el.min, max = el.max === '' ? 100 : +el.max, st = el.step === 'any' ? 0 : +(el.step || 1);
  const nv = String(rawOf(v, min, max, st));
  if (el.value === nv) return;
  el.value = nv;
  el.dispatchEvent(new Event('input', { bubbles: true }));
  el.dispatchEvent(new Event('change', { bubbles: true }));
}
function isOn(el: Element): boolean { return el.classList.contains('on') || el.getAttribute('aria-pressed') === 'true'; }

function domTargets(): Target[] {
  const out: Target[] = [];
  const radio = (el: Element) => !!R?.isRadioEl(el);
  for (const el of document.querySelectorAll<HTMLInputElement>('input[type=range][id]')) {
    if (el.closest(SKIP)) continue;
    const id = el.id;
    const get = () => document.getElementById(id) as HTMLInputElement | null;
    out.push({ id: `dom:${id}`, label: labelFor(el), category: categoryOf(el), kind: 'level', radio: radio(el),
      available: () => { const e = get(); return !!e && domAvailable(e); },
      get: () => { const e = get(); return e ? normOf(+e.value, e.min === '' ? 0 : +e.min, e.max === '' ? 100 : +e.max) : undefined; },
      set: (v) => { const e = get(); if (e) setRange(e, v); } });
  }
  for (const el of document.querySelectorAll<HTMLSelectElement>('select[id]')) {
    if (el.closest(SKIP)) continue;
    const id = el.id;
    const get = () => document.getElementById(id) as HTMLSelectElement | null;
    out.push({ id: `dom:${id}`, label: labelFor(el), category: categoryOf(el), kind: 'choice', radio: radio(el),
      available: () => { const e = get(); return !!e && domAvailable(e) && e.options.length > 0; },
      options: () => [...(get()?.options ?? [])].map((o) => o.text), get: () => get()?.selectedIndex ?? -1,
      set: (i) => { const e = get(); if (e && e.selectedIndex !== i && i >= 0 && i < e.options.length) { e.selectedIndex = i; e.dispatchEvent(new Event('change', { bubbles: true })); } } });
  }
  // seg groups: one choice of their keys
  for (const seg of document.querySelectorAll<HTMLElement>('.seg')) {
    if (seg.closest(SKIP)) continue;
    const keys = [...seg.querySelectorAll<HTMLButtonElement>(':scope > button[data-v]')];
    if (keys.length < 2) continue;
    const sid = seg.id || seg.closest<HTMLElement>('.mrow[id]')?.id;
    if (!sid) continue;
    const keysOf = () => { const s = seg.isConnected ? seg : document.getElementById(sid); return s ? [...s.querySelectorAll<HTMLButtonElement>('button[data-v]')] : []; };
    out.push({ id: `seg:${sid}`, label: textOf(seg.closest('.mrow')?.querySelector('label')) || sid, category: categoryOf(seg), kind: 'choice', radio: radio(seg),
      available: () => domAvailable(seg) && seg.isConnected, options: () => keysOf().map((b) => textOf(b)),
      get: () => keysOf().findIndex(isOn), set: (i) => { const b = keysOf()[i]; if (b && !isOn(b)) b.click(); } });
  }
  for (const el of document.querySelectorAll<HTMLButtonElement>('button[id]')) {
    if (el.closest(SKIP) || el.closest('.seg')?.querySelectorAll(':scope > button[data-v]').length! >= 2) continue;
    const id = el.id;
    const get = () => document.getElementById(id) as HTMLButtonElement | null;
    const lone = el.parentElement?.classList.contains('seg') && el.parentElement.children.length === 1;
    const toggle = isOn(el) || el.hasAttribute('aria-pressed') || /^(ON|OFF)$/i.test(textOf(el)) || !!lone;
    out.push({ id: `dom:${id}`, label: labelFor(el), category: categoryOf(el), kind: toggle ? 'toggle' : 'press', radio: radio(el),
      available: () => { const e = get(); return !!e && domAvailable(e); },
      get: toggle ? () => { const e = get(); return e ? (isOn(e) ? 1 : 0) : undefined; } : undefined,
      press: () => get()?.click() });
  }
  return out;
}

// ── Inputs: pads, keys, MIDI ────────────────────────────────────────────────────────────────────────────────────

const padWas = new Map<string, boolean[]>();
const NONE = { all: false, owned: new Set<number>(), axes: new Set<number>() };
/** gamepad.ts calls this every frame for every pad, before its own scheme: which buttons / axes are ours. */
function padFrame(id: string, down: boolean[], axes: readonly number[], now: number) {
  if (!engine) return NONE;
  const dev = `pad:${id}`;
  const was = padWas.get(dev) ?? [];
  padWas.set(dev, down.slice());
  const listening = !!engine.capture || engine.identify;
  const p = engine.store.devices[dev];
  if (!listening && !p?.bindings.length && scanning !== dev) return NONE;
  const owned = new Set<number>();
  down.forEach((d, i) => {
    const src = `btn:${i}`;
    if (d !== !!was[i]) { const u = engine.input({ dev, button: src, down: d }, now); kick(); if (u && d && !listening) maybeHide(dev); }
    if (engine.owns(dev, src)) owned.add(i);
  });
  const bound = engine.boundAxes(dev);
  if (listening || bound.size || scanning === dev) { engine.input({ dev, axes: [...axes] }, now); }
  if (isOpen()) render(true);
  return { all: listening, owned, axes: bound };
}

function keySrc(e: KeyboardEvent): string { return `key:${(e.code || e.key || '').replace(/[^\w.,\-+=<>/\\;'\[\]`#]/g, '').slice(0, 24) || 'Unknown'}`; }
function typing(t: EventTarget | null): boolean {
  if (!(t instanceof HTMLElement)) return false;
  if (t.isContentEditable || t instanceof HTMLTextAreaElement || t instanceof HTMLSelectElement) return true;
  return t instanceof HTMLInputElement && !['button', 'submit', 'reset', 'checkbox', 'radio', 'image', 'range'].includes(t.type);
}
/** gamepad.ts's keydown, first: true = a learnt key (or the wizard listening) — the default scheme leaves it alone. */
function keyIn(e: KeyboardEvent): boolean {
  if (!engine || typing(e.target) || e.ctrlKey || e.metaKey || e.altKey) return false;
  // ★ Escape and Backspace always leave the wizard / the card (never learnt while listening — the way out stays)
  if (engine.capture && (e.key === 'Escape' || e.key === 'Backspace')) return false;
  const src = keySrc(e);
  if (!engine.owns('keyboard', src)) return false;
  if (!e.repeat) { engine.input({ dev: 'keyboard', button: src, down: true }, performance.now()); kick(); }
  return true;
}

/** ★★ V12 11-30 WHY THERE IS NO MIDI, IN WORDS THAT LEAD SOMEWHERE (Sloper, Windows, Chrome AND Edge: "The controller isn't being
 *  detected at all" — the card blamed "Safari"). Chrome, Edge and Opera only offer MIDI on a SECURE page (https, or localhost):
 *  a server opened by its LAN address over plain http has none, in any browser. Safari and iOS have no MIDI at all. */
function midiWhyNot(): string {
  const http = typeof window !== 'undefined' && window.isSecureContext === false;
  if (http) return 'MIDI needs a secure page: this one is plain http (' + location.host.replace(/[<>&"]/g, '') + '), and Chrome, Edge and Opera only offer MIDI on https. '
    + 'Open this server by its https address (its vibesdr.net link), or on the server machine itself as http://localhost. Game controllers and keys work here as they are.';
  return 'This browser has no MIDI (Safari and every iPhone or iPad browser) — game controllers and keys can still be mapped here. For MIDI, use Chrome, Edge or Opera on a computer.';
}

async function connectMidi(ask: boolean, sysex = wantSysex()): Promise<void> {
  if (!midiSupported) return;
  try {
    midi = await (navigator as any).requestMIDIAccess({ sysex });
  } catch {
    // ★ SysEx refused (or the whole prompt): try again without it — lights and CC still work, a screen needs SysEx
    if (sysex) { try { midi = await (navigator as any).requestMIDIAccess({ sysex: false }); } catch { midi = null; } }
    if (!midi) { if (ask) render(); return; }
  }
  try { localStorage.setItem(MIDI_WANTED, '1'); } catch { /* no storage */ }
  midi!.onstatechange = () => { hookInputs(); render(); };
  hookInputs();
  render();
}
function wantSysex(): boolean {
  return Object.values(engine?.store.devices ?? {}).some((p) => p.outputOn && p.output?.items.some((i) => i.sysex));
}

const hooked = new WeakSet<MIDIInput>();
function hookInputs() {
  if (!midi) return;
  for (const inp of midi.inputs.values()) {
    if (inp.state !== 'connected') continue;
    if (!hooked.has(inp)) {
      hooked.add(inp);
      inp.onmidimessage = (ev: MIDIMessageEvent) => { if (ev.data) onMidi(inp.name || inp.id, ev.data); };
    }
    plugged(inp.name || inp.id);
  }
}

function onMidi(dev: string, data: Uint8Array) {
  if (!engine) return;
  const used = engine.input({ dev, midi: data }, performance.now());
  if (used && !engine.capture && !engine.identify) { noteControllerDrive(); maybeHide(dev); }
  kick();
  if (isOpen() || scanning) render(true);
  else if (!used) maybeOffer(dev);
}

/** A device seen for the first time this session: a known one gets its preset (no setup); an unknown one is offered. */
function plugged(dev: string) {
  if (engine.hasProfile(dev) || offered.has(dev)) return;
  const pre = presetFor(dev);
  if (pre) {
    engine.setProfile(dev, presetProfile(pre));
    offered.add(dev);
    toast(`${dev}: ready (${pre.name})`);
    startOutput();
    return;
  }
}
function maybeOffer(dev: string) {
  if (offered.has(dev) || engine.hasProfile(dev)) return;
  offered.add(dev);
  // ★ SET UP goes straight to "move every control once" — then the suggested layout (three taps in all)
  toast(`New controller found: ${dev}. Set it up?`, 'SET UP', () => { selDev = dev; scanning = dev; suggestFor = null; openControllers(); });
}

// ── Hide the on-screen controls while a controller drives (Phase 2, per device, off by default) ──────────────────

/**
 * ★★ A CLEAN WATERFALL WHILE THE CONTROLLER DRIVES (Stuart: "when a mapped controller is in use, the on-screen controls
 * can be FULLY HIDDEN … any mouse movement, touch or keyboard press brings them straight back").
 *  • Only a control some rule of THIS device covers is hidden (the tune keys when a wheel tunes; the mode key when
 *    something changes the mode …) — never one the controller cannot do. All of them covered: the whole card goes.
 *  • The exits are never touched: only the control card's own keys are candidates (panels, ✕, back are not).
 *  • visibility + opacity only — the card floats over the waterfall, so nothing resizes, redraws or freezes.
 *  • A touch or click while hidden ONLY REVEALS: that pointer's down / up / click never reach the page (a tap on the
 *    waterfall must not tune). A mouse that really moves, a wheel or a key press reveal too (gamepad.ts's "hand" rule).
 */
const HIDE_COVER: [string, string[]][] = [
  ['mVfoDial', ['tune', 'tune:fine', 'tune:coarse', 'tune:x100', 'bookmark:step']], ['mZoomDial', ['zoom']], ['mStep', ['step']],
  ['mMenu', ['nav:menu']], ['mMode', ['mode']], ['mAudio', ['audio:mute', 'audio:volume']], ['mChat', ['dom:mChat']],
  ['mFreqBox', ['freq:entry']],
];
let hidden = false;
let swallowUntil = 0;
function coveredIds(dev: string): string[] {
  const ts = new Set((engine.store.devices[dev]?.bindings ?? []).map((b) => b.target));
  return HIDE_COVER.filter(([id, cover]) => cover.some((t) => ts.has(t)) || ts.has(`dom:${id}`)).map(([id]) => id);
}
function maybeHide(dev: string) {
  if (!engine.store.devices[dev]?.hideControls || hidden) return;
  const ids = coveredIds(dev);
  if (!ids.length) return;
  hidden = true;
  for (const id of ids) document.getElementById(id)?.classList.add('ctlHid');
  document.body.classList.toggle('ctlHideAll', ids.length === HIDE_COVER.length);
  document.body.classList.add('ctlHide');
}
function reveal() {
  if (!hidden) return;
  hidden = false;
  document.body.classList.remove('ctlHide', 'ctlHideAll');
  document.querySelectorAll('.ctlHid').forEach((e) => e.classList.remove('ctlHid'));
  noteHandInput();
}
/** Whether the controls are hidden now (the e2e). */
export function ctlHidden(): boolean { return hidden; }
function initHide() {
  const eat = (e: Event) => {
    if (hidden && (e.type === 'pointerdown' || e.type === 'mousedown' || e.type === 'touchstart')) {
      swallowUntil = performance.now() + 700;
      reveal();
    } else if (performance.now() > swallowUntil) return;
    // ★ FIRST TAP = REVEAL ONLY: this pointer's whole gesture stops here
    e.preventDefault(); e.stopImmediatePropagation();
    if (e.type === 'click' || e.type === 'touchend') swallowUntil = 0;
  };
  for (const t of ['pointerdown', 'mousedown', 'touchstart', 'pointerup', 'mouseup', 'touchend', 'click']) window.addEventListener(t, eat, { capture: true, passive: false });
  window.addEventListener('keydown', (e) => { if (hidden && !engine.owns('keyboard', keySrc(e))) reveal(); }, true);
  // ★ a mouse that has really travelled or a wheel: gamepad.ts calls that a hand — the same rule brings them back
  onDriveInput((d) => { if (d === null) reveal(); });
}

// ── Output: the screen and the lights ───────────────────────────────────────────────────────────────────────────

function outputPort(dev: string): MIDIOutput | null {
  if (!midi) return null;
  for (const o of midi.outputs.values()) if ((o.name || o.id) === dev && o.state === 'connected') return o;
  return null;
}
function sendTo(dev: string, bytes: number[]) {
  const o = outputPort(dev);
  if (!o) return;
  if (bytes[0] === 0xf0 && !midi?.sysexEnabled) return;     // ★ SysEx not granted: never an exception, never blocks input
  try { o.send(bytes); } catch { /* the port went away */ }
}
function startOutput() {
  const any = Object.entries(engine.store.devices).some(([d, p]) => p.outputOn && outputPort(d));
  if (any && !outTimer) outTimer = setInterval(outFrame, 100);
  if (!any && outTimer) { clearInterval(outTimer); outTimer = null; }
}
function outFrame() {
  if (!R) return;
  let state: OutputState | null = null;
  for (const [dev, p] of Object.entries(engine.store.devices)) {
    if (!p.outputOn || !outputPort(dev)) continue;
    state ??= deriveLines({ ...R.outputState(), layer: engine.layer });
    for (const m of engine.feedback(dev)) sendTo(dev, m);
    if (!p.output) continue;
    let pump = pumps.get(dev);
    if (!pump || pump.tpl !== p.output) { pump = new OutputPump(p.output); pumps.set(dev, pump); }
    for (const m of pump.frame(state, performance.now())) sendTo(dev, m);
  }
}

function onEngine(e: EngineEvent) {
  if (e.kind === 'input') {
    const row = engine.inventory.rowOf(e.dev, e.src);
    const text = e.bindings.length ? e.bindings.map((b) => ruleText(b, registry, e.dev)).join(' · ') : `${row ? (row.name ?? plainName(row, e.dev)) : controlName(e.src)} — not mapped`;
    lastInput = { dev: e.dev, src: e.src, text, at: performance.now() };
    if (scanning === e.dev || isOpen()) { if (!selDev || selDev === e.dev || !engine.hasProfile(selDev)) selDev = e.dev; }
  }
}

// ── Macros: record the page's own controls ──────────────────────────────────────────────────────────────────────

function recordClick(ev: Event) {
  if (!recording) return;
  const el = (ev.target as Element | null)?.closest?.('button');
  if (!el || el.closest('#ctlCard')) return;
  const seg = el.closest('.seg');
  const sid = seg && (seg.id || seg.closest<HTMLElement>('.mrow[id]')?.id);
  if (sid && registry.known(`seg:${sid}`) && el.hasAttribute('data-v')) { engine.recordPush({ target: `seg:${sid}`, op: 'option', option: textOf(el) }); render(); return; }
  if (el.id && registry.known(`dom:${el.id}`)) { engine.recordPush({ target: `dom:${el.id}`, op: 'press' }); render(); }
}
function recordChange(ev: Event) {
  if (!recording) return;
  const el = ev.target as HTMLElement;
  if (!el?.id || el.closest('#ctlCard')) return;
  const t = registry.known(`dom:${el.id}`);
  if (!t) return;
  if (t.kind === 'level') engine.recordPush({ target: t.id, op: 'set', v: +(t.get?.() ?? 0).toFixed(3) });
  else if (t.kind === 'choice' && el instanceof HTMLSelectElement) engine.recordPush({ target: t.id, op: 'option', option: el.options[el.selectedIndex]?.text });
  render();
}

// ── The card ────────────────────────────────────────────────────────────────────────────────────────────────────

function isOpen(): boolean { return !!R?.isPanelOpen(CARD); }

function ensureCard(): HTMLElement {
  let c = document.getElementById(CARD);
  if (c) return c;
  c = document.createElement('div');
  c.id = CARD;
  c.setAttribute('role', 'dialog');
  c.setAttribute('aria-label', 'Controllers');
  document.body.appendChild(c);
  return c;
}

/** Every device the card knows: MIDI ports, pads, the keyboard (only once it has rules or the card is learning). */
function devices(): { dev: string; kind: 'midi' | 'pad' | 'keyboard'; on: boolean }[] {
  const out: { dev: string; kind: 'midi' | 'pad' | 'keyboard'; on: boolean }[] = [];
  const seen = new Set<string>();
  if (midi) for (const i of midi.inputs.values()) { const d = i.name || i.id; if (!seen.has(d)) { seen.add(d); out.push({ dev: d, kind: 'midi', on: i.state === 'connected' }); } }
  try { for (const gp of navigator.getGamepads?.() ?? []) if (gp) { const d = `pad:${gp.id}`; if (!seen.has(d)) { seen.add(d); out.push({ dev: d, kind: 'pad', on: true }); } } } catch { /* no pads */ }
  for (const d of Object.keys(engine.store.devices)) if (!seen.has(d) && (engine.store.devices[d].bindings.length || d === selDev)) {
    seen.add(d); out.push({ dev: d, kind: d === 'keyboard' ? 'keyboard' : d.startsWith('pad:') ? 'pad' : 'midi', on: false });
  }
  if (!seen.has('keyboard')) out.push({ dev: 'keyboard', kind: 'keyboard', on: true });
  return out;
}
function devName(d: string): string { return d === 'keyboard' ? 'Keyboard / TV remote' : d.startsWith('pad:') ? d.slice(4).replace(/\s*\(.*?Vendor.*\)$/i, '') : d; }

let lastRender = 0;
let trailing: ReturnType<typeof setTimeout> | null = null;
function render(light = false) {
  const c = document.getElementById(CARD);
  if (!c || !isOpen()) return;
  const now = performance.now();
  if (light) {
    // ★ just the live bits (activity lights, the "last control" line) — never rebuild under a pointer
    // ★ throttled, with a trailing pass so the last burst is never left undrawn
    if (now - lastRender < 120) { if (!trailing) trailing = setTimeout(() => { trailing = null; render(true); }, 130); return; }
    lastRender = now;
    c.querySelectorAll<HTMLElement>('[data-row]').forEach((el) => {
      const r = selDev ? engine.inventory.rowOf(selDev, el.dataset.row!) : undefined;
      el.classList.toggle('ctlLive', !!(r && selDev && engine.inventory.active(selDev, r, now)));
    });
    const li = c.querySelector('#ctlLast');
    if (li) li.textContent = lastInput && now - lastInput.at < 8000 ? lastInput.text : '';
    // the wizard may have moved on (a quiet burst settled)
    const ws = c.querySelector<HTMLElement>('#ctlWiz');
    if (ws && ws.dataset.step !== wizard.step) render();
    const sc = c.querySelector<HTMLElement>('#ctlScanCount');
    if (sc && selDev) { const n = engine.inventory.rows(selDev).length; if (sc.dataset.n !== String(n)) render(); }
    // ★ touching a control highlights its row and scrolls to it
    if (lastInput && now - lastInput.at < 300 && selDev === lastInput.dev) {
      const row = c.querySelector<HTMLElement>(`[data-row="${CSS.escape(engine.inventory.rowOf(lastInput.dev, lastInput.src)?.src ?? '')}"]`);
      row?.scrollIntoView({ block: 'nearest' });
    }
    return;
  }
  lastRender = now;
  const devs = devices();
  if (!selDev || !devs.some((d) => d.dev === selDev)) selDev = devs.find((d) => d.kind === 'midi' && d.on)?.dev ?? devs.find((d) => d.kind === 'pad')?.dev ?? 'keyboard';
  const dev = selDev;
  const prof = engine.store.devices[dev];
  const h: string[] = [];
  h.push(`<div id="menuHead" class="ctlHead"><span>CONTROLLERS</span><button class="btn" id="ctlClose">CLOSE</button></div>`);
  if (midiSupported && !midi) {
    h.push(`<div class="ctlBox"><p>Plug in a MIDI controller — knobs, faders, jog wheels, a DIY box — and drive the receiver with it.</p>
      <button class="btn on" id="ctlMidi">CONNECT MIDI CONTROLLERS</button><p class="ctlDim">Your browser asks once. Game controllers and keys need no permission.</p></div>`);
  }
  // devices
  h.push(`<div class="seg ctlDevs" role="tablist">${devs.map((d) => `<button class="btn${d.dev === dev ? ' on' : ''}" data-dev="${esc(d.dev)}">${esc(devName(d.dev))}${d.on ? '' : ' (unplugged)'}</button>`).join('')}</div>`);
  const pre = presetFor(dev);
  const rows = engine.inventory.rows(dev);
  if (wizard.step !== 'move' || wizard.active) h.push(wizardHtml(dev));
  else if (scanning === dev) {
    h.push(`<div class="ctlBox" id="ctlScan"><h3>Move every control once.</h3><p class="ctlDim">Turn each wheel and knob, slide each fader, press each button. They appear below as you go.</p>
      <p id="ctlScanCount" data-n="${rows.length}"><b>${rows.length}</b> control${rows.length === 1 ? '' : 's'} found</p>
      <button class="btn on" id="ctlScanDone">DONE</button> <button class="btn" id="ctlScanCancel">CANCEL</button></div>`);
    h.push(rowsHtml(dev, rows));
  } else if (suggestFor === dev) {
    const sug = suggestLayout(rows, registry);
    h.push(`<div class="ctlBox"><h3>Here's a suggested layout.</h3><p>Try it, or set it up yourself.</p>
      <ul class="ctlRules">${sug.map((b) => `<li>${esc(ruleText(b, registry))}</li>`).join('') || '<li>Nothing found to suggest — move some controls first.</li>'}</ul>
      <button class="btn on" id="ctlSugUse"${sug.length ? '' : ' disabled'}>USE THIS LAYOUT</button> <button class="btn" id="ctlSugOwn">SET IT UP MYSELF</button></div>`);
  } else {
    if (!prof?.bindings.length) {
      h.push(`<div class="ctlBox"><h3>${esc(devName(dev))}</h3><p>${pre ? `This is a ${esc(pre.name)}.` : dev === 'keyboard' ? 'Give any key a job — on a keyboard or a TV remote.' : 'New controller found. Set it up?'}</p>
        ${pre ? `<button class="btn on" id="ctlPreset">USE ITS LAYOUT</button> ` : dev === 'keyboard' ? '' : `<button class="btn on" id="ctlQuick">QUICK SETUP</button> `}
        <button class="btn${pre || dev === 'keyboard' ? '' : ''}" id="ctlMap">MAP A CONTROL</button></div>`);
    } else {
      h.push(`<div class="ctlBar"><button class="btn on" id="ctlMap">MAP A CONTROL</button>
        <button class="btn${engine.identify ? ' on' : ''}" id="ctlIdent" title="Touch a control on the device to see what it does — nothing happens while this is on">WHAT DOES THIS DO?</button>
        ${undo.length ? '<button class="btn" id="ctlUndo">UNDO</button>' : ''}</div>`);
      // ★★ 12-11 SLOW WHEEL = FINE — only where this controller turns the dial (a button on Tune would not change)
      if (prof.bindings.some(tunesByTurning)) {
        const cur = wheelFineSens();
        h.push(`<div class="ctlBox"><p><b>SLOW WHEEL = FINE</b></p><div class="seg">${FINE_SENS.map((v) => `<button class="btn${v === cur ? ' on' : ''}" data-wf="${v}">${FINE_SENS_LABEL[v]}</button>`).join('')}</div>
          <p class="ctlDim">Turn the tuning wheel slowly — click … click — and it tunes in a tenth of the step (50 Hz on a 500 Hz step); turn it at speed and it steps as usual. HIGH counts more of your turning as slow; OFF never steps fine. For every controller in this browser.</p></div>`);
      }
    }
    h.push(`<p id="ctlLast" class="ctlLast" aria-live="polite">${lastInput && lastInput.dev === dev && now - lastInput.at < 8000 ? esc(lastInput.text) : ''}</p>`);
    h.push(rowsHtml(dev, rows));
  }
  // ADVANCED
  h.push(`<button class="btn ctlAdvTg${advanced ? ' on' : ''}" id="ctlAdv" aria-expanded="${advanced}">ADVANCED</button>`);
  if (advanced) h.push(advancedHtml(dev));
  h.push(`<div class="ctlHelp">${midiSupported ? '' : `<p>${midiWhyNot()}</p>`}
    <p>Built your own controller? Send us a MIDI monitor dump of every control — both directions — and what its screen accepts, and we will add it as a preset. The VibeSDR display protocol is a few lines in your firmware.</p></div>`);
  const c2 = c;
  c2.innerHTML = h.join('');
  wire(c2, dev);
}

/** YOUR CONTROLLER: every control seen, its type, a live light, what it does. Tap one to map it. */
function rowsHtml(dev: string, rows: ControlRow[]): string {
  if (!rows.length) return '';
  const h = [`<h3 class="ctlSub">YOUR CONTROLLER</h3><div class="ctlRows">`];
  for (const r of rows) {
    h.push(`<button class="ctlRow" data-row="${esc(r.src)}"><span class="ctlLed"></span><span class="ctlName">${esc(r.name ?? plainName(r))}</span>
      <span class="ctlType">${esc(TYPE_WORDS[r.type])}${advanced ? ` · ${esc(srcLabel(r.src))}${r.src2 ? ' / ' + esc(srcLabel(r.src2)) : ''}` : ''}</span>
      <span class="ctlTo">→ ${esc(rowTargets(engine, registry, dev, r))}</span></button>`);
  }
  h.push('</div>');
  return h.join('');
}
/** The rule in the card's words: the control by its plain name ("Wheel A") unless ADVANCED is open. */
function ruleText(b: Binding, reg: TargetRegistry, dev = selDev): string {
  return ruleTextRaw(b, reg, (x) => {
    if (advanced || !dev) return undefined;
    const r = engine.inventory.rowOf(dev, x.src);
    return r ? (r.name ?? plainName(r, dev)) : undefined;
  });
}
/** ★ Plain words unless ADVANCED is open: "Wheel A", "Slider 2", "Button 5" (wizard.ts plainControlName). */
function plainName(r: ControlRow, dev = selDev): string {
  if (advanced || !dev) return controlName(r.src, r.type, r.src2);
  return plainControlName(engine.inventory.rows(dev), r);
}

function wizardHtml(dev: string): string {
  const w = wizard;
  const h: string[] = [`<div class="ctlBox ctlWiz" id="ctlWiz" data-step="${w.step}"><h3>MAP CONTROLS TO VIBESDR</h3>`];
  if (w.step === 'type') {
    h.push(`<p>${esc(w.words())}</p><div class="seg">${(['button', 'encoder', 'slider', 'axis'] as CtlType[]).map((t) => `<button class="btn" data-type="${t}">${esc(TYPE_WORDS[t])}</button>`).join('')}</div>`);
  } else if (w.step === 'assign') {
    h.push(`<p class="ctlDet">${esc(advanced ? w.detected!.words : plainWords(w.detected!))}</p><p><b>${w.detected?.type === 'slider' && !w.detected.dir ? esc(w.words()) : 'What should it do?'}</b></p>`);
    const quick = quickActions(w.detected!, registry);
    if (!moreList && quick.length) {
      h.push(`<div class="ctlActs">${quick.map((a, i) => `<button class="btn" data-qa="${i}">${esc(a.label)}</button>`).join('')}</div><button class="btn" id="ctlMore">MORE…</button>`);
    } else {
      h.push(`<input id="ctlSearch" type="search" placeholder="Search (e.g. noise reduction)" value="${esc(search)}" autocomplete="off">`);
      const groups = w.actions(search);
      h.push(`<div class="ctlCats">${groups.map(([cat, list]) => `<h4>${esc(cat)}</h4><div class="ctlActs">${list.slice(0, 60).map((a) => `<button class="btn" data-act="${esc(JSON.stringify(a))}">${esc(a.label)}</button>`).join('')}</div>`).join('') || '<p class="ctlDim">Nothing matches.</p>'}</div>`);
    }
    if (advanced) h.push(`<p class="ctlDim">WHEN <select id="ctlWhen">${whenChoices().map(([v, l]) => `<option value="${esc(v)}">${esc(l)}</option>`).join('')}</select></p>`);
  } else if (w.step === 'done') {
    h.push(`<p class="ctlOk">${esc(w.words())}</p><p>${esc(ruleText(w.rule!, registry))}</p>`);
    if (w.detected?.dir) h.push(`<button class="btn on" id="ctlOther">MAP THE OTHER DIRECTION</button> `);
    h.push(`<button class="btn${w.detected?.dir ? '' : ' on'}" id="ctlAnother">MAP ANOTHER CONTROL</button> <button class="btn" id="ctlWizDone">DONE</button>`);
  } else {
    h.push(`<p class="ctlStep">${esc(w.words())}</p><p class="ctlDim">${dev === 'keyboard' ? 'Press a key or a TV remote button.' : 'Listening…'}</p>`);
  }
  if (w.step !== 'done') h.push(`<button class="btn" id="ctlWizCancel">CANCEL</button>`);
  h.push(`</div>`);
  return h.join('');
}
/** No "CC 35" unless ADVANCED is open (Stuart: plain words). */
const plainWords = plainDetected;
function whenChoices(): [string, string][] {
  const modes = R?.modes() ?? [];
  return [...WHEN_CHOICES, ...modes.map((m) => [`mode:${m}`, `mode is ${m.toUpperCase()}`] as [string, string])];
}

function advancedHtml(dev: string): string {
  const prof = engine.store.devices[dev];
  const h: string[] = ['<div class="ctlAdv">'];
  h.push(`<h3 class="ctlSub">MAP BY TYPE</h3><p class="ctlDim">For a slider with a short or reversed travel, an encoder in a special mode, or a joystick axis.</p>
    <div class="seg">${(['button', 'encoder', 'slider', 'axis'] as CtlType[]).map((t) => `<button class="btn" data-type="${t}">${esc(TYPE_WORDS[t])}</button>`).join('')}</div>`);
  // the rules
  h.push(`<h3 class="ctlSub">RULES</h3>`);
  const rules = prof?.bindings ?? [];
  if (!rules.length) h.push('<p class="ctlDim">No rules yet.</p>');
  rules.forEach((b, i) => {
    const rel = b.enc && b.enc !== 'abs' && b.enc !== 'button' || typeOfBinding(b) === 'updown' || b.src.startsWith('btn:') || b.src.startsWith('key:') || /^axes?:/.test(b.src);
    const t = registry.known(b.target);
    h.push(`<div class="ctlRule" data-rule="${i}"><div>${esc(ruleText(b, registry))}</div><div class="ctlRuleKeys">
      <button class="btn" data-test="${i}">TEST</button><button class="btn" data-del="${i}">DELETE</button></div>`);
    if (rel && (t?.kind === 'step' || t?.kind === 'level')) {
      h.push(`<label class="ctlSl">SPEED <input type="range" min="0.25" max="8" step="0.25" value="${b.sens ?? 1}" data-sens="${i}"><span>${(b.sens ?? 1).toFixed(2)}×</span></label>
        <label class="ctlSl">ACCELERATION <input type="range" min="0" max="1" step="0.05" value="${b.accelAmt ?? 1}" data-acc="${i}"><span>${Math.round((b.accelAmt ?? 1) * 100)}%</span></label>`);
    }
    if (!b.dir && t?.kind === 'level' && (b.enc === 'abs' || b.src.startsWith('pb:'))) {
      h.push(`<label class="ctlSl">TAKE OVER <select data-tk="${i}">${[['pickup', 'pick up (no jumps)'], ['jump', 'jump'], ['relative', 'relative']].map(([v, l]) => `<option value="${v}"${(b.takeover ?? 'pickup') === v ? ' selected' : ''}>${l}</option>`).join('')}</select></label>
        <label class="ctlSl">CURVE <select data-cv="${i}">${['linear', 'log', 'exp'].map((v) => `<option${(b.curve ?? 'linear') === v ? ' selected' : ''}>${v}</option>`).join('')}</select></label>`);
    }
    h.push(`</div>`);
  });
  // macros
  h.push(`<h3 class="ctlSub">MACROS</h3><p class="ctlDim">One button, a whole set-up: "40 m FT8" = band, mode, filter, decoder. Record, then press the page's own controls in order.</p>`);
  if (recording) h.push(`<p>Recording “${esc(recording.name)}”: ${engine.recordingSteps ?? 0} step${engine.recordingSteps === 1 ? '' : 's'}</p><button class="btn on" id="ctlRecStop">SAVE MACRO</button> <button class="btn" id="ctlRecCancel">CANCEL</button>`);
  else h.push(`<input id="ctlMacName" placeholder="Name (e.g. 40 m FT8)" maxlength="40"> <button class="btn" id="ctlRec">RECORD</button>`);
  for (const m of engine.store.macros) h.push(`<div class="ctlRule"><div>${esc(m.name)} — ${m.steps.length} steps</div><div class="ctlRuleKeys"><button class="btn" data-mrun="${esc(m.id)}">RUN</button><button class="btn" data-mdel="${esc(m.id)}">DELETE</button></div></div>`);
  // output
  if (dev !== 'keyboard' && !dev.startsWith('pad:')) {
    const tpl = prof?.output;
    h.push(`<h3 class="ctlSub">SCREEN AND LIGHTS</h3><p class="ctlDim">Send the frequency, mode, S-meter and station name to the controller's screen, and its lights to follow. Off unless you switch it on.</p>
      <div class="seg"><button class="btn${prof?.outputOn ? ' on' : ''}" id="ctlOut">${prof?.outputOn ? 'ON' : 'OFF'}</button></div>
      <select id="ctlTpl"><option value="">Lights only</option><option value="vibesdr"${tpl?.name === VIBESDR_DISPLAY.name ? ' selected' : ''}>${esc(VIBESDR_DISPLAY.name!)}</option>
      <option value="mackie"${tpl?.name === MACKIE_LCD.name ? ' selected' : ''}>${esc(MACKIE_LCD.name!)}</option>${tpl && tpl.name !== VIBESDR_DISPLAY.name && tpl.name !== MACKIE_LCD.name ? `<option value="own" selected>${esc(tpl.name ?? 'This device\'s own')}</option>` : ''}</select>
      ${midi && !midi.sysexEnabled && tpl?.items.some((i) => i.sysex) ? '<p class="ctlDim">The screen needs SysEx permission: <button class="btn" id="ctlSysex">ALLOW</button></p>' : ''}`);
  }
  h.push(`<h3 class="ctlSub">HIDE THE ON-SCREEN CONTROLS</h3><p class="ctlDim">While this controller is in use, hide the keys it can do — a clean waterfall. Moving the mouse, a key or a touch brings them back (that first touch only brings them back). Keys it cannot do stay.</p>
    <div class="seg"><button class="btn${prof?.hideControls ? ' on' : ''}" id="ctlHideTg">${prof?.hideControls ? 'ON' : 'OFF'}</button></div>`);
  // presets, import / export, start again
  h.push(`<h3 class="ctlSub">PRESETS AND FILES</h3><select id="ctlPre"><option value="">Load a preset…</option>${PRESETS.map((p) => `<option value="${esc(p.id)}">${esc(p.name)}</option>`).join('')}</select>
    <div class="ctlBar"><button class="btn" id="ctlExp">EXPORT THIS CONTROLLER</button><button class="btn" id="ctlExpAll">EXPORT ALL</button>
    <label class="btn" for="ctlImp">IMPORT…</label><input type="file" id="ctlImp" accept=".json,application/json" hidden>
    <button class="btn" id="ctlScanAgain">SCAN CONTROLS</button><button class="btn" id="ctlSug">SUGGEST A LAYOUT</button><button class="btn" id="ctlReset">START AGAIN</button></div>`);
  if (engine.store.devices[dev]?.preset) h.push(`<p class="ctlDim">From the preset “${esc(PRESETS.find((p) => p.id === engine.store.devices[dev].preset)?.name ?? engine.store.devices[dev].preset!)}”${PRESETS.find((p) => p.id === engine.store.devices[dev].preset)?.notes ? ' — ' + esc(PRESETS.find((p) => p.id === engine.store.devices[dev].preset)!.notes!) : ''}</p>`);
  h.push('</div>');
  return h.join('');
}

function wire(c: HTMLElement, dev: string) {
  const on = (sel: string, f: (el: HTMLElement) => void) => c.querySelectorAll<HTMLElement>(sel).forEach((el) => { el.onclick = (e) => { e.stopPropagation(); f(el); }; });
  on('#ctlClose', () => { cancelAll(); R?.togglePanel(CARD); });
  on('#ctlMidi', () => { void connectMidi(true); });
  on('[data-dev]', (el) => { selDev = el.dataset.dev!; cancelAll(); render(); });
  on('#ctlMap', () => { snapshot(); moreList = false; search = ''; engine.identify = false; wizard.begin(null); });
  on('#ctlQuick', () => { scanning = dev; render(); });
  on('#ctlScanAgain', () => { scanning = dev; render(); });
  on('#ctlScanDone', () => { scanning = null; suggestFor = dev; render(); });
  on('#ctlScanCancel', () => { scanning = null; render(); });
  on('#ctlSug', () => { suggestFor = dev; render(); });
  on('#ctlSugUse', () => { snapshot(); for (const b of suggestLayout(engine.inventory.rows(dev), registry)) engine.setBinding(dev, b); suggestFor = null; toast('Layout set — try it. To change one, touch it and pick again.'); render(); });
  on('#ctlSugOwn', () => { suggestFor = null; moreList = false; wizard.begin(null); });
  on('#ctlPreset', () => { const p = presetFor(dev); if (p) { snapshot(); engine.setProfile(dev, presetProfile(p)); startOutput(); render(); } });
  on('#ctlIdent', () => { engine.identify = !engine.identify; render(); });
  on('#ctlUndo', () => { const s = undo.pop(); if (s) { engine.store = loadStore(s); writeStore(engine.store); registry.invalidate(); render(); } });
  on('#ctlAdv', () => { advanced = !advanced; render(); });
  on('[data-wf]', (el) => { setWheelFine(parseFineSens(el.dataset.wf)); render(); });
  on('[data-type]', (el) => { snapshot(); moreList = false; wizard.begin(el.dataset.type as CtlType); });
  on('[data-row]', (el) => {
    const r = engine.inventory.rowOf(dev, el.dataset.row!);
    if (!r) return;
    snapshot(); moreList = false; search = '';
    wizard.begin(null, rowDetected(dev, r));
  });
  on('#ctlMore', () => { moreList = true; render(); setTimeout(() => (document.getElementById('ctlSearch') as HTMLInputElement | null)?.focus(), 0); });
  on('[data-qa]', (el) => { const a = quickActions(wizard.detected!, registry)[+el.dataset.qa!]; if (a) wizard.assign(a, whenNow()); });
  on('[data-act]', (el) => { try { wizard.assign(JSON.parse(el.dataset.act!) as Action, whenNow()); } catch { /* a stale list */ } });
  on('#ctlOther', () => { moreList = false; search = ''; wizard.otherDirection(); });
  on('#ctlAnother', () => { moreList = false; search = ''; wizard.begin(null); });
  on('#ctlWizDone', () => { wizard.cancel(); render(); });
  on('#ctlWizCancel', () => { wizard.cancel(); undo.pop(); render(); });
  const s = c.querySelector<HTMLInputElement>('#ctlSearch');
  if (s) s.oninput = () => { search = s.value; const pos = s.selectionStart; render(); const n = document.getElementById('ctlSearch') as HTMLInputElement | null; if (n) { n.focus(); try { n.setSelectionRange(pos, pos); } catch { /* */ } } };
  // the rules
  const rules = () => engine.store.devices[dev]?.bindings ?? [];
  on('[data-del]', (el) => { snapshot(); const b = rules()[+el.dataset.del!]; if (b) engine.removeBinding(dev, b); render(); });
  on('[data-test]', (el) => { const b = rules()[+el.dataset.test!]; if (b) testRule(b); });
  c.querySelectorAll<HTMLInputElement>('[data-sens],[data-acc]').forEach((el) => {
    el.oninput = () => {
      const b = rules()[+(el.dataset.sens ?? el.dataset.acc!)];
      if (!b) return;
      if (el.dataset.sens) { b.sens = +el.value; (el.nextElementSibling as HTMLElement).textContent = `${b.sens.toFixed(2)}×`; }
      else { b.accelAmt = +el.value; (el.nextElementSibling as HTMLElement).textContent = `${Math.round(b.accelAmt * 100)}%`; }
      engine.setBinding(dev, b);   // ★ live: turn the wheel to try it
    };
  });
  c.querySelectorAll<HTMLSelectElement>('[data-tk],[data-cv]').forEach((el) => {
    el.onchange = () => { const b = rules()[+(el.dataset.tk ?? el.dataset.cv!)]; if (!b) return; snapshot(); if (el.dataset.tk) b.takeover = el.value as Binding['takeover']; else b.curve = el.value as Binding['curve']; engine.setBinding(dev, b); render(); };
  });
  // macros
  on('#ctlRec', () => { const n = (c.querySelector('#ctlMacName') as HTMLInputElement | null)?.value.trim() || `Macro ${engine.store.macros.length + 1}`;
    recording = { id: `m${Date.now().toString(36)}`, name: n };
    // ★ the dial and the mode as they are now are the macro's first steps; then the page's clicks and the controller's
    //   own actions (engine.recordStart) in order
    engine.recordStart(R ? [{ target: 'mode', op: 'option', option: R.mode().toUpperCase() }, { target: 'freq:set', op: 'raw', raw: R.freq() }] : []);
    toast('Recording: press the controls the macro should press, then SAVE MACRO'); render(); });
  on('#ctlRecStop', () => { if (recording) { snapshot(); engine.saveMacro({ id: recording.id, name: recording.name, steps: engine.recordStop() }); recording = null; render(); } });
  on('#ctlRecCancel', () => { engine.recordStop(); recording = null; render(); });
  on('[data-mrun]', (el) => { engine.runMacro(el.dataset.mrun!, performance.now()); kick(); });
  on('[data-mdel]', (el) => { snapshot(); engine.deleteMacro(el.dataset.mdel!); render(); });
  // output
  on('#ctlOut', () => { snapshot(); const p = engine.profile(dev); p.outputOn = !p.outputOn; engine.resetFeedback(dev); pumps.delete(dev); engine.setProfile(dev, p);
    if (p.outputOn && wantSysex() && midi && !midi.sysexEnabled) void connectMidi(true, true);
    startOutput(); render(); });
  on('#ctlSysex', () => { void connectMidi(true, true); });
  on('#ctlHideTg', () => { snapshot(); const p = engine.profile(dev); p.hideControls = !p.hideControls; engine.setProfile(dev, p); if (!p.hideControls) reveal(); render(); });
  const tplSel = c.querySelector<HTMLSelectElement>('#ctlTpl');
  if (tplSel) tplSel.onchange = () => { snapshot(); const p = engine.profile(dev); const v = tplSel.value;
    p.output = v === 'vibesdr' ? VIBESDR_DISPLAY : v === 'mackie' ? MACKIE_LCD : v === 'own' ? p.output : null; pumps.delete(dev); engine.setProfile(dev, p); startOutput(); render(); };
  const preSel = c.querySelector<HTMLSelectElement>('#ctlPre');
  if (preSel) preSel.onchange = () => { const p = PRESETS.find((x) => x.id === preSel.value); if (p) { snapshot(); engine.setProfile(dev, presetProfile(p)); startOutput(); render(); } };
  on('#ctlExp', () => download(`vibesdr-controller-${slug(devName(dev))}.json`, exportProfile(engine.store, dev)));
  on('#ctlExpAll', () => download('vibesdr-controllers.json', exportAll(engine.store)));
  const imp = c.querySelector<HTMLInputElement>('#ctlImp');
  if (imp) imp.onchange = async () => {
    const f = imp.files?.[0]; if (!f) return;
    const r = importJson(await f.text());
    if (!r) { toast('That file is not a VibeSDR controller profile.'); return; }
    snapshot();
    if (r.kind === 'all') { engine.store = r.store; writeStore(engine.store); registry.invalidate(); }
    else { engine.setProfile(dev, r.profile); for (const m of r.macros) engine.saveMacro(m); }
    startOutput(); toast('Imported.'); render();
  };
  on('#ctlReset', () => { if (!confirm(`Start again with ${devName(dev)}? Its rules and its controls list are cleared (UNDO brings them back).`)) return;
    snapshot(); engine.setProfile(dev, { bindings: [] }); render(); });
}

function whenNow(): string | undefined { const v = (document.getElementById('ctlWhen') as HTMLSelectElement | null)?.value; return v || undefined; }
function cancelAll() { if (wizard.active || wizard.step !== 'move') wizard.cancel(); scanning = null; suggestFor = null; engine.identify = false; }

/** A row tapped in the list: the wizard already knows the control (no "move it" step). */
function rowDetected(dev: string, r: ControlRow): Detected {
  const type = r.type;
  return { dev, src: r.src, src2: r.src2, type, enc: r.enc ?? (type === 'updown' ? (r.src2 ? 'incdec' : 'pulse') : type === 'slider' ? 'abs' : undefined),
           words: r.name ?? plainName(r, dev) };
}

/** TEST: do what the rule does once, so the user sees it (a press, one step, half a slider). */
function testRule(b: Binding) {
  const t = registry.get(b.target);
  if (!t) { toast('That control is not on this radio / page now.'); return; }
  if (t.radio && !R?.dialFree()) return;
  const down = b.mode === 'down' || b.mode === 'prev' || b.invert;
  switch (t.kind) {
    case 'step': t.step?.(down ? -1 : 1); break;
    case 'level': { const v = t.get?.() ?? 0.5; t.set?.(Math.max(0, Math.min(1, v + (down ? -0.05 : 0.05)))); break; }
    case 'toggle': if (t.set) t.set((t.get?.() ?? 0) >= 0.5 ? 0 : 1); else t.press?.(); break;
    case 'choice': { const n = t.options?.().length ?? 0; const i = t.get?.() ?? 0; if (n) t.set?.((i + (down ? n - 1 : 1)) % n); break; }
    default: t.press?.();
  }
}

// ── Little helpers ──────────────────────────────────────────────────────────────────────────────────────────────

function esc(s: unknown): string { return String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]!)); }
function slug(s: string): string { return s.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '').slice(0, 40) || 'controller'; }
function download(name: string, text: string) {
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([text], { type: 'application/json' }));
  a.download = name;
  document.body.appendChild(a); a.click(); a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 2000);
}
function toast(text: string, key?: string, act?: () => void) {
  document.getElementById('ctlToast')?.remove();
  const t = document.createElement('div');
  t.id = 'ctlToast';
  t.setAttribute('role', 'status');
  t.textContent = text;
  if (key && act) {
    const b = document.createElement('button');
    b.className = 'btn on'; b.textContent = key;
    b.onclick = () => { t.remove(); act(); };
    t.appendChild(b);
    const x = document.createElement('button');
    x.className = 'btn'; x.textContent = 'NOT NOW';
    x.onclick = () => t.remove();
    t.appendChild(x);
    const off = pushBack(() => { t.remove(); });
    setTimeout(() => { t.remove(); off(); }, 12000);
  } else setTimeout(() => t.remove(), 3200);
  document.body.appendChild(t);
}

/** For the e2e and the app's shared tests: the engine in use. */
export function ctlEngine(): CtlEngine { return engine; }
