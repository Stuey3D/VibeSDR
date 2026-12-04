/**
 * binauralModes.ts — ★★ b101 BINAURAL AM and BINAURAL I/Q (VibeServer, per listener), and the one rule every left/right
 * feature in the audio menu shares. Pure: no React, no sockets, no storage — scripts/test_binaural_modes.ts.
 *
 * THE WIRE (VibeServer only):
 *   hwinfo  → "binaural": { "amModes": ["am","sam",…], "iqModes": ["usb","lsb","cwu","cwl",…], "am": bool, "iq": bool }
 *             am / iq = THIS listener's state now. amModes may be EMPTY where the server cannot do Binaural AM for this
 *             listener (a shared dial) — then that row is not drawn. Key absent (an older VibeServer, OWRX, Kiwi,
 *             UberSDR…) = neither row: the app has no hardcoded settings, the options come from hwinfo.
 *   client  → { "type": "binaural", "am": bool, "iq": bool }   (always both)
 *
 * ★★★ LAYERS, NOT RIVALS (Stuart 12-04: "all 3 of these can be on at once as binaural tuning then drops into binaural
 *     AM when on the signal and VFO a/b only applies when 2 VFO's are on screen"). Binaural AM, Binaural I/Q, VFO A/B
 *     STEREO and Binaural Tuning are four switches that may ALL be on; who has the ears at any moment is lrLayer:
 *       1. a second VFO on screen (VFO B mixing)  → VFO A/B: the server's mix, lower VFO left / higher right;
 *       2. else Binaural AM / I/Q live in this mode and the listener ON the signal (OnSignalGate) → the server's image;
 *       3. else Binaural Tuning on → its lean (on Binaural AM / I/Q audio: the pair folded to mono first, BINAURAL_FOLD);
 *       4. else the audio as it comes.
 *     The hand-over 2 ⟷ 3 is a crossfade of BINAURAL_XFADE_SEC with the gate's hysteresis, never a switch. Binaural AM and
 *     I/Q apply in disjoint mode lists, so both may be on too. WFM stereo and AM stereo are MODES, not switches: the
 *     binaural rows are not drawn there, because the server does not list them in amModes / iqModes.
 */

export interface BinauralCaps {
  /** modes (lower case) where this listener may have Binaural AM — empty = not here (e.g. a shared dial) */
  amModes: string[];
  /** modes (lower case) where this listener may have Binaural I/Q */
  iqModes: string[];
  /** this listener's state now, as the server reports it */
  am: boolean;
  iq: boolean;
}

const modeList = (v: unknown): string[] =>
  Array.isArray(v)
    ? v.filter((m): m is string => typeof m === 'string' && /^[a-z0-9]{1,8}$/i.test(m)).map((m) => m.toLowerCase()).slice(0, 32)
    : [];

/** hwinfo's `binaural` → caps, or null when the key is absent / not an object (= draw neither row). */
export function parseBinauralCaps(v: unknown): BinauralCaps | null {
  if (!v || typeof v !== 'object' || Array.isArray(v)) return null;
  const o = v as Record<string, unknown>;
  return { amModes: modeList(o.amModes), iqModes: modeList(o.iqModes), am: o.am === true, iq: o.iq === true };
}

const modeOf = (mode: unknown) => String(mode ?? '').toLowerCase();

/** Draw the BINAURAL AM row? Only where the server lists the current mode. */
export function binauralAmShown(caps: BinauralCaps | null | undefined, mode: unknown): boolean {
  return !!caps && caps.amModes.includes(modeOf(mode));
}
/** Draw the BINAURAL I/Q row? Only where the server lists the current mode. */
export function binauralIqShown(caps: BinauralCaps | null | undefined, mode: unknown): boolean {
  return !!caps && caps.iqModes.includes(modeOf(mode));
}
/** Is the server making binaural audio for this listener RIGHT NOW (its own word, in the current mode)? While it is,
 *  Binaural Tuning leans the FOLDED pair while the listener tunes and hands over to the image on the signal (lrLayer). */
export function binauralServerLive(caps: BinauralCaps | null | undefined, mode: unknown): boolean {
  return (!!caps?.am && binauralAmShown(caps, mode)) || (!!caps?.iq && binauralIqShown(caps, mode));
}
/** Is it Binaural I/Q (not AM) the server is making now? (the fold's level: I + Q is √2, L + R of AM is 2·carrier). */
export function binauralServerIq(caps: BinauralCaps | null | undefined, mode: unknown): boolean {
  return !!caps?.iq && binauralIqShown(caps, mode);
}

