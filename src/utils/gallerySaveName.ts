// gallerySaveName.ts — 12-14 THE NAME A GALLERY ITEM IS SAVED UNDER, one rule for both clients: the web's DOWNLOAD
// (an <a download="…">, galleryPanel.ts) and the app's OPEN / SAVE (a file in the cache dir handed to the share sheet,
// GalleryOverlay.tsx). Before this the app opened the system browser, which named the file from the URL.
// ★ PURE (no React Native, no DOM): scripts/test_gallery_save_name.ts.
import { galleryAlignDownloadName, type GalleryAlign } from './galleryAlign';

/** The picture (or text) as shown: "… aligned.png" when shifted, "… rotated 90.png" when turned. `name` = the item's
 *  own name (it.dn — "WEFAX Northwood 2026-12-14 0600.png") or its file. */
export function galleryPicName(name: string, align: GalleryAlign, rot: number): string {
  const n = galleryAlignDownloadName(name, align);
  return rot ? n.replace(/\.png$/i, '') + ` rotated ${rot}.png` : n;
}
/** The picture with its SNR strip down the left: "… SNR strip.png", "… SNR strip rotated 90.png". */
export function galleryStripName(name: string, rot: number): string {
  return name.replace(/\.png$/i, '') + ' SNR strip' + (rot ? ` rotated ${rot}` : '') + '.png';
}
/** The sky plot's picture. */
export const GALLERY_SKY_NAME = 'Sky plot.png';
/** A name made safe as ONE file in a folder (the app's cache file): no path separators or characters a file system
 *  refuses; never empty, never a dot file. The words people read stay as they are. */
export function galleryFileSafe(name: string, fallback = 'gallery item'): string {
  const s = String(name ?? '').replace(/[\\/:*?"<>|\u0000-\u001f]+/g, ' ').replace(/\s+/g, ' ').trim().replace(/^\.+/, '').slice(0, 120).trim();
  return s || fallback;
}
