/**
 * ★★★ GAME CONTROLLERS AND HANDHELDS (Stuart, 2026-10-10 — memory: gamepad_mapping). The receiver page driven by a
 * pad: a PS / Xbox controller on a computer, a Steam Deck, or an Anbernic / R36S-type console running the page in a
 * full-screen shell. The browser's Gamepad API, standard layout.
 *
 *  Pads WITHOUT analogue sticks — face buttons by POSITION:
 *    D-pad = move the highlight · R shoulder = enter · L shoulder = back
 *    top = zoom in · bottom = zoom out · left = tune down · right = tune up
 *  Pads WITH two analogue sticks:
 *    D-pad = move the highlight · ✕ (bottom) = enter · ○ (right) = back
 *    LEFT stick turned like a jog wheel = tune (clockwise forwards) · RIGHT stick turned = zoom (clockwise in) —
 *    the rate follows the speed, like the drum: slow turning is fine, a fast spin covers ground (gamepadNav Jog) —
 *    ★★ 12-11 and turned SLOWLY the left stick steps a TENTH of the step (fineBySpeed; SLOW STICK = FINE sets how slow)
 *  SELECT opens and closes the CONTROLLER GUIDE (padGuide.ts — the pad drawn with what each control does, Stuart
 *  approved 2026-10-19); while it is open the D-pad left / right moves between its two tabs, up / down scroll it, and
 *  back closes it. It opens on the layout in use and follows a HOLD START switch.
 *  HOLD START (~1 s) switches between the two (Stuart: a pad with one stick may be reported as having two) — shown on
 *  screen and remembered on this device. ?pad=buttons|sticks forces one for a session.
 *  ★ HELD, never tapped (Stuart, 2026-10-18: "i pressed the l and r button by mistake and it switched … with no way
 *    back"): a pad whose browser numbering is not the standard layout can report a shoulder button as START, and a
 *    tap is too easy to make by accident. The toast always says how to switch back.
 *
 * ★★ THE DECODER BOX IS ONE PLACE, AS IN THE APP (Stuart, 2026-10-18: "move up to select it then it grabs the up down
 *    left and right with enter and backspace to select an item or to move the controls away from the decoder back to
 *    the main controls"). A [data-navbox] is a single stop for the highlight; enter on it hands it the D-pad (the
 *    highlight goes to its first [data-navstart] item, a DAB station), the D-pad then moves only inside it — up/down
 *    the list, left/right to the header's keys; with nothing selectable, up/down scroll its [data-navscroll] —
 *    enter presses, and back gives the D-pad back with the box itself highlighted. [data-navauto] (DAB, where the box
 *    IS the tuning) takes the D-pad by itself on the first press after it appears, once — back still releases it.
 *    The app's DecoderPanel does exactly this (enterBox / leave / autoOwn).
 * ★ Nothing runs until a pad is connected: no polling loop, no listener work, no cost to anyone without one.
 * ★ Enter on a slider or a drop-down ADJUSTS it: D-pad left/right changes the value, enter or back finishes.
 *   A key registered with padAdjuster() (WEFAX's MARGIN / SLANT) is the same: highlighted it is a key like the rest
 *   and left/right move on; enter presses INTO it (the amber .gpAdjust ring) and left/right step it; enter or back
 *   comes out again onto the same key — back is ONE level, never the box let go (the R36S's picAdjRow, the app's).
 *
 * ★★★ THE KEYBOARD DRIVES THE SAME HIGHLIGHT (Stuart, 2026-10-18 — src/utils/keyActions.ts): arrows and W A S D are the
 *   D-pad, Enter is enter, Backspace and Escape are back, < > tune and - + zoom. One set of actions below, fed by the
 *   pad, the keyboard, and nothing else — so the two can never disagree. Every older keyboard shortcut is gone.
 * ★★ BACK IS ONE PATH. A menu or overlay that is not a .open panel (the step menu, the meter menu, the tour, the
 *   admin panel) registers its close with pushBack() while it is up; back closes the newest of those first, then the
 *   panels. That used to be six separate Escape listeners, which a pad's back never reached.
 * ★★★ Enter on a TEXT BOX opens the CONTROLLER KEYBOARD (padKeyboard.ts — the app's layouts and rules, decided by
 *    Stuart 2026-10-20); while it is open every button goes to it (kbPoll). A pad press in a box somebody is typing in
 *    with the phone's keyboard or a real one hands it over with the text and caret; BACK in such a box lets go of it
 *    (the audit's "on the web, pad Back doesn't release a text field" — the highlight used to walk away while the box
 *    kept the cursor). Only a real press or a stick past STICK_USE counts as using the pad; a connected pad does not.
 */
import { pickNext, Jog, padProfile, type Box, type Dir } from '../../../src/utils/gamepadNav';
import { FineGate, FINE_SENS_DEFAULT, type FineSens } from '../../../src/utils/fineBySpeed';
import { keyAction, keyDigit, keyDir, keyRepeats, type KeyAction } from '../../../src/utils/keyActions';
import { guideTabStep, type PadLayout } from '../../../src/utils/padGuide';
import { padGuideOpen, padGuideLayout, setPadGuideLayout, scrollPadGuide } from './padGuide';
import { isTextField, fieldEdited, openPadKeyboard, padKbOpen, padKbLayout, padKbMove, padKbPress, padKbBack, padKbEdit,
         padKbSubmit, padKbCheckField, onPadKbClose, notePadInput, inputSource } from './padKeyboard';

export interface GamepadHooks {
  tune(dir: 1 | -1, fine?: boolean): void;   // one step of the current tuning step; fine = a tenth (Shift held on the keyboard)
  fine?(): void;                     // ★★ 12-11 SELECT: FINE on / off (main.ts fineArm) — the guide is in MENU
  zoom(dir: 1 | -1): void;           // one zoom step in (+1) or out (−1)
  back(): boolean;                   // close the top panel/menu; false if there was nothing to close
  guide(): void;                     // SELECT: open the controller guide on activePadLayout(), or close it
  /** ★★ V12 (found on the R36S in Cog, 2026-11-05): any button going DOWN, called from the pad's own poll BEFORE the
   *  press acts. A pad press is not a DOM gesture, so the start screen's pointer/key/click resume never unlocked audio in
   *  WPE — an AudioContext.resume() made from the poll itself does (measured by the image agent). */
  activate?(): void;
  /** ★★ V12 VFO A/B: swap which VFO the controls tune (does nothing while A/B is off). V on a keyboard; on a pad △ in
   *  the two-stick layout, and a TAP of START in either (a hold still switches the layout). */
  swapVfo?(): void;
  /** ★★ DIRECT NUMBER ENTRY: a digit typed on the page (nobody typing in a field) opens the frequency box with it. */
  typeFreq?(digit: string): void;
}

