/**
 * hardwareKeys.ts — the app's ONE door for hardware-keyboard keys (iPhone, iPad, Mac).
 *
 * ★★★ ONE SCHEME (Stuart, 2026-10-18 — src/utils/keyActions.ts): arrows and W A S D move the highlight, Enter selects,
 *   Backspace and Escape go back, < > tune, - + zoom. Exactly what a game controller or the Apple TV remote does, and
 *   exactly what the web page does. Every older shortcut is gone.
 *
 * VibeKeyWindow (ios/VibeSDR/AppDelegate.swift) reports the raw key; THIS maps it, once, through the same table the
 * web page uses, and hands every listener a canonical name:
 *
 *   'ArrowUp' 'ArrowDown' 'ArrowLeft' 'ArrowRight'   move (W A S D arrive as these)
 *   'Enter'                                          select
 *   'Back'                                           back (Backspace, Escape, forward Delete)
 *   'TuneDown' 'TuneUp' 'ZoomOut' 'ZoomIn'           tune and zoom (< > , .  - + = _)
 *   0 – 9 (addDigitListener, not the bus)            open the frequency card with that digit typed
 *
 * ★ `plain` is false for anything that is not the physical arrow key it stands for (W A S D) — the Full Keyboard
 *   Access detector needs that, see PanelNav noteKeyForFka.
 * ★ `typing` is true while a text field has the cursor. The native side then sends only Enter (the field's own
 *   commit — a typed frequency, a search) and Escape (leave the field and close its panel). Nothing else: a letter,
 *   comma, full stop, minus or Backspace is a character somebody is typing.
 * ★★ NEWEST LISTENER FIRST, and a listener that returns `true` CONSUMES the key. That is how "back" peels one layer at
 *   a time: a panel's sub-page (or a slider in adjust mode) takes Back before the screen underneath would close the
 *   whole panel. A listener that returns nothing passes it on, as every listener always did.
 *
 * ★★★ GAME CONTROLLERS COME IN THROUGH THIS SAME DOOR (V12). The native side (VibeGamepad.swift on iPhone / iPad / Mac,
 *   VibeGamepad.kt on Android) reports the whole pad as a 'VibePad' event whenever it changes; src/utils/padActions.ts
 *   turns that into the keyboard's own keys by Stuart's scheme, and they go through the same bus with `pad: true`. So
 *   every listener above works with a pad, with no code of its own. Nothing runs without a pad connected.
 *   ★ SELECT is not a key: it opens and closes the CONTROLLER GUIDE (PadGuide, 2026-10-19) through addPadGuideListener,
 *     and the menu's CONTROLLER GUIDE key asks for it with openPadGuide — both on the layout in use (padProfileNow).
 *   ★ While a field has the cursor the pad obeys the keyboard's rule (toHwKey): only enter and back reach the app, and
 *     back lets go of the cursor — natively, as Escape does (leaveTextField).
 */
import { NativeEventEmitter, NativeModules } from 'react-native';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { KeyBus, keyDigit, type HwKey, type HwKeyEvent } from './keyActions';
import { PadMapper, type PadButton, type PadOut, type PadProfile, type PadReport } from './padActions';
import { parseFineSens, type FineSens } from './fineBySpeed';
import { inputSource } from './inputSource';

export type { HwKey, HwKeyEvent };

const bus = new KeyBus();
let native: { remove(): void }[] | null = null;

function ensureNative() {
  if (native) return;
  const mod = NativeModules.VibePowerModule;
  if (!mod) { native = []; return; }   // no native module (a platform without one): no keys
  const em = new NativeEventEmitter(mod);
  native = [
    // ★ The last input source (src/utils/inputSource.ts) is set HERE, before any listener hears the key: a physical
    //   key is 'keyboard', a pad report 'pad' (runPad). Only keys that are ours count — but a key typed into a field
    //   still says a keyboard is in use.
    em.addListener('VibeKeyDown', (r: any) => {
      if (r?.key) inputSource.set('keyboard');
      if (r?.key && hwExt?.keyIn(String(r.key), true, !!r.typing)) return;
      // ★★ DIRECT NUMBER ENTRY: a digit is text for the frequency card, not an action — it goes to its own listeners
      //    (never while a field has the cursor: the native side sends a digit only when nobody is typing)
      if (keyDigit(r?.key)) { if (!r?.typing) digitListeners.forEach((f) => { try { f(r.key); } catch { /* a listener's fault */ } }); return; }
      bus.dispatch('down', r);
    }),
    em.addListener('VibeKeyUp', (r: any) => { if (r?.key && hwExt?.keyIn(String(r.key), false, !!r.typing)) return; if (!keyDigit(r?.key)) bus.dispatch('up', r); }),
    em.addListener('VibePad', (r: any) => onPad(r)),
  ];
}

