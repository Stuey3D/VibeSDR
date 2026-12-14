/**
 * ismCaps.ts — ★★★ 12-14 THE ISM GALLERY'S BOUNDS, one rule for the web client (web/client/src/ism.ts) and the app
 * (src/services/ism.ts). Both kept their own copy of the "stations received" parser and the day-card merge, each with a
 * fixed cut the server had long outgrown: 500 rows a day card (the server keeps 5000 — vibe_ism_gallery.h kMaxNodes) and
 * 2000 nodes merged (the map ceiling — mapCeiling.ts — is 4 096 … 32 768 by the device's memory).
 *
 * ★★ NOTHING IS CUT SILENTLY (Stuart 11-29: "any limits like that on any map need to be removed"): a day card's own
 *    "Not listed: N" line (the server's trim past its table) and anything the client drops past its ceiling ride on the
 *    node list as `notListed`, and the map's status says "Not listed: N".
 */
import { clientMapRows } from './mapCeiling';

/** The rows a "stations received" day card can hold — the server's own table (vibe_ism_gallery.h kMaxNodes). */
export const ISM_CARD_ROWS = 5000;

/** The server's own trim on a day card: "Not listed:   123 (this card keeps …)" → 123; 0 when the card lists every node. */
export function ismCardNotListed(body: string): number {
  const m = /^Not listed:\s+(\d+)/m.exec(body);
  const n = m ? Number(m[1]) : 0;
  return Number.isFinite(n) && n > 0 ? n : 0;
}

/** The node list with what it does NOT list riding on it (non-enumerable: a copy or a filter is a new list and drops it). */
export function ismWithNotListed<T>(list: T[], n: number): T[] {
  Object.defineProperty(list, 'notListed', { value: Math.max(0, Math.round(n) || 0), enumerable: false, configurable: true, writable: true });
  return list;
}
/** How many nodes a list from ismNodesParse / ismGalMerge left out (0 when none, or for any other list). */
export function ismNotListed(list: readonly unknown[] | null | undefined): number {
  const n = list ? (list as { notListed?: unknown }).notListed : 0;
  return typeof n === 'number' && n > 0 ? n : 0;
}
/** The status words: "Not listed: 1,234" — '' when nothing was left out. */
export function ismNotListedWords(n: number): string {
  return n > 0 ? `Not listed: ${Math.round(n).toLocaleString('en-GB')}` : '';
}

/** How many nodes the day cards merge into, on this device — its map ceiling, never below a full day card. */
export function ismMergeCeiling(): number {
  return Math.max(ISM_CARD_ROWS, clientMapRows());
}
