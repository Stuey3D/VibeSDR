/**
 * listenerDsp.ts — THE LISTENER'S OWN AUDIO CHOICES, remembered and re-applied on every connection (Stuart 12-12:
 * "right now they are resetting to OFF when I disconnect and reconnect to a server").
 *
 * ★★★ STUART'S RULE: "the NR is now client side on shared dials, so it cannot affect another user. The only time the
 *     settings shouldn't be remembered, or the server overrides them, is on shared-VFO servers where one user's actions
 *     affect all users." So the question for every saved setting is ONE question: DOES CHANGING IT AFFECT ANOTHER
 *     LISTENER? If not, it is the listener's — remembered, re-applied, never overwritten by a server's report.
 *
 *  On the shim (local_sdr_shim.cpp), per server type:
 *   · NR level / Adaptive, AUTO NOTCH (LMS + whistle), ELECTRIC NOTCH, squelch — the listener's EVERYWHERE: a locked range
 *     or a one-listener radio runs them in the listener's own pipeline; a shared dial runs them per session (sessionFx_,
 *     sessionSquelch) or on the listener's phone (the client NR route). Never the room's.
 *   · the HF NOISE BLANKER (nbx) and the FM blanker (nb) — the listener's, except on a shared dial whose owner has the
 *     shared-dial extras OFF: there they switch the shared pipeline (nbPerSession → perListener's shared branch).
 *   · the Broadcast FM row — IMS, channel EQ (ceq), and WFM's A-BW (autobw): perListener() with no ClientDsp on a shared
 *     dial = the SHARED pipeline: everybody's. Restated everywhere else.
 *   · ★★★ 12-12 the old FM "NR" (wsp: the server's high-blend + high-cut) is GONE from the app, as from the web on 12-09 —
 *     the NR slider runs G on FM stereo (Stuart 12-12: "remove it"). A saved ON is RETIRED: sent OFF once on the next
 *     connection to the listener's OWN pipeline (never on a shared dial — there it is everybody's), then forgotten.
 *   · frequency / mode / passband / the passband AUTO on a shared dial: the room's (listenerPlace.ts, bwAuto.ts).
 *
 * ★★ THE FAULT THIS ENDS: every one of these was PAINTED from the server's hwinfo report and the blob SAVED what was
 *    painted. A new session starts at the server's default (off), so a connection that did not re-state a choice — the
 *    FM row was never re-stated to a remote VibeServer at all — painted "off" and saved it as the listener's choice, and
 *    the next connect restored off. A choice is now written ONLY by a press (or carried over from storage), never by a
 *    report.
 */

export type FmKey = 'ims' | 'ceq' | 'nb' | 'autobw';
export const FM_KEYS: readonly FmKey[] = ['ims', 'ceq', 'nb', 'autobw'];
/** The blob's field for each (the names the per-device blob has always used). */
export const FM_BLOB: Record<FmKey, string> = { ims: 'fmIms', ceq: 'fmCeq', nb: 'fmNb', autobw: 'fmAutoBw' };
/** ★★★ 12-12 the retired FM "NR" (wsp)'s old blob field — read only to retire a saved ON (FmMemory.retireWsp). */
export const FM_WSP_BLOB = 'fmNr';

export interface DspOwnerCtx {
  /** One dial everybody hears (unlocked, more than one listener) — config.shared / the pre-connect decision. */
  sharedDial: boolean;
  /** hwinfo `sharedExtras` (present only on a shared dial without the listener's own pipeline). */
  sharedExtras?: boolean;
}

/** Does changing this FM treatment move anybody else's audio? false = it is the listener's to restate. */
export function fmAffectsOthers(key: FmKey, ctx: DspOwnerCtx): boolean {
  if (!ctx.sharedDial) return false;
  if (key === 'nb') return ctx.sharedExtras !== true;   // the NB twin: per session only while the extras are on
  return true;                                          // ims / ceq / A-BW: the shared pipeline
}

/** NR / notch / mains / squelch: the listener's on every server (client-side or per session on a shared dial). */
export function noiseIsListeners(opt: 'nr' | 'notch' | 'hetNotch' | 'mains' | 'squelch' | 'nbx', ctx: DspOwnerCtx): boolean {
  if (opt !== 'nbx') return true;
  if (!ctx.sharedDial) return true;
  return ctx.sharedExtras === true;
}

/** A report older than this after our own send / press may predate it — the web's 4 s. */
export const FM_PAINT_HOLD_MS = 4000;

export type FmReport = { wsp?: boolean; ims: boolean; ceq: boolean; nb: boolean; autobw?: boolean };

/**
 * The Broadcast FM row, remembered. `want` holds only what the listener CHOSE (a press, or a blob written before) —
 * an unchosen key is the server's (the owner's Broadcast FM defaults stand, 2026-11-03).
 */
export class FmMemory {
  want: Partial<Record<FmKey, boolean>> = {};
  private stated = false;
  private statedAt = -Infinity;
  private pressAt: Partial<Record<FmKey, number>> = {};

