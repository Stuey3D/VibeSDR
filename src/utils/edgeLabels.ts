/**
 * edgeLabels.ts — THE PASSBAND READOUT AT ITS EDGES, and the drawn passband's AUTO hysteresis: the web client's b101 work
 * (web/client/src/waterfall.ts edgeLabels, main.ts syncBw edgeInfo + passbandDrawn — Stuart 12-01), as pure functions so
 * the app's spectrum (WaterfallView) draws the same thing (Stuart 12-02: "the sideband indicators can port straight over
 * from the web client" · "anything we added to the web client waterfall goes in the app").
 *
 *   Lower          Upper       two blocks of three lines, in the VFO's colour on LISTEN's dark box, against the
 *   Auto           Auto        passband's edges — outside them (flipped inside where the screen ends), their foot
 *   2.5 kHz        2.7 kHz     level with LISTEN, both lifted a row at a time (together — "they stay symmetrical")
 *                              until neither touches LISTEN, the VFO's box or any placed label; nothing drawn when no
 *                              clean place exists, or the passband is too narrow on screen to tell its edges apart.
 * Pure — no React, no canvas: the caller measures (the web with measureText, the app with estimateLabelWidth).
 */

/** What the blocks say: each edge's width from the dial, and Auto / Manual. null = a mode where the width means nothing. */
export interface EdgeInfo { lo: string; hi: string; how: 'Auto' | 'Manual'; cutting: boolean }

/** "50 Hz" under 1 kHz, else "2.5 kHz" / "3 kHz" (the web's khz()). */
export function edgeWidthText(hz: number): string {
  const a = Math.abs(hz);
  return a < 1000 ? `${Math.round(a)} Hz` : `${(a / 1000).toFixed(1).replace(/\.0$/, '')} kHz`;
}

/** Modes whose width is not the listener's to read off (the web's list): DRM, FreeDV, M17, DV ID — and whole-radio modes. */
export const EDGE_NONE_MODES: readonly string[] = ['drm', 'freedv', 'm17', 'dvsig'];

/** ★★ b101 (the web's 12-03 fix, bcb7a192d — "it's saying 4.3 but the audio hasn't changed"): Auto / Manual and the
 *  amber "cutting" come from the SERVER's report (`st`) wherever there is one — what it is applying — and from this
 *  client's key (`autoOn`) only before the first report arrives. A key that disagrees for a moment (a press in flight)
 *  must not relabel edges the server is not applying. */
export function edgeInfoFor(shown: { low: number; high: number }, mode: string, autoOn: boolean,
                            st: { on: boolean; cut: boolean } | null, wholeRadio: boolean): EdgeInfo | null {
  if (wholeRadio || EDGE_NONE_MODES.includes(String(mode).toLowerCase())) return null;
  const srvOn = st ? st.on : autoOn;
  return { lo: edgeWidthText(shown.low), hi: edgeWidthText(shown.high), how: srvOn ? 'Auto' : 'Manual',
           cutting: !!st?.on && !!st?.cut };
}

/** A box on the label row grid: x span and its rows (r0 lowest … r1). */
export interface RowBox { x0: number; x1: number; r0: number; r1: number }

export interface EdgePlan {
  /** The blocks' lowest row (the width line's); the Lower/Upper line is r + 2. */
  r: number;
  lower: { x: number; w: number; flushRight: boolean; lines: [string, string, string] };
  upper: { x: number; w: number; flushRight: boolean; lines: [string, string, string] };
}

/**
 * Where the two blocks go. `measure` = a line's width; `pad` the room from the edge (5), `gap` the clearance (6), `box`
 * the dark box's margin each side (3). `obstacles` = LISTEN / the VFO's box; `placed` = the spectrum's labels
 * ({lx, w, row, span}). `rowOk(r)` says whether a block whose width line is on row r stays on the spectrum.
 */
export function edgeLabelPlan(e: EdgeInfo | null, loX: number, hiX: number, W: number, measure: (t: string) => number,
                              baseRow: number, obstacles: readonly RowBox[],
                              placed: readonly { lx: number; w: number; row: number; span?: number }[] | null,
                              rowOk: (r: number) => boolean, dpr = 1): EdgePlan | null {
  if (!e || hiX - loX < 10 * dpr) return null;
  const pad = 5 * dpr, gap = 6 * dpr, m = 3 * dpr;
  const L: [string, string, string] = ['Lower', e.how, e.lo], U: [string, string, string] = ['Upper', e.how, e.hi];
  const twL = Math.max(...L.map(measure)), twU = Math.max(...U.map(measure));
  const lOut = loX - pad - twL >= 0, uOut = hiX + pad + twU <= W;
  const lx = lOut ? loX - pad - twL : loX + pad, ux = uOut ? hiX + pad : hiX - pad - twU;
  const boxes = [{ x0: lx - m, x1: lx + twL + m }, { x0: ux - m, x1: ux + twU + m }];
  const hits = (a: { x0: number; x1: number }, b: { x0: number; x1: number }) => a.x0 < b.x1 + gap && b.x0 < a.x1 + gap;
  const rowsClear = (r: number) => {
    for (const bx of boxes) {
      for (const o of obstacles) if (o.r0 <= r + 2 && r <= o.r1 && hits(bx, o)) return false;
      for (const p of placed ?? []) {
        const span = Math.max(1, p.span ?? 1);
        if (p.row + span - 1 >= r && p.row <= r + 2 && hits(bx, { x0: p.lx, x1: p.lx + p.w })) return false;
      }
    }
    return true;
  };
  let r = baseRow;
  while (r < baseRow + 12 && !rowsClear(r)) r++;
  if (!rowsClear(r) || !rowOk(r)) return null;   // ★ no clean place: say nothing rather than overlap
  return { r, lower: { x: lx, w: twL, flushRight: lOut, lines: L }, upper: { x: ux, w: twU, flushRight: !uOut, lines: U } };
}

/**
 * ★★ THE DRAWN PASSBAND'S HYSTERESIS (the web's passbandDrawn): an edge only sets out for a new place when it has moved
 * clearly — more than 6 % of its distance from the dial and at least 150 Hz — and then GLIDES there, a fifth of the way a
 * frame, snapping within 1 Hz. So a passband AUTO nudges by a few hertz each report stays put, a real cut is seen to
 * happen, and a user's own drag (far more than the deadband) follows in ~10 frames. One instance per spectrum.
 */
export class PassbandGlide {
  low = NaN; high = NaN; goalLow = NaN; goalHigh = NaN;
  /** Feed the edges to draw; returns where to draw them THIS frame. */
  step(lo: number, hi: number): { low: number; high: number } {
    const moved = (goal: number, v: number) => !Number.isFinite(goal) || Math.abs(v - goal) > Math.max(150, 0.06 * Math.abs(v));
    if (moved(this.goalLow, lo)) this.goalLow = lo;
    if (moved(this.goalHigh, hi)) this.goalHigh = hi;
    const glide = (v: number, goal: number) => (!Number.isFinite(v) || Math.abs(goal - v) < 1 ? goal : v + (goal - v) * 0.2);
    this.low = glide(this.low, this.goalLow); this.high = glide(this.high, this.goalHigh);
    return { low: this.low, high: this.high };
  }
  /** At rest — nothing left to glide. */
  settled(): boolean { return this.low === this.goalLow && this.high === this.goalHigh; }
}
