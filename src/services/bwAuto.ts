/**
 * ★★ V12 THE AUTO KEY BY THE PASSBAND SLIDERS (docs/v12/AM-SYNC.md §11) — shared by the app (ModeSelector) and the
 * web client's bandwidth row. Pure functions; no React, no DOM.
 *
 * ★★★ NOTHING HERE DECIDES WHERE AUTO EXISTS. The server lists the modes it can act on (hwinfo `autoBwModes`) and
 *     says what it has done (`{"type":"bwauto"}`); a client draws the key only where that list names the current
 *     mode, and draws AUTO's edges only while the server says it is cutting (feedback_app_no_hardcoded_settings).
 *     An older server lists nothing, so the row is exactly the one it always was: two sliders and SYNC.
 */

/** What the server says AUTO has done to this listener's passband. lo/hi in the sliders' own coordinates (Hz from the
 *  dial); null = that edge is the listener's own. */
export interface BwAutoState { on: boolean; cut: boolean; lo: number | null; hi: number | null }

/** hwinfo `autoBwModes` → a clean list of lower-case mode ids, or [] (absent, malformed, an older server). */
export function parseAutoBwModes(v: unknown): string[] {
  if (!Array.isArray(v)) return [];
  return v.filter((m): m is string => typeof m === 'string' && /^[a-z0-9]{1,8}$/i.test(m)).map((m) => m.toLowerCase()).slice(0, 32);
}

const edge = (v: unknown): number | null => (typeof v === 'number' && Number.isFinite(v) && Math.abs(v) <= 500_000 ? Math.round(v) : null);

/** The `bwauto` message → state, or null if it is not one. */
export function parseBwAuto(o: unknown): BwAutoState | null {
  const m = o as Record<string, unknown> | null;
  if (!m || m.type !== 'bwauto' || typeof m.on !== 'boolean') return null;
  const cut = m.cut === true;
  return { on: m.on, cut, lo: cut ? edge(m.lo) : null, hi: cut ? edge(m.hi) : null };
}

/** Is the AUTO key drawn for this mode? Only where the server listed it. */
export function autoBwOffered(modes: readonly string[] | null | undefined, mode: unknown): boolean {
  return !!modes && modes.length > 0 && modes.includes(String(mode ?? '').toLowerCase());
}

/** The edges the sliders SHOW: AUTO's while the SERVER says it is on and cutting, otherwise the listener's own. Display
 *  only — these are never sent back as a bandwidth (the server set them; the client has no vote).
 *  ★★ b101 (Stuart 12-03 14:55, 6130: "it's saying 4.3 but the audio hasn't changed"): the SERVER's report decides, never
 *  this page's key. `autoOn` (the key as drawn here) is kept in the signature for the callers but no longer gates: a key
 *  that disagrees with the server for a moment (a press in flight, a report ignored for 4 s after a press) must not draw
 *  edges the server is not applying — nor hide the ones it is. */
export function shownEdges(own: { low: number; high: number }, _autoOn: boolean, st: BwAutoState | null): { low: number; high: number } {
  if (!st || !st.on || !st.cut) return own;
  const low = st.lo ?? own.low, high = st.hi ?? own.high;
  return high > low ? { low, high } : own;
}

/** ★★ B105 The report that may be DRAWN in `mode`: none where the server does not offer AUTO. A server up to b104 went on
 *  reporting AUTO's edges in FreeDV (+300…+2000 Hz on an LSB dial), so the passband flapped from side to side while the
 *  listener sat still (Stuart 12-20, 3733 kHz). */
export function bwAutoFor(modes: readonly string[] | null | undefined, mode: unknown, st: BwAutoState | null): BwAutoState | null {
  return autoBwOffered(modes, mode) ? st : null;
}

/* ★★ b101 (Stuart 12-02: "auto bandwidth should be remembered between sessions too"). THE LISTENER'S AUTO CHOICE IS
 *  REMEMBERED: the passband AUTO of the AM family, SSB and CW — one switch on the server (ClientDsp::autoBwOn per
 *  listener, g_autoBwPassOn on one shared pipeline), so one remembered choice for the three. It is saved only when the
 *  listener PRESSES the key (never from a server report, never from a slider drag — that is "off for this session"), and
 *  stated once a connection, the first time the dial is in one of those modes.
 *  ★ WFM's A-BW is NOT this: it is part of the Broadcast FM row, which the SERVER remembers (vibe_fm_defaults.h — the
 *    owner's defaults or the last listener's, by the owner's choice), and a browser re-asserting that row is what spread
 *    CEQ OFF across servers (2026-11-03).
 *  ★ Only where the server offers AUTO for the mode (autoBwModes — an older server, an Icom, OWRX/Kiwi list nothing), and
 *    never by a JOINER on a shared dial (others listening): the shared-dial contract — they adopt the room's. */