/** The four left/right features. */
export interface LrUse { binAm: boolean; binIq: boolean; vfoStereo: boolean; tuning: boolean }
export type LrFeature = keyof LrUse;

/** ★★★ A press touches ITS feature only (the layers, above) — none switches another off. */
export function lrTakeOver(cur: LrUse, which: LrFeature, on: boolean): LrUse {
  return { ...cur, [which]: on };
}

/** Who has the ears now (see LAYERS, NOT RIVALS). */
export type LrLayer = 'ab' | 'binaural' | 'tune' | 'plain';
export function lrLayer(s: { abMixing: boolean; serverBinaural: boolean; tuning: boolean; onSignal: boolean }): LrLayer {
  if (s.abMixing) return 'ab';
  if (s.serverBinaural && (!s.tuning || s.onSignal)) return 'binaural';
  if (s.tuning) return 'tune';
  return 'plain';
}

/** The hand-over's crossfade (tuning lean ⟷ the server's binaural image), seconds — inside Stuart's 150–300 ms. */
export const BINAURAL_XFADE_SEC = 0.2;
/** The level a binaural PAIR is folded to mono with, so the fold is at the image's level: AM's ears are the same
 *  programme (½(L+R) = it); I/Q's are 90° apart (|I + Q| = √2·|I|, so ½(I+Q)·√2). */
export function binauralFold(iq: boolean): number { return iq ? Math.SQRT2 : 1; }

/** The family the gate judges "on the signal" by: the AM family by its carrier, SSB / CW by a dial at rest. */
export type SigFamily = 'am' | 'iq' | 'none';
const AM_FAMILY = /^(am|sam|sau|sal|ecssu|ecssl|dsb|amn|amw)$/;   // as binauralPlan's AM case
const IQ_FAMILY = /^(usb|lsb|cw|cwu|cwl)$/;
export function sigFamily(mode: unknown): SigFamily {
  const m = modeOf(mode);
  return AM_FAMILY.test(m) ? 'am' : IQ_FAMILY.test(m) ? 'iq' : 'none';
}

/**
 * ★★★ ON THE SIGNAL — when Binaural Tuning hands the ears to Binaural AM / I/Q. Fed every spectrum frame.
 *   AM family: the measured carrier (BinauralTracker's reading — the one the lean uses; SAM's loop pulls in within it)
 *     within AM_ENTER_HZ of the dial for AM_ENTER_MS → on; off once it reads beyond AM_EXIT_HZ (tuned away), or no
 *     carrier at all for LOST_MS. Between the two thresholds the state holds: a fading carrier that wobbles does not flap.
 *   SSB / CW: the dial at rest REST_MS with a signal in the passband → on; any move of the dial → off at once (the
 *     listener is tuning); the signal gone LOST_MS → off (a pause between overs is shorter).
 * ★★★ THE READING IS ONLY AS FINE AS THE VIEW'S BINS (Stuart 12-04, local48, RX888 zoomed out: "binaural am didnt seem to
 *     take over, i then zoomed in a minute or so later and it snapped into live"). A carrier is read to a fraction of a
 *     bin, and at a wide view a bin is hundreds of Hz: a carrier exactly on the dial read 300 Hz off, never inside 30 Hz,
 *     so the hand-over waited for a zoom. So the AM thresholds are never finer than the reading — enter within
 *     max(AM_ENTER_HZ, AM_ENTER_BINS bins), exit beyond max(AM_EXIT_HZ, 2 × enter) — the same rule that sets the lean's
 *     own dead zone (binauralPlan: 0.6 bin). And where the passband is under AM_MIN_BINS bins the carrier cannot be read
 *     at all: then the dial at rest AM_COARSE_REST_MS is "on the signal" (the lean is centred there too).
 */
export const ON_SIGNAL = { AM_ENTER_HZ: 30, AM_EXIT_HZ: 80, AM_ENTER_MS: 300, AM_ENTER_BINS: 0.6, AM_MIN_BINS: 4,
                           AM_COARSE_REST_MS: 500, REST_MS: 1000, LOST_MS: 3000, MOVE_HZ: 2 } as const;
