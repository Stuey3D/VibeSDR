/**
 * ★★ b101 THE GALLERY'S DX KEY AND SEARCH (Stuart 12-04: "add a DX button, that would be great" — the RX888 background-decodes
 * Tokyo JMH, Guangzhou XSQ, Bangkok HSW64 and Boston NMF among dozens of everyday Pinneberg / Northwood charts, and Tokyo
 * was missed in the list). ONE copy of the rules for both clients: the web (galleryPanel.ts) and the app (GalleryOverlay).
 *
 * The server measures each item's transmitter distance (vibe_gallery_dx.h — WEFAX and NAVTEX from the station the title
 * names and the receiver's place; NDB cards are left out, Stuart 12-04) and sends it as the item's "dx" (km). It
 * filters and sorts for us: gallery.json ?dx=<km> (only items at least that far), ?sort=dx (furthest first), ?find=<words>
 * (title, frequency, a WEFAX station's country — every word, any case; q= was already the quality filter). Each narrows
 * the page and its "total", so the pager keeps working. Its answer says "dxMax" (the furthest measured item in the whole
 * gallery, km) and "find":true.
 *
 * ★ NO DEAD CONTROLS (AGENTS.md): an older server sends neither — no DX key and no search box. A server that has measured
 *   nothing as far as the nearest threshold (1,000 km; no place set, or only local stations) draws no DX key either: every
 *   choice would show an empty list.
 *
 * Pure: no React, no DOM, no fetch — scripts/test_gallery_dx.ts.
 */

/** The DX thresholds the menu offers, km. */
export const GALLERY_DX_STEPS = [1000, 2000, 5000] as const;
export const GALLERY_DX_DEFAULT = 2000;
/** The threshold, remembered per device (localStorage / AsyncStorage). DX on / off is this visit's only. */
export const GALLERY_DX_KEY = 'vibesdr.galleryDxKm';

/** A remembered threshold, or the default. */
export function galleryDxOf(saved: string | number | null | undefined): number {
  const n = Number(saved);
  return (GALLERY_DX_STEPS as readonly number[]).includes(n) ? n : GALLERY_DX_DEFAULT;
}

/** 9560 → "9,560". */
export function galleryKm(n: number): string {
  return String(Math.max(0, Math.round(n || 0))).replace(/\B(?=(\d{3})+(?!\d))/g, ',');
}

/** Does this server measure distances? (It says "dxMax", even 0.) */
export function galleryKnowsDx(j: { dxMax?: unknown } | null | undefined): boolean {
  return typeof j?.dxMax === 'number' && Number.isFinite(j.dxMax);
}
/** Is the DX key drawn? Only for a server that measures, with at least one item past the nearest threshold. */
export function galleryDxShown(j: { dxMax?: unknown } | null | undefined): boolean {
  return galleryKnowsDx(j) && (j!.dxMax as number) >= GALLERY_DX_STEPS[0];
}
/** Does this server search? ("find":true.) */
export function galleryKnowsFind(j: { find?: unknown } | null | undefined): boolean {
  return j?.find === true;
}

/** What is typed, as sent: trimmed, inner spaces folded, at most 80 characters ('' = no search). */
export function galleryFindClean(s: string | null | undefined): string {
  return String(s ?? '').replace(/\s+/g, ' ').trim().slice(0, 80);
}

export interface GalleryDxView {
  /** The DX key is on. */
  dx: boolean;
  /** Its threshold, km. */
  dxKm: number;
  /** Furthest first (only while DX is on). */
  far: boolean;
  /** The search box's text. */
  find: string;
  /** ★★ 12-13 STRONGEST FIRST (the NEWEST | STRONGEST key) — by the record's SNR over what its decoder needs; wins over
   *  furthest first. Sent only to a server that answers "snrSort":true (galleryKnowsSnrSort). */
  strong?: boolean;
}

/** ★★ 12-13 Does this server order by signal? ("snrSort":true — Stuart: "I am having to scroll to find the ones with a
 *  decent image".) An older server is never sent sort=snr, so its list never claims an order it did not apply. */
export function galleryKnowsSnrSort(j: { snrSort?: unknown } | null | undefined): boolean {
  return j?.snrSort === true;
}
export const GALLERY_NEWEST_LABEL = 'NEWEST';
export const GALLERY_STRONGEST_LABEL = 'STRONGEST';
export const GALLERY_STRONGEST_HINT = 'Best signal first — by how far each item\'s signal was above what its decoder needs';

/** The query's part for the view — "&dx=2000&sort=dx&find=tokyo" — only what is on, and only what the server knows
 *  (`dxOk` / `findOk`: an older server is never sent a filter it would ignore while the list claimed to be filtered). */
