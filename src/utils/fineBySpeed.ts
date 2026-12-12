/**
 * ★★ FINE TUNING — the rules shared by the web page and the app (PURE; tested by scripts/test_fine_by_speed.ts, and
 * test_controllers / test_pad_actions). Fine = a TENTH of the step on the fine grid — the FINE key's step (web main.ts
 * fineNudge, app SDRScreen onVfoStep's fine path).
 *
 *  ★★ 12-12 NOTHING IS FINE BY SPEED ANY MORE (Stuart, iPhone 633: "I keep triggering fine tuning by accident … make it a
 *  TOGGLE on the drum, maybe a DOUBLE TAP … the difference between a user simply tuning normally and wanting to fine tune
 *  is too slim"). The SLOW DRUM / SLOW STICK / SLOW WHEEL = FINE settings went with it (old saved values are ignored).
 *  ONE FINE state per screen (FineLatch), driven by:
 *    • a DOUBLE TAP on the tune drum — on while the thumb is on the drum, off DRUM_FINE_LIFT_MS after it lifts (a re-touch
 *      keeps it); a sustained fast spin, another double tap, a new step or a jump of the dial end it (DrumFine / DrumTouch)
 *    • the FINE key — on until FINE_KEY_MS pass with no fine press
 *    • SELECT on a game controller — a toggle
 *    • a learnt MIDI FINE button (vfo:fine) — TOGGLE (press on, press off) or HOLD (fine while held); the mapped tuning
 *      wheel then steps fine
 */

/** ★ The finger's speed on the drum, smoothed over ~TAU ms of movement (an EMA weighted by time, so the sparse events of
 *  a creeping finger and the dense ones of a drag both settle on the true speed). Reset when the finger lands. */
/** The finger's smoothing time, ms. */
export const FINGER_TAU_MS = 150;
export class FingerSpeed {
  speed = 0;
  private started = false;
  reset() { this.speed = 0; this.started = false; }
  /** dx px moved over dtMs since the previous event. */
  feed(dx: number, dtMs: number): number {
    const dt = Math.max(1, dtMs);
    const inst = Math.abs(dx) * 1000 / dt;
    // A touch's first movement starts from rest — a brisk drag reaches speed within a detent or two
    const a = 1 - Math.exp(-dt / FINGER_TAU_MS);
    this.speed = this.started ? this.speed + (inst - this.speed) * a : inst * a;
    this.started = true;
    return this.speed;
  }
}

/** ★★ 12-11 THE FINE DETENT (Stuart, build 625: "the click is still the same distance away so hold the dial and you get
 *  at most one fine tune click … leaning the thumb is enough to trigger it"). Fine mode used to step a tenth of the step
 *  per NORMAL detent of travel (22 dp) — one thumb's reach gave one fine click. A fine click is now FINE_DETENT_PX of
 *  travel: a lean of the thumb is a click, and ~10 clicks (one whole step) are one comfortable slow drag (~40 dp).
 *  ★ A STILL THUMB NEVER TICKS: the finger's position goes through a BACKLASH of ±FINE_JITTER_PX first (it moves only
 *  when the finger leaves that band), so a held thumb's ±1 dp of touch jitter never reaches the detent — not even when
 *  it rests right at a detent's edge. Reversing costs the backlash once (2 × 1.25 dp). The detents are a fixed grid
 *  (a click at each line, both ways): nothing is lost. */
export const FINE_DETENT_PX = 22;  // 12-12 4 → 22 (= LSV_PX_STEP, the normal detent): fine is a deliberate double-tap toggle now, so it needs no close clicks — 4 dp was twitchy and easy to overshoot (Stuart, 634)
/** ★★ 12-12 FINE ON THE DRUM ENDS on a SUSTAINED fast spin ("if you start going hell for leather on the drum it switches
 *  back to normal"): faster than FINE_EXIT_DPS continuously for FINE_EXIT_MS in ONE direction (a reversal restarts the run;
 *  a nudge back onto a signal never counts). Fine-tuning at 200 dp/s would be 50 clicks a second — nobody does. */