// Standard-layout button indices.
const B_SOUTH = 0, B_EAST = 1, B_WEST = 2, B_NORTH = 3, B_L1 = 4, B_R1 = 5, B_SELECT = 8, B_START = 9;
const PROFILE_KEY = 'vibe.padProfile';
const B_UP = 12, B_DOWN = 13, B_LEFT = 14, B_RIGHT = 15;
const FOCUSABLE = 'button, input:not([type=hidden]), select, a[href], [role="button"], [tabindex]:not([tabindex="-1"])';
const NAVBOX = '[data-navbox]';
const BOX_SCROLL = 90;                          // px the D-pad scrolls a box with nothing selectable (the app's step)
const REPEAT_DELAY = 380, REPEAT_EVERY = 110;
const SWITCH_HOLD_MS = 900;                     // START held this long switches the controls
// ★★ WHAT COUNTS AS USING THE PAD (Stuart, 2026-10-20: "only show the on-screen keyboard when the web client is actually
//    being driven by a control pad"): a button going DOWN, or a stick pushed past this — never a pad that is merely
//    connected, and never drift or axis noise. The jog itself engages at 0.6 (gamepadNav Jog).
const STICK_USE = 0.5;

let hooks: GamepadHooks | null = null;
let running = false;
let current: HTMLElement | null = null;
// ★ Where the highlight last stood. A panel that redraws itself (the admin panel's tables, every 2 s) replaces the
//   highlighted button with a new one; the next press carries on from here instead of jumping to the top.
let lastBox: Box | null = null;
let adjusting = false;
/** ★ A key the pad and the keyboard press INTO and step with left / right (padAdjuster). A click is unchanged. */
export interface PadAdjuster { begin?(): void; step(d: 1 | -1): void; }
const adjusters = new WeakMap<HTMLElement, PadAdjuster>();
export function padAdjuster(el: HTMLElement, a: PadAdjuster) { adjusters.set(el, a); }
let grabbed: HTMLElement | null = null;         // the [data-navbox] that has the D-pad, if any
let autoTaken = '';
let grabDepth = 0;                              // backStack depth when the box took the D-pad (see back)                             // the data-navauto token already taken (once per appearance)
const held = new Map<string, number>();        // action → when it next repeats (ms)
const tuneJog = new Jog(30), zoomJog = new Jog(45);
/* ★★ 12-11 FINE BY SPEED (Stuart): the left stick turned SLOWLY steps a tenth of the step — hooks.tune(dir, true), the
 *  same flag Shift gives the keyboard. How slow counts is the listener's (CONTROLS → GAME CONTROLLER → SLOW STICK = FINE,
 *  main.ts setStickFine). Decided per step, with hysteresis (src/utils/fineBySpeed). */
const tuneFine = new FineGate('stick');
let stickFine: FineSens = FINE_SENS_DEFAULT;
export function setStickFine(s: FineSens) { stickFine = s; }
// ★★★ V12 WHAT IS DRIVING THE RECEIVER (Stuart, 2026-11-04: "if gamepad, keyboard, remote control detected the tune
//    and zoom controls … disappear, if I revert back to touchscreen or trackpad/mouse then they … back"). The LAST
//    input: 'pad' or 'keyboard' (a TV remote's D-pad arrives as keys) = driven; null = a hand (touch, mouse, trackpad).
//    The hand side is the controller keyboard's own tracker (padKeyboard.ts inputSource → 'touch' on every
//    pointerdown), and a pad press is the same notePadInput() — so the two features agree on "using a pad".
//    ★ A key counts only when it DRIVES something here (it reached act(), or V for A/B) — never a character typed
//      into a box: typing a frequency or a chat line on a desktop is not "switching to the keyboard".
//    ★ A mouse WHEEL / trackpad scroll and a mouse really MOVED (movementX/Y, so the synthetic move a browser fires
//      when the layout shifts under a parked cursor never counts) are a hand too — inputSource never sees those.
//    ★ The last pad unplugged while the pad was the driver: a hand again.
//    ★ THE START (Stuart: on the R36S "they dont show at all unless i plug a mouse into it"): a device with NO touch
//      and NO fine pointer (a handheld, a TV box) starts driven, as does ?input=pad (the kiosk image's hint) or a pad
//      the browser already shows at load. Everything else starts as a hand, keys out.
type Drive = 'pad' | 'keyboard' | null;
/** ★ A PAD-FIRST device: no hand to fall back to (no touch, no fine pointer), or the kiosk said so (?input=pad). Such
 *  a device starts driven, and unplugging its pad does not bring the keys back — only a mouse or touch really used. */
const padFirst: boolean = (() => {
  try { const u = new URLSearchParams(location.search).get('input'); if (u === 'pad') return true; } catch { /* no URL */ }
  try {
    const mq = (q: string) => typeof matchMedia === 'function' && matchMedia(q).matches;
    const touch = (navigator.maxTouchPoints ?? 0) > 0 || mq('(any-pointer: coarse)');
    return !touch && !mq('(any-pointer: fine)');
  } catch { return false; }   // no media queries: assume a hand
})();
function startDrive(): Drive {
  if (padFirst) return 'pad';
  try { if (new URLSearchParams(location.search).get('input') === 'keyboard') return 'keyboard'; } catch { /* no URL */ }
  try { if (navigator.getGamepads && [...navigator.getGamepads()].some(Boolean)) return 'pad'; } catch { /* no API */ }
  return null;
}
let driven: Drive = startDrive();
const driveSubs = new Set<(d: Drive) => void>();
function setDriven(v: Drive) {
  if (v === driven) return;
  driven = v;
  driveSubs.forEach((f) => { try { f(v); } catch { /* a listener's fault */ } });
}
/** What is driving the receiver now: a pad, a keyboard / remote, or null (a hand — touch, mouse, trackpad). */
export function driveInput(): Drive { return driven; }
/** Told whenever driveInput() changes. */
export function onDriveInput(f: (d: Drive) => void): () => void {
  driveSubs.add(f);
  return () => { driveSubs.delete(f); };
}
let mouseTravel = 0;   // px a real mouse has moved since the page was last driven (see the header above)
const MOUSE_TRAVEL = 12;
const lastButtons = new Map<number, boolean[]>();   // per pad: what was down last frame (to see a press, not a hold)
const lastSticks = new Map<number, boolean[]>();    // per pad: which sticks were past STICK_USE last frame
// ★ Buttons that were down when the keyboard opened or closed: ignored until let go, so the press that opened it never
//   also types a key, and the ↵ that closed it never also presses the field again (which would reopen it).
const suppressed = new Set<string>();
function suppressHeld() {
  // ★ And forget every hold in progress: a button let go while the other side had the pad never told press() so, and a
  //   one-shot (enter, back) would otherwise stay "held" for ever and never fire again.
  held.clear();
  const pads = navigator.getGamepads ? [...navigator.getGamepads()].filter(Boolean) as Gamepad[] : [];
  for (const gp of pads) gp.buttons.forEach((b, i) => { if (b?.pressed) suppressed.add(`${gp.index}:${i}`); });
}

