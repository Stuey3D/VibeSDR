/**
 * sameList.ts — ★★ b98 (Stuart 11-28, the XCover "laggy and sticking" waterfall in SATELLITE): is a freshly built list
 * the SAME list, element for element (by identity)? A once-a-second timer that rebuilds an array with `.filter()` and
 * hands it to setState re-renders the whole screen every second even when nothing in it changed — and on the app's JS
 * path (iOS, the Mac) the waterfall's fixed output clock is pumped from that same JS thread, so every needless render is
 * a gap in the scroll followed by a two-row catch-up. Keep the old array when this says the new one is the same.
 * Pure — scripts/test_same_list.ts.
 */
export function sameList<T>(a: readonly T[] | null | undefined, b: readonly T[] | null | undefined): boolean {
  if (a === b) return true;
  if (!a || !b || a.length !== b.length) return false;
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
  return true;
}
