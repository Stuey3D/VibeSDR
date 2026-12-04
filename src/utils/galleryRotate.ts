/**
 * ★★ b101 ROTATE in the gallery's item viewer (Stuart 12-04: the DWD Pinneberg schedule on 7880 kHz is sent turned 90°, so
 * its text runs sideways). ONE copy of the rules for the web (galleryPanel.ts) and the app (GalleryOverlay).
 *
 * ★ Each press turns the picture 90° clockwise: 0 → 90 → 180 → 270 → 0. The server turns it (gallery/file/<png>?rot=90,
 *   vibe_gallery_rotate.h) — what is shown, zoomed and downloaded are the same picture, a strip or a map outline turns
 *   with it, and the saved original is never changed. A server that can (gallery.json "rot":true) is the only one
 *   offered the key: an older one would ignore ?rot= (no dead controls, AGENTS.md). PNGs only (SSDV JPEGs are upright).
 * ★ Remembered per ITEM on this device (localStorage / AsyncStorage, the newest 300). A per-STATION default was left out:
 *   Pinneberg's charts are upright and only its schedule is sideways, so "always rotate Pinneberg" would turn the charts.
 *
 * Pure — scripts/test_gallery_rotate.ts.
 */

export const GALLERY_ROT_KEY = 'vibesdr.galleryRot';
/** How many items' turns are remembered (the oldest forgotten first). */
export const GALLERY_ROT_KEEP = 300;
export type GalleryRot = 0 | 90 | 180 | 270;
/** item name → its turn; insertion order = oldest first. */
export type GalleryRots = Record<string, GalleryRot>;

const ok = (d: unknown): d is GalleryRot => d === 0 || d === 90 || d === 180 || d === 270;

/** The next turn, clockwise. */
export function galleryRotNext(d: number): GalleryRot {
  const n = ((Math.round(d / 90) * 90 + 90) % 360 + 360) % 360;
  return ok(n) ? n : 0;
}
/** The stored map (a JSON string) → a clean map; junk → {}. */
export function galleryRotsOf(saved: string | null | undefined): GalleryRots {
  if (!saved) return {};
  try {
    const j = JSON.parse(saved);
    if (!j || typeof j !== 'object' || Array.isArray(j)) return {};
    const out: GalleryRots = {};
    for (const [k, v] of Object.entries(j)) if (k && ok(v) && v) out[k] = v;
    return out;
  } catch { return {}; }
}
/** An item's turn (0 when none). */
export function galleryRotOf(rots: GalleryRots, f: string): GalleryRot {
  return rots[f] ?? 0;
}
/** The map with `f` set to `d` — 0 forgets it; the item moves to the newest; past GALLERY_ROT_KEEP the oldest go. */
export function galleryRotSet(rots: GalleryRots, f: string, d: GalleryRot): GalleryRots {
  const out: GalleryRots = {};
  for (const [k, v] of Object.entries(rots)) if (k !== f) out[k] = v;
  if (d) out[f] = d;
  const keys = Object.keys(out);
  for (let i = 0; i < keys.length - GALLERY_ROT_KEEP; i++) delete out[keys[i]];
  return out;
}
/** Can this item be turned on this server? (A PNG, and the server says "rot":true.) */
export function galleryRotOk(f: string, server: { rot?: unknown } | null | undefined): boolean {
  return /\.png$/i.test(f) && server?.rot === true;
}
/** The query's part: "rot=90" ('' unturned) — added to a picture's URL for showing AND for downloading. */
export function galleryRotQuery(d: number): string { return ok(d) && d ? `rot=${d}` : ''; }
/** A URL with the turn added ("…png?vs=…&rot=90"). */
export function galleryRotUrl(url: string, d: number): string {
  const q = galleryRotQuery(d);
  return q ? `${url}${url.includes('?') ? '&' : '?'}${q}` : url;
}
/** The key's word: "ROTATE" / "ROTATE 90°". */
export function galleryRotLabel(d: number): string { return d ? `ROTATE ${d}°` : 'ROTATE'; }
export const GALLERY_ROT_HINT = 'Turn the picture 90° clockwise (the DWD schedule is sent sideways). DOWNLOAD saves it as shown; the original is never changed.';
