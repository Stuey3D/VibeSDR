/**
 * ★★ beta94 SATELLITE IN LOCAL HARDWARE (tester Mac Ha, Stuart 2026-11-25) — the pure half: when the SATELLITE key is
 * drawn, whether it opens on the position prompt, and the words. No React Native here (scripts/test_sat_place.ts runs it).
 *
 * Stuart: "allow it to be selected if no location and give the user the ability to enable location or add their own …
 * location, state satellites need location to calculate doppler and will not work without your location. This doesn't
 * need to be street level, nearest town will work." · "in local hardware mode the location goes nowhere anyway".
 *
 *  - The app's OWN engine (Local Hardware: a radio on this phone, or rtl_tcp / SpyServer through this phone's shim) with
 *    hwinfo's `dopplerNeed: "location"`: the key is drawn and SELECTABLE; the box opens on the prompt (ENABLE LOCATION /
 *    a town or locator). The position goes to this phone's satellite engine only (setSatObserver) — never to a server.
 *  - ★★ b101 A VIBESERVER SIMPLE (hwinfo `dopplerPlace: "client"` — LAN only, one listener, no owner location; Stuart
 *    12-01: "in simple mode we should allow satellite mode however the client needs to supply the location and obtain
 *    the passes"): the same prompt, but the position goes to THAT server over its socket (`{"type":"sat","op":"place"}`),
 *    snapped to its 4-character grid square here and again on the server; the server computes the passes and Doppler.
 *  - Anywhere else (a real server with no location): the menu's rule, unchanged — a refused key is not drawn unless on
 *    (Stuart 10-27: the reason is the owner's to fix, not the listener's).
 */
import { satCapFrom, type SatCap } from './satellites';
import { gridToLatLon, latLonToGrid } from './grid';

/** Where Local Hardware's position came from: the user typed a town / locator (kept on this phone; it wins), or the
 *  phone's own location. */
export type LocalPlaceSource = 'entered' | 'gps';
export type LocalPlace = { lat: number; lon: number; label?: string; src: LocalPlaceSource };

/** Does this session run on the app's OWN engine (the shim in this phone's app process)? A VibeServer reached over the
 *  local path carries `localHost`; Local Hardware (USB, rtl_tcp, SpyServer) does not. Android only: iOS has no orbit
 *  data supply in its engine (vsSatSupply), so a position there would only swap "no location" for "no orbit data". */
export function satOwnEngine(o: { os: string; isLocal: boolean; localHost?: string | null; hasNative: boolean }): boolean {
  return o.os === 'android' && o.isLocal && !o.localHost && o.hasNative;
}

/** ★★ b101 WHERE a position for the satellite engine goes: this phone's own engine ('engine', Local Hardware), the server
 *  over its socket ('server', a VibeServer Simple that asks for the listener's — `place: 'client'`), or nowhere (null). */
export function satPlaceTo(cap: SatCap | null | undefined, ownEngine: boolean): 'engine' | 'server' | null {
  if (!cap) return null;
  if (ownEngine) return 'engine';
  return cap.place === 'client' ? 'server' : null;
}

/** The engine says it has no position, and THIS app can give it one (its own engine, or ★★ b101 a Simple server's). */
export function satNeedsPlace(cap: SatCap | null | undefined, ownEngine: boolean): boolean {
  return !!satPlaceTo(cap, ownEngine) && !!cap && !cap.ok && cap.need === 'location';
}

/* ── ★★ b101 VIBESERVER SIMPLE: the listener's position over the server's socket ─────────────────────────────────────── */
/** A position snapped to the CENTRE of its 4-character Maidenhead square (2° × 1°) — all a Simple server is ever sent
 *  (the server snaps again, whatever arrives). `grid` = the square ("IO92"). null = not a position on Earth / 0,0. */
