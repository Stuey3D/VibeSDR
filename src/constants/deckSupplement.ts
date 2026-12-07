/**
 * deckSupplement.ts — THE FREQUENCY WINDOW'S SUPPLEMENTAL LINE (Stuart 12-02): the one small line above the unit where
 * the airband channel tag has always sat ("CH 128.590 · 8.33"), and ONE model of what goes in it. Every Display draws
 * it exactly as it draws that tag today — the same plain text, font, grey and size (Stuart: "the supplemental line
 * might be clearer to leave as it is"); only what it SAYS is new. Pure — no React — so the tests read what the deck shows.
 *
 * ★★ THE WEB SHOWS MORE; THE DECK HAS ONE LINE, so the fat is trimmed:
 *   sat   satellite Doppler   web "A.DOPPLER ▲ +1.3 kHz" + RF line   →  [satellite glyph] "▲1.3kHz" / "ARMED" (b103: 11 chars incl. the glyph)
 *   sync  SAM / ECSS / DSB    web "SYNC +5.4 Hz" + NOTCH line          →  "SYNC +5.4" / "DSB +5.4" / "SEARCHING" (b103: 10 chars)
 *   air   airband channel     (the app's own)                         →  "CH 128.590", or the true "128.5917" / "25 kHz" (b103)
 *   ✗ not here: the web card's "20 m BAND" (Band spots) and ISM band names have no app equivalent on the deck; the notch
 *     and the AUTO BW edges have homes of their own (the audio sheet; the spectrum's passband edge readouts).
 * ★★ ONE AT A TIME, by priority: sat > sync > air. Doppler is a live correction applied to what you hear; the sync line
 *    says whether the demodulator you chose is working at all; the channel tag is a reference figure (a satellite is
 *    never on the airband, and SAM there is rare).
 * ★ FIXED WIDTH per kind (SUPP_CHARS): a figure that moves never moves the digits beside it.
 */

import type { AmSyncState } from '../services/amSync';

export type SupplementKind = 'sat' | 'sync' | 'air';

export interface Supplement {
  kind: SupplementKind;
  /** The line as drawn. */
  text: string;
  /** What a screen reader says. */
  label: string;
  /** Drawn at half strength — Doppler armed / coasting / on old orbits (the web's `dim`). */
  dim: boolean;
}

/** Each kind's FIXED room in characters — its longest wording ("DOPPLER ▲ 8.8 kHz", "SYNC −123.4 Hz", the tag's 15). */
/* ★★ b103 ONE SIZE FOR ALL THREE, 11 (Stuart 12-07, Nixie: "the SYNC SEARCHING text barely fits the Nixie display and
 *  squashes everything up" · "check all other supplimental text fits the same size"): satellite glyph + "▲8.5kHz" / "ARMED",
 *  "SYNC +5.7" / "SEARCHING", "CH 128.590" / "128.5917" — the full words stay in the spoken label (and, for sync, the AUDIO
 *  sheet). Was sat 17 · sync 14 · air 15, a column wide enough to squeeze the digits. */
export const SUPP_CHARS: Readonly<Record<SupplementKind, number>> = { sat: 11, sync: 11, air: 11 };

/** The Doppler badge as the deck reads it (services/satellites satDopplerBadge). */
export interface SatDopLike { dir: 1 | -1 | 0; dim: boolean; offHz?: number; label: string }

/**
 * ★★ THE DOPPLER FIGURE — the shift's SIZE; the triangle carries its sign (▲ approaching = received high):
 *   under 1 kHz   to 10 Hz       "840 Hz"
 *   under 10 kHz  to 100 Hz      "8.5 kHz"
 *   from 10 kHz   whole kHz      "12 kHz"   (a 13 cm pass tops out near 57)
 */
export function satDopFigure(offHz: number): string {
  const a = Math.abs(offHz);
  if (a < 995) return `${Math.round(a / 10) * 10} Hz`;
  if (a < 9950) return `${(a / 1000).toFixed(1)} kHz`;
  return `${Math.round(a / 1000)} kHz`;
}

export function satSupplement(b: SatDopLike | null): Supplement | null {
  if (!b) return null;
  const armed = b.dir === 0 || b.offHz == null || !Number.isFinite(b.offHz);
  // ★★ b103 (Stuart 12-07: "doppler can be a satellite logo with ^4KHz and down arrow 3KHz"): the deck draws a satellite
  //    glyph (SupplementField) before this text — the words "DOPPLER" are gone from the line, kept in the spoken label.
  return { kind: 'sat', text: armed ? 'ARMED' : `${b.dir > 0 ? '▲' : '▼'}${satDopFigure(b.offHz!).replace(' ', '')}`,
           label: b.label, dim: b.dim };
}

/** The sync line for an AM-sync mode's state (amSync.ts amSyncLockText's words), or null (not a sync mode / no report). */
export function syncSupplement(s: AmSyncState | null, mode: string, isSyncMode: boolean): Supplement | null {
  if (!s || !isSyncMode) return null;
  const w = mode === 'dsb' ? 'DSB' : 'SYNC';
  const a = Math.abs(s.offHz);
  const text = s.lock ? `${w} ${s.offHz >= 0 ? '+' : '−'}${a.toFixed(a < 99.95 ? 1 : 0)}` : 'SEARCHING';
  return { kind: 'sync', text, dim: false,
           label: s.lock ? `${w} locked, ${s.offHz.toFixed(1)} hertz off the dial` : `${w} searching for the carrier` };
}

/** The supplemental line, or null for none — the ONE place its priority is decided. */
export function deckSupplement(i: { sat: SatDopLike | null; sync: Supplement | null; airTag: string | null }): Supplement | null {
  return satSupplement(i.sat) ?? i.sync ?? (i.airTag ? { kind: 'air', text: i.airTag, label: i.airTag, dim: false } : null);
}