function visible(el: HTMLElement): boolean {
  if ((el as HTMLButtonElement).disabled || el.hidden) return false;
  const r = el.getBoundingClientRect();
  if (r.width < 2 || r.height < 2) return false;
  const cs = getComputedStyle(el);
  return cs.visibility !== 'hidden' && cs.display !== 'none' && cs.pointerEvents !== 'none';
}

/** What the highlight moves within: the admin panel or the START screen, else the top open panel or menu, else the whole page. */
function scope(): HTMLElement {
  if (grabbed && !(grabbed.isConnected && visible(grabbed))) release(false);   // it closed under us
  // ★ The admin panel first: it is drawn ABOVE the splash (where an owner most often opens it) and is shown by its
  //   `hidden` attribute, not .open — so the pad stayed on the page underneath (Stuart, 2026-10-18: "in the admin menu
  //   there is no way to navigate it with the controller").
  for (const id of ['adminPanel', 'audioGate', 'splash']) {
    const el = document.getElementById(id);
    if (el && visible(el)) return el;
  }
  // ★ data-navscope: a pop-up menu that is not one of the .open panels (the step menu, the meter menu).
  // ★ A [data-navbox] is .open but DOCKED beside the radio, not over it (the decoder box) — never a scope of its own
  //   until enter hands it the D-pad (see the header).
  const open = [...document.querySelectorAll<HTMLElement>('.open:not([data-navbox]), [data-navscope]')].filter(visible);
  if (open.length) {
    // The one drawn on top: highest z-index, later in the page on a tie.
    const top = open.reduce((a, b) => ((+getComputedStyle(b).zIndex || 0) >= (+getComputedStyle(a).zIndex || 0) ? b : a));
    // ★ A box INSIDE that scope which has the D-pad keeps it (ADS-B's list inside its map view): the scope is where the
    //   box lives, not something opened over it.
    return grabbed && top.contains(grabbed) ? grabbed : top;
  }
  // ★ A box that has the D-pad comes AFTER the panels and pop-ups: one opened from inside it (a header key's menu) or by
  //   the mouse over it is on top, and takes the D-pad until it closes.
  if (grabbed) return grabbed;
  return document.body;
}

function candidates(root: HTMLElement): HTMLElement[] {
  // ★ [data-gpskip]: pointer-only chrome (the health pill's tuck › and its edge tab, 2026-11-12) is never a stop — the
  //   corner dock caught every route and the highlight could not get back to MENU (test-web-keyboard)
  // ★★ V12 maps: [data-gpkeep] inside a skipped part brings a corner back (the map's own zoom keys and credits — the
  //    map itself, its markers and popups are never stops; the LIST and the cards are the way to an item)
  const skipped = (e: HTMLElement) => { const s = e.closest('[data-gpskip]'); if (!s) return false; const k = e.closest('[data-gpkeep]'); return !(k && s.contains(k)); };
  const all = [...root.querySelectorAll<HTMLElement>(FOCUSABLE)].filter((e) => visible(e) && !skipped(e));
  if (root === grabbed) return all;
  // Outside a box, the box is ONE stop and what is inside it is not on the route.
  const boxes = [...root.querySelectorAll<HTMLElement>(NAVBOX)].filter(visible);
  // ★★ V12 [data-navout] (the map's LIST, Stuart 11-27): the box's own controls — its maximise tab, its bar's keys — are
  //    stops of their own in the walk, each with its ring; only the rows wait behind ENTER
  const out = (el: HTMLElement, b: HTMLElement) => !!b.dataset.navout && el.matches(b.dataset.navout);
  return [...all.filter((el) => !boxes.some((b) => b.contains(el) && !out(el, b))), ...boxes];
}

/** Enter on a box: it takes the D-pad, the highlight goes to its first list item (else its first key). */
function grab(b: HTMLElement) {
  grabbed = b;
  grabDepth = backStack.length;
  b.classList.add('gpGrab');
  const list = candidates(b);
  const start = b.dataset.navstart;
  highlight((start && list.find((el) => el.matches(start))) || list[0] || null);
}

/** Back inside a box: the D-pad goes back to the page, the box itself highlighted. */
function release(highlightBox = true) {
  const b = grabbed;
  grabbed = null;
  b?.classList.remove('gpGrab');
  highlight(highlightBox && b && b.isConnected && visible(b) ? b : null);
}

/** DAB: the box takes the D-pad by itself on the first press after it appears (and only then). */
function autoGrab(): boolean {
  const b = document.querySelector<HTMLElement>('[data-navbox][data-navauto]');
  const token = b?.dataset.navauto || '';
  if (!b || !token || grabbed || token === autoTaken || !visible(b) || scope() !== document.body) return false;
  autoTaken = token;
  grab(b);
  return true;
}

/* ★ [data-navrect]: a big stop (the map's LIST drawer) is measured by a part of it (its first row) — measured whole, its
 *  centre lay so far from everything that the walk could miss it entirely in portrait (test-web-map-pad) */
function box(el: HTMLElement): Box {
  const part = el.dataset.navrect ? el.querySelector<HTMLElement>(el.dataset.navrect) : null;
  const r = (part && part.getClientRects().length ? part : el).getBoundingClientRect(); return { x: r.left, y: r.top, w: r.width, h: r.height };
}
/** ★★ A WIDE STOP IS STRAIGHT AHEAD OF WHATEVER IS ABOVE OR BELOW IT ([data-navwide] — the menu's category headers,
 *  2026-11-12). pickNext scores by centre-to-centre distance, so a full-width header's centre sat far to the side of the
 *  CENTRE key above it, and down skipped every header to land on a narrow key further down that happened to line up
 *  (found by test-web-menu-cats). For a move up or down, a wide stop is measured where it meets the column the highlight
 *  is in — and FROM a wide stop, anything under its span is straight ahead (or SAVE FOR ALL, a narrow key between two
 *  headers, was skipped both ways). Opt-in: nothing else on the page navigates differently. */
function navBox(el: HTMLElement, from: Box | null, dir: Dir, fromWide: boolean): Box {
  const b = box(el);
  if (!from || (dir !== 'up' && dir !== 'down')) return b;
  const c = from.x + from.w / 2;
  if (el.hasAttribute('data-navwide') && c >= b.x && c <= b.x + b.w) return { x: c - 1, y: b.y, w: 2, h: b.h };
  const bc = b.x + b.w / 2;
  if (fromWide && bc >= from.x && bc <= from.x + from.w) return { x: c - b.w / 2, y: b.y, w: b.w, h: b.h };
  return b;
}

let hlSeq = 0;   // ★ every highlight() — so back() can tell whether a hook placed one (padHighlight)
function highlight(el: HTMLElement | null) {
  hlSeq++;
  current?.classList.remove('gpFocus', 'gpAdjust');
  current = el;
  adjusting = false;
  if (el) { el.classList.add('gpFocus'); el.scrollIntoView({ block: 'nearest', inline: 'nearest' }); lastBox = box(el); }
}

