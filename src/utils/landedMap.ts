/**
 * landedMap.ts — ★★ b98-2 THE OWNER'S LANDING MAP, OPENED (Stuart 11-29 10:56, Pi 500 V4L: "open the amateur map on ISM 868
 * on first open" — the radio landed on ISM 868 but the map stayed shut until he opened it himself).
 *
 * The server lands a new listener on a map mode (local_sdr_shim.cpp landOnMap: the owner's landingMap + landingModes) by
 * entering the MODE. For ADS-B, AIS, VDL2 / ACARS and the VOR map the mode's screen IS the map, so it opened; ISM's screen
 * is its box, and its map (the mesh nodes, the drawer's waterfall) opens on a press — and nothing told the client it had
 * been LANDED rather than joined. The server now says so, to that one listener, once per landing:
 *     {"type":"landed","map":"amateur","mode":"ism","band":"868"}
 * An older server sends nothing, and nothing changes.
 *
 * The rule (one for the web and the app — LandedMapLatch):
 *   • the map opens ONCE per landing: the message arms the latch; the mode's first report (or the mode already on) opens it;
 *   • never again for that page / screen — a reconnect, a mode re-entry or a later report never re-opens it, so a listener
 *     who CLOSES the map is never forced back into it;
 *   • an arming the mode never follows within LANDED_WAIT_MS (the entry refused) lapses.
 * Pure — no DOM, no React — so scripts/test_landed_map.ts proves it.
 */

/** The maps a landing names (vibe_keep_store.h kMapAvMar / kMapAmateur). */
export type LandedMap = 'amateur' | 'avmar';
/** Modes whose map opens only on a press — the ones this latch serves. ADS-B, AIS, VDL2 and the VOR map open by mode. */
export const LANDED_OPENS: ReadonlySet<string> = new Set(['ism']);
export const LANDED_WAIT_MS = 20_000;

export interface LandedMsg { map: LandedMap; mode: string; band: string }

/** The server's message, checked (untrusted input): null when it is not one. */
export function landedSanitise(msg: unknown): LandedMsg | null {
  const m = msg as Record<string, unknown> | null;
  if (!m || typeof m !== 'object' || m.type !== 'landed') return null;
  const map = m.map === 'amateur' || m.map === 'avmar' ? m.map : null;
  const mode = typeof m.mode === 'string' ? m.mode.slice(0, 12) : '';
  if (!map || !/^[a-z0-9]+$/.test(mode)) return null;
  const band = typeof m.band === 'string' ? m.band.slice(0, 12) : '';
  return { map, mode, band };
}

export class LandedMapLatch {
  private armed: { mode: string; at: number } | null = null;
  private spent = false;
  /** The landing arrived. `modeOnNow` = the client already shows that mode. true = open its map NOW. */
  landed(m: LandedMsg, now: number, modeOnNow: boolean): boolean {
    if (this.spent || !LANDED_OPENS.has(m.mode)) return false;
    if (modeOnNow) { this.spent = true; this.armed = null; return true; }
    this.armed = { mode: m.mode, at: now };
    return false;
  }
  /** A mode's report arrived (each one may call this). true = open its map now — at most once. */
  modeOn(mode: string, now: number): boolean {
    const a = this.armed;
    if (!a || this.spent) return false;
    if (now - a.at > LANDED_WAIT_MS) { this.armed = null; return false; }
    if (a.mode !== mode) return false;
    this.spent = true; this.armed = null;
    return true;
  }
  /** Armed and not yet spent (tests, diagnostics). */
  get pending(): string { return this.armed?.mode ?? ''; }
  get used(): boolean { return this.spent; }
}
