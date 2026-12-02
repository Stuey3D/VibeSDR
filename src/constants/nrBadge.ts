/**
 * nrBadge.ts — what the status row's NR badge SAYS (b101, Stuart 12-02). Pure, shared by every Display.
 *
 *   our NR (VibeServer / on-device)   a NUMBER: the live Adaptive level (NR72 → NR15 …) or, without Adaptive, the
 *                                     slider's own value (NR75) — "in manual mode for NR just show the static number"
 *   a SERVER's own NR (UberSDR's server-side DSP, a KiwiSDR's noise filters)   the SERVER MARK then "NR" — no type
 *                                     names (Stuart: "a small server icon then NR")
 *
 * The badge store carries the server case as SERVER_NR. On the glass (VCR / DOT) both fill the same FIVE fixed cells:
 * a level is "NR" + three digit cells right-aligned ("NR 72", "NR   "); the server case is the server mark (two cells,
 * the status row's own node electrode / dot mark) + a dark cell + "NR". The box never resizes.
 */
import type { StatusPart } from './statusField';

/** The badge store's value for a server's own NR. */
export const SERVER_NR = 'S:NR';

/** A server filter that is a BLANKER, not noise reduction (Kiwi's "Noise Blanker") — it lights NB, never NR. */
export const isServerBlanker = (filter: string) => /blank/i.test(String(filter ?? ''));

/** The badge store's text: '' = plain NR (nothing known), "NR72" = a level, SERVER_NR = the server's own NR. */
export function nrBadgeText(o: { serverNr: boolean; level: number; adaptive: boolean; live: number }): string {
  if (o.serverNr) return SERVER_NR;
  if (o.level <= 0) return '';
  return o.adaptive && o.live >= 0 ? `NR${o.live}` : `NR${o.level * 5}`;
}

/** The badge's words on a text face (Hyperlegible, Nixie) — the server case draws its mark before them. */
export const nrBadgePlain = (t: string) => (t === SERVER_NR || !t ? 'NR' : t);

/** The NR tag on the GLASS as five cells' text: "NR" + a level right-aligned in three. (The server case: nrGlassParts.) */
export function nrGlassTag(t: string): string {
  const lv = /^NR(\d{1,3})$/.exec(t)?.[1] ?? '';
  return `NR${lv.padStart(3, ' ')}`;
}

/** The DSP badges on the glass as status-run parts, and each tag's [first, last] cell for VCR's frames. VCR: framed, a
 *  dark cell between tags; DOT: bracketed. NR first (always five cells), then NB, AN. */
export function dspGlassParts(nrText: string | null, rest: readonly string[], face: 'seg' | 'dot'):
    { parts: StatusPart[]; frames: Array<[number, number]> } {
  const parts: StatusPart[] = [], frames: Array<[number, number]> = [];
  let at = 0;
  const open = () => { if (face === 'dot') { parts.push('['); at++; } };
  const close = (from: number) => { if (face === 'seg') frames.push([from, at - 1]); else { parts.push(']'); at++; } };
  const sep = () => { if (face === 'seg' && at > 0) { parts.push(' '); at++; } };
  if (nrText != null) {
    sep(); open(); const from = at;
    if (nrText === SERVER_NR) { parts.push({ kind: 'node' }, ' NR'); at += 2 + 3; }
    else { const t = nrGlassTag(nrText); parts.push(t); at += t.length; }
    close(from);
  }
  for (const t of rest) { sep(); open(); const from = at; parts.push(t); at += t.length; close(from); }
  return { parts, frames };
}
