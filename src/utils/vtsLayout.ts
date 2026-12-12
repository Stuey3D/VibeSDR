/**
 * ★★★ THE STATION STRIP'S (VTS) FIXED LAYOUT (Stuart, 12-12, the Mac at a ~590 pt strip on Horizon 104.7):
 *   ◄ [RDS mark][flag] | text window | [TP TA AF] ►
 *  "the scrolling should happen inside the RDS icon/flag and the TA TP AF icons, those icons are only meant to go when
 *  the screen is too small to show them … the text for the RDS should scroll between them like a real VFD would."
 *
 *  The side blocks stay whatever the TEXT is. They drop only when the STRIP is too narrow for them plus a text window
 *  of VTS_MIN_CELLS characters. ★ The fault: the old rule compared the LINE's width with the room beside the sides
 *  (needW > withSides), so a long RadioText ("… THE HOME OF TONY AND EMMA AT BREAKFAS…") threw the RDS mark, flag and
 *  TP·TA·AF off a wide strip while a short one kept them, and the window jumped width (restarting the scroll) as
 *  the line changed. Text length is never an input here.
 *
 *  Pure (no React Native) so scripts/test_vts_layout.ts can run it under node.
 */

/** The smallest text window, in the strip's own character cells, the side blocks are kept for. 16 cells drops them
 *  on every phone upright (~9–14 cells of room beside them) and keeps them on any tablet, Mac window or landscape
 *  phone (a 590 pt strip leaves ~31 cells). */
export const VTS_MIN_CELLS = 16;
/** The plain (non-VFD) strip's cell: an average character of its 16 pt Atkinson Hyperlegible line. */
export const VTS_PLAIN_CELL = 9;
/** Points of spare the window must have before hidden sides come BACK (a re-measure a few points out never loops). */
export const VTS_SIDES_HYSTERESIS = 24;

/**
 * Should the strip draw the text alone (side blocks dropped)? Width only.
 * @param areaW     the text window's width as laid out NOW (with the sides if they are shown, without if hidden)
 * @param textOnly  whether the sides are hidden now
 * @param sidesW    the room the sides take when shown (their last measurement, mirrored as laid out)
 * @param cellW     one character cell of the strip's font
 */
export function vtsTextOnly(areaW: number, textOnly: boolean, sidesW: number, cellW: number): boolean {
  if (!(areaW > 0) || !(cellW > 0)) return textOnly;   // not measured yet: leave it as it is
  const withSides = textOnly ? areaW - sidesW : areaW;
  const need = VTS_MIN_CELLS * cellW + (textOnly ? VTS_SIDES_HYSTERESIS : 0);
  return withSides < need;
}

/**
 * ★ REDUCE MOTION on a VFD strip: no stepping — the window shows the line's start with an ellipsis in its last cell(s).
 *  Dot (Doto has U+2026): one '…' cell. 14-segment (DSEG14 has no '…'): the last three cells are lone decimal points
 *  ('!' = the all-off cell, '.' rides on it), which reads as ". . ." on the glass. A line that fits is untouched.
 */
export function vfdEllipsize(cells: string[], n: number, seg: boolean): string[] {
  if (n <= 0 || cells.length <= n) return cells;
  const out = cells.slice(0, n);
  if (seg) { for (let i = Math.max(0, n - 3); i < n; i++) out[i] = '!.'; }
  else out[n - 1] = '…';
  return out;
}