/** ★ A list that redraws itself under the highlight (the ADS-B list, once a second) hands over the new copy of the
 *  highlighted row, so the highlight stays lit on it rather than on the detached old one. Only while the old one
 *  is gone — never a way to move the highlight. */
/** ★★ V12 the map's cards: a card opened with the pad or the keyboard takes the highlight onto its first control, and a
 *  card shut with BACK puts it back on its chip — only while a pad or keyboard drives (a hand never sees a ring). */
export function padHighlight(el: HTMLElement | null) {
  if (!driven || !el || !visible(el)) return;
  highlight(el);
}
export function padRehighlight(el: HTMLElement) {
  if (!current || current.isConnected) return;
  current = el;
  el.classList.add('gpFocus');
  lastBox = box(el);
}

/** ★★★ 11-30 A LIST IN PAGES ([data-navpage] — the map's LIST, mapChrome.ts): one page on (+1) or back (−1), the highlight
 *  onto the new page's first row. The list the highlight is in, else the one on screen. True = it moved a page. */
function pageList(d: 1 | -1, kb = false): boolean {
  const host = (current?.isConnected ? current.closest<HTMLElement>('[data-navpage]') : null)
    ?? [...document.querySelectorAll<HTMLElement>('[data-navpage]')].find(visible) ?? null;
  if (!host) return false;
  if (kb) {
    setDriven('keyboard'); mouseTravel = 0;   // ★ before the step: its highlight lands on the new page's first row
    // ★ …and real focus elsewhere does not linger behind it (onKey's rule: the next arrow would start from that control)
    const f = document.activeElement as HTMLElement | null;
    if (f && f !== document.body && !host.contains(f)) f.blur();
  }
  // ★ the LIST is one stop until ENTER takes it ([data-navbox]): a page step from outside takes it, so up / down then walk
  //   the new page's rows (the highlight lands on its first) and BACK lets go, as ever
  const box = host.closest<HTMLElement>('[data-navbox]');
  if (box && grabbed !== box && visible(box) && (kb || driven)) grab(box);
  const ev = new CustomEvent('vibe-page', { detail: d, cancelable: true });
  host.dispatchEvent(ev);
  return ev.defaultPrevented;
}

function move(dir: Dir) {
  // ★ The guide is a picture, not a form: left / right are its two tabs, up / down scroll it (a phone shows the list
  //   below the pad). Checked first — it is drawn over everything, a grabbed decoder box included.
  if (padGuideOpen()) {
    if (dir === 'left' || dir === 'right') setPadGuideLayout(guideTabStep(padGuideLayout(), dir === 'right' ? 1 : -1));
    else scrollPadGuide(dir === 'down' ? 1 : -1);
    return;
  }
  if (autoGrab()) return;
  const root = scope();
  if (adjusting && current && (dir === 'left' || dir === 'right')) { adjust(dir === 'right' ? 1 : -1); return; }
  // ★★★ 11-30 left / right on a ROW of a paged list (a full-width stop, nothing beside it): the page before / after
  if ((dir === 'left' || dir === 'right') && current?.isConnected && current.parentElement?.hasAttribute('data-navpage')
      && current.hasAttribute('data-key') && pageList(dir === 'right' ? 1 : -1)) return;
  const list = candidates(root);
  const cur = current && root.contains(current) && visible(current) ? current : null;
  // ★ Redrawn under the highlight (detached), or HIDDEN under it (the tune / zoom keys tucked away while a pad or keyboard drives —
  //   padTuck): carry on from where it stood, never back to the top of the page.
  const from = cur ? box(cur) : current && (!current.isConnected || root.contains(current)) ? lastBox : null;
  const fromWide = !!cur?.hasAttribute('data-navwide');
  // ★★ A ROW KEEPS LEFT / RIGHT ([data-navrow] — WEFAX's MARGIN · SLANT · AUTO · RAW, 2026-11-15): sideways from a key
  //    in a row goes to the next key IN THAT ROW while there is one, never up to a header key that happens to score
  //    nearer (SLANT's LEFT landed on SAVE). Off the row's end the whole page is the route again. Opt-in.
  const edge = listEdge(dir, cur, list);
  if (edge) { highlight(edge); return; }
  const row = cur && (dir === 'left' || dir === 'right') ? cur.closest<HTMLElement>('[data-navrow]') : null;
  const inRow = row ? list.filter((e) => row.contains(e)) : [];
  const j = row ? pickNext(from, inRow.map((e) => navBox(e, from, dir, fromWide)), dir) : -1;
  const i = j >= 0 ? list.indexOf(inRow[j]) : pickNext(from, list.map((e) => navBox(e, from, dir, fromWide)), dir);
  if (i >= 0) highlight(list[i]);
  else if (!from && list.length) highlight(list[0]);
  else if (root === grabbed && (dir === 'up' || dir === 'down')) {
    // Nothing further that way inside the box: scroll it (a text decoder, spots — "nothing to select, just scroll").
    const sc = root.querySelector<HTMLElement>('[data-navscroll]') ?? root;
    sc.scrollTop += dir === 'down' ? BOX_SCROLL : -BOX_SCROLL;
  }
}

function adjust(d: 1 | -1) {
  const el = current;
  const pa = el ? adjusters.get(el) : undefined;
  if (pa) { pa.step(d); return; }
  if (el instanceof HTMLInputElement && el.type === 'range') {
    d > 0 ? el.stepUp() : el.stepDown();
    el.dispatchEvent(new Event('input', { bubbles: true }));
    el.dispatchEvent(new Event('change', { bubbles: true }));
  } else if (el instanceof HTMLSelectElement) {
    const n = Math.max(0, Math.min(el.options.length - 1, el.selectedIndex + d));
    if (n !== el.selectedIndex) { el.selectedIndex = n; el.dispatchEvent(new Event('change', { bubbles: true })); }
  }
}

function enter() {
  if (padGuideOpen()) return;                     // nothing on it to press — the D-pad has the tabs
  if (autoGrab()) return;
  const root = scope();
  if (!current || !root.contains(current) || !visible(current)) { move('down'); return; }
  const el = current;
  if (el !== grabbed && el.matches(NAVBOX)) { grab(el); return; }
  const pa = adjusters.get(el);
  if (pa) {
    adjusting = !adjusting;
    if (adjusting) pa.begin?.();
    el.classList.toggle('gpAdjust', adjusting);
    return;
  }
  if ((el instanceof HTMLInputElement && el.type === 'range') || el instanceof HTMLSelectElement) {
    adjusting = !adjusting;
    el.classList.toggle('gpAdjust', adjusting);
    return;
  }
  // ★★ A TEXT BOX: the controller keyboard (padKeyboard.ts) — never el.focus(), which on a phone pops up a keyboard
  //    the pad cannot drive, and on a handheld kiosk gives the cursor to a box nothing can type into.
  //    ★ V12: the KEYBOARD drives this highlight too (onKey) — Enter from a real keyboard types in place, never the
  //    on-screen one (src/utils/inputSource.ts: keyboard → in place, pad → the controller keyboard).
  if (isTextField(el) && inputSource.get() !== 'pad') { el.focus(); return; }
  if (isTextField(el)) { openPadKeyboard(el); suppressHeld(); return; }
  el.click();
}