// ── Game controllers ─────────────────────────────────────────────────────────
// The choice START last made is remembered on this device (the web page keeps its own, in the browser).
const PAD_PROFILE_KEY = 'vibe.padProfile';
const pad = new PadMapper(null, (p) => { AsyncStorage.setItem(PAD_PROFILE_KEY, p).catch(() => {}); });
let padLoaded = false;
let padTyping = false;
let padHoldTimer: ReturnType<typeof setTimeout> | null = null;
const padNoticeListeners = new Set<(text: string, profile: PadProfile) => void>();
const padGuideListeners = new Set<(cmd: 'toggle' | 'open', profile: PadProfile) => void>();

/** What START last chose on this device — read once, on the first pad report or the first guide. */
function loadPadChoice(): Promise<void> {
  if (padLoaded) return Promise.resolve();
  padLoaded = true;
  void loadStickFine();
  return AsyncStorage.getItem(PAD_PROFILE_KEY).then((v) => { if (v === 'sticks' || v === 'buttons') pad.setChosen(v); }).catch(() => {});
}

/* ★★ 12-11 FINE BY SPEED — the left stick turned slowly steps a tenth (padActions / fineBySpeed). Its sensitivity is this
 *  device's (MENU → CONTROL CUSTOMISATION → SLOW STICK = FINE), and the row is shown only once a pad WITH STICKS has been
 *  seen here (remembered) — a pad without sticks, or none, has nothing it would change. */
const STICK_FINE_KEY = 'vibe.stickFine', STICK_SEEN_KEY = 'vibe.padSticksSeen';
let stickFineLoad: Promise<void> | null = null;
let stickSeen = false;
const stickSeenListeners = new Set<() => void>();
export function loadStickFine(): Promise<void> {
  if (!stickFineLoad) {
    stickFineLoad = AsyncStorage.multiGet([STICK_FINE_KEY, STICK_SEEN_KEY]).then((kv) => {
      const m = new Map(kv);
      pad.setFineSens(parseFineSens(m.get(STICK_FINE_KEY)));
      if (m.get(STICK_SEEN_KEY) === '1') markStickSeen(false);
    }).catch(() => {});
  }
  return stickFineLoad;
}
export function stickFineSens(): FineSens { return pad.fineSens; }
export function setStickFineSens(v: FineSens) { pad.setFineSens(v); AsyncStorage.setItem(STICK_FINE_KEY, v).catch(() => {}); }
export function stickPadSeen(): boolean { return stickSeen; }
export function addStickPadSeenListener(f: () => void): { remove(): void } {
  stickSeenListeners.add(f);
  return { remove: () => { stickSeenListeners.delete(f); } };
}
function markStickSeen(save: boolean) {
  if (stickSeen) return;
  stickSeen = true;
  if (save) AsyncStorage.setItem(STICK_SEEN_KEY, '1').catch(() => {});
  stickSeenListeners.forEach((f) => { try { f(); } catch { /* a listener's fault */ } });
}

/** ★★ beta98 CONTROLLERS (src/services/appControllers.ts): learnt pad buttons / sticks and keys are taken first —
 *  they OVERRIDE this scheme for that device only; while the learn wizard listens nothing here acts. Set by the
 *  receiver screen (it owns the app's controller instance). */
export interface HwExtension {
  /** null = drop the report; else the report with the learnt buttons masked out and learnt sticks centred. */
  padReport<R extends PadReport>(r: R): R | null;
  /** true = a learnt key (or the wizard listening): not this scheme's. */
  keyIn(key: string, down: boolean, typing: boolean): boolean;
}
let hwExt: HwExtension | null = null;
export function setHwExtension(x: HwExtension | null) { hwExt = x; }