export function satSquare(lat: number, lon: number): { lat: number; lon: number; grid: string } | null {
  if (!Number.isFinite(lat) || !Number.isFinite(lon) || Math.abs(lat) > 90 || Math.abs(lon) > 180 || (lat === 0 && lon === 0)) return null;
  const grid = latLonToGrid(lat, lon).slice(0, 4);
  const c = gridToLatLon(grid);
  return c ? { lat: c.lat, lon: c.lon, grid } : null;
}
/** A typed Maidenhead locator (4 or 6 characters, any case, spaces ignored) → its square. null = not a locator. */
export function satLocatorSquare(text: string): { lat: number; lon: number; grid: string } | null {
  const t = String(text ?? '').replace(/\s+/g, '').slice(0, 12);
  if (!/^[A-Ra-r]{2}[0-9]{2}([A-Xa-x]{2})?$/.test(t)) return null;
  const c = gridToLatLon(t);
  return c ? satSquare(c.lat, c.lon) : null;
}
/** `{"type":"sat","op":"place","lat","lon"}` — the square's centre only; `null` = CLEAR (`"clear":1`). */
export function satPlaceMsg(p: { lat: number; lon: number } | null): Record<string, unknown> | null {
  if (!p) return { type: 'sat', op: 'place', clear: 1 };
  const q = satSquare(p.lat, p.lon);
  return q ? { type: 'sat', op: 'place', lat: q.lat, lon: q.lon } : null;
}
/** The server's answer: `placed` (with its square), `cleared`, or `OFF` (refused, with why). null = not a place answer.
 *  `cap` = the satellite capability as it now stands (the answer carries vibeserver.json's doppler fields — hwinfo on the
 *  socket does not, and the client read vibeserver.json at connect). null = the answer had none. */
export type SatPlaceReply = { state: 'placed' | 'cleared' | 'OFF'; grid?: string; why?: string; cap: SatCap | null };
export function parseSatPlaceReply(m: unknown): SatPlaceReply | null {
  const o = m as Record<string, unknown> | null;
  if (!o || o.type !== 'sat' || o.op !== 'place') return null;
  const state = o.state === 'placed' || o.state === 'cleared' ? o.state : 'OFF';
  const grid = typeof o.grid === 'string' && /^[A-R]{2}[0-9]{2}$/.test(o.grid) ? o.grid : undefined;
  const why = typeof o.why === 'string' ? o.why.slice(0, 200) : undefined;
  return { state, ...(grid ? { grid } : {}), ...(why ? { why } : {}), cap: satCapFrom(o) };
}
/* ── ★★ b101 ORBIT DATA FROM THIS DEVICE (Stuart 12-01): a server cut off from the internet (its own fetch failed —
 *  sat_list `dataFrom: "client"`) is handed the SAME file it would have synced: vibesdr.net's mirror (never CelesTrak),
 *  which allows a browser's fetch (access-control-allow-origin: *). ★★★ ONE request per need, no retry: any failure ends
 *  it with the reason (satcat's hard rule applies to the client too). The server checks the file and keeps it only when
 *  it has no fresh copy of its own. ───────────────────────────────────────────────────────────────────────────────── */
export const SAT_DATA_URL = 'https://vibeserver.vibesdr.net/api/sats';
export const SAT_DATA_MAX_BYTES = 256 * 1024;   // ★ the server's own bound (vssat::kListenerMaxBytes); the file is ~26 KB
export const SAT_DATA_FETCHING = 'This server cannot reach the internet — fetching the satellite data on this device for it…';
export const SAT_DATA_DONE = 'Satellite data handed to the server from this device.';
/** Fetch vibesdr.net's sats.json once and POST it to the server at `base` (http://host:port). ok, or why not in words. */
export async function satDataGive(base: string, fetchFn: typeof fetch = fetch): Promise<{ ok: boolean; why: string }> {
  const to = (ms: number) => { try { return (AbortSignal as any).timeout ? (AbortSignal as any).timeout(ms) : undefined; } catch { return undefined; } };
  let body = '';
  try {
    const r = await fetchFn(SAT_DATA_URL, { signal: to(20000) } as RequestInit);
    if (r.status !== 200) return { ok: false, why: `This device could not get the satellite data either (vibesdr.net answered HTTP ${r.status})` };
    body = await r.text();
  } catch { return { ok: false, why: 'This device could not reach vibesdr.net for the satellite data either' }; }
  if (!body || body.length > SAT_DATA_MAX_BYTES || body[0] !== '{' || body.indexOf('"satellites"') < 0)
    return { ok: false, why: 'vibesdr.net’s answer was not satellite data' };
  try {
    const r = await fetchFn(`${String(base).replace(/\/+$/, '')}/vibeserver/sat-data`,
                            { method: 'POST', body, headers: { 'Content-Type': 'application/json' }, signal: to(20000) } as RequestInit);
    let j: any = null; try { j = await r.json(); } catch { /* none */ }
    if (r.status === 200 && j?.ok) return { ok: true, why: '' };
    return { ok: false, why: String(j?.why || `The server refused the satellite data (HTTP ${r.status})`).slice(0, 200) };
  } catch { return { ok: false, why: 'The satellite data could not be handed to the server' }; }
}