/* ★★ V12 R36S (handheldMap.ts, "SET FROM MAP"): A LAYER THAT TAKES THE WHOLE PAD. A full-screen map has no
 *  highlight to move — the D-pad and left stick pan it, the shoulders zoom, enter / back pick or cancel. While a capture
 *  is set every press goes to it (as the controller keyboard's do, kbPoll) and nothing underneath tunes, zooms, moves its
 *  highlight or opens the guide; the keyboard's arrows, Enter, Escape, + / − and Page Up / Down go to it too. Setting
 *  and clearing it both ignore the buttons that are down at that moment (suppressHeld) — the A that opened it must not
 *  also pick, and the B that closed it must not also close the menu underneath. */
export type PadCaptureAction = 'up' | 'down' | 'left' | 'right' | 'enter' | 'back' | 'zoomIn' | 'zoomOut';
export interface PadCapture {
  act(a: PadCaptureAction): void;
  /** Every pad frame: the left and right sticks (−1…1, y down). */
  sticks?(lx: number, ly: number, rx: number, ry: number): void;
}
let capture: PadCapture | null = null;
/** Hand every press to `c` until the returned function is called. */
export function setPadCapture(c: PadCapture): () => void {
  capture = c;
  suppressHeld();
  return () => { if (capture === c) { capture = null; suppressHeld(); } };
}
const CAPTURED: ReadonlySet<string> = new Set(['up', 'down', 'left', 'right', 'enter', 'back', 'zoomIn', 'zoomOut']);

/** The pad while a capture has it: standard layout, the same enter / back as everywhere for this layout. */
function capPoll(gp: Gamepad, prof: string, id: string, btn: (i: number) => boolean) {
  const c = capture!;
  press(id + 'cup', btn(B_UP), () => c.act('up'));
  press(id + 'cdown', btn(B_DOWN), () => c.act('down'));
  press(id + 'cleft', btn(B_LEFT), () => c.act('left'));
  press(id + 'cright', btn(B_RIGHT), () => c.act('right'));
  // ★ L2 / R2 zoom in either layout; the shoulders zoom where they are not enter / back (two sticks); a stickless pad
  //   keeps its own zoom buttons (top in, bottom out).
  press(id + 'czout2', btn(6), () => c.act('zoomOut'));
  press(id + 'czin2', btn(7), () => c.act('zoomIn'));
  if (prof === 'buttons') {
    press(id + 'center', btn(B_R1), () => c.act('enter'), false);
    press(id + 'cback', btn(B_L1), () => c.act('back'), false);
    press(id + 'czin', btn(B_NORTH), () => c.act('zoomIn'));
    press(id + 'czout', btn(B_SOUTH), () => c.act('zoomOut'));
  } else {
    press(id + 'center', btn(B_SOUTH), () => c.act('enter'), false);
    press(id + 'cback', btn(B_EAST), () => c.act('back'), false);
    press(id + 'czout', btn(B_L1), () => c.act('zoomOut'));
    press(id + 'czin', btn(B_R1), () => c.act('zoomIn'));
  }
  // ★ The capture may have been cleared by a press above (enter / back closed it): no sticks for a layer that is gone.
  if (capture === c) c.sticks?.(gp.axes[0] ?? 0, gp.axes[1] ?? 0, gp.axes[2] ?? 0, gp.axes[3] ?? 0);
}

// ★ Closers for whatever is up that is not a .open panel — newest last. See the header.
const backStack: (() => void | HTMLElement | undefined)[] = [];

/** Register `close` as what back does while this menu/overlay is up. Call the returned function when it closes
 *  (by any route) so a later back does not close it twice.
 *  ★ `close` may return the control the highlight should land on afterwards (a folded menu category returns its
 *    header — menuCats.ts); otherwise the highlight is cleared, as before. */
export function pushBack(close: () => void | HTMLElement | undefined): () => void {
  backStack.push(close);
  return () => { const i = backStack.lastIndexOf(close); if (i >= 0) backStack.splice(i, 1); };
}

function back() {
  if (padGuideOpen()) { hooks?.back(); return; }   // closes the guide first, whatever is grabbed underneath
  if (adjusting && current) { adjusting = false; current.classList.remove('gpAdjust'); return; }
  // ★ LAYERS IN ORDER: what opened AFTER the box took the D-pad (a header key's menu) closes first; then the box lets
  //   go; only then what was already up before it (the first-visit tour, which stays on screen while you use the radio).
  // ★★★ beta92 A LIST INSIDE THE BOX ([data-navlist] — the spots list): back from ANY row goes to the box's header keys in
  //    ONE press, however deep in a list of hundreds; back again lets go of the box (Stuart, 2026-11-23).
  if (grabbed && backStack.length <= grabDepth && listBack()) return;
  if (grabbed && backStack.length <= grabDepth) { release(); return; }
  const top = backStack.pop();
  if (top) { const to = top(); highlight(to instanceof HTMLElement && visible(to) ? to : null); return; }
  if (grabbed) { release(); return; }
  // ★ the hook may have put the highlight somewhere new (the map: a shut card's chip, padHighlight) — keep it then
  const seq = hlSeq;
  if (hooks?.back() && (hlSeq === seq || !current || !current.isConnected || !visible(current))) highlight(null);
}

/** [data-navlist]: the highlight is on one of its rows → onto the first key of the header its value names. */
function listBack(): boolean {
  const list = current?.closest<HTMLElement>('[data-navlist]');
  if (!grabbed || !list || !grabbed.contains(list)) return false;
  const head = list.dataset.navlist ? grabbed.querySelector<HTMLElement>(list.dataset.navlist) : null;
  const key = head ? candidates(grabbed).find((el) => head.contains(el)) : undefined;
  if (!key) return false;
  highlight(key);
  return true;
}
/** [data-navlist]: up from its FIRST row is the header (never a key that merely scores nearer, never a wrap); down from
 *  the header is its TOP row (the newest spot), wherever the list was scrolled to — never a row left deep in it. */
function listEdge(dir: Dir, cur: HTMLElement | null, list: HTMLElement[]): HTMLElement | null {
  if ((dir !== 'up' && dir !== 'down') || !cur || !grabbed) return null;
  for (const box of grabbed.querySelectorAll<HTMLElement>('[data-navlist]')) {
    const head = box.dataset.navlist ? grabbed.querySelector<HTMLElement>(box.dataset.navlist) : null;
    const first = list.find((el) => box.contains(el));
    if (!head || !first) continue;
    if (dir === 'up' && cur === first) return list.find((el) => head.contains(el)) || null;
    if (dir === 'down' && head.contains(cur)) return first;
  }
  return null;
}

