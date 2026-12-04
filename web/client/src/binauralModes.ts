/**
 * binauralModes.ts — ★★ b101 BINAURAL AM / BINAURAL I/Q on the web page's audio menu. The pure parts: the server's report,
 * which row is drawn, what this listener wants restated, and the LAYERS with Binaural Tuning and VFO A/B STEREO.
 *
 * ★★★ THE SERVER'S LISTS, NEVER OURS. hwinfo carries "binaural":{"amModes":[…],"iqModes":[…],"am":bool,"iq":bool} — the
 *     modes this listener can have each in (amModes EMPTY = not possible here, e.g. a shared dial) and its state now. No
 *     key = an older server: no rows at all. A row is drawn only in a mode its list names — never a control that does
 *     nothing (AGENTS.md).
 * ★★★ LAYERS, NOT RIVALS (as the app, src/services/binauralModes.ts lrLayer — Stuart 12-04: "all 3 of these can be on
 *     at once as binaural tuning then drops into binaural AM when on the signal and VFO a/b only applies when 2 VFO's
 *     are on screen"). All four switches may be on; a press touches its own only (layerSet). Who has the ears: a second
 *     VFO on screen → VFO A/B's mix; else on the signal → Binaural AM / I/Q; else Binaural Tuning (the pair folded to
 *     mono and leaned); tuneStage turns that into the player's crossfade.
 * ★ Pure: no DOM, so scripts/test-web-binaural.ts runs it under plain node.
 */

import { binauralFold, lrLayer } from '../../../src/services/binauralModes.ts';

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
 *  Both may be on: they apply in different modes. */
export function binauralWant(saved: { am?: unknown; iq?: unknown }, b: Binaural | undefined): { am: boolean; iq: boolean } {
  if (!b) return { am: false, iq: false };
  const am = b.amModes.length > 0 && (typeof saved.am === 'boolean' ? saved.am : b.am);
  const iq = b.iqModes.length > 0 && (typeof saved.iq === 'boolean' ? saved.iq : b.iq);
  return { am, iq };
}

export type StereoKind = 'am' | 'iq' | 'ab' | 'tune';
export interface StereoSet { am: boolean; iq: boolean; ab: boolean; tune: boolean }

/** `which` switched to `on`: that switch only (see LAYERS, NOT RIVALS). */
export function layerSet(cur: StereoSet, which: StereoKind, on: boolean): StereoSet {
  return { ...cur, [which]: on };
}

/** ★★★ Binaural Tuning's stage for this frame (audio.ts setPanBlend): `stereo` 1 = the frames' own image (VFO A/B's mix,
 *  a stereo mode, Binaural AM / I/Q on the signal), 0 = the lean on a mono — a mono frame, or the server's pair FOLDED at
 *  `fold` while the listener tunes. `lean` = whether the tuning lean applies at all (0 otherwise). */
export function tuneStage(s: { frameCh: number; abMixing: boolean; serverBinaural: boolean; iq: boolean; onSignal: boolean })
  : { stereo: 0 | 1; lean: boolean; fold: number } {
  const layer = lrLayer({ abMixing: s.abMixing, serverBinaural: s.serverBinaural, tuning: true, onSignal: s.onSignal });
  if (layer === 'ab') return { stereo: 1, lean: false, fold: 1 };
  if (layer === 'binaural') return { stereo: 1, lean: false, fold: binauralFold(s.iq) };
  if (s.frameCh === 2 && !s.serverBinaural) return { stereo: 1, lean: false, fold: 1 };   // a stereo MODE: its own image
  return { stereo: 0, lean: true, fold: s.frameCh === 2 ? binauralFold(s.iq) : 1 };
}

/** The control-socket message. */
export function binauralMsg(am: boolean, iq: boolean): { type: 'binaural'; am: boolean; iq: boolean } {
  return { type: 'binaural', am, iq };
}
