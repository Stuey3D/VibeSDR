/**
 * ★★ 12-11 FINE BY SPEED (Stuart: "they don't need a fine button, they are triggered by use, so holding a finger on the
 * drum and very slowly moving it is the fine tune, this needs to be a sensitivity option too, the analogue stick and midi
 * too"). Moved SLOWLY, a tuning control steps a TENTH of the step on the fine grid — exactly the FINE key's step (web
 * main.ts fineNudge, app SDRScreen onVfoStep's fine path); moved at a normal speed it steps the step. PURE — shared by
 * the web page and the app; tested by scripts/test_fine_by_speed.ts (and test_pad_actions / test_controllers).
 *
 *  • Three inputs, each with its own speed and its own unit:
 *      drum     — the finger on the app's on-screen tuning drum, dp/s (the web page has no drum: buttons only, mobile.ts)
 *      stick    — the left analogue stick turned like a jog wheel, °/s of rotation (gamepadNav Jog's smoothed speed)
 *      encoder  — a MIDI / controller wheel on the 'tune' target, detents/s (tune:fine / coarse / x100 keep their scale)
 *  • Each has a SENSITIVITY, OFF / LOW / MEDIUM / HIGH — how slow counts as fine. OFF is never fine. Default MEDIUM.
 *  • HYSTERESIS: fine begins below `enter` and ends only above `enter × FINE_LEAVE`, so a hand hovering at the line
 *    never flickers between a tenth and a whole step. The decision is made per step (per detent), from the recent speed.
 *  • Never fine: a drum FLICK's coast (no finger on it), a button, and anywhere the FINE key is not offered (DAB / ISM /
 *    BAND hops, a step under 10 Hz) — the callers check that with the same fineOffered they use for the key.
 */

export type FineSens = 'off' | 'low' | 'medium' | 'high';
export type FineInput = 'drum' | 'stick' | 'encoder';

export const FINE_SENS: FineSens[] = ['off', 'low', 'medium', 'high'];
export const FINE_SENS_DEFAULT: FineSens = 'medium';
export const FINE_SENS_LABEL: Record<FineSens, string> = { off: 'OFF', low: 'LOW', medium: 'MEDIUM', high: 'HIGH' };

/**
 * Below this speed a step is fine (per input, per sensitivity). HIGH counts more movement as slow.
 *  drum (dp/s of finger): a normal careful drag is ~50–150 dp/s, a flick hundreds; the drum's own slow end is 40 dp/s
 *    (SDRScreen VFO_VEL_FINE). MEDIUM 30 dp/s ≈ 5 mm a second — the finger held on and crept along.
 *  stick (°/s of rotation): gamepadNav's JOG_SLOW is 120 °/s, a deliberate quarter turn ~90 °/s, a spin 300+.
 *    MEDIUM 60 °/s = a quarter turn taking 1.5 s.
 *  encoder (detents/s): a wheel turned normally gives 10–20 detents/s; click … click … is 2–4. MEDIUM 4/s (a quarter
 *    second or more between clicks).
 */
export const FINE_ENTER: Record<FineInput, Record<Exclude<FineSens, 'off'>, number>> = {
  drum:    { low: 15, medium: 30, high: 50 },
  stick:   { low: 30, medium: 60, high: 100 },
  encoder: { low: 2,  medium: 4,  high: 7 },
};
/** Fine ends only above enter × this (hysteresis). */
export const FINE_LEAVE = 2;

export function parseFineSens(v: unknown, dflt: FineSens = FINE_SENS_DEFAULT): FineSens {
  return typeof v === 'string' && (FINE_SENS as string[]).includes(v) ? v as FineSens : dflt;
}
/** The web's seg buttons carry numbers (segment(): data-v 0…3). */
export function fineSensOfIndex(i: unknown): FineSens { return typeof i === 'number' && FINE_SENS[i] ? FINE_SENS[i] : FINE_SENS_DEFAULT; }

/** The fine / normal decision with hysteresis. One per input (per pad, per drum). */
export class FineGate {
  fine = false;
  private input: FineInput;
  constructor(input: FineInput) { this.input = input; }   // ★ no parameter property: node runs this file type-stripped
  /** @param speed the recent speed in the input's unit; null = not a hand on it (a coast) — never fine. */
  feed(speed: number | null, sens: FineSens): boolean {
    if (sens === 'off' || speed === null || !Number.isFinite(speed)) { this.fine = false; return false; }
    const enter = FINE_ENTER[this.input][sens];
    if (this.fine) { if (speed > enter * FINE_LEAVE) this.fine = false; }
    else if (speed < enter) this.fine = true;
    return this.fine;
  }
  reset() { this.fine = false; }
}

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
export const FINE_DETENT_PX = 4;
/** ★★ 12-11 HOLD TO ENTER FINE (Stuart): a new touch tunes NORMALLY; fine engages only once the finger has been on the
 *  drum this long (held), and then only while it moves slowly. The drum now reports every movement (not one batch per
 *  22 dp), so without this a brisk re-touch read as slow for its first frames (the finger's speed starts from rest) and
 *  paid out a few fine clicks before the step — the "jump" on re-touch. ≈ FINGER_TAU_MS: by then a brisk drag reads
 *  brisk. */
export const FINE_HOLD_MS = 1000;  // 12-12 150 → 300 → 1000: Stuart, "go as high as 1 second" — accidental fine on the iPhone (632)
/** ★★ 12-11 Fine, once engaged in a held touch, ends only after this long of fast movement in ONE direction (DrumFine). */
export const FINE_EXIT_MS = 180;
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

