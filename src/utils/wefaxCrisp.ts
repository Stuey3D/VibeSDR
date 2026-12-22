/**
 * wefaxCrisp — the "gold standard" WEFAX rendering, app + web (no server cost).
 *
 * ★★★ WHY (Stuart, 2026-10-04, holding up a DWD chart received perfectly: "this is probably a gold standard WEFAX
 *     receive" — clean white paper, solid black lines, readable text). Our charts came out as mid-grey speckle:
 *     measured on Northwood 4610 the "white" paper sat at ~138 of 255. Tested on two real Northwood charts:
 *       1. a 5×5 [1 4 6 4 1] smoothing — noise is random pixel to pixel and averages away; lines and text are
 *          several pixels wide and survive;
 *       2. the chart's OWN paper and ink levels (70th / 2nd percentile of everything received so far);
 *       3. a firm curve: white above 90 % of the way from ink to paper, black below 35 %, a straight ramp between.
 *     ★ NOT pure black-and-white: a hard threshold erased Northwood's grey-shaded title box (dark text on light
 *       shading) and its lighter precipitation areas. The ramp keeps both, and the paper still comes out white.
 * ★★ LIGHTER DOWN THE PAGE, GENTLER RAMP (b101, 2026-12-01 — Stuart: "do the wefax decoder changes"). The 5×5 merged
 *    strokes 1–2 px apart (isobar labels like "1020" went solid). Now [1 2 1]/4 down the page and [1 4 6 4 1]/16 along
 *    the line, black below 30 %, white above 88 %. Measured against the TRUE pictures (4 NOAA line charts of
 *    scripts/wefax-world sent through the decoder at 6/10/15 dB SNR, old and new demodulator — the folder "WEFAX decoder
 *    before-after" on Stuart's Desktop): narrow gaps between strokes kept open 51 → 64 % (old demodulator) and
 *    37 → 50 % (new), pixels right 97.5 → 97.7 / 97.5 → 98.0 %; no speckle at 10 dB and up either way, at 6 dB 1.2 → 2.8
 *    dark specks in 10 000 paper pixels (old) and 2.4 → 6.4 (new). A 3×3 everywhere separated strokes as well but let
 *    6–20× the speckle through on the old demodulator — which is what UberSDR and older servers still send.
 * ★ Works on the lines AFTER SHIFT / SLANT (wefaxAlign), so the smoothing runs down the page as it is drawn. A line
 *   is final once the two below it have arrived (~1 s at 120 lpm); until then it is drawn with what exists.
 */
export const CRISP_WHITE = 0.88;
export const CRISP_BLACK = 0.30;

/** A running histogram of the chart's raw pixels — 256 counters; add every line as it arrives. */
export function newHist(): Uint32Array { return new Uint32Array(256); }
export function addToHist(h: Uint32Array, line: ArrayLike<number>): void {
  for (let i = 0; i < line.length; i++) h[line[i] & 255]++;
}
/** [lo, hi] — below lo is ink (black), above hi is paper (white). Null until there is enough to judge. */
export function crispLevels(h: Uint32Array): [number, number] | null {
  let n = 0;
  for (let v = 0; v < 256; v++) n += h[v];
  if (n < 2000) return null;
  const at = (p: number) => { let acc = 0; for (let v = 0; v < 256; v++) { acc += h[v]; if (acc >= n * p) return v; } return 255; };
  const ink = at(0.02), paper = at(0.70);
  if (paper - ink < 8) return null;              // a blank or flat page: leave it as it is
  return [ink + CRISP_BLACK * (paper - ink), ink + CRISP_WHITE * (paper - ink)];
}

const K = [1, 4, 6, 4, 1];   // /16 along the line; [1 2 1]/4 down the page (see ★★ above)

/**
 * The crisp version of line `y`: `row(j)` returns line j as DRAWN (after shift/slant) or undefined if it has not
 * arrived — a missing neighbour is replaced by the line itself. `out` receives `width` greys.
 */
export function crispLine(row: (j: number) => ArrayLike<number> | undefined, y: number, width: number,
                          lv: [number, number], out: Uint8Array): void {
  const W = width;
  const rows: ArrayLike<number>[] = [];
  const self = row(y);
  if (!self) return;
  for (let d = -1; d <= 1; d++) rows.push(row(y + d) ?? self);
  const v = new Float32Array(W);
  for (let x = 0; x < W; x++) {
    v[x] = (rows[0][x] + rows[1][x] * 2 + rows[2][x]) / 4;
  }
  const [lo, hi] = lv, span = Math.max(1, hi - lo);
  for (let x = 0; x < W; x++) {
    const a = v[x < 2 ? x : x - 2], b = v[x < 1 ? x : x - 1], c = v[x], d = v[x > W - 2 ? x : x + 1], e = v[x > W - 3 ? x : x + 2];
    const g = (a * K[0] + b * K[1] + c * K[2] + d * K[3] + e * K[4]) / 16;
    const t = (g - lo) / span;
    out[x] = t <= 0 ? 0 : t >= 1 ? 255 : Math.round(t * 255);
  }
}

