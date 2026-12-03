/**
 * ★★ A PS THAT IS THE ENCODER'S FACTORY DEFAULT, NOT A STATION NAME (Stuart, 2026-12-03).
 *
 * Some stations never set their RDS encoder's Programme Service name, so it sends whatever the box shipped with —
 * Sloper's Italian local on 101.0 MHz (PI 5264) sends "* RDS *" while its RadioText is real ("AMICA (2026)"). Shown
 * bare, "* RDS *" reads as the station's name. It is still SHOWN AS RECEIVED (it is what is on air, and an FM-DXer
 * logs it), but labelled: "* RDS * (No Station Name)".
 *
 * ★ Display only. The raw PS stays the data everywhere (the DX log, the server, the stores); the label is added where a
 *   name is DRAWN as text. Never on a VFD / 14-segment strip — those show the PS as received, with nothing appended.
 * ★ Deliberately CONSERVATIVE: only values no real station could be called. "RDS FM", "RADIO", "R.D.S." are names.
 * ★ Pure, shared by the web client (web/client/src/main.ts) and the app; tested by scripts/test_ps_placeholder.ts.
 */

/** What is appended to a placeholder PS. */
export const PS_NO_NAME_NOTE = '(No Station Name)';

/** The encoder defaults, spaces removed and upper-cased: "* RDS *", "*RDS*", "* RDS*", "-RDS-", "RDS", "RDS ON". */
const DEFAULT_RE = /^(?:[*-]?RDS[*-]?|RDSON)$/;
/** One punctuation character repeated ("--------", "********", "........"); letters and digits never qualify. */
const SAME_PUNCT_RE = /^([^\p{L}\p{N}\s])\1*$/u;

/** True when a PS is an encoder's factory default or filler rather than a name (empty / all spaces counts). */
export function psPlaceholder(ps: string | null | undefined): boolean {
  const compact = String(ps ?? '').replace(/\s+/g, '').toUpperCase();
  if (!compact) return true;
  return DEFAULT_RE.test(compact) || SAME_PUNCT_RE.test(compact);
}

/** The PS as it should be DRAWN as text: as received (trimmed), plus the note when it is a placeholder.
 *  An empty / all-space PS gives '' — there is nothing received to show, and callers fall back (RadioText, PI). */
export function psDisplay(ps: string | null | undefined): string {
  const s = String(ps ?? '').trim();
  if (!s) return '';
  return psPlaceholder(s) ? `${s} ${PS_NO_NAME_NOTE}` : s;
}

/** A PS worth using as a station's NAME (logo lookup, auto-naming): '' when it is a placeholder. */
export function psAsName(ps: string | null | undefined): string {
  const s = String(ps ?? '').trim();
  return psPlaceholder(s) ? '' : s;
}
