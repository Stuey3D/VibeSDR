/**
 * ★★ b101 SHIFT + SLANT for a WEFAX chart in the gallery's item viewer (Stuart 12-04: a weak chart the server could not align
 * comes out split round its margin bar, or leaning). ONE copy of the rules for the web (galleryPanel.ts) and the app
 * (GalleryOverlay).
 *
 * ★ SHIFT (px) moves the picture left round the line (it wraps): a bar 1200 px across is put at the edge by SHIFT 1200 + half
 *   its width. SLANT (px per 1000 lines) straightens a chart that leans: line y moves a further slant·y/1000 px. The server
 *   does it (gallery/file/<png>?shift=&slant=, vibe_gallery_shift.h) BEFORE a strip or a turn, so what is shown, zoomed and
 *   downloaded are one picture, a WITH STRIP / ROTATE download carries it, and the saved original is never changed.
 * ★ Only on a WEFAX chart (a PNG whose kind is "wefax") from a server that says "al":true — an older one would ignore the
 *   query (no dead controls, AGENTS.md).
 * ★ Remembered per ITEM on this device (localStorage / AsyncStorage, the newest 300) — as ROTATE (galleryRotate.ts).
 *
 * Pure — scripts/test_gallery_align.ts.
 */

export const GALLERY_ALIGN_KEY = 'vibesdr.galleryAlign';
export const GALLERY_ALIGN_KEEP = 300;
/** Bounds: a shift past a line's width wraps on the server anyway; ±300 px / 1000 lines is a lean no chart has. */
export const GALLERY_SHIFT_MAX = 8000;
export const GALLERY_SLANT_MAX = 300;
/** The keys' steps: SHIFT ◀◀ ◀ ▶ ▶▶ and SLANT ◀◀ ◀ ▶ ▶▶. */
export const GALLERY_SHIFT_STEPS = [-100, -10, 10, 100] as const;
export const GALLERY_SLANT_STEPS = [-10, -1, 1, 10] as const;
/** How long the viewer waits after the last press before asking the server for the picture again (ms). */
export const GALLERY_ALIGN_SETTLE_MS = 350;

export interface GalleryAlign { s: number; k: number }
export type GalleryAligns = Record<string, GalleryAlign>;
export const GALLERY_ALIGN_NONE: GalleryAlign = { s: 0, k: 0 };

const clampInt = (v: unknown, max: number): number | null => {
  if (typeof v !== 'number' || !Number.isFinite(v)) return null;
  return Math.max(-max, Math.min(max, Math.round(v)));
};
/** A clean value, or null when it is not one. */
export function galleryAlignClean(a: unknown): GalleryAlign | null {
  if (!a || typeof a !== 'object') return null;
  const s = clampInt((a as { s?: unknown }).s ?? 0, GALLERY_SHIFT_MAX), k = clampInt((a as { k?: unknown }).k ?? 0, GALLERY_SLANT_MAX);
  return s === null || k === null ? null : { s, k };
}
export function galleryAlignIsNone(a: GalleryAlign | null | undefined): boolean { return !a || (!a.s && !a.k); }
/** The stored map (a JSON string) → a clean map; junk → {}. */
export function galleryAlignsOf(saved: string | null | undefined): GalleryAligns {
  if (!saved) return {};
  try {
    const j = JSON.parse(saved);
    if (!j || typeof j !== 'object' || Array.isArray(j)) return {};
    const out: GalleryAligns = {};
    for (const [f, v] of Object.entries(j)) { const a = galleryAlignClean(v); if (f && a && !galleryAlignIsNone(a)) out[f] = a; }
    return out;
  } catch { return {}; }
}
/** An item's shift + slant (none when nothing is remembered). */
export function galleryAlignOf(m: GalleryAligns, f: string): GalleryAlign { return m[f] ?? GALLERY_ALIGN_NONE; }
/** The map with `f` set to `a` — none forgets it; the item moves to the newest; past GALLERY_ALIGN_KEEP the oldest go. */
export function galleryAlignSet(m: GalleryAligns, f: string, a: GalleryAlign): GalleryAligns {
  const out: GalleryAligns = {};
  for (const [k, v] of Object.entries(m)) if (k !== f) out[k] = v;
  const c = galleryAlignClean(a);
  if (c && !galleryAlignIsNone(c)) out[f] = c;
  const keys = Object.keys(out);
  for (let i = 0; i < keys.length - GALLERY_ALIGN_KEEP; i++) delete out[keys[i]];
  return out;
}
/** A press: `what` moved by `step` (clamped). */
export function galleryAlignNudge(a: GalleryAlign, what: 's' | 'k', step: number): GalleryAlign {
  const n = { ...a, [what]: a[what] + step };
  return galleryAlignClean(n) ?? a;
}
/** Can this item be shifted / straightened here? A WEFAX PNG, and the server says "al":true. */
export function galleryAlignOk(it: { f: string; k?: string } | null | undefined, server: { al?: unknown } | null | undefined): boolean {
  return !!it && /\.png$/i.test(it.f) && (it.k === 'wefax' || /-wefax-/i.test(it.f)) && server?.al === true;
}
/** The query's part: "shift=120&slant=-8" ('' when none). */
export function galleryAlignQuery(a: GalleryAlign | null | undefined): string {
  const c = galleryAlignClean(a);
  if (!c) return '';
  return [c.s ? `shift=${c.s}` : '', c.k ? `slant=${c.k}` : ''].filter(Boolean).join('&');
}
/** A URL with the shift + slant added (for showing AND downloading). */
export function galleryAlignUrl(url: string, a: GalleryAlign | null | undefined): string {
  const q = galleryAlignQuery(a);
  return q ? `${url}${url.includes('?') ? '&' : '?'}${q}` : url;
}
/** The readout: "SHIFT +120 px · SLANT −8" / "as saved". */
export function galleryAlignLabel(a: GalleryAlign): string {
  if (galleryAlignIsNone(a)) return 'as saved';
  const sg = (v: number) => (v > 0 ? `+${v}` : v < 0 ? `−${-v}` : '0');
  return `SHIFT ${sg(a.s)} px · SLANT ${sg(a.k)}`;
}
/** The download's name: "… aligned.png" when moved. */
export function galleryAlignDownloadName(name: string, a: GalleryAlign): string {
  return galleryAlignIsNone(a) ? name : name.replace(/\.png$/i, '') + ' aligned.png';
}
export const GALLERY_SHIFT_HINT = 'Move the chart round its line (it wraps) — put a margin bar at the edge. DOWNLOAD saves it as shown; the original is never changed.';
export const GALLERY_SLANT_HINT = 'Straighten a leaning chart: pixels per 1000 lines. DOWNLOAD saves it as shown; the original is never changed.';