/** Where a browser remembers the square it gave a Simple server (per server: `host`), re-sent on every connect. */
export const satPlaceStoreKey = (host: string) => `vibe.satPlace.${String(host || '').slice(0, 120)}`;

/** The SATELLITE key: drawn? / greyed with a reason? / opens on the position prompt?
 *  `avail` false = not drawn. `why` set = drawn dimmed (a press says it). `prompt` = selectable, opens on the prompt. */
export function satOffer(o: { cap: SatCap | null | undefined; on: boolean; isVibe: boolean; ownEngine: boolean }):
    { avail: boolean; why?: string; prompt: boolean } {
  const { cap, on } = o;
  if (!cap || !o.isVibe) return { avail: false, prompt: false };   // ★ no `doppler` = no key at all (no dead controls)
  const prompt = satNeedsPlace(cap, o.ownEngine);
  if (cap.ok || prompt) return { avail: true, prompt };            // ★ the prompt is the way in — not dimmed
  // ★ the menu's rule (Stuart 10-27): refused = not drawn, unless on (so it can always be left)
  return on ? { avail: true, why: undefined, prompt: false } : { avail: false, prompt: false };
}

/** The prompt's words (Stuart's, in plain English). */
export const SAT_PLACE_TITLE = 'SATELLITES NEED YOUR LOCATION';
export const SAT_PLACE_TEXT =
  'Satellites need your location to work out when each one passes over and to correct its Doppler shift — ' +
  'without it, satellite mode cannot work. It does not need to be exact: the nearest town is enough.';
export const SAT_PLACE_PRIVATE =
  'It stays on this phone: it is used for satellites, spot distances and the maps in Local Hardware, and is never ' +
  'sent to a server or published.';
export const SAT_PLACE_ENTRY_HINT = 'Town or locator (e.g. Northampton or IO92nh)';
/** ★★ b101 the words where the position goes to a VibeServer Simple (not this phone's own engine). */
export const SAT_PLACE_SERVER_TEXT =
  'Satellites need your location to calculate Doppler. Nearest town / grid square is enough.';
export const SAT_PLACE_SERVER_PRIVATE =
  'Only its grid square (about 110 km across) goes to this server, for the satellite passes only — never published or ' +
  'listed, and forgotten when the server restarts.';
export const SAT_PLACE_LOCATOR_HINT = 'Grid square, e.g. IO92 or IO92nh';
/** The web page's version: it takes a grid square only (no town lookup in the page). */
export const SAT_PLACE_WEB_TEXT =
  'Satellites need your location to calculate Doppler. Your grid square is enough — the nearest town’s will do.';
export const SAT_PLACE_NO_FIX = 'This browser did not give a location — type your grid square instead.';
export const SAT_PLACE_BAD_LOCATOR = 'That is not a grid square — four or six characters, such as IO92 or IO92nh.';
export const SAT_PLACE_DENIED =
  'VibeSDR is not allowed to use this phone’s location. Allow it in the phone’s Settings (Apps › VibeSDR › ' +
  'Permissions › Location), or type the nearest town or your locator instead.';
export const SAT_PLACE_NOT_FOUND = 'That place could not be found. Try the nearest town, or a locator such as IO92nh (a locator works offline).';

/** "Position: Northampton · IO92nh (entered)" / "Position: this phone's location · IO92nh". */
export function satPlaceLine(p: LocalPlace | null | undefined, grid: string): string {
  if (!p) return '';
  return p.src === 'entered'
    ? `Position: ${p.label && p.label.toUpperCase() !== grid.toUpperCase() ? `${p.label} · ` : ''}${grid} (entered)`
    : `Position: this phone’s location · ${grid}`;
}

/** Which position Local Hardware uses: one the user ENTERED wins (their choice); else the phone's location. */
export function localPlaceChoose(entered: { lat: number; lon: number; label?: string } | null | undefined,
                                 gps: { lat: number; lon: number } | null | undefined): LocalPlace | null {
  if (entered && Number.isFinite(entered.lat) && Number.isFinite(entered.lon)) return { ...entered, src: 'entered' };
  if (gps && Number.isFinite(gps.lat) && Number.isFinite(gps.lon)) return { lat: gps.lat, lon: gps.lon, src: 'gps' };
  return null;
}
