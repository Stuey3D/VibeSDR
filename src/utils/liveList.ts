/** ★★★ beta98 A LIVE LIST NEVER MOVES THE SATELLITES PANEL (Stuart 11-28) — the pure half of the app's LiveBox
 *  (src/components/SatellitePanel.tsx): the row height a box is sized in, and stable keys for plain lines. */

/** s.mono's lineHeight — a LiveBox is `rows` of these tall. */
export const LIVE_ROW_H = 15;

/** Stable keys for plain lines (newest first): a line's key is its text + its occurrence, so a line keeps its key as new
 *  lines arrive above it — the anchoring (maintainVisibleContentPosition) needs that; an index key would make every row
 *  "new" each time one is added. */
export function lineKeys(lines: string[]): string[] {
  const seen = new Map<string, number>();
  return lines.map((l) => { const n = seen.get(l) ?? 0; seen.set(l, n + 1); return `${l}#${n}`; });
}