function onPad(r: (PadReport & { typing?: boolean }) | null | undefined) {
  if (!r || typeof r.id !== 'string') return;
  if (hwExt) { const x = hwExt.padReport(r); if (!x) return; r = x; }
  void loadPadChoice();
  if (r.sticks) markStickSeen(true);
  padTyping = !!r.typing;
  runPad(pad.feed(r, Date.now()));
  armPadHold();
}

const padTypingListeners = new Set<() => void>();
/** ★ A pad button pressed while a text field has the cursor (not Back) — the hand-over to the controller keyboard. */
export function addPadWhileTypingListener(f: () => void): { remove(): void } {
  ensureNative();
  padTypingListeners.add(f);
  return { remove: () => { padTypingListeners.delete(f); } };
}

const padKbListeners = new Set<(o: { kbButton: PadButton; profile: PadProfile } | { kbSubmit: true }) => void>();

/** ★ The controller keyboard is open: the mapper turns START taps into submit and the spare buttons into edits. */
export function setPadKeyboardOpen(on: boolean) { pad.setKeyboardOpen(on); }
/** The controller keyboard's pad buttons (kbPadAction) and START taps. */
export function addPadKbListener(f: (o: { kbButton: PadButton; profile: PadProfile } | { kbSubmit: true }) => void): { remove(): void } {
  ensureNative();
  padKbListeners.add(f);
  return { remove: () => { padKbListeners.delete(f); } };
}

const digitListeners = new Set<(digit: string) => void>();
/** ★★ DIRECT NUMBER ENTRY (Stuart, 2026-11-07: "If a user starts typing a number say I press the 9 key then the
 *  frequency entry box needs to pop up with the number 9 already entered"): a digit key ('0'…'9', top row or number
 *  pad) with nobody typing in a field. The receiver screen opens the frequency card with it (keyActions keyDigit). */
export function addDigitListener(f: (digit: string) => void): { remove(): void } {
  ensureNative();
  digitListeners.add(f);
  return { remove: () => { digitListeners.delete(f); } };
}

const fineListeners = new Set<() => void>();
/** ★★ 12-11 SELECT = FINE tuning (Stuart: "select could be used as the guide is in the menu to access via the Dpad"). The
 *  receiver screen listens; with nobody listening (another screen) SELECT still opens the guide. */
export function addPadFineListener(f: () => void): { remove(): void } {
  ensureNative();
  fineListeners.add(f);
  return { remove: () => { fineListeners.delete(f); } };
}
/** PadGuide says when it is up, so SELECT can close it (nobody is stuck in the guide) instead of toggling FINE under it. */
let padGuideShown = false;
export function setPadGuideShown(on: boolean) { padGuideShown = on; }

const swapVfoListeners = new Set<() => void>();
/** ★★ V12 VFO A/B: the pad's swap (START tap, △ on a stick pad — padActions). The receiver screen listens. */
export function addSwapVfoListener(f: () => void): { remove(): void } {
  ensureNative();
  swapVfoListeners.add(f);
  return { remove: () => { swapVfoListeners.delete(f); } };
}

function runPad(outs: PadOut[]) {
  for (const o of outs) {
    if ('swapVfo' in o) {
      inputSource.set('pad');
      swapVfoListeners.forEach((f) => { try { f(); } catch { /* a listener's fault */ } });
      continue;
    }
    if ('kbButton' in o || 'kbSubmit' in o) {
      inputSource.set('pad');
      padKbListeners.forEach((f) => { try { f(o); } catch { /* a listener's fault */ } });
      continue;
    }
    // ★ Any pad press says a pad is in use — even with a field's cursor up, when the bus below drops the key: that is
    //   how a pad takes over from the system keyboard (the controller keyboard's hand-over).
    if ('kind' in o && o.kind === 'down') inputSource.set('pad');
    if ('guide' in o) {
      if (!padGuideShown && fineListeners.size > 0) { fineListeners.forEach((f) => { try { f(); } catch { /* a listener's fault */ } }); continue; }
      emitGuide('toggle', o.profile); continue;
    }
    if ('notice' in o) { padNoticeListeners.forEach((f) => { try { f(o.notice, o.profile); } catch { /* a listener's fault */ } }); continue; }
    // ★ A pad press while a field has the cursor (the system keyboard, or typing in place): the controller keyboard
    //   takes over that field (usePadField) — except Back, which lets go of the field, one layer, as Escape does.
    if (o.kind === 'down' && padTyping && o.key !== 'Escape') padTypingListeners.forEach((f) => { try { f(); } catch { /* a listener's fault */ } });
    // ★★ 12-11 a slow turn of the left stick = a FINE tap: carried as Shift is on the keyboard's , . (HwKeyEvent.shift)
    bus.dispatch(o.kind, { key: o.key, plain: false, typing: padTyping, pad: true, shift: !!o.fine });
    // ★ Back in a field leaves it — one layer, exactly as Escape on the keyboard (the native window does that one).
    if (o.kind === 'down' && o.key === 'Escape' && padTyping) NativeModules.VibePowerModule?.leaveTextField?.();
  }
}