/** ★★ beta98 CONTROLLERS (controllers.ts): learnt rules on a pad's buttons / axes or a key OVERRIDE this scheme for that
 *  device only — and while the learn wizard listens, nothing here acts at all. */
export interface PadExtension {
  frame(id: string, down: boolean[], axes: readonly number[], now: number): { all: boolean; owned: Set<number>; axes: Set<number> };
  key(e: KeyboardEvent): boolean;
}
let padExt: PadExtension | null = null;
export function setPadExtension(x: PadExtension | null) { padExt = x; }
/** The D-pad / enter / back actions for a controller rule (a MIDI button bound to "Highlight up"). */
export function padAct(a: KeyAction) { act(a); }
/** A MIDI / HID controller is driving: the same "driven" state a pad sets (the tune and zoom keys tuck away). */
export function noteControllerDrive() { setDriven('pad'); mouseTravel = 0; }
/** A hand again (the controls the controller hid were brought back by a touch that the controller layer swallowed). */
export function noteHandInput() { setDriven(null); }

/** One action, from whichever device. */
/** ★★ 12-11 Shift held with , . (< >) on the keyboard = FINE steps (koosjooste / Stuart) — set by onKey for the one act. */
let kbFine = false;
function act(a: KeyAction) {
  const d = keyDir(a);
  if (d) { move(d); return; }
  switch (a) {
    case 'enter': enter(); break;
    case 'back': back(); break;
    case 'tuneDown': hooks?.tune(-1, kbFine); break;
    case 'tuneUp': hooks?.tune(1, kbFine); break;
    case 'zoomOut': hooks?.zoom(-1); break;
    case 'zoomIn': hooks?.zoom(1); break;
  }
}

/** Somebody is typing here: a text box, a drop-down or slider holding real focus, or editable text. */
function typingIn(t: EventTarget | null): t is HTMLElement {
  if (!(t instanceof HTMLElement)) return false;
  if (t.isContentEditable || t instanceof HTMLTextAreaElement || t instanceof HTMLSelectElement) return true;
  return t instanceof HTMLInputElement && !['button', 'submit', 'reset', 'checkbox', 'radio', 'image'].includes(t.type);
}

function onKey(e: KeyboardEvent) {
  // ★★ beta98: a learnt key (or the learn wizard listening) is the controller layer's, not this scheme's
  if (padExt?.key(e)) { e.preventDefault(); setDriven('keyboard'); mouseTravel = 0; return; }
  if (capture) {
    if (e.ctrlKey || e.metaKey || e.altKey) return;
    const a = e.key === 'PageUp' ? 'zoomIn' : e.key === 'PageDown' ? 'zoomOut' : keyAction(e.key, { ctrl: false, meta: false, alt: false });
    if (!a || !CAPTURED.has(a)) return;
    e.preventDefault();
    if (e.repeat && (a === 'enter' || a === 'back')) return;
    setDriven('keyboard'); mouseTravel = 0;
    capture.act(a as PadCaptureAction);
    return;
  }
  // ★★★ 11-30 PageUp / PageDown page the map's LIST (a list in pages on screen); elsewhere they are the browser's
  if ((e.key === 'PageUp' || e.key === 'PageDown') && !e.ctrlKey && !e.metaKey && !e.altKey && !typingIn(e.target) && !padKbOpen()) {
    if (pageList(e.key === 'PageDown' ? 1 : -1, true)) { e.preventDefault(); return; }
  }
  // ★★ V12 VFO A/B — the one extra key: V swaps A↔B. Never while typing, never with a modifier, never repeated.
  if ((e.key === 'v' || e.key === 'V') && !e.ctrlKey && !e.metaKey && !e.altKey && !e.repeat && !typingIn(e.target) && !padKbOpen()) {
    hooks?.swapVfo?.();
    setDriven('keyboard'); mouseTravel = 0;
    return;
  }
  // ★★ DIRECT NUMBER ENTRY (Stuart, 2026-11-07): a DIGIT — top row or number pad — opens the frequency box with that
  //    digit in it. Never a full stop (it is tune up: MW in MHz is 0 then .648), never while typing, never repeated.
  if (keyDigit(e.key, { ctrl: e.ctrlKey, meta: e.metaKey, alt: e.altKey }) && !e.repeat && !typingIn(e.target) && !padKbOpen() && hooks?.typeFreq) {
    e.preventDefault();
    setDriven('keyboard'); mouseTravel = 0;
    hooks.typeFreq(e.key);
    return;
  }
  /* ★★ 12-11 Shift + the COMMA / FULL STOP KEY is the fine step on EVERY layout (Stuart: "is < always above , and > above
   *  . ?" — no: on German, Nordic, Spanish and French keyboards Shift gives ; : or ? there, and < > live on their own key).
   *  So with Shift held the physical key (e.code) decides, not the character it prints. */
  const shiftTune = e.shiftKey && !e.ctrlKey && !e.metaKey && !e.altKey
    ? (e.code === 'Comma' ? 'tuneDown' : e.code === 'Period' ? 'tuneUp' : null) : null;
  const a = shiftTune ?? keyAction(e.key, { ctrl: e.ctrlKey, meta: e.metaKey, alt: e.altKey });
  if (!a) return;
  const t = e.target;
  // ★★ TYPING IS NEVER HIJACKED: W, A, S, D, comma, full stop, minus and Backspace are characters somebody needs.
  //    Escape is the one exception — it LEAVES THE FIELD (one layer, like every back); the arrows then move round the
  //    panel the field is in (the frequency card's units, the search results) and a second Escape closes it. The app
  //    does the same.
  if (typingIn(t)) {
    if (e.key === 'Escape') t.blur();
    return;
  }
  // ★ Browser key repeat already repeats a held key at the system's rate — no second repeat of our own on top.
  if (e.repeat && !keyRepeats(a)) return;
  const focused = t instanceof HTMLElement && t !== document.body && t.matches(FOCUSABLE) ? t : null;
  // ★ A control holding real focus (reached with Tab) keeps the browser's own Enter — Tab users and screen readers
  //   press what they are on, and a control with its own Enter handler (the frequency box) is never pressed twice.
  if (a === 'enter' && focused) return;
  // ★ Arrows start from it, so Tab and the arrows share one place on the page…
  if (keyDir(a) && focused && focused !== current && visible(focused)) highlight(focused);
  e.preventDefault();
  setDriven('keyboard'); mouseTravel = 0;
  kbFine = e.shiftKey && (a === 'tuneDown' || a === 'tuneUp');
  try { act(a); } finally { kbFine = false; }
  // ★ …and once the highlight has moved on, focus does not linger behind it (a button keeps focus after a click), or
  //   the next Enter would press the old control instead of the highlighted one.
  if (keyDir(a) && focused && focused !== current) focused.blur();
}