export function galleryViewQuery(v: GalleryDxView, dxOk: boolean, findOk: boolean, snrOk = false): string {
  let q = '';
  const strong = snrOk && !!v.strong;
  if (dxOk && v.dx) q += `&dx=${galleryDxOf(v.dxKm)}${v.far && !strong ? '&sort=dx' : ''}`;
  if (strong) q += '&sort=snr';
  const f = findOk ? galleryFindClean(v.find) : '';
  if (f) q += `&find=${encodeURIComponent(f)}`;
  return q;
}

/** The badge on a card and in the item view — "DX 9,560 km" — for an item at least `km` away (the DX threshold, so a
 *  rare catch stands out even with the key off); '' otherwise or when the item was not measured. */
export function galleryDxBadge(dx: unknown, km: number): string {
  const d = Number(dx);
  return Number.isFinite(d) && d > 0 && d >= galleryDxOf(km) ? `DX ${galleryKm(d)} km` : '';
}

/** ★★ 12-04 (Stuart) THE DISTANCE, ONCE, ON EVERY ITEM THAT HAS ONE: past the DX threshold the highlighted DX badge
 *  ("DX 9,555 km", galleryDxBadge); under it a plain, unhighlighted chip ("1,600 km"). Never both, and never the
 *  title's own figure as well (galleryTitleText). null = the item was not measured (an older server, no place set,
 *  no known transmitter — NDB is never measured). */
export function galleryDistChip(dx: unknown, km: number): { text: string; dx: boolean } | null {
  const d = Number(dx);
  if (!(Number.isFinite(d) && d > 0)) return null;
  const badge = galleryDxBadge(d, km);
  return badge ? { text: badge, dx: true } : { text: `${galleryKm(d)} km`, dx: false };
}

/** ★★ 12-04 The title as a list line or the item view shows it: a NAVTEX title's own "· DX 2,600 km" (the station table's
 *  rounded figure — "M · Istanbul, Turkey 🇹🇷 · DX 2,600 km · Nav warning · #58") dropped when the item carries its
 *  measured `dx` (2,570), the one the DX badge shows: two different distances side by side read as a fault. Servers from
 *  this build leave it out themselves; this is for the items an older one wrote. An item without `dx` keeps its title. */
export function galleryTitleText(title: string, dx: unknown): string {
  const d = Number(dx);
  if (!title || !(Number.isFinite(d) && d > 0)) return title;
  return title.replace(/ \u00b7 DX [0-9][0-9,]* km(?= \u00b7 |$)/, '');
}

/** The key's own word: "DX ≥ 2,000 KM". */
export function galleryDxLabel(km: number): string { return `DX ≥ ${galleryKm(galleryDxOf(km))} KM`; }
/** Its menu's rows: "1,000 km" … */
export function galleryDxStepLabel(km: number): string { return `${galleryKm(km)} km`; }
export const GALLERY_DX_HINT = 'Only items from transmitters at least this far away — WEFAX and NAVTEX stations. '
  + 'Measured from this server’s own location.';
export const GALLERY_FAR_LABEL = 'FURTHEST FIRST';
export const GALLERY_FIND_PLACEHOLDER = 'Search: station, call sign or frequency';

/** The view in words, for the delete's confirm and the empty list: "DX ≥ 2,000 km · matching “tokyo”". */
export function galleryViewWords(v: GalleryDxView, dxOk: boolean, findOk: boolean): string {
  const parts: string[] = [];
  if (dxOk && v.dx) parts.push(`DX ≥ ${galleryKm(galleryDxOf(v.dxKm))} km`);
  const f = findOk ? galleryFindClean(v.find) : '';
  if (f) parts.push(`matching “${f}”`);
  return parts.join(' · ');
}

/** The empty list under the view, or '' (no view on — the caller's own words). */
export function galleryViewEmpty(v: GalleryDxView, dxOk: boolean, findOk: boolean): string {
  const w = galleryViewWords(v, dxOk, findOk);
  if (!w) return '';
  return `Nothing ${w} here${dxOk && v.dx && galleryDxOf(v.dxKm) > GALLERY_DX_STEPS[0] ? ' — try a shorter DX distance' : ''}.`;
}

/** The footer under a view: the view's own count first — "3 items DX ≥ 2,000 km — " + the usual footer. No view (or an
 *  older server with no "total"): the usual footer alone. */
export function galleryViewFooter(total: number | undefined, v: GalleryDxView, dxOk: boolean, findOk: boolean, base: string): string {
  const w = galleryViewWords(v, dxOk, findOk);
  if (!w || typeof total !== 'number') return base;
  return `${galleryKm(total)} item${total === 1 ? '' : 's'} ${w} \u2014 ${base}`;
}