/** A held START reports nothing more, so the switch is timed here. */
function armPadHold() {
  if (padHoldTimer) { clearTimeout(padHoldTimer); padHoldTimer = null; }
  const d = pad.nextDeadline();
  if (d === null) return;
  padHoldTimer = setTimeout(() => { padHoldTimer = null; runPad(pad.tick(Date.now())); armPadHold(); }, Math.max(0, d - Date.now()));
}

/** The notice to show when HOLD START switches a pad's controls (PadNotice draws it). */
export function addPadNoticeListener(f: (text: string, profile: PadProfile) => void): { remove(): void } {
  ensureNative();
  padNoticeListeners.add(f);
  return { remove: () => { padNoticeListeners.delete(f); } };
}

function emitGuide(cmd: 'toggle' | 'open', p: PadProfile) {
  padGuideListeners.forEach((f) => { try { f(cmd, p); } catch { /* a listener's fault */ } });
}

/** SELECT on a pad ('toggle') or the menu's CONTROLLER GUIDE key ('open'), with the layout to open on (PadGuide). */
export function addPadGuideListener(f: (cmd: 'toggle' | 'open', profile: PadProfile) => void): { remove(): void } {
  ensureNative();
  padGuideListeners.add(f);
  return { remove: () => { padGuideListeners.delete(f); } };
}

/** The layout in use now: the connected pad's, else what START last chose here, else two sticks. */
export function padProfileNow(): PadProfile { return pad.current(); }

/** The menu's CONTROLLER GUIDE key — opens it on the layout in use (once the remembered choice has been read). */
export function openPadGuide() {
  loadPadChoice().then(() => emitGuide('open', pad.current()));
}

/** Listen for key presses ('down') or releases ('up'). Returns a subscription like NativeEventEmitter's. A 'down'
 *  listener that returns true consumes the key (newest listener first — see the header). */
export function addKeyListener(kind: 'down' | 'up', f: (e: HwKeyEvent) => boolean | void,
                               opts?: { priority?: number }): { remove(): void } {
  ensureNative();
  return bus.add(kind, f, opts?.priority ?? 0);
}

/** ★★ beta98 CONTROLLERS: a MIDI / controller rule bound to a D-pad action ("Highlight up", "Enter", "Back") presses
 *  that key through the same bus as a pad's — down then up, `pad: true` (never counted as a keyboard by the FKA detector). */
export function injectKey(key: 'ArrowUp' | 'ArrowDown' | 'ArrowLeft' | 'ArrowRight' | 'Enter' | 'Escape' | '.' | ',' | '+' | '-') {
  ensureNative();
  inputSource.set('pad');
  bus.dispatch('down', { key, plain: false, typing: false, pad: true });
  bus.dispatch('up', { key, plain: false, typing: false, pad: true });
}

/** The priority a SCREEN's own listener takes, so every panel and box over it hears a key first. */
export const SCREEN_PRIORITY = -1;

/** A movement key's direction, for the highlight code. */
export function keyDirOf(k: HwKey | string): 'up' | 'down' | 'left' | 'right' | null {
  return k === 'ArrowUp' ? 'up' : k === 'ArrowDown' ? 'down' : k === 'ArrowLeft' ? 'left' : k === 'ArrowRight' ? 'right' : null;
}
