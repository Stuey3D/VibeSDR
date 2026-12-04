/**
 * binauralModes.ts — ★★ b101 BINAURAL AM / BINAURAL I/Q on the web page's audio menu. The pure parts: the server's report,
 * which row is drawn, what this listener wants restated, and the exclusivity with VFO A/B STEREO.
 *
 * ★★★ THE SERVER'S LISTS, NEVER OURS. hwinfo carries "binaural":{"amModes":[…],"iqModes":[…],"am":bool,"iq":bool} — the
 *     modes this listener can have each in (amModes EMPTY = not possible here, e.g. a shared dial) and its state now. No
 *     key = an older server: no rows at all. A row is drawn only in a mode its list names — never a control that does
 *     nothing (AGENTS.md).
 * ★★ WHO HAS THE EARS (as the app, src/services/binauralModes.ts lrTakeOver): Binaural AM and Binaural I/Q each make
 *    their own stereo image, so either one on switches off the other, VFO A/B STEREO and Binaural Tuning. Binaural
 *    Tuning and VFO A/B STEREO live together (Tuning centres while a second VFO is mixed); either one on switches
 *    Binaural AM and I/Q off and leaves the other alone.
 * ★ Pure: no DOM, so scripts/test-web-binaural.ts runs it under plain node.
 */

export interface Binaural { amModes: string[]; iqModes: string[]; am: boolean; iq: boolean }

const modes = (v: unknown): string[] =>
  Array.isArray(v) ? v.filter((m): m is string => typeof m === 'string' && m.length > 0).slice(0, 32).map((m) => m.toLowerCase()) : [];

/** hwinfo's `binaural`, or undefined (absent / not an object = an older server). */
export function parseBinaural(v: unknown): Binaural | undefined {
  if (!v || typeof v !== 'object' || Array.isArray(v)) return undefined;
  const o = v as Record<string, unknown>;
  return { amModes: modes(o.amModes), iqModes: modes(o.iqModes), am: o.am === true, iq: o.iq === true };
}

/** Which rows are drawn in `mode`. */
export function binauralRows(b: Binaural | undefined, mode: string): { am: boolean; iq: boolean } {
  const m = mode.toLowerCase();
  return { am: !!b && b.amModes.includes(m), iq: !!b && b.iqModes.includes(m) };
}

/** What this listener wants: the remembered choice where the server can do it at all (its list is not empty), else off.
 *  Never both — a stored pair from anywhere keeps AM. */
export function binauralWant(saved: { am?: unknown; iq?: unknown }, b: Binaural | undefined): { am: boolean; iq: boolean } {
  if (!b) return { am: false, iq: false };
  const am = b.amModes.length > 0 && (typeof saved.am === 'boolean' ? saved.am : b.am);
  const iq = !am && b.iqModes.length > 0 && (typeof saved.iq === 'boolean' ? saved.iq : b.iq);
  return { am, iq };
}

export type StereoKind = 'am' | 'iq' | 'ab' | 'tune';
export interface StereoSet { am: boolean; iq: boolean; ab: boolean; tune: boolean }

/** `which` switched to `on` (see WHO HAS THE EARS); off touches nothing else. */
export function exclusiveSet(cur: StereoSet, which: StereoKind, on: boolean): StereoSet {
  if (!on) return { ...cur, [which]: false };
  if (which === 'am' || which === 'iq') return { am: which === 'am', iq: which === 'iq', ab: false, tune: false };
  return { ...cur, am: false, iq: false, [which]: true };
}

/** Binaural Tuning's lean is applied only to MONO audio of one VFO: centred (bypassed) for stereo frames (WFM stereo,
 *  AM stereo, Binaural AM / I/Q, VFO A/B STEREO) and while VFO A/B mixes a second VFO. */
export function tuneLeanLive(on: boolean, frameCh: number, abMixing: boolean): boolean {
  return on && frameCh === 1 && !abMixing;
}

/** The control-socket message. */
export function binauralMsg(am: boolean, iq: boolean): { type: 'binaural'; am: boolean; iq: boolean } {
  return { type: 'binaural', am, iq };
}
