/**
 * ★★★ 12-20 TWO BROADCAST FM MODES ON NEWER OpenWebRX+ (Stuart, live on 1.2.134): `wfm` = the old one, mono; `bcfm` = the new
 * one, stereo. The app has ONE broadcast FM mode, and everything hangs on its name being 'wfm' — RDS, the station logo, the
 * filter, the noise reduction. Passed through as a mode of its own, BCFM sat among the digital decoders with none of them.
 * So: 'wfm' everywhere in the app, `bcfm` on the wire whenever the server lists it. An older server is asked for `wfm` as ever.
 * Pure, so the tests can load it.
 */
export const OWRX_STEREO_FM = 'bcfm';

/** A mode name from the server (start_mod, a bookmark, the mode list) → the app's. */
export function owrxModeIn(id: string): string { return id === OWRX_STEREO_FM ? 'wfm' : id; }

/** The app's mode → what to ask this server for. `modes` = the ids it lists (null = not heard yet). `stereo` = the listener's
 *  WFM STEREO switch in the audio menu (Stuart 12-20): off asks for the server's mono `wfm`, quieter on a weak station. */
export function owrxFmWire(mod: string, modes: readonly string[] | null | undefined, stereo = true): string {
  if (mod !== 'wfm' || !modes?.includes(OWRX_STEREO_FM)) return mod;
  return stereo || !modes.includes('wfm') ? OWRX_STEREO_FM : mod;
}

/** The mode list as the app shows it: one broadcast FM entry, carrying the stereo mode's own filter when there is one. */
export function owrxFoldFm<T extends { id: string; name: string }>(list: T[]): T[] {
  const st = list.find((m) => m.id === OWRX_STEREO_FM);
  if (!st) return list;
  const mono = list.find((m) => m.id === 'wfm');
  const one = { ...st, id: 'wfm', name: mono?.name ?? 'WFM' };
  return list.filter((m) => m !== (mono ? st : null)).map((m) => (m === (mono ?? st) ? one : m));
}

/** Can this server give both? Only then is there a switch to draw. */
export function owrxFmChoice(modes: readonly string[] | null | undefined): boolean {
  return !!modes?.includes(OWRX_STEREO_FM) && modes.includes('wfm');
}
