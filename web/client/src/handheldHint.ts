/**
 * handheldHint.ts — b101 web trim: the one question the page asks about the R36S handheld before it knows it is one.
 * `?handheld` in the address (the image's Cog URL) is the only way handheld.ts is ever fetched (main.ts hhMod); every
 * other visitor's first visit no longer carries the handheld profile, its menus or its map picker.
 */
export function handheldHinted(): boolean {
  try { return new URLSearchParams(location.search).has('handheld'); } catch { return false; }
}
