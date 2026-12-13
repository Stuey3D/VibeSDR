/**
 * ★★★ b101 WHICH CONTROLS ARE THE OWNER'S — read from the server, never kept as a second list (Stuart 12-03).
 *
 * On the RX888 a listener who was NOT signed in saw the AGC lit and could toggle it; the server rightly ignored it, so
 * the setting did nothing until he signed in. Each client had its own idea of "what is behind the admin password", and
 * each idea had drifted from the server's gates: the RX888 / USRP AGC, the dongle's gain on a locked range, the HF+
 * and Airspy panels and the RSP's AGC target were on no client's list at all.
 *
 * The server now says so in hwinfo: `ownerOnly` is the list of controls on THIS radio, right now, that it refuses
 * unless the asker is the signed-in admin (local_sdr_shim.cpp ownerOnlyJson, one key per gate). It does not depend on
 * whether this listener is signed in — the client adds that from its own admin state, which flips the instant the
 * server's `admin` message lands, so signing in or out updates the controls without waiting for anything else.
 *
 * Shared by the web client (main.ts) and the app (LocalHardwarePanel via SDRScreen). Pure: no DOM, no React.
 */

/** One key per server gate. Kept in step with ownerOnlyJson's comment. */
export type OwnerKey =
  | 'biasT' | 'amp' | 'ppm' | 'ppb' | 'hostIq' | 'directSampling' | 'autoDirectSampling' | 'vagcMode'
  | 'antenna' | 'frontEnd' | 'sampleRate' | 'tunerbw' | 'agcSet' | 'notch'
  | 'autoNotch'   // ★ 12-13 the RSP's notch AUTO key — always the owner's (adminGate)
  | 'tefHw'
  | 'tefAgc';   // ★★ a TEF6686's RF AGC threshold — always the owner's (a front-end setting, like an SDR's gain)   // ★★ a TEF6686's own settings on a shared dial (local_sdr_shim.cpp tefControl)

/** hwinfo `ownerOnly` → a set, or null when the server did not send one (an older server: keep the old rules). */
export function ownerOnlyFrom(v: unknown): ReadonlySet<string> | null {
  if (!Array.isArray(v)) return null;
  return new Set(v.filter((x): x is string => typeof x === 'string'));
}

/**
 * Is this control locked for this listener?
 *  - the signed-in admin is never locked (every gate the list names lets the admin through);
 *  - a server that sends the list is the authority;
 *  - an older server falls back to `legacy`, the rule the client used before (so nothing changes there).
 */
export function ownerLocked(list: ReadonlySet<string> | null, key: OwnerKey, admin: boolean, legacy: boolean): boolean {
  if (admin) return false;
  if (list) return list.has(key);
  return legacy;
}

/** The front end on a locked range (sharedGate) carries the aerial with it, so the antenna asks both keys. */
export function antennaOwnerLocked(list: ReadonlySet<string> | null, admin: boolean, legacy: boolean): boolean {
  if (admin) return false;
  if (list) return list.has('antenna') || list.has('frontEnd');
  return legacy;
}

/**
 * The tooltip on a greyed owner-only control. Where the receiver has an admin password, say how in; where it has none,
 * only the machine running the server may change it, and there is nothing to sign into.
 */
export function ownerOnlyTip(passwordSet: boolean): string {
  return passwordSet ? 'Owner only: sign in as ADMIN' : 'Owner only: set on the machine running this server';
}