/** Is this mode one whose AUTO choice is remembered (the server offers AUTO here, and it is the passband AUTO)? */
export function autoBwPassMode(modes: readonly string[] | null | undefined, mode: unknown): boolean {
  const m = String(mode ?? '').toLowerCase();
  return m !== 'wfm' && m !== 'fm' && autoBwOffered(modes, m);
}

/** ★★ b101 ONE AUTO MESSAGE FOR A BURST OF CHANGES (the server log, 12-03: "auto bandwidth on / off / on" and "off / on"
 *  in the same second from one page — each a rebuild of the listener's chain). Every path that sets AUTO (the key, the
 *  remembered restate, a slider drag) goes through this: the LAST value wins, sent once after `delayMs` of quiet, and
 *  not at all if it is what was last sent. `schedule` is setTimeout (injectable for the test). */
export function autoBwSender(send: (on: boolean) => void, delayMs = 250,
                             schedule: (fn: () => void, ms: number) => unknown = (fn, ms) => setTimeout(fn, ms)) {
  let last: boolean | null = null, want: boolean | null = null, armed = false;
  return {
    set(on: boolean) {
      want = on;
      if (armed) return;
      armed = true;
      schedule(() => { armed = false; if (want !== null && want !== last) { last = want; send(want); } }, delayMs);
    },
    /** A new receiver: nothing has been sent to it yet. */
    reset() { last = null; },
    /** ★★ b101 (app parity) the SERVER's report of what it is applying now: the next press is judged against that, not
     *  against what this client last sent — otherwise a server that turned AUTO off by itself (a new mode, a joiner's
     *  room) would never be told "on" again by a press, because "on" was the last thing sent. */
    heard(on: boolean) { last = on; },
  };
}

/** What to state on (re)connect: the remembered choice, or null = nothing to send.
 *  `server` = the server's report for this mode (undefined = not reported yet, which states the choice anyway). */
export function autoBwRestate(o: {
  modes: readonly string[] | null | undefined; mode: unknown; want: unknown; server: boolean | undefined;
  joiner: boolean;
}): boolean | null {
  if (typeof o.want !== 'boolean' || o.joiner || !autoBwPassMode(o.modes, o.mode)) return null;
  return o.server === o.want ? null : o.want;
}

/* ★★★ b101 (Stuart 12-04) IN SSB, DRAGGING THE VOICE'S TOP KEEPS AUTO ON AND SETS ITS CEILING. AUTO never cuts past the
 *  listener's width (the server's AutoPassband takes the passband as its ceiling: `setUserHi`), so the working sequence
 *  was "drag, then press AUTO" — and a drag alone turned AUTO off for the session. The drag of that one edge now does
 *  both in one step: AUTO stays on (key lit, readout "Auto"), the new width goes to the server as always, and AUTO trims
 *  under the new top. The edge is the OUTER one — the voice's top: USB's high slider, LSB's low (its edges are negative,
 *  the top of the audio is the most negative). Only with the edges unlinked (SYNC off): a linked drag moves both.
 *  Everything else — the inner edge, CW, the AM family, WFM — stays a manual override (AUTO off for the session). */
export function dragKeepsAuto(mode: unknown, edge: 'low' | 'high', linked: boolean): boolean {
  if (linked) return false;
  const m = String(mode ?? '').toLowerCase();
  return (m === 'usb' && edge === 'high') || (m === 'lsb' && edge === 'low');
}

/** What AUTO will report once the server has the new ceiling: on, the passband whole again — `setUserHi` restarts its
 *  verdicts at the new width (autobw.cpp configure → retune) — until it has 3 s of evidence under the new top. Drawn at
 *  once so the slider follows the finger instead of snapping back to the old cut until the server's report arrives. */
export function ceilingMoved(st: BwAutoState | null): BwAutoState | null {
  return st && st.on ? { on: true, cut: false, lo: null, hi: null } : st;
}

/** ★★★ b101 THE AUTO KEY'S HELP — one text for the web key's title and the app key's accessibility hint (AGENTS.md: the
 *  copy that says how a control works moves with it). The web's index.html carries the same words (test_bw_auto checks). */
export const AUTO_BW_HELP = "AUTO bandwidth: fits the passband to the signal to cut out noise. AM opens to the station's full width. SSB stops at 2.7 kHz in the amateur bands and opens up elsewhere. Drag the upper edge to let it go higher.";
