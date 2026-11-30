/* ★★ V12 beta98 MAPS AND GALLERY ON THE LANDING SCREEN AND THE DIRECTORY (Stuart 11-28) — the clients' half of
 * android/app/src/main/cpp/vibe_landing_viewers.h (the server's rule; the words and defaults MUST match it).
 *
 *   landingLinks       'off' · 'maps' · 'maps+gallery'          (default 'maps+gallery' — what the landing always did)
 *   landingLinksWhere  'landing' · 'landing+directory'           (default 'landing')
 *
 * The server publishes the resolved flags (vibeserver.json, the door's /vibeserver/radios, hwinfo): landingMaps,
 * landingGallery, dirMaps, dirGallery. The landing (web main.ts splashViewersOffer, the app's SDRScreen chooser) draws a
 * button only where its flag allows AND its offer has something; an OLDER server sends no flag, which means today's
 * behaviour (the offer alone). Pure — tested in node (scripts/test_landing_links.ts).
 */
export type LandingLinks = 'off' | 'maps' | 'maps+gallery';
export type LandingLinksWhere = 'landing' | 'landing+directory';

export const LANDING_LINKS_OPTIONS: ReadonlyArray<readonly [LandingLinks, string]> = [
  ['off', 'Off'], ['maps', 'Maps only'], ['maps+gallery', 'Maps and gallery'],
];
export const LANDING_WHERE_OPTIONS: ReadonlyArray<readonly [LandingLinksWhere, string]> = [
  ['landing', 'Landing screen only'], ['landing+directory', 'Landing screen and VibeSDR.net directory'],
];

export function normLandingLinks(v: unknown): LandingLinks {
  return v === 'off' || v === 'maps' ? v : 'maps+gallery';
}
export function normLandingWhere(v: unknown): LandingLinksWhere {
  return v === 'landing+directory' ? 'landing+directory' : 'landing';
}

/** The note beside the setting: "Maps and gallery" with a private gallery shows the maps only. '' = no note. */
export function landingLinksNote(what: LandingLinks, galleryPublic: boolean): string {
  return what === 'maps+gallery' && !galleryPublic
    ? 'The gallery is only yours (Everyone may see the gallery is off, at the top of this section), so only the maps are shown.'
    : '';
}

/** The section's one-line summary (the Setup page's summaries say the same). */
export function landingLinksSummary(what: LandingLinks, where: LandingLinksWhere, galleryPublic: boolean): string {
  // ★★ b100 the END of the "Maps and gallery" line (after the size and who sees it) — the Setup page's same words
  if (what === 'off') return 'not on the landing screen';
  const w = what === 'maps' || !galleryPublic ? 'maps' : 'maps and gallery';
  return `${w} on the landing screen${where === 'landing+directory' ? ' and directory' : ''}`;
}

/** The server's rule, mirrored (vibe_landing_viewers.h shown()) — for tests and the app's own server preview. */
export function landingShown(what: LandingLinks, where: LandingLinksWhere, galleryPublic: boolean, galleryHas: boolean, mapsHas: boolean, serverPin = false) {
  const landingMaps = what !== 'off' && mapsHas;
  const landingGallery = what === 'maps+gallery' && galleryPublic && galleryHas;
  const dir = where === 'landing+directory' && !serverPin;   // ★★★ a whole-server PIN: no directory links
  return { landingMaps, landingGallery, dirMaps: dir && landingMaps, dirGallery: dir && landingGallery };
}

/** ★ The landing's gate for one button: the server's published flag (false = never; absent = an older server, the offer
 *  alone) AND the offer's "something to show". */
export function landingButtonOn(flag: unknown, offerShows: boolean): boolean {
  return flag !== false && offerShows;
}

/** The published flags from a vibeserver.json / /vibeserver/radios / hwinfo answer: booleans only, absent stays absent. */
export function landingFlagsOf(j: any): { maps?: boolean; gallery?: boolean; pin?: boolean } {
  const out: { maps?: boolean; gallery?: boolean; pin?: boolean } = {};
  // ★★★ the WHOLE server's PIN (never a radio's own) — absent on an older server (the client asks /vibeserver/auth then)
  if (j && typeof j.landingPin === 'boolean') out.pin = j.landingPin;
  if (j && typeof j.landingMaps === 'boolean') out.maps = j.landingMaps;
  if (j && typeof j.landingGallery === 'boolean') out.gallery = j.landingGallery;
  return out;
}

/** ★★ THE DIRECTORY'S LINKS for one listing (the web directory's viewerLinks, the app's picker row): only the server's own
 *  true (an older server sends nothing). ★★★ The SERVER decides the PIN rule (Stuart 11-28: a whole-server PIN blocks
 *  everything — it sends false then; a radio's own PIN blocks only that radio — it sends true). The listing's `pin` /
 *  the row's needsPin are NOT used: on a one-radio server they also mean that radio's own PIN, which must not hide these. */
export function directoryLinksOf(e: { dirMaps?: unknown; dirGallery?: unknown }): { maps: boolean; gallery: boolean } {
  return { maps: e.dirMaps === true, gallery: e.dirGallery === true };
}

/** ★ A deep link from the directory (?open=map / ?open=gallery) — which viewer to open on arrival, or ''. */
export function landingOpenOf(search: string): 'map' | 'gallery' | '' {
  try {
    const v = new URLSearchParams(search).get('open');
    return v === 'map' || v === 'gallery' ? v : '';
  } catch { return ''; }
}