/* ★★★ WEAK-CHART DESPECKLE (2026-12-22 — Stuart, shown the Athens 8105 charts side by side: "the right image on those
 *  look a lot better"). A weak chart's noise is SPECKLE ALONG THE LINE (the demodulator's noise is short horizontal runs);
 *  what the chart draws runs on over several lines. So on noisy lines each pixel becomes the median of itself and the
 *  pixels above and below it (the lines as DRAWN, after shift/slant) — the speckle goes, fronts, coasts, isobars and
 *  wind barbs stay. ADAPTIVE: a line's noise = its mean |step| along the line, over the 9 lines around it, against the
 *  chart's own ink→paper span; under 0.12 untouched, the full median from 0.16, blended between. Clean lines with text
 *  are left alone: the median everywhere blurred Athens's "06:00" towards "08:00". Measured: 0 lines touched on 12 of
 *  the 13 clean NOAA line charts of scripts/wefax-world (0.4 % on PYEA11), 55–76 % of the lines of the weak Athens
 *  charts (12-22 recording). A chart with little ink→paper span (< 100: satellite pictures) is never touched.
 *  Only for what is DRAWN (crispLine's rows) — the aligner's own rendering (wefaxAlign) is unchanged. Integer sums and
 *  one double expression, so vibe_wefax_finish.h (despeckle) matches pixel for pixel. */
export const DESPECKLE_LO = 0.12;
export const DESPECKLE_RAMP = 0.04;
export const DESPECKLE_MIN_SPAN = 100;
export function despeckle(row: (j: number) => ArrayLike<number> | undefined, width: number, lv: [number, number]):
  (j: number) => ArrayLike<number> | undefined {
  const span = (lv[1] - lv[0]) / (CRISP_WHITE - CRISP_BLACK);
  if (span < DESPECKLE_MIN_SPAN) return row;
  const hfC = new Map<number, number>();
  const outC = new Map<number, ArrayLike<number> | undefined>();
  const hf = (j: number): number => {
    const h = hfC.get(j);
    if (h !== undefined) return h;
    const r = row(j);
    let s = -1;
    if (r) { s = 0; for (let x = 1; x < width; x++) s += Math.abs(r[x] - r[x - 1]); }
    hfC.set(j, s);
    return s;
  };
  return (j: number) => {
    if (outC.has(j)) return outC.get(j);
    const self = row(j);
    if (!self) { outC.set(j, undefined); return undefined; }
    let S = 0, c = 0;
    for (let k = j - 4; k <= j + 4; k++) { const h = hf(k); if (h >= 0) { S += h; c++; } }
    const w = Math.min(1, Math.max(0, (S / (c * (width - 1)) / span - DESPECKLE_LO) / DESPECKLE_RAMP));
    if (w <= 0) { outC.set(j, self); return self; }
    const up = row(j - 1) ?? self, dn = row(j + 1) ?? self;
    const o = new Uint8Array(width);
    for (let x = 0; x < width; x++) {
      const p = self[x], q = up[x], r = dn[x];
      const med = Math.max(Math.min(q, p), Math.min(Math.max(q, p), r));
      o[x] = Math.round(w * med + (1 - w) * p);
    }
    outC.set(j, o);
    return o;
  };
}

/* ★★ LOST LINES (2026-10-05). A line the client never got (a gap in the line numbers — dropped on the way, or
 *  skipped by the decoder) was left BLANK: a black stripe across the chart. A WEFAX chart changes little from one
 *  line to the next (120 lpm, ~0.2 mm a line), so the line above is the best guess there is — the way a fax
 *  machine smears its last line over a dropout. Only the DRAWN rows are filled: the received rows (`raw`) stay as
 *  they came, so a filled row never counts as content to findChartAlign or to the paper/ink histogram.
 *  ★ A run longer than WEFAX_FILL_MAX is an outage, not a lost line — smearing one line down 2 cm of chart would
 *    draw weather that was never sent, so a long gap stays blank (honest). */
export const WEFAX_FILL_MAX = 8;

/**
 * Fill every lost row in y0..y1 from the row above. `received(j)` — line j arrived; `copyAbove(y)` — make drawn row y
 * a copy of drawn row y-1 (the caller's storage). Rows are walked top-down, so a run of lost lines all repeat the last
 * received one. A run starting at the top of the chart (nothing above) or longer than `maxRun` is left alone.
 */
export function fillLostLines(received: (j: number) => boolean, copyAbove: (y: number) => void,
                              y0: number, y1: number, maxRun = WEFAX_FILL_MAX): void {
  for (let y = Math.max(1, y0); y <= y1; y++) {
    if (received(y)) continue;
    let k = y - 1;
    while (k >= 0 && !received(k)) k--;
    if (k < 0) continue;                                   // nothing received above it yet
    let e = y + 1;                                         // the run's end: first received row below (or y1+1)
    while (e <= y1 && !received(e)) e++;
    if (e - k - 1 > maxRun) { y = e - 1; continue; }       // an outage, not a lost line — leave it blank
    copyAbove(y);
  }
}
