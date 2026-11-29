/** ★ Recorded, but never consulted to gate the tour — see tutorial.ts' header. It exists so a future "you have not seen
 *  the tutorial" nudge has something to read, and so the button can say "View tutorial again" to somebody who has.
 *  ★★ b100 page diet: its own file, so the start gate can word its button without the tour's code (lazy/tourLazy.ts). */
export const SEEN_KEY = 'vibe.webTutorialSeen';
export function tutorialSeen(): boolean {
  try { return localStorage.getItem(SEEN_KEY) === '1'; } catch { return false; }
}