export const FINE_EXIT_DPS = 200;
export const FINE_EXIT_MS = 180;
/** ★★ 12-12 a DOUBLE TAP on the tune drum: two touches, each lifted within DRUM_TAP_MAX_MS and never more than
 *  DRUM_TAP_MAX_PX from where it landed, the second landing within DRUM_DOUBLE_TAP_MS of the first's lift. */
export const DRUM_TAP_MAX_PX = 6;
export const DRUM_TAP_MAX_MS = 250;
export const DRUM_DOUBLE_TAP_MS = 300;
/** ★★ 12-12 the FINE key's own time: a key press keeps FINE on this long after the last fine press (as on the web). */
export const FINE_KEY_MS = 5000;
/** ★★ 12-12 FINE from the drum ends this long after the thumb LIFTS (Stuart: "I often find myself resting my thumb on the
 *  drum if I am exploring and only want to dwell for a short time on a signal" — so never while it is on the drum); a
 *  re-touch inside it keeps FINE on. */
export const DRUM_FINE_LIFT_MS = 3000;

/**
 * ★★ 12-12 THE ONE FINE STATE of a screen (Stuart: the FINE key, the drum's double tap, a MIDI FINE button and the pad's
 * SELECT all drive it). `until` = when it ends (0 off, Infinity = until told). The screen runs one timer from it.
 *   key()        the FINE key: on for FINE_KEY_MS, or off
 *   keep()       a fine step from the keys: FINE_KEY_MS more, never shorter than it already has
 *   latch(on)    a MIDI FINE button (toggle, or held: on at the press, off at the release) / the pad's SELECT: on until
 *                told, or off
 *   drumOn()     the drum's double tap turned it on: the drum now owns it (the thumb is up: DRUM_FINE_LIFT_MS)
 *   touchDown()  a thumb on the drum: a drum-owned or timed FINE stays on while it is there (a latched one is left alone)
 *   lift()       the thumb up: a drum-owned FINE ends DRUM_FINE_LIFT_MS later, unless the drum is touched again
 *   off()        every other way out: a double tap, a fast spin, a new step, a jump of the dial
 */
export class FineLatch {
  until = 0;
  private drumOwns = false;
  on(now: number): boolean { return now < this.until; }
  key(now: number) { if (this.on(now)) this.off(); else { this.until = now + FINE_KEY_MS; this.drumOwns = false; } }
  keep(now: number) { if (this.on(now) && this.until < now + FINE_KEY_MS) this.until = now + FINE_KEY_MS; }
  latch(on: boolean) { this.until = on ? Infinity : 0; this.drumOwns = false; }
  drumOn(now: number) { this.until = now + DRUM_FINE_LIFT_MS; this.drumOwns = true; }
  touchDown(now: number) {
    if (!this.on(now)) return;
    if (this.drumOwns || Number.isFinite(this.until)) { this.drumOwns = true; this.until = Infinity; }
  }
  lift(now: number) { if (this.on(now) && this.drumOwns) this.until = now + DRUM_FINE_LIFT_MS; }
  off() { this.until = 0; this.drumOwns = false; }
}
export const FINE_JITTER_PX = 1.25;
export class FineDetent {
  private raw = 0;      // the finger's position since the detent began, dp
  private pos = 0;      // after the backlash
  private notch = 0;    // the detent the drum sits in (the grid is fixed: a click each FINE_DETENT_PX)
  reset() { this.raw = 0; this.pos = 0; this.notch = 0; }
  /** @returns whole fine clicks (signed) for this movement. */
  feed(px: number): number {
    if (!Number.isFinite(px)) return 0;
    this.raw += px;
    if (this.raw > this.pos + FINE_JITTER_PX) this.pos = this.raw - FINE_JITTER_PX;
    else if (this.raw < this.pos - FINE_JITTER_PX) this.pos = this.raw + FINE_JITTER_PX;
    // ★ A FIXED GRID, the touch-down in the middle of a notch (iOS 631, an over-tune back): a reversal clicks back at the
    //   line it just crossed, as a real detented knob does — not a whole detent past a part-travelled remainder.
    const notch = Math.floor(this.pos / FINE_DETENT_PX + 0.5);
    const n = notch - this.notch;
    this.notch = notch;
    return n;
  }
}

