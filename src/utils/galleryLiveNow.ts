/**
 * galleryLiveNow.ts — ★★ b101 LIVE NOW's three words for the LANDING (galleryOffer.ts): kept apart from galleryLive.ts so the
 * landing's first visit carries these few lines only — the viewer's rules come with the gallery's own chunk.
 */
/** Does this gallery.json answer come from a server that streams items being received? */
export function galleryKnowsLive(j: unknown): boolean { return !!j && typeof j === 'object' && (j as any).live === true; }
/** gallery.json's "liveNow" (0 = none, or an older server). */
export function galleryLiveNow(j: unknown): number {
  const v = galleryKnowsLive(j) ? (j as any).liveNow : 0;
  return typeof v === 'number' && isFinite(v) ? Math.max(0, Math.floor(v)) : 0;
}
/** The landing's GALLERY caption with the live count: "12 today · newest METEOR 3 h ago · 2 live now". */
export function withLiveNow(line: string, liveNow: number): string {
  if (!liveNow) return line;
  const tail = `${liveNow} live now`;
  return line ? `${line} · ${tail}` : tail;
}
