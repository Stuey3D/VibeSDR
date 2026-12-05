/**
 * bandCrossing — the sentence the VTS shows when the dial crosses into a band, and the conditions it carries.
 *
 * ★★ ONE SENTENCE FOR BOTH CLIENTS (b101 audit 12-05). The web said
 *    "40m Ham Band · 7.000–7.200 MHz (ITU R1) — Conditions: Predicted: Good / Actual: Fair (6 dB)" on a VibeServer;
 *    the app said "BAND: 7.000–7.200 MHz · 40m Ham Band" there, with no conditions at all, because it only knew
 *    UberSDR's /api/noisefloor/latest. Web main.ts (checkBandCrossing) and the app's SDRScreen (showBandNotif) both
 *    build the line here now, so they cannot drift again.
 * ★ Name first, then the range: the NAME is what a band change is (Stuart, 2026-08-06).
 * ★ The MEASURED figure is this aerial right now, so it leads; the prediction is context. Silent for a band the
 *   receiver does not measure — inventing a verdict would be worse than saying nothing.
 * Pure: no fetch, no DOM, no React. The fetch cadence lives with each client (web: 60 s timer; app: 60 s cache).
 */

/** /vibeserver/conditions, as the VTS needs it: measured SNR by band label, and the solar prediction words. */
export type BandConditions = { measured: Record<string, number>; predicted: Record<string, string> };

export const EMPTY_BAND_CONDITIONS: BandConditions = { measured: {}, predicted: {} };

/** ★ The web's refresh period for /vibeserver/conditions. The app's cache never reads more often than this. */
export const BAND_CONDITIONS_REFRESH_MS = 60_000;

/** /vibeserver/conditions → BandConditions; null when the reply is not that document. */
export function parseBandConditions(j: unknown): BandConditions | null {
  if (!j || typeof j !== 'object') return null;
  const o = j as { measured?: unknown; solar?: { bands?: unknown } };
  if (!Array.isArray(o.measured)) return null;
  const measured: Record<string, number> = {};
  for (const x of o.measured as { band?: unknown; snrDb?: unknown }[]) {
    if (x && typeof x.band === 'string' && typeof x.snrDb === 'number' && Number.isFinite(x.snrDb)) measured[x.band] = x.snrDb;
  }
  const predicted: Record<string, string> = {};
  const b = o.solar && typeof o.solar === 'object' ? o.solar.bands : null;
  if (b && typeof b === 'object') {
    for (const [k, v] of Object.entries(b as Record<string, unknown>)) if (typeof v === 'string' && v) predicted[k] = v;
  }
  return { measured, predicted };
}

/** The four words both the landing page and the VTS use, on the receiver's measured SNR (15 / 9 / 4 dB). */
export function conditionWord(db: number): 'Excellent' | 'Good' | 'Fair' | 'Poor' {
  return db >= 15 ? 'Excellent' : db >= 9 ? 'Good' : db >= 4 ? 'Fair' : 'Poor';
}

/** "7.000 MHz", "14.0 MHz", "28 MHz", "530 kHz". */
export function fmtBandFreq(hz: number): string {
  if (hz >= 1_000_000) {
    const mhz = hz / 1_000_000;
    return (mhz === Math.floor(mhz) ? mhz.toFixed(0) : mhz.toFixed(mhz < 10 ? 3 : 1)) + ' MHz';
  }
  return Math.round(hz / 1000) + ' kHz';
}

/** " — Conditions: Predicted: Good / Actual: Fair (6 dB)", " — Conditions: Predicted: Good", or '' when this
 *  receiver has nothing to say about the band. */
export function vibeConditionsTail(cond: BandConditions | null | undefined, bandLabel: string | undefined): string {
  if (!cond || !bandLabel) return '';
  const meas = cond.measured[bandLabel];
  const pred = cond.predicted[bandLabel];
  if (meas !== undefined) {
    return ` — Conditions: Predicted: ${pred || '—'} / Actual: ${conditionWord(meas)} (${meas.toFixed(0)} dB)`;
  }
  return pred ? ` — Conditions: Predicted: ${pred}` : '';
}

/** The whole announcement. `multi` = more than one band covers this frequency (only then is the ITU region worth
 *  saying); `tail` = a conditions tail (vibeConditionsTail, or the app's UberSDR equivalent). */
export function bandCrossingMessage(band: { name: string; lo: number; hi: number }, multi: boolean,
                                    region: number | null | undefined, tail = ''): string {
  return `${band.name} · ${fmtBandFreq(band.lo)}–${fmtBandFreq(band.hi)}`
       + (multi && region ? ` (ITU R${region})` : '')
       + tail;
}
