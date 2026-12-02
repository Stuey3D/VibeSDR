/**
 * ★★ b101 THE EDGE LINK ("SYNC" between the Lower and Upper passband sliders) FOLLOWS THE MODE (Stuart 12-02: "in ssb
 * mode and ecss mode the Sync button that ties the upper and lower sideband adjustments together should deactivate and
 * then reactivate again for modes that use symmetrical sidebands like am fm etc"). Shared by the web client's
 * bandwidth row and the app's ModeSelector; pinned by scripts/test_bw_link.ts. Pure functions — no DOM, no React.
 *
 *  · A ONE-SIDED passband (USB, LSB, CW, ECSS-U/L, and anything not listed below) is always shown UNLINKED on arrival:
 *    its two edges are a low cut and a high cut, not mirror images. A hand-link there lasts while you stay in it.
 *  · A SYMMETRIC passband (AM, SAM, AM stereo, DSB, FM/NFM/WFM — and SAM-U/L, which keep AM's symmetric ±width slider
 *    and only pick which sideband is heard) arrives with the listener's OWN choice for that group: linked unless they
 *    unlinked it by hand in a symmetric mode, which is remembered until they link it again.
 */

const SYMMETRIC = ['am', 'sam', 'sau', 'sal', 'amst', 'dsb', 'fm', 'nfm', 'wfm'];

/** Is this mode's passband symmetric about the carrier (so its edges mirror)? */
export function symmetricPassband(mode: unknown): boolean {
  return SYMMETRIC.includes(String(mode ?? '').toLowerCase());
}

/** The listener's own choice for the symmetric group: null = never touched (linked). */
export type LinkMemory = boolean | null;

/** The link a mode arrives with. */
export function linkOnArrival(mode: unknown, mem: LinkMemory): boolean {
  return symmetricPassband(mode) ? mem ?? true : false;
}

/** A hand toggle: what to remember (only a symmetric mode's choice is kept; a one-sided mode always arrives unlinked). */
export function rememberLink(mode: unknown, on: boolean, mem: LinkMemory): LinkMemory {
  return symmetricPassband(mode) ? on : mem;
}

/** Did the mode change cross between the two groups (the only time the link is set for the listener)? */
export function groupChanged(prevMode: unknown, mode: unknown): boolean {
  return prevMode == null || symmetricPassband(prevMode) !== symmetricPassband(mode);
}