/** The finger as DrumWheel reports it: smoothed speed dp/s, a number per touch, ms since it touched down. */
export interface DrumFingerIn { pxS: number; touch: number; heldMs?: number }

/** ★★ 12-12 THE DRUM's FINE, per batch of drag (DrumWheel → SDRScreen / TunerScreen onVfoDelta). `latched` = FINE is on
 *  (the screen's one state, shared with the FINE key). Fine: FINE_DETENT_PX clicks (a fixed grid, touch-down mid-notch,
 *  through the jitter backlash). A coast or a hardware wheel (no finger) is never fine. `exit` = a SUSTAINED fast spin
 *  (FINE_EXIT_DPS for FINE_EXIT_MS one way) — the caller turns FINE off, and this batch on tunes at the step. `switched` =
 *  the size changed — the caller drops its part-step so the change never lands as a jump. */
export class DrumFine {
  private detent = new FineDetent();
  private touch = -1;
  private last = false;
  private fastSince: number | null = null;   // heldMs when the current run of fast, same-way movement began
  private fastDir = 0;
  step(px: number, finger: DrumFingerIn | undefined, latched: boolean): { fine: boolean; switched: boolean; clicks: number; exit: boolean } {
    if (finger && finger.touch !== this.touch) {
      this.touch = finger.touch; this.detent.reset(); this.fastSince = null; this.fastDir = 0;
    }
    let fine = latched && !!finger, exit = false;
    if (fine && finger && this.fastRun(finger, px)) { fine = false; exit = true; }
    const switched = fine !== this.last;
    if (switched) this.detent.reset();
    this.last = fine;
    return { fine, switched, clicks: fine ? this.detent.feed(px) : 0, exit };
  }
  /** true when the finger has spun fast one way for FINE_EXIT_MS. A reversal restarts the run; a pause ends it. */
  private fastRun(finger: DrumFingerIn, px: number): boolean {
    const dir = Math.sign(px);
    if (!dir) return false;
    const t = finger.heldMs ?? 0;
    const fast = finger.pxS > FINE_EXIT_DPS;
    if (!fast || dir !== this.fastDir || this.fastSince === null) {
      this.fastDir = dir;
      this.fastSince = fast ? t : null;
      return false;
    }
    if (t - this.fastSince < FINE_EXIT_MS) return false;
    this.fastSince = null; this.fastDir = 0;
    return true;
  }
}

/** ★★ 12-12 ONE TOUCH on the tune drum, for the DOUBLE TAP — and so a TAP NEVER TUNES: while a touch may still be a tap
 *  (under DRUM_TAP_MAX_PX from where it landed, under DRUM_TAP_MAX_MS old) its movement is HELD back; once it is clearly a
 *  drag the held movement is paid out whole (nothing lost), and at a tap's lift it is dropped. */
