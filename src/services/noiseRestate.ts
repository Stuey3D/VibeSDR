/**
 * ★★ b102 THE LISTENER'S NOISE OPTIONS, REMEMBERED AND RE-STATED (Stuart 12-05: "can all the noise options be remembered
 * each time, right now NB and I think Auto Notch might disable again between sessions").
 *
 * The web page (web/client/src/main.ts onDspState) and the app (SDRScreen onFmDsp) share these two rules:
 *
 *  1. WHOSE IS IT? A remembered choice is re-stated only where the option is THIS listener's own on the server — never
 *     a setting of the dial that every listener hears (the shared-dial contract: a reconnect must not flip anything for
 *     the room). On the shim (local_sdr_shim.cpp):
 *       · a locked range (own pipeline) or a one-listener radio: every option is the listener's;
 *       · a SHARED DIAL (unlocked, more than one listener): NR / AUTO NOTCH (LMS + whistle) / ELECTRIC NOTCH / binaural /
 *         squelch are per listener (sessionFx_), but the channel blanker `nbx` is per listener ONLY while the owner's
 *         shared-dial extras are on (the NB twin) — with them off it switches the shared pipeline.
 *     hwinfo carries `sharedExtras` exactly when the listener is on a shared dial without a pipeline of their own (b101+).
 *     Absent on a shared dial = an older server, where these went to the shared pipeline: nothing is re-stated there.
 *
 *  2. HOW OFTEN? The report PAINTS (never saved over the listener's choice); when it disagrees with the remembered value
 *     the value is sent again — at most once per RESTATE_GAP_MS for one value (the nfmVoice / binaural pattern, beta93's
 *     echo ring rule). The value sent is always the remembered one, which only a press changes, so two values can never
 *     be in flight from this side.
 */

/** The options this decides for. */
export type NoiseOpt = 'nr' | 'notch' | 'hetNotch' | 'mains' | 'nbx';

export interface NoiseOwnerCtx {
  /** The radio is one dial shared by several listeners (web: tuneMode 'open'; app: !locked && users > 1). */
  sharedDial: boolean;
  /** hwinfo's `sharedExtras` — present only on a shared dial without the listener's own pipeline (b101+). */
  sharedExtras?: boolean;
}

/** May the remembered value of `opt` be sent to this server without moving anybody else's audio? */
export function listenerOwns(opt: NoiseOpt, c: NoiseOwnerCtx): boolean {
  if (c.sharedExtras !== undefined) return opt === 'nbx' ? c.sharedExtras === true : true;
  return !c.sharedDial;
}

export const RESTATE_GAP_MS = 5000;

/** Per option: the last value re-stated and when. `should` is asked on every report. */
export class NoiseRestater {
  private last = new Map<string, { v: string; at: number }>();
  /** true = send `want` now. `want` null / undefined = never chosen on this device: the server's default stands. */
  should(opt: string, want: unknown, reported: unknown, nowMs: number, same?: (a: unknown, b: unknown) => boolean): boolean {
    if (want === undefined || want === null) return false;
    if (same ? same(want, reported) : Object.is(want, reported)) return false;
    const w = JSON.stringify(want);
    const l = this.last.get(opt);
    if (l && l.v === w && nowMs - l.at < RESTATE_GAP_MS) return false;
    this.last.set(opt, { v: w, at: nowMs });
    return true;
  }
  /** A new connection: anything may be stated again at once. */
  reset() { this.last.clear(); }
}
