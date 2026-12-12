/**
 * listenerPlace.ts — WHERE THIS LISTENER LEFT THEIR OWN VFO on a VibeServer radio, and whether arriving may put it back.
 *
 * ★★★ THE BUG (Stuart 12-12, iPhone build 632, the M1 Air's RX888 locked to 0–32.4 MHz, 50 individual VFOs):
 *     "the app isn't remembering my place when I reconnect … it's dropped me on Caroline" — and "it's forgetting my NR
 *     settings too". ONE decision caused both. Before the first socket, a radio reached WITHOUT the door's card (the
 *     radio's own /r/<id> address, a two-servers swap, a watch connect, a door-less single-radio server) was judged by
 *     /vibeserver.json alone: `maxUsers > 1` ⇒ "shared dial". A LOCKED range also has maxUsers > 1 — every listener has
 *     their OWN VFO there — so the app (1) threw the saved tune away and took the owner's landing (648 kHz AM, Radio
 *     Caroline), and (2) decided NR / notch / NB were the room's, so the remembered NR was never re-stated. And then
 *     the save paths wrote the server's state (648 AM, NR off) as if the listener had chosen it — so the loss STUCK.
 *     The same JSON says the window: `rangeHi > 0` is a locked centre (local_sdr_shim vsSharedDial is exactly
 *     "maxUsers > 1 AND no locked centre"). The SDRScreen comment had even predicted it: "A LOCKED single-radio server
 *     … would also be caught here and lose its saved tune … on a configuration nobody runs yet." The Air runs it.
 *
 * ★★ AND THE KEY WAS NOT THE RADIO'S. A VibeServer session runs with `isLocal`, so its tune was stored under
 *    `lsv_last_tune:usb` + the /r/<id> suffix — every door-less VibeServer and the phone's own USB dongle shared ONE
 *    slot. The place is now kept per RADIO IDENTITY: the radio's serial (hashed — serials stay out of anything that
 *    could travel, vibeserverRadios.ts) or, where a radio reports none, the server's name + radio id. Never a URL:
 *    a quick tunnel's address changes on every restart, and the same server is reached over the LAN or the tunnel.
 *
 * ★ Shared dials keep today's behaviour (follow the room). A deep link / bookmark / directory "tune to" still wins —
 *   the screen applies those after the place. Pure functions; SDRScreen does the storage.
 */

/** What the listener had on their own VFO. Every field but frequency/mode is optional: an older blob, or a radio whose
 *  view was never touched, restores what it has. */
export interface ListenerPlace {
  frequency: number;
  mode: string;
  bwLow?: number;
  bwHigh?: number;
  step?: number;
  /** The waterfall: its centre and Hz per bin (span = binBandwidth × bins). */
  viewCentre?: number;
  binBandwidth?: number;
  at?: number;
}

export const PLACE_PREFIX = 'lsv_place:';

/** FNV-1a 32-bit, hex — enough to tell radios apart in one phone's storage without writing a serial into a key. */
function fnv1a(s: string): string {
  let h = 0x811c9dc5;
  for (let i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 0x01000193) >>> 0; }
  return h.toString(16).padStart(8, '0');
}

/** The radio's STABLE identity, or null when there is nothing stable to key on (then the caller keeps its old key).
 *  ★ The serial first: it survives a tunnel change, a LAN/tunnel switch, a server update and a rename. A radio with no
 *    serial (an Icom, a Beast feed, an older server) falls back to the server's own name + the radio's id. */
export function radioIdentity(r: { serial?: string | null; serverName?: string | null; radioId?: string | null }): string | null {
  const serial = (r.serial ?? '').trim();
  if (serial) return 's' + fnv1a(serial.toUpperCase());
  const name = (r.serverName ?? '').trim();
  if (!name) return null;
  return 'n' + fnv1a(name.toLowerCase() + '|' + (r.radioId ?? '').trim());
}

export function placeKey(identity: string): string { return PLACE_PREFIX + identity; }

/** Read a stored place — the new blob, or the old `lsv_last_tune` one ({frequency, mode}). Bad data → null. */
export function parsePlace(json: string | null | undefined): ListenerPlace | null {
  if (!json) return null;
  try {
    const p = JSON.parse(json) as Record<string, unknown>;
    const f = Number(p.frequency);
    if (!Number.isFinite(f) || f <= 0) return null;
    const num = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : undefined);
    const out: ListenerPlace = { frequency: Math.round(f), mode: typeof p.mode === 'string' ? p.mode : '' };
    const lo = num(p.bwLow), hi = num(p.bwHigh);
    if (lo !== undefined && hi !== undefined && hi > lo) { out.bwLow = lo; out.bwHigh = hi; }
    const st = num(p.step); if (st !== undefined && st > 0) out.step = st;
    const vc = num(p.viewCentre), bb = num(p.binBandwidth);
    if (vc !== undefined && vc > 0 && bb !== undefined && bb > 0) { out.viewCentre = vc; out.binBandwidth = bb; }
    const at = num(p.at); if (at !== undefined) out.at = at;
    return out;
  } catch { return null; }
}

/** Is `hz` inside what the radio reaches NOW? `ranges` = the door's `allowed` (or `coverage`) pairs, or the radio's
 *  locked window [lo, hi]. No ranges known = no window to be outside of (the server's config check still runs). */
export function placeReachable(hz: number, ranges: Array<[number, number]> | null | undefined): boolean {
  if (!ranges || !ranges.length) return true;
  return ranges.some(([lo, hi]) => Number.isFinite(lo) && Number.isFinite(hi) && hz >= lo && hz <= hi);
}

/** ★★★ THE DECISION — is this radio ONE DIAL EVERYBODY HEARS, judged before the first socket?
 *  - The door's card says it per radio: unlocked AND room for more than one (vibeserverRadios.isSharedDial).
 *  - Without a card, /vibeserver.json: more than one listener AND no locked window. A locked window gives every
 *    listener their own VFO (perClientDsp), so it is NOT shared however many may listen.
 *  - Nothing known (no answer in time) → not shared here; the server's `config.shared` still governs the restore. */
export function sharedBeforeConnect(
  door: { locked: boolean; users: number } | null,
  occ: { maxUsers: number; locked?: boolean } | null,
): boolean {
  if (door) return !door.locked && (door.users ?? 1) > 1;
  return !!occ && occ.maxUsers > 1 && occ.locked !== true;
}

/** May the audio socket open on the remembered frequency (i.e. is arriving allowed to tune)? The screen's
 *  `assertTuneOk`: a dial that is ours. Unknown stays timid — the config restores a moment later instead. */
export function mayAssertOnConnect(
  door: { locked: boolean; users: number } | null,
  occ: { maxUsers: number; locked?: boolean } | null,
): boolean {
  if (door) return !sharedBeforeConnect(door, null);
  return !!occ && !sharedBeforeConnect(null, occ);
}