/** Press, hold-to-repeat: fires on the press, then after a pause, then steadily while held. */
function press(action: string, down: boolean, fire: () => void, repeat = true) {
  const now = performance.now();
  if (!down) { held.delete(action); return; }
  const next = held.get(action);
  // ★ Recorded BEFORE it fires: a press that opens or closes the controller keyboard clears every hold (suppressHeld),
  //   and must not be written back afterwards as a hold that never ends.
  if (next === undefined) { held.set(action, repeat ? now + REPEAT_DELAY : Infinity); fire(); return; }
  if (now >= next) { held.set(action, now + REPEAT_EVERY); fire(); }
}

/** The choice: ?pad= for this session, else what START last chose on this device, else decided from the pad. */
let chosen: string | null = (() => {
  try { const u = new URLSearchParams(location.search).get('pad'); if (u) return u; } catch { /* no URL */ }
  try { return localStorage.getItem(PROFILE_KEY); } catch { return null; }
})();
function forcedProfile(): string | null { return chosen; }

/** The layout in use now — what the guide opens on: the first connected pad's, else what START chose, else sticks. */
export function activePadLayout(): PadLayout {
  const gp = navigator.getGamepads ? [...navigator.getGamepads()].find(Boolean) : null;
  return gp ? padProfile(gp.axes.length, chosen) : chosen === 'buttons' ? 'buttons' : 'sticks';
}

function toggleProfile(axes: number) {
  chosen = padProfile(axes, chosen) === 'sticks' ? 'buttons' : 'sticks';
  try { localStorage.setItem(PROFILE_KEY, chosen); } catch { /* private window: this session only */ }
  setPadGuideLayout(chosen as PadLayout);         // the guide, if open, follows the switch
  toast((chosen === 'sticks' ? 'Controls: two sticks — turn the left stick to tune, the right to zoom'
                             : 'Controls: buttons by position — face buttons tune and zoom, R enter, L back')
        + ' · hold START to switch back');
}

function toast(text: string) {
  document.getElementById('gpToast')?.remove();
  const t = document.createElement('div');
  t.id = 'gpToast';
  t.textContent = text;
  t.style.cssText = 'position:fixed;left:50%;bottom:24px;transform:translateX(-50%);z-index:9600;max-width:90vw;' +
    'background:var(--ov-warn,rgba(40,10,0,0.94));color:#ffb833;border:1px solid rgba(255,120,0,0.6);border-radius:8px;' +
    'padding:8px 14px;font:13px ui-monospace,monospace;text-align:center;pointer-events:none';
  document.body.appendChild(t);
  setTimeout(() => t.remove(), 2600);
}

function poll() {
  if (!running) return;
  const pads = navigator.getGamepads ? [...navigator.getGamepads()].filter(Boolean) as Gamepad[] : [];
  if (!pads.length) { running = false; highlight(null); if (driven === 'pad' && !padFirst) setDriven(null); return; }
  padKbCheckField();
  for (const gp of pads) {
    const prof = padProfile(gp.axes.length, forcedProfile());
    const id = `${gp.index}:`;
    const down = gp.buttons.map((b) => !!b?.pressed);
    const was = lastButtons.get(gp.index) ?? [];
    lastButtons.set(gp.index, down);
    const rising = down.map((d, i) => d && !was[i]);
    const sticks = [Math.hypot(gp.axes[0] ?? 0, gp.axes[1] ?? 0) > STICK_USE, Math.hypot(gp.axes[2] ?? 0, gp.axes[3] ?? 0) > STICK_USE];
    const sWas = lastSticks.get(gp.index) ?? [false, false];
    lastSticks.set(gp.index, sticks);
    if (rising.some(Boolean) || sticks.some((v, i) => v && !sWas[i])) { notePadInput(); setDriven('pad'); mouseTravel = 0; }
    if (rising.some(Boolean)) { try { hooks?.activate?.(); } catch { /* never blocks the press */ } }
    // ★★ beta98 CONTROLLERS: learnt buttons / axes are the controller layer's; while it learns, nothing below acts
    let ext: ReturnType<PadExtension['frame']> | null = null;
    try { ext = padExt?.frame(gp.id, down, gp.axes, performance.now()) ?? null; } catch { ext = null; }
    if (ext?.all) continue;
    // ★★ A PAD PRESS WHILE A TEXT BOX HAS THE CURSOR (kbHandover: system / in place + pad).
    if (rising.some(Boolean) && padWhileTyping(rising[prof === 'buttons' ? B_L1 : B_EAST])) suppressHeld();
    const btn = (i: number) => {
      if (ext?.owned.has(i)) return false;
      const k = id + i;
      if (suppressed.has(k)) { if (!down[i]) suppressed.delete(k); return false; }
      return down[i];
    };
    if (padKbOpen()) { kbPoll(gp, prof, id, btn); continue; }
    if (capture) { capPoll(gp, prof, id, btn); continue; }
    // HOLD to switch: fires once when START has been down SWITCH_HOLD_MS, never on a tap.
    if (btn(B_START)) {
      const since = held.get(id + 'start');
      if (since === undefined) held.set(id + 'start', performance.now());
      else if (since > 0 && performance.now() - since >= SWITCH_HOLD_MS) {
        toggleProfile(gp.axes.length); held.set(id + 'start', -1);   // -1: done until released
      }
    } else {
      // ★★ V12: a TAP of START (released before the hold switched anything) swaps VFO A/B.
      const since = held.get(id + 'start');
      if (since !== undefined && since > 0 && performance.now() - since < SWITCH_HOLD_MS) hooks?.swapVfo?.();
      held.delete(id + 'start');
    }
    press(id + 'select', btn(B_SELECT), () => (hooks?.fine ? hooks.fine() : hooks?.guide()), false);   // ★★ 12-11 SELECT = FINE (Stuart: the guide is in MENU, reached with the D-pad)
    press(id + 'up', btn(B_UP), () => move('up'));
    press(id + 'down', btn(B_DOWN), () => move('down'));
    press(id + 'left', btn(B_LEFT), () => move('left'));
    press(id + 'right', btn(B_RIGHT), () => move('right'));
    if (prof === 'buttons') {
      press(id + 'enter', btn(B_R1), () => act('enter'), false);
      press(id + 'back', btn(B_L1), () => act('back'), false);
      press(id + 'zin', btn(B_NORTH), () => act('zoomIn'));
      press(id + 'zout', btn(B_SOUTH), () => act('zoomOut'));
      press(id + 'tdn', btn(B_WEST), () => act('tuneDown'));
      press(id + 'tup', btn(B_EAST), () => act('tuneUp'));
    } else {
      press(id + 'enter', btn(B_SOUTH), () => act('enter'), false);
      press(id + 'back', btn(B_EAST), () => act('back'), false);
      press(id + 'swapab', btn(B_NORTH), () => hooks?.swapVfo?.(), false);   // ★★ V12 VFO A/B — △
      // ★★★ 11-30 the shoulders page a paged list (the map's LIST) — free in this layout (the buttons layout's are enter / back)
      press(id + 'pgprev', btn(B_L1), () => { pageList(-1); });
      press(id + 'pgnext', btn(B_R1), () => { pageList(1); });
      // ★ With the time, so the jog's rate follows the stick's speed — slow to land, fast to cross (gamepadNav Jog).
      const now = performance.now();
      // ★ an axis learnt in the Controllers card is that rule's, not the stick-rotate jog's
      const ax = ext?.axes;
      const t = ax && (ax.has(0) || ax.has(1)) ? 0 : tuneJog.feed(gp.axes[0] ?? 0, gp.axes[1] ?? 0, now);
      if (!tuneJog.held) tuneFine.reset();
      const fine = t !== 0 && tuneFine.feed(tuneJog.rate, stickFine);   // ★★ 12-11 a slow turn = fine steps
      for (let k = 0; k < Math.abs(t); k++) hooks?.tune(t > 0 ? 1 : -1, fine);
      const z = ax && (ax.has(2) || ax.has(3)) ? 0 : zoomJog.feed(gp.axes[2] ?? 0, gp.axes[3] ?? 0, now);
      for (let k = 0; k < Math.abs(z); k++) hooks?.zoom(z > 0 ? 1 : -1);
    }
  }
  requestAnimationFrame(poll);
}

