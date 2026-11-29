/**
 * mapText.ts — the two words-helpers the maps share (escape, age), out of mapChrome.ts so that a module which only needs
 * them (tracks.ts: what a ship or a station LOOKS like) does not drag the whole map card system into the first visit.
 * ★★ b100 page diet (Stuart 11-29): mapChrome.ts — the map window, its cards and their CSS, 49 KB of gzip — is loaded the
 *    first time a map opens (lazy/mapChromeLazy.ts); mapChrome re-exports these, so its own API is unchanged.
 */
/** ★★ b96-rangefeed `approx`: words for a position that is not exact (the locator square's centre — rxPosition.ts) */
export type LatLon = { lat: number; lon: number; approx?: string };
export function esc(v: unknown): string {
  return String(v ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]!));
}
export function ago(s: number): string {
  const v = Math.max(0, Math.round(s));
  return v < 5 ? 'now' : v < 60 ? `${v} s` : v < 3600 ? `${Math.round(v / 60)} min` : `${Math.floor(v / 3600)} h ${Math.round((v % 3600) / 60)} min`;
}
