/**
 * listSections.ts — ★★★ 12-14 THE SECTION HEADINGS IN A MIXED LIST (the AIR & SEA map's SHIPS / NAVTEX / NAVAIDS tabs),
 * one set of words for the web client (main.ts shipCompose / asRender, its `.sec` rows) and the app (TrackRow `sec`, drawn
 * by MapChrome). A heading is a row of the list that is never a stop for the pad, never picked, never counted.
 * ★ PURE: no React Native — node runs it.
 */
import type { TrackRow } from './tracks';

export const SEC_WORDS = {
  shipsNow: 'SHIPS — HEARD NOW',
  shipsStore: 'SHIPS — FROM THE SHIP STORE',
  ships: 'SHIPS',
  dsc: 'DSC',
  coast: 'DSC COAST STATIONS',
  coastShips: 'SHIPS IN COAST-STATION CALLS — NO POSITION SENT',
  navst: 'NAVTEX STATIONS',
  weather: 'WEATHER — LATEST PER SEA AREA',
  warnings: 'WARNINGS',
  ndbLive: 'NDB — BEACONS HEARD',
  ndbHeard: 'NDB BEACONS — HEARD BY THIS SERVER',
  vorMem: 'VOR STATIONS — REMEMBERED',
} as const;

/** A heading row ('head': the section's name) or a line of words in the list ('note': the VOR FIX, "N of M shown"). */
export function secRow(text: string, kind: 'head' | 'note' = 'head'): TrackRow {
  return { key: `sec:${kind}:${text}`, colour: '', flag: '', name: text, second: '', sp: '', trend: 0, range: '', brg: '', noPos: true, age: '', em: false, sec: kind };
}
/** A section: its heading, then its rows — nothing at all when it has none (or no heading when `head` is false). */
export function withSec(title: string, rows: TrackRow[], head = true): TrackRow[] {
  return rows.length ? (head ? [secRow(title), ...rows] : rows) : [];
}
/** The rows that are things (the tab's count, the page bar's total) — headings and notes are not. */
export function rowsCount(rows: readonly TrackRow[]): number {
  let n = 0;
  for (const r of rows) if (!r.sec) n++;
  return n;
}
/** ★ The web's shipCompose rule: in a list that mixes layers (`many`), a layer's rows under its heading — an empty layer's
 *  words under it where it has some to say; one layer alone = its rows as they are (the list's own empty words). */
export function secList(many: boolean, title: string, rows: TrackRow[], empty = ''): TrackRow[] {
  if (!many) return rows;
  return rows.length ? [secRow(title), ...rows] : empty ? [secRow(title), secRow(empty, 'note')] : [];
}
/** ★★★ 12-14 ONE LIST (MapChrome ListIn.order — the AIR & SEA map's AIRCRAFT with ADS-B live): the entries in the order
 *  named (the live rows among the rest, the shared sort); anything not named follows in its own order, nothing dropped. */
export function inOrder<T extends { key: string }>(all: readonly T[], order: readonly string[] | undefined): T[] {
  if (!order?.length) return all.slice();
  const by = new Map(all.map((x) => [x.key, x]));
  const out: T[] = [];
  for (const k of order) { const x = by.get(k); if (x) { out.push(x); by.delete(k); } }
  for (const x of all) if (by.has(x.key)) { out.push(x); by.delete(x.key); }
  return out;
}