/** ★ The drum's whole decision, per batch of drag (DrumWheel → SDRScreen / TunerScreen onVfoDelta). A new touch starts
 *  afresh (the gate's hysteresis resets; the finger's speed starts from rest — HOLD it and move slowly for fine); a coast
 *  or a hardware wheel (no finger) is never fine. `switched` = the decision changed — the caller drops its part-step so
 *  the change of size never lands as a jump (a half-built whole step is not paid out as five tenths). */
/** The finger as DrumWheel reports it: smoothed speed dp/s, a number per touch, ms since it touched down. */
export interface DrumFingerIn { pxS: number; touch: number; heldMs?: number }
export class DrumFine {
  private gate = new FineGate('drum');
  private detent = new FineDetent();
  private touch = -1;
  private last = false;
  private fastSince: number | null = null;   // heldMs when the current run of fast, same-way movement began
  private fastDir = 0;
  private fineThisTouch = false;             // fine has engaged in THIS touch (the latch never carries into the next)
  feed(finger: DrumFingerIn | undefined, sens: FineSens, px = 0): { fine: boolean; switched: boolean } {
    if (finger && finger.touch !== this.touch) {
      this.touch = finger.touch; this.gate.reset(); this.detent.reset(); this.fastSince = null; this.fastDir = 0;
      this.fineThisTouch = false;
    }
    // Not held long enough yet: normal, and the gate stays cold (no hysteresis carried in from the touch's first frames)
    const young = !!finger && finger.heldMs !== undefined && finger.heldMs < FINE_HOLD_MS;
    if (young) this.gate.reset();
    let fine: boolean;
    if (this.last && this.fineThisTouch && finger && !young && finger.heldMs !== undefined && sens !== 'off') {
      fine = this.stayFine(finger, sens, px);
      if (!fine) this.gate.reset();
    } else {
      fine = young ? false : this.gate.feed(finger ? finger.pxS : null, sens);
      this.fastSince = null; this.fastDir = 0;
    }
    if (fine && finger) this.fineThisTouch = true;
    const switched = fine !== this.last;
    if (switched) this.detent.reset();
    this.last = fine;
    return { fine, switched };
  }
  /** ★★ 12-11 FINE HOLDS FOR THE TOUCH (Stuart, iOS 631: "fine tuning one way but move backwards for an over tune and it
   *  goes back to the normal step rate even though I didn't lift my thumb"). Once fine in a held touch, a REVERSAL never
   *  counts as speed (it restarts the run), and fine ends only on a CLEAR, SUSTAINED fast movement: above the exit line
   *  (enter × FINE_LEAVE) continuously for FINE_EXIT_MS in ONE direction — a deliberate spin still gets out. Not a single
   *  quick nudge back onto a signal, not a wobble. (Not a pure latch to the lift: a spin would then crawl in tenths.) */
  private stayFine(finger: DrumFingerIn, sens: Exclude<FineSens, 'off'>, px: number): boolean {
    const t = finger.heldMs as number;
    const dir = Math.sign(px);
    if (!dir) return true;                                     // a hold report / no movement: as it was
    const fast = finger.pxS > FINE_ENTER.drum[sens] * FINE_LEAVE;
    if (!fast || dir !== this.fastDir) {
      this.fastDir = dir;
      this.fastSince = fast ? t : null;                        // a reversal restarts the run
      return true;
    }
    if (this.fastSince === null) { this.fastSince = t; return true; }
    if (t - this.fastSince < FINE_EXIT_MS) return true;
    this.fastSince = null; this.fastDir = 0;
    return false;
  }
  /** The decision AND, when fine, the fine clicks this movement made (FINE_DETENT_PX each, through the jitter backlash).
   *  `clicks` is 0 when not fine — the caller steps by its own px path then. */
  step(px: number, finger: DrumFingerIn | undefined, sens: FineSens): { fine: boolean; switched: boolean; clicks: number } {
    const d = this.feed(finger, sens, px);
    return { ...d, clicks: d.fine ? this.detent.feed(px) : 0 };
  }
}

/** ★★ 12-11 THE TEF / FM-DX SCREEN's DRUM (Stuart: "hold the drum and then move the drum slow and as the haptics click that
 *  is a fine tune step"). Its fine step is a tenth of the step ROUNDED UP to what the receiver can tune (`resHz`, the
 *  band's tuning resolution — fmdxBands.fmdxTuneResHz): FM 100 kHz → 10 kHz, 1 MHz → 100 kHz, 50 kHz → 10 kHz;
 *  AM 9 / 10 / 5 kHz → 1 kHz. 0 = no fine on this step (the rounded tenth is the step itself: FM 10 kHz, AM 1 kHz) — the
 *  drum then simply steps, and the screen offers no SLOW DRUM row when no step on the band has a fine one. */
export function tunerFineStep(stepHz: number, resHz: number): number {
  if (!(stepHz >= 10) || !(resHz > 0)) return 0;
  const fs = Math.ceil(stepHz / 10 / resHz - 1e-9) * resHz;
  return fs < stepHz ? fs : 0;
}

/** ★★ 12-11 THE STEP BUTTON SAYS FINE (Stuart: a visible indicator, for everyone — haptics off too). While any fine tuning
 *  is engaged (the drum held + slow, a slow stick / wheel, MIDI fine, the FINE key latched) the step button's label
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