/** A pad press while a text box has the cursor. Back lets go of the box (the highlight stays on it); any other press in
 *  a box somebody was typing in hands it to the controller keyboard with the text and caret; a box that took the cursor
 *  by itself (autofocus) is only let go, and the press then does what it always does. True = the press is used up. */
function padWhileTyping(isBack: boolean): boolean {
  const el = document.activeElement;
  if (!isTextField(el) || padKbOpen()) return false;
  if (isBack) { el.blur(); highlight(el); return true; }
  if (fieldEdited(el)) {
    let caret: number | undefined;
    try { caret = el.selectionStart ?? undefined; } catch { /* no caret on this type */ }
    highlight(el);
    openPadKeyboard(el, caret);
    return true;
  }
  el.blur();
  highlight(el);
  return false;
}

/** The pad while the controller keyboard is open: every button goes to it, nothing reaches tuning, zoom or panels. */
function kbPoll(gp: Gamepad, prof: string, id: string, btn: (i: number) => boolean) {
  // START: a TAP submits (released before the hold time); a HOLD is ignored while open — switching the controls
  // mid-word would change what every button means.
  if (btn(B_START)) { if (!held.has(id + 'kbstart')) held.set(id + 'kbstart', performance.now()); }
  else {
    const t = held.get(id + 'kbstart');
    held.delete(id + 'kbstart');
    if (t !== undefined && performance.now() - t < SWITCH_HOLD_MS) { padKbSubmit(); return; }
  }
  press(id + 'kbup', btn(B_UP), () => padKbMove('up'));
  press(id + 'kbdown', btn(B_DOWN), () => padKbMove('down'));
  press(id + 'kbleft', btn(B_LEFT), () => padKbMove('left'));
  press(id + 'kbright', btn(B_RIGHT), () => padKbMove('right'));
  const now = performance.now();
  if (prof === 'buttons') {
    press(id + 'kbpress', btn(B_R1), padKbPress, false);
    press(id + 'kbback', btn(B_L1), padKbBack, false);
    press(id + 'kbcl', btn(B_WEST), () => padKbEdit('left'));      // the tune buttons move the caret
    press(id + 'kbcr', btn(B_EAST), () => padKbEdit('right'));
  } else {
    const numeric = padKbLayout() === 'numeric';
    press(id + 'kbpress', btn(B_SOUTH), padKbPress, false);
    press(id + 'kbback', btn(B_EAST), padKbBack, false);
    press(id + 'kbbs', btn(B_WEST), () => padKbEdit('bs'));
    press(id + 'kbsp', btn(B_NORTH), () => padKbEdit('space'));
    press(id + 'kbl1', btn(B_L1), () => padKbEdit(numeric ? 'unit' : 'shift'), false);
    press(id + 'kbr1', btn(B_R1), () => padKbEdit(numeric ? 'unit' : 'symbols'), false);
    // The left stick turned (the tune action) moves the caret; the right stick (zoom) does nothing here.
    const t = tuneJog.feed(gp.axes[0] ?? 0, gp.axes[1] ?? 0, now);
    for (let k = 0; k < Math.abs(t); k++) padKbEdit(t > 0 ? 'right' : 'left');
    zoomJog.feed(gp.axes[2] ?? 0, gp.axes[3] ?? 0, now);
  }
}

/** The pad AND the keyboard. */
export function initGamepad(h: GamepadHooks): void {
  hooks = h;
  window.addEventListener('keydown', onKey);
  // When the keyboard closes by ↵ or Back, the highlight goes back to the box it was typing into.
  onPadKbClose((el, why) => { suppressHeld(); if (why !== 'handover' && el.isConnected && visible(el)) highlight(el); });
  // ★ A box that takes the cursor BY ITSELF while the pad is driving (a panel that focuses its field on opening): let
  //   go of it and highlight it instead — enter on it opens the controller keyboard. Otherwise a phone would pop up
  //   its own keyboard, and a kiosk would leave the cursor in a box nothing can type into.
  document.addEventListener('focusin', (e) => {
    if (!isTextField(e.target) || padKbOpen() || inputSource.get() !== 'pad') return;
    const el = e.target as HTMLElement;
    el.blur();
    if (running) highlight(el);
  });
  // ★ A pad-first device (see padFirst): the pad IS the input from the start, for the controller keyboard too.
  if (padFirst) inputSource.set('pad');
  const start = () => { if (!running) { running = true; requestAnimationFrame(poll); } };
  window.addEventListener('gamepadconnected', start);
  // ★ The last pad unplugged: in use no longer (poll() notices too, but only while it runs).
  window.addEventListener('gamepaddisconnected', () => {
    if (driven === 'pad' && !padFirst && !(navigator.getGamepads && [...navigator.getGamepads()].some(Boolean))) setDriven(null);
  });
  // ★ A hand: padKeyboard.ts sets 'touch' on every pointerdown (a tap, a click, a trackpad tap) …
  inputSource.subscribe((src) => { if (src === 'touch') setDriven(null); });
  // … a wheel or trackpad scroll, and a mouse that has really travelled (never the browser's synthetic move).
  window.addEventListener('wheel', () => { if (driven) setDriven(null); }, { passive: true, capture: true });
  window.addEventListener('pointermove', (e) => {
    if (!driven || e.pointerType !== 'mouse') return;
    mouseTravel += Math.abs(e.movementX || 0) + Math.abs(e.movementY || 0);
    if (mouseTravel >= MOUSE_TRAVEL) { mouseTravel = 0; setDriven(null); }
  }, { passive: true, capture: true });
  // ★ A pad already connected before the page loaded announces itself only on its first press — poll once to see.
  if (navigator.getGamepads && [...navigator.getGamepads()].some(Boolean)) start();
}