  /** From the per-device blob: only booleans that are there. */
  load(prefs: Record<string, unknown>) {
    for (const k of FM_KEYS) { const v = prefs[FM_BLOB[k]]; if (typeof v === 'boolean') this.want[k] = v; }
    this.retireWsp = prefs[FM_WSP_BLOB] === true;   // ★★★ 12-12 a saved ON of the retired FM "NR": switch it off once
  }
  /** ★★★ 12-12 the listener once switched the old FM "NR" (wsp) ON — not yet switched off on their own pipeline. */
  retireWsp = false;
  press(k: FmKey, on: boolean, now: number) { this.want[k] = on; this.pressAt[k] = now; }
  /** A new session on the server: it starts at its defaults, so everything may be stated again. */
  newConnection() { this.stated = false; this.statedAt = -Infinity; }

  /**
   * A report (hwinfo). `ready` = the blob has been read (before that nothing is known, and nothing is consumed).
   * Returns what to SEND (once a connection, only the listener's own keys that differ) and what to SHOW.
   */
  onReport(rep: FmReport, ctx: DspOwnerCtx & { wfm: boolean; ready: boolean }, now: number):
      { send: Partial<Record<FmKey, boolean>>; show: Record<FmKey, boolean | undefined>; wspOff: boolean } {
    const send: Partial<Record<FmKey, boolean>> = {};
    let wspOff = false;
    if (ctx.ready && !this.stated) {
      this.stated = true;
      this.statedAt = now;
      /* ★★★ 12-12 THE RETIRED FM "NR": a listener who had it ON gets it OFF once, on their OWN pipeline (a locked range, a
       *  one-listener radio, this phone's dongle) — the server would otherwise keep running it for them with no control
       *  left to stop it. Never on a shared dial (it is everybody's there). Sent only while the server says it is on
       *  (absent = an older report: sent to be sure); retired either way, so it is never said again. */
      if (this.retireWsp && !ctx.sharedDial) {
        this.retireWsp = false;
        wspOff = rep.wsp !== false;
      }
      for (const k of FM_KEYS) {
        const w = this.want[k];
        if (w === undefined || fmAffectsOthers(k, ctx)) continue;
        if (k === 'autobw' && !ctx.wfm) continue;   // ★ A-BW is WFM's: elsewhere the passband AUTO (bwAuto.ts) decides
        if (rep[k] !== undefined && rep[k] !== w) send[k] = w;
      }
    }
    const show = {} as Record<FmKey, boolean | undefined>;
    for (const k of FM_KEYS) {
      const w = this.want[k];
      const recent = now - Math.max(this.statedAt, this.pressAt[k] ?? -Infinity) < FM_PAINT_HOLD_MS;
      show[k] = w !== undefined && recent && !fmAffectsOthers(k, ctx) ? w : rep[k];
    }
    return { send, show, wspOff };
  }

  /** The blob's fields: the CHOICES only — never a painted report. */
  blob(): Record<string, boolean | undefined> {
    const o: Record<string, boolean | undefined> = {};
    for (const k of FM_KEYS) o[FM_BLOB[k]] = this.want[k];
    o[FM_WSP_BLOB] = this.retireWsp ? true : undefined;   // ★★★ 12-12 kept only until retired, then dropped
    return o;
  }
}

/**
 * ★★★ 12-12 THE FM 'NR' AS AN OFF-SWITCH ONLY (Stuart: "we need a way in the app to disable it on pre-v12 servers too, so
 * if the server still reports the control then the button should appear in the app to deactivate it"). An older server
 * (or one whose owner default still has it on) can run wsp for this listener with no key left to stop it. So the key is
 * drawn ONLY while the server REPORTS it ON (`wsp: true`); off or absent = hidden, and it is never offered to turn ON.
 * A press sends OFF and hides it; a report inside the 4 s hold may predate the press and is not believed. A report after
 * it that still says ON (the server refused, e.g. the ask lock on a shared dial) shows it again — honestly.
 * ★ On a shared dial it follows IMS / CEQ: the key is the room's there, behind the same ask gate (askWrap) — shown,
 *   and the gate decides whether a press goes through.
 */
export class WspOffSwitch {
  private pressAt = -Infinity;
  /** Is the key drawn, given this report? (`reported` = hwinfo's wsp, undefined when the server did not say.) */
  visible(reported: boolean | undefined, now: number): boolean {
    return reported === true && now - this.pressAt >= FM_PAINT_HOLD_MS;
  }
  /** The listener pressed it: OFF is sent by the caller; hidden from now. */
  press(now: number) { this.pressAt = now; }
}

/** The network servers' (Kiwi / UberSDR / OpenWebRX) client-side DSP — one remembered set for all of them. */
export const NET_DSP_KEY = 'lsv_net_dsp';
export interface NetDsp { nr: 'off' | 'nr'; nb: boolean; notch: boolean; kiwiSql: number; snrSql: number }
export const NET_DSP_DEFAULT: NetDsp = { nr: 'off', nb: false, notch: false, kiwiSql: -130, snrSql: -999 };
export function parseNetDsp(json: string | null | undefined): NetDsp {
  try {
    const o = json ? JSON.parse(json) as Record<string, unknown> : {};
    return {
      nr: o.nr === 'nr' ? 'nr' : 'off',
      nb: o.nb === true,
      notch: o.notch === true,
      kiwiSql: typeof o.kiwiSql === 'number' && Number.isFinite(o.kiwiSql) ? o.kiwiSql : NET_DSP_DEFAULT.kiwiSql,
      snrSql: typeof o.snrSql === 'number' && Number.isFinite(o.snrSql) ? o.snrSql : NET_DSP_DEFAULT.snrSql,
    };
  } catch { return { ...NET_DSP_DEFAULT }; }
}