/** The view the reading came from: its bin width and the passband's width (Hz). */
export interface SigView { binHz: number; passHz: number }
export class OnSignalGate {
  on = false;
  private fam: SigFamily = 'none';
  private dial = NaN;
  private restAt = -Infinity;
  private candAt = NaN;
  private lostAt = NaN;
  reset(): void { this.on = false; this.fam = 'none'; this.dial = NaN; this.restAt = -Infinity; this.candAt = NaN; this.lostAt = NaN; }
  /** `carrier`: AM's offset reading (Hz from the dial); `present`: a signal in the passband (SSB / CW). `now` ms. */
  step(fam: SigFamily, dialHz: number, carrier: { ok: boolean; hz: number }, present: boolean, now: number, view?: SigView): boolean {
    if (fam !== this.fam) { this.reset(); this.fam = fam; }
    if (fam === 'none') return (this.on = false);
    const moved = Number.isFinite(dialHz) && !(Math.abs(dialHz - this.dial) < ON_SIGNAL.MOVE_HZ);
    if (moved) { this.dial = dialHz; this.restAt = now; }
    const sig = fam === 'am' ? carrier.ok && Number.isFinite(carrier.hz) : present;
    if (sig) this.lostAt = NaN; else if (Number.isNaN(this.lostAt)) this.lostAt = now;
    const lost = !sig && now - this.lostAt >= ON_SIGNAL.LOST_MS;
    const binHz = view && view.binHz > 0 ? view.binHz : 0;
    if (fam === 'am' && binHz > 0 && view!.passHz < ON_SIGNAL.AM_MIN_BINS * binHz) {
      // too coarse to read a carrier at all: the dial at rest is the listener settled on it
      if (moved) this.on = false;
      else if (!this.on && now - this.restAt >= ON_SIGNAL.AM_COARSE_REST_MS) this.on = true;
      return this.on;
    }
    if (fam === 'am') {
      const off = Math.abs(carrier.hz);
      const enter = Math.max(ON_SIGNAL.AM_ENTER_HZ, ON_SIGNAL.AM_ENTER_BINS * binHz);
      const exit = Math.max(ON_SIGNAL.AM_EXIT_HZ, 2 * enter);
      if (this.on) {
        if ((sig && off > exit) || lost) { this.on = false; this.candAt = NaN; }
      } else if (sig && off <= enter) {
        if (Number.isNaN(this.candAt)) this.candAt = now;
        if (now - this.candAt >= ON_SIGNAL.AM_ENTER_MS) this.on = true;
      } else if (sig) this.candAt = NaN;   // a frame with no reading (a fade) does not restart the count
      return this.on;
    }
    if (moved) this.on = false;
    else if (this.on) { if (lost) this.on = false; }
    else if (sig && now - this.restAt >= ON_SIGNAL.REST_MS) this.on = true;
    return this.on;
  }
}

/** The message for a state, always both halves. */
export function binauralMessage(am: boolean, iq: boolean): { type: 'binaural'; am: boolean; iq: boolean } {
  return { type: 'binaural', am, iq };
}

/**
 * The listener's REMEMBERED choice, stated once a connection (as AGC New / NFM Voice are) when hwinfo first carries
 * `binaural`. `want` = what storage holds (null = never chosen: the server's default stands). A half the server cannot
 * offer here (an empty list) keeps the server's value rather than ask for something it cannot do. Both may be on (they
 * apply in different modes). Returns the message to send, or null when the server already has it.
 */
export function binauralRestate(want: { am: boolean | null; iq: boolean | null }, caps: BinauralCaps)
  : { am: boolean; iq: boolean } | null {
  const am = want.am !== null && caps.amModes.length ? want.am : caps.am;
  const iq = want.iq !== null && caps.iqModes.length ? want.iq : caps.iq;
  if (am === caps.am && iq === caps.iq) return null;
  return { am, iq };
}

/** Short help for each row (AudioSheet). Kept here so the test can check what they promise. */
export const BINAURAL_AM_HELP =
  'For headphones. The lower sideband in your left ear and the upper in your right, both locked to the carrier: interference on one side stays in one ear and the programme sits in the middle. With BINAURAL TUNING on too, it takes over once you are on the carrier; a second VFO on screen takes over from both.';
export const BINAURAL_IQ_HELP =
  'For headphones. The audio as its two quadrature channels (90° apart), left and right: notes and CW signals of different pitch sit in different places, and the noise spreads around them. With BINAURAL TUNING on too, it takes over once the dial rests on the signal; a second VFO on screen takes over from both.';