export class DrumTouch {
  private down = 0; private travel = 0; private maxTravel = 0; private held = 0; private released = true;
  private lastTapUp = -1e9;
  /** A touch lands at `t`. `tappable` false (the A/B key in the window) = never a tap: its movement passes straight on. */
  begin(t: number, tappable = true) {
    this.down = t; this.travel = 0; this.maxTravel = 0; this.held = 0; this.released = !tappable;
    if (!tappable) this.lastTapUp = -1e9;
  }
  /** A movement of `dx` at `t`: the px to send now (0 while the touch may still be a tap). */
  move(dx: number, t: number): number {
    this.travel += dx;
    this.maxTravel = Math.max(this.maxTravel, Math.abs(this.travel));
    if (this.released) return dx;
    this.held += dx;
    if (this.maxTravel < DRUM_TAP_MAX_PX && t - this.down <= DRUM_TAP_MAX_MS) return 0;
    this.released = true;
    const out = this.held; this.held = 0;
    return out;
  }
  /** The lift at `t`. `tap` = it was a tap (its held movement is dropped — `flush` 0); `doubleTap` = it completes a double
   *  tap; otherwise `flush` = held movement still owed (a touch held long and lifted without moving far). */
  end(t: number): { tap: boolean; doubleTap: boolean; flush: number } {
    if (this.released) { this.lastTapUp = -1e9; return { tap: false, doubleTap: false, flush: 0 }; }
    this.released = true;
    const tap = this.maxTravel < DRUM_TAP_MAX_PX && t - this.down <= DRUM_TAP_MAX_MS;
    if (!tap) { this.lastTapUp = -1e9; const f = this.held; this.held = 0; return { tap: false, doubleTap: false, flush: f }; }
    this.held = 0;
    if (this.down - this.lastTapUp <= DRUM_DOUBLE_TAP_MS) { this.lastTapUp = -1e9; return { tap: true, doubleTap: true, flush: 0 }; }
    this.lastTapUp = t;
    return { tap: true, doubleTap: false, flush: 0 };
  }
  /** Still possibly a tap (no inertia for it). */
  get maybeTap(): boolean { return !this.released; }
}

/** ★★ 12-11 THE TEF / FM-DX SCREEN's DRUM (Stuart: "hold the drum and then move the drum slow and as the haptics click that
 *  is a fine tune step"). Its fine step is a tenth of the step ROUNDED UP to what the receiver can tune (`resHz`, the
 *  band's tuning resolution — fmdxBands.fmdxTuneResHz): FM 100 kHz → 10 kHz, 1 MHz → 100 kHz, 50 kHz → 10 kHz;
 *  AM 9 / 10 / 5 kHz → 1 kHz. 0 = no fine on this step (the rounded tenth is the step itself: FM 10 kHz, AM 1 kHz) — the
 *  drum then simply steps. */
export function tunerFineStep(stepHz: number, resHz: number): number {
  if (!(stepHz >= 10) || !(resHz > 0)) return 0;
  const fs = Math.ceil(stepHz / 10 / resHz - 1e-9) * resHz;
  return fs < stepHz ? fs : 0;
}

/** ★★ 12-11 THE STEP BUTTON SAYS FINE (Stuart: a visible indicator, for everyone — haptics off too). While any fine tuning
 *  is engaged (FINE on — the key or a double tap on the drum —, a slow stick / wheel, MIDI fine) the step button's label
 *  ALTERNATES "FINE" ↔ the fine step, one word per FINE_LABEL_MS (a text swap, no motion — fine under Reduce Motion);
 *  back to the step the moment fine ends. App ControlsBar + web main.ts / tefScreen share this. */
export const FINE_LABEL_MS = 800;
export const FINE_WORD = 'FINE';
/** The label for tick `phase` (0, 1, 2 … one per FINE_LABEL_MS): `fineLabel` null = not fine → the normal label. Starts on
 *  FINE, so engaging says so at once. */
export function fineAltLabel(normal: string, fineLabel: string | null, phase: number): string {
  if (fineLabel === null) return normal;
  return phase % 2 === 0 ? FINE_WORD : fineLabel;
}
/** How long a fine step from a stick / wheel / MIDI keeps the label (and thump state) on: those have no "release", so fine
 *  ends when the fine steps stop — or at once on a normal step. */
export const FINE_PULSE_HOLD_MS = 1200;
/** ★★ 12-11 fine ENGAGED or not, and the once-per-engagement THUMP rule (components/fineIndicator drives it).
 *  engage() → true exactly when fine has just begun (thump now, start the FINE label); release() → true when it ends. */
export class FineEngage {
  on = false;
  engage(): boolean { if (this.on) return false; this.on = true; return true; }
  release(): boolean { if (!this.on) return false; this.on = false; return true; }
}
