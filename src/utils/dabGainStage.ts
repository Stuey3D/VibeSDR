/**
 * dabGainStage.ts — ★★ 12-12 THE DAB GAIN'S STAGE IN THE SIGNAL LINE (Stuart: "a Gain Level Settling message" — the stutter
 * while a block's gain settles read as a fault). The app's twin of the web's main.ts dabGainLine (c200ae5cd, 9bda74bdc).
 *
 * The server sends `{"type":"dabgain","stage":"settling"|"set"|"saved"|"","db":x}` on change only (vibe_dab_agc_impl.inc
 * dabGainStageSend). Shown: "Setting the gain…" while it moves, then "Gain set 1.4 dB" or "Saved gain 1.4 dB" (a block
 * opened at its remembered gain) for DAB_GAIN_FRESH_MS, then nothing. It goes BEFORE the meter's detail — a long detail
 * ("No audio reaching you · 98 % frames bad") pushed it off the line (9bda74bdc).
 */

export type DabGainStage = { stage: string; db: number; at: number };

/** How long "Gain set" / "Saved gain" stays on the line (the web's 6 s). */
export const DAB_GAIN_FRESH_MS = 6000;

/** The server's `dabgain` message → the stage, or null (not one). `at` = the caller's clock (ms). */
export function parseDabGain(msg: unknown, at: number): DabGainStage | null {
  const m = msg as { type?: unknown; stage?: unknown; db?: unknown } | null;
  if (!m || m.type !== 'dabgain') return null;
  return { stage: String(m.stage ?? ''), db: Number(m.db), at };
}

/** The line's words for a stage at `now` (ms, the same clock as `at`), '' when there is nothing to say. */
export function dabGainLine(g: DabGainStage | null | undefined, now: number): string {
  if (!g) return '';
  const fresh = now - g.at < DAB_GAIN_FRESH_MS;
  const db = Number.isFinite(g.db) ? g.db.toFixed(1) : '';
  if (g.stage === 'settling') return 'Setting the gain…';
  if (g.stage === 'set' && fresh) return `Gain set ${db} dB`;
  if (g.stage === 'saved' && fresh) return `Saved gain ${db} dB`;
  return '';
}

/** The meter's detail slot with the gain's stage FIRST: "Setting the gain… · 3 % frames lost", or either alone. */
export function withDabGain(detail: string | undefined, gainLine: string): string | undefined {
  const s = [gainLine, detail].filter(Boolean).join(' · ');
  return s || undefined;
}
