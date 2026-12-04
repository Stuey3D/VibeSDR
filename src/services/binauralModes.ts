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
 * ★★ FOUR THINGS USE THE TWO EARS (lrTakeOver): Binaural AM, Binaural I/Q, VFO A/B STEREO and Binaural Tuning (the
 *    app's own pan by tuning offset). Binaural AM or I/Q switched ON takes the ears from all three others. Binaural
 *    Tuning and VFO STEREO keep their old relationship — both may be on; Binaural Tuning pauses while VFO B is on
 *    (SDRScreen abAudio) — and either switched ON switches only Binaural AM and I/Q OFF. WFM stereo and AM
 *    stereo are MODES, not switches: the binaural rows simply are not drawn there, because the server does not list
 *    them in amModes / iqModes. ★ A row that is drawn is never greyed because another one is on — pressing it takes
 *    over. That is also what keeps Binaural Tuning's pan off audio that is already binaural.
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
 *  Binaural Tuning's pan must stand aside — it would re-pan audio that is already left/right. */
export function binauralServerLive(caps: BinauralCaps | null | undefined, mode: unknown): boolean {
  return (!!caps?.am && binauralAmShown(caps, mode)) || (!!caps?.iq && binauralIqShown(caps, mode));
}

/** The four left/right features. */
export interface LrUse { binAm: boolean; binIq: boolean; vfoStereo: boolean; tuning: boolean }
export type LrFeature = keyof LrUse;

/** ★★ The exclusivity rule. Switched OFF: touches nothing else. Binaural AM / I/Q switched ON: every other OFF.
 *  Binaural Tuning / VFO STEREO switched ON: Binaural AM and I/Q OFF, the other of the pair left as it was. */
export function lrTakeOver(cur: LrUse, which: LrFeature, on: boolean): LrUse {
  if (!on) return { ...cur, [which]: false };
  if (which === 'binAm' || which === 'binIq') return { binAm: false, binIq: false, vfoStereo: false, tuning: false, [which]: true };
  return { ...cur, binAm: false, binIq: false, [which]: true };
}

/** The message for a state, always both halves. */
export function binauralMessage(am: boolean, iq: boolean): { type: 'binaural'; am: boolean; iq: boolean } {
  return { type: 'binaural', am, iq };
}

/**
 * The listener's REMEMBERED choice, stated once a connection (as AGC New / NFM Voice are) when hwinfo first carries
 * `binaural`. `want` = what storage holds (null = never chosen: the server's default stands). A half the server cannot
 * offer here (an empty list) keeps the server's value rather than ask for something it cannot do. Never both on (the
 * exclusivity; AM wins if storage somehow says both). Returns the message to send, or null when the server already
 * has it.
 */
export function binauralRestate(want: { am: boolean | null; iq: boolean | null }, caps: BinauralCaps)
  : { am: boolean; iq: boolean } | null {
  const am = want.am !== null && caps.amModes.length ? want.am : caps.am;
  let iq = want.iq !== null && caps.iqModes.length ? want.iq : caps.iq;
  if (am && iq) iq = false;
  if (am === caps.am && iq === caps.iq) return null;
  return { am, iq };
}

/** Short help for each row (AudioSheet). Kept here so the test can check what they promise. */
export const BINAURAL_AM_HELP =
  'For headphones. The lower sideband in your left ear and the upper in your right, both locked to the carrier: interference on one side stays in one ear and the programme sits in the middle.';
export const BINAURAL_IQ_HELP =
  'For headphones. The audio as its two quadrature channels (90° apart), left and right: notes and CW signals of different pitch sit in different places, and the noise spreads around them.';
