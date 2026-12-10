/**
 * lazy/tefDialLazy.ts — the TEF6686 dial's station list and DX Log corner text (b103, Stuart 12-07).
 *
 * Fetched only on a TEF (main.ts tefDialMod) so the first visit of every other radio stays inside its budget
 * (scripts/build-web.mjs PAGE_BUDGET — only ever lowered).
 *
 *   • the server's bookmarks (every radio's manual / imported ones, this TEF's learned ones) and this browser's
 *   • EiBi's schedule, ON AIR NOW, on AM / HF (a bookmark wins on the same channel)
 *   • the DX Log's verdicts: "(Local)" / "(DX heard 3 times)" under the station it classed, and its own catches added
 */
import { parseTefBand, tefBandKeep, tefBandBars, tefBandFootnote, tefFootFit, tefBandInView, tefBandForView, type TefBand, type TefBar } from '../../../../src/utils/tefBand';
import { tefProgSeen } from './tefRadioVis';   // ★★ 12-08 RadioDNS programme image + NOW text (rides tefRds)

/** ★★ 12-08 one frame of the band snapshot for the dial (tefUi draws it): the bars in view and the footnote — here, in the
 *  TEF-only chunk, so no other radio's first visit carries it. null = nothing to draw (no DX Log, AM, out of the band). */
/** Paints the bars rising from the scale line (top margin 22 px) in rgb, the live bar strongest, stale ones faint; then sets
 *  the dark LAYER SHADOW everything drawn after carries (Stuart 12-08: the dial and stations read as a layer above the
 *  chart). Returns the footnote, or null when there was nothing to draw (no shadow set). */
export function tefBandPaint(g: CanvasRenderingContext2D, b: TefBand | null, lo: number, hi: number, w: number, specTop: number,
                             rgb: [number, number, number], live: { hz: number; dbf: number } | null,
                             mode = '', lut: Uint8Array | null = null): string | null {
  const f = tefBandFrame(b, lo, hi, Date.now(), live);
  if (!f || !f.bars.length) return null;
  const x = (hz: number) => ((hz - lo) / (hi - lo)) * w;
  const bw = Math.max(1, Math.min(14, (f.stepHz / (hi - lo)) * w * 0.6));
  /* ★★ 12-08 its OWN STRIP from @p specTop to the bottom (Stuart: "make the spectrum a separate element below it"),
   *  framed; the bars fill it (full height, so Flex against Heart still shows), the footnote sits in its top corner. */
  const h = (g.canvas as HTMLCanvasElement).clientHeight || specTop / 0.62;
  const top = specTop + 22, base = h - 3, room = Math.max(1, base - top);
  g.fillStyle = 'rgba(0,0,0,0.35)'; g.fillRect(1, specTop, w - 2, h - specTop - 1);
  g.strokeStyle = 'rgba(255,255,255,0.12)'; g.lineWidth = 1; g.strokeRect(1.5, specTop + 0.5, w - 3, h - specTop - 2);
  /* ★★ 12-08 (Stuart: "a single colour can be difficult to read") three ways to colour a bar: the chosen colour (default);
   *  'pal' — the menu's COLOUR MAP by the bar's height, as the waterfall would draw that level; 'snr' — by its height over
   *  the band's floor (the 10th percentile of the bars in view): red under 10 dB, amber to 25, green above 35. */
  const sorted = mode === 'snr' ? f.bars.map((x) => x.dbf).sort((a, b) => a - b) : null;
  const floor = sorted ? sorted[Math.floor(sorted.length * 0.1)] : 0;
  const colour = (bar: TefBar): [number, number, number] => {
    // ★ from a quarter of the map up: a short bar stays visible
    if (mode === 'pal' && lut && lut.length >= 1024) { const i = Math.round(64 + Math.max(0, Math.min(1, bar.frac)) * 191) * 4; return [lut[i], lut[i + 1], lut[i + 2]]; }
    if (mode === 'snr') {
      const t = Math.max(0, Math.min(1, (bar.dbf - floor - 5) / 30));   // 5 dB → red … 35 dB → green, through amber
      return t < 0.5 ? [230, Math.round(60 + 340 * t), 40] : [Math.round(230 - 380 * (t - 0.5)), 230, Math.round(40 + 40 * (t - 0.5))];
    }
    return rgb;
  };
  for (const bar of f.bars) {
    const bh = Math.max(1, bar.frac * room);
    const [r, gg, bb] = colour(bar);
    g.fillStyle = `rgba(${r},${gg},${bb},${(bar.live ? 1 : bar.stale ? 0.3 : 0.8) * bar.edge})`;   // ★ edge: the fade at a cut-off end
    g.fillRect(Math.round(x(bar.hz) - bw / 2), base - bh, Math.max(1, Math.round(bw)), bh);
  }
  return f.foot;
}
/** ★★ STATION NAMES IN ROWS THAT NEVER OVERPRINT (Stuart 12-06: crowded at full-band zoom), ABOVE AND BELOW the scale
 *  (12-08: "allowing the stations to sit both sides of the dial to prevent overcrowding"): each name takes the first free
 *  slot of above-1, below-1, above-2, below-2, … so neighbours split between the sides. @p items come in PRIORITY order
 *  (names, then bare "PI: …", then EiBi); what finds no room is left off and comes back as the dial zooms in. A DX Log
 *  verdict ("(Local)") is a smaller second line under its name (Stuart 12-07). */
export function tefNamesPaint(g: CanvasRenderingContext2D, items: Array<{ hz: number; name: string; tag?: string; src?: TefSrc }>,
                              x: (hz: number) => number, scaleY: number, tunedHz: number, bottom: number, rgb: [number, number, number],
                              ink: [number, number, number], needle: string, dxRgb?: [number, number, number]) {
  // ★ 12-08 the LOCAL · DX · BOTH switch (tefDxSwitch): only while the key shows (FM, the DX Log ready); the tuned one stays
  if (keyShown && dxShow !== 'both' && tunedHz >= 64e6) {
    const isDx = (t?: string) => !!t && t.startsWith('(DX');
    items = items.filter((s) => s.hz === tunedHz || (dxShow === 'dx' ? isDx(s.tag) : !isDx(s.tag)));
  }
  /* ★★ 12-08 STUART'S SKETCH (after the app's dial — "the app's dial is a better layout"):
   *         96                             97
   *   ------|-------------------------------|-------
   *           Flex FM (Local)                   Smooth (Local)
   *                 Corby Radio (DX)
   *                          Heart (Local)
   *  EVERY name BELOW the scale, STARTING at its frequency (a small block marker in the dial's colour, from the vintage
   *  dial glass) and reading right, the DX Log verdict on the SAME line in brackets; rows stacked down to the dial's
   *  bottom, each name in the first row with room (by priority: names, bare "PI: …", EiBi); what finds none is left off
   *  and comes back as the dial zooms in. A narrow face, so more fit. */
  const [sr, sg, sb] = rgb;
  const PITCH = 16, MK = 5, GAP = 3, PAD = 4, IW = 15;   // IW: the source icon + its gap (12-08: ". v In2Beats (Local)")   // PAD: every name reserves the tuned BOX's margin, so tuning never moves one
  const face = "'Avenir Next Condensed','Roboto Condensed','sans-serif-condensed','Arial Narrow',sans-serif";
  const nameFont = `600 13px ${face}`, tagFont = `500 11px ${face}`;
  /* ★★ 12-08 (Stuart: "the dial needs to be sized to accommodate large blocks of stations close together"): placed in as
   *  many rows as the names need (to 24); drawn while they fit above `bottom`; the rows wanted are RETURNED and the dial
   *  grows to them, up to its share of the window (tefUi drawDial) — a short screen drops the last rows, zoom brings them */
  const rows: Array<Array<[number, number]>> = Array.from({ length: 24 }, () => []);
  // ★ 12-08 (Stuart's screenshot: the 1.6-1.7 MHz stack wrote over "DX Log learning locals") — the dial's last line is the
  //   FOOT (band name · DX Log state · footnote, tefSmallPrint): names stop above it, and the dial grows by it (dialFit)
  const fit = Math.max(1, Math.floor((bottom - FOOT - scaleY - 24) / PITCH) + 1);
  const W = g.canvas.width / (window.devicePixelRatio || 1);
  let want = 0, drawTuned: (() => void) | null = null;
  g.textBaseline = 'alphabetic'; g.textAlign = 'left';
  // ★★ 12-08 stations sharing a frequency (co-channel DX) are ONE BLOCK: their lines in consecutive rows under one marker
  /* ★★ 12-09 (Stuart: "the dial is very crowded" · "your ticks can be the DX colour") A DX CATCH WITH NO NAME — a bare
   *  "PI: …" — is a TICK across the scale line in the DX colour, not a row: the snapshot bar under it already says how
   *  strong it was. Tuned, it is a label again (boxed, as any tuned station). Locals and named stations keep their rows. */
  const tickC = dxRgb ?? rgb;
  dxKeyRgb = tickC;
  // ★ an unset DX colour row shows what DX is drawn in (the local stations' colour) — here, off the first visit
  const dxc = document.getElementById('tefDxColor') as HTMLInputElement | null;
  if (dxc?.dataset.unset) dxc.value = '#' + tickC.map((v) => Math.round(v).toString(16).padStart(2, '0')).join('');
  g.fillStyle = `rgba(${tickC[0]},${tickC[1]},${tickC[2]},0.95)`;
  items = items.filter((s) => {
    if (s.hz === tunedHz || !/^PI[: ]/i.test(s.name) || !/^ ?\(DX/.test(s.tag ?? '')) return true;
    // ★ 12-09 (Stuart: "might be easy to miss a tiny tick") a solid POINTER, 8 px wide, down onto the scale line — in the
    //   gap between the MHz figures and the line, so it still takes no name row; a 1 px stem through the line
    // ★★ 12-09 (Stuart: "solid for recent DX then fade to an outline for older ones") — the age from the tag (DX n|age):
    //   solid to 1 h, the fill fading out to 12 h, then the outline alone (past 24 h it is off the dial, tefDialList)
    const m = /\|(now|(\d+)([mhd]))\)/.exec(s.tag ?? '');
    const ageH = !m || m[1] === 'now' ? 0 : Number(m[2]) * (m[3] === 'm' ? 1 / 60 : m[3] === 'h' ? 1 : 24);
    const fillA = Math.max(0, Math.min(1, 1 - (ageH - 1) / 11));
    const px = Math.round(x(s.hz)) + 0.5;
    g.beginPath(); g.moveTo(px - 4, scaleY - 8.5); g.lineTo(px + 4, scaleY - 8.5); g.lineTo(px, scaleY - 0.5); g.closePath();
    // ★ (Stuart: "brighter and more solid then fades to a dim outline") — a fresh one GLOWS, full strength; the outline
    //   itself dims with age too, to 0.4 at a day
    const lineA = Math.max(0.4, 1 - 0.6 * Math.min(1, ageH / 24));
    const col = g.fillStyle as string;
    if (fillA > 0) {
      if (ageH < 1) { g.shadowColor = col; g.shadowBlur = 6; }
      g.globalAlpha = fillA; g.fill();
      g.shadowBlur = 0;
    }
    g.globalAlpha = lineA; g.strokeStyle = col; g.lineWidth = 1; g.stroke();
    g.fillRect(px - 0.5, scaleY, 1, 5);
    g.globalAlpha = 1;
    return false;
  });
  /* ★★ 12-09 (Stuart: "inspiration and Hits that I manually saved at 107.8 and 107.9 are missing") WHO GETS A ROW FIRST
   *  when there is not room for all: the stations SAVED (yours, the server's) and the LOCALS, then other names, then bare
   *  "PI: …", then EiBi — each tier in the order it came (frequency). Placement still never depends on what is tuned. */
  // ★ 12-09 the SAVED ones (yours, the server owner's) ahead of the locals: nearly every name on a band is a local, so one
  //   shared tier let a crowded patch drop the two stations Stuart saved (107.8 / 107.9)
  const tier = (s: { name: string; tag?: string; src?: TefSrc }) =>
    s.src === 'user' || s.src === 'server' ? 0 : /^ ?\(L\)/.test(s.tag ?? '') ? 1 : s.src === 'eibi' ? 4 : /^PI[: ]/i.test(s.name) ? 3 : 2;
  items = items.map((s, i) => ({ s, i, t: tier(s) })).sort((a, b) => a.t - b.t || a.i - b.i).map((x) => x.s);
  const groups = new Map<number, Array<{ hz: number; name: string; tag?: string; src?: TefSrc }>>();
  for (const s of items) { const gr = groups.get(s.hz); if (gr) gr.push(s); else groups.set(s.hz, [s]); }
  let hidden = 0;
  for (const [hz, gr] of groups) {
    const xx = Math.round(x(hz));
    const lines = gr.map((s) => {
      g.font = nameFont; const nw = g.measureText(s.name).width;
      const tag = s.tag ? ' ' + s.tag : '';
      let tw = 0; if (tag) { g.font = tagFont; tw = g.measureText(tag).width; }
      return { name: s.name, tag, nw, w: IW + nw + tw, src: s.src };
    });
    const mw = Math.max(...lines.map((l) => l.w));
    /* ★ 12-08 at the right edge the name reads LEFT of its marker, so it is never cut off ("Greatest |", "Ca").
     * ★★ 12-09 (Stuart: "around the 98MHz mark would have to be a combination of both left and right") — anywhere: a name
     *  reads RIGHT of its marker where that row has room, else LEFT of it, before it drops a row. */
    const span = (fl: boolean): [number, number] => fl ? [xx - MK / 2 - GAP - mw - PAD, xx + MK / 2 + PAD] : [xx - MK / 2 - PAD, xx + MK / 2 + GAP + mw + PAD];
    const canR = xx + MK / 2 + GAP + mw + PAD <= W - 2, canL = xx - MK / 2 - GAP - mw - PAD >= 2;
    const freeAt = (r: number, [l0, r0]: [number, number]) => r < rows.length && rows[r].every(([l, rr]) => r0 + 2 < l || l0 - 2 > rr);
    /* ★★ 12-09 (Stuart: "lower half of the dial stations are to the right of the mark, upper half they are to the left so
     *  it avoids the edge of the screen clipping") — the side a name PREFERS is by where it sits: the left half reads
     *  right, the right half reads left; the other side only where its own row is blocked. */
    // ★ 12-09 STRICT (Stuart's crop: right-half names that fell back to reading right took the room 107.8 / 107.9 needed):
    //   a name reads the other way ONLY when its own side cannot hold it at all (off the dial's edge) — never because a row
    //   is busy; then it drops a row on its own side
    const own = xx > W / 2;
    const sides = [(own ? canL : canR) ? own : !own];
    let r = -1, flip = sides[0];
    for (let i = 0; i + lines.length <= rows.length && r < 0; i++) {
      for (const fl of sides) {
        const sp = span(fl);
        if (lines.every((_, j) => freeAt(i + j, sp))) { r = i; flip = fl; break; }
      }
    }
    const [a, b] = span(flip);
    const tuned = hz === tunedHz;
    if (r >= 0) { want = Math.max(want, r + lines.length); for (let j = 0; j < lines.length; j++) rows[r + j].push([a, b]); }
    if ((r < 0 || r + lines.length > fit) && !tuned) { hidden += lines.length; continue; }
    const y0 = scaleY + 24 + (r >= 0 && r + lines.length <= fit ? r : 0) * PITCH;   // ★ a tuned name with no room still shows, boxed, in the first row
    // ★ 12-09 (Stuart, a narrow window: "the current station needs to be clearly over the top of the others") — the tuned
    //   block is drawn LAST, on a solid ground, so no later name writes over it
    const draw = () => {
    if (tuned) {   // ★★ 12-08 the TUNED station in its own box in the VFO colour, where it always is: [Flex FM (Local)]
      const bh = lines.length * PITCH + 1;
      g.fillStyle = 'rgba(0,0,0,0.92)'; g.fillRect(a - 2, y0 - 15, b - a + 4, bh + 4);
      g.strokeStyle = needle; g.lineWidth = 1; g.strokeRect(a + 0.5, y0 - 12.5, b - a - 1, bh - 1);
    }
    g.fillStyle = tuned ? needle : `rgba(${ink[0]},${ink[1]},${ink[2]},0.75)`;
    g.fillRect(xx - MK / 2, y0 - 8, MK, 5);   // the marker, at the exact frequency
    lines.forEach((l, j) => {
      const y = y0 + j * PITCH, lx = flip ? xx - MK / 2 - GAP - l.w : xx + MK / 2 + GAP;
      // ★ 12-08 marker · SOURCE icon · name — and mirrored at the right edge: name · icon · marker
      const tx = flip ? lx : lx + IW;
      // ★★ 12-09 (Stuart) DX catches in their own colour (MENU › DISPLAY › DX STATIONS COLOUR) — the listener's choice
      const [cr, cg, cb] = dxRgb && /^ ?\(DX/.test(l.tag) ? dxRgb : [sr, sg, sb];
      g.fillStyle = tuned ? needle : `rgba(${cr},${cg},${cb},0.8)`;
      srcIcon(g, l.src, flip ? lx + l.w - IW + 3 + 5.5 : lx + 5.5, y - 4.5);
      g.font = nameFont; g.fillStyle = tuned ? needle : `rgba(${cr},${cg},${cb},0.9)`; g.fillText(l.name, tx, y);
      if (l.tag) { g.font = tagFont; g.fillStyle = tuned ? needle : `rgba(${cr},${cg},${cb},0.55)`; g.fillText(l.tag, tx + l.nw, y); }
    });
    };
    if (tuned) drawTuned = draw; else draw();
  }
  drawTuned?.();
  namesHidden = hidden;
  g.textAlign = 'center';
  dialFit(g.canvas, want, g.canvas.clientHeight - bottom);
}
/** ★★ 12-08 (Stuart: "the dial labels need their icon for source … space is very limited") — a 9 px mark centred on the
 *  station's frequency, in the fill colour already set: USER head and shoulders (this browser's bookmark), SERVER the
 *  VibeServer node V (the owner's), RDS the RDS ∞ loop without its letters (heard on air: learnt, the DX Log, the live PS),
 *  EiBi a circled E (the schedule). No source: the old block. */
/** The RDS mark's loop — the first path of src/components/rdsLogoPaths.ts (generated from assets/branding/rds/RDS_Logo.svg;
 *  third-party artwork, see src/components/RdsMark.tsx), its own coordinates: x 102.7-518.1, y 149.8-410.2. */
const RDS_LOOP = 'M 232.78125,149.84375 C 160.91375,149.84375 102.65625,208.11554 102.65625,280 C 102.65625,351.86683 160.91375,410.15625 232.78125,410.15625 C 298.42865,410.15624 352.72285,361.5558 361.65625,298.375 C 362.74855,299.94305 363.96945,301.43824 365.34375,302.8125 C 371.42156,308.89096 379.5271,312.25 388.125,312.25 C 405.19831,312.25 419.18745,298.91566 420.28125,282.125 L 420.25,282.0625 L 437.5625,292.125 L 437.6875,292.09375 C 432.26089,314.52239 412.04,331.1875 387.9375,331.1875 C 378.89979,331.18751 370.444,328.82392 363.0625,324.71875 C 362.25199,327.07967 361.3706,329.39707 360.4375,331.6875 C 368.79965,336.15432 378.18625,338.5625 387.9375,338.5625 C 415.49329,338.56251 438.6563,319.46539 444.875,293.8125 L 444.78125,293.71875 L 465.40625,279.84375 L 465.4375,279.75 C 465.3135,237.05979 430.6637,202.5 387.9375,202.5 C 345.14229,202.49999 310.375,237.18646 310.375,280 C 310.375,322.79591 275.59475,357.5 232.78125,357.5 C 189.98465,357.49999 155.28125,322.79592 155.28125,280 L 137.09375,267.875 C 143.05468,220.33152 183.63848,183.5625 232.78125,183.5625 C 249.71215,183.5625 265.59315,187.9296 279.40625,195.59375 L 279.40625,195.53125 C 280.93835,193.55794 282.5496,191.6352 284.1875,189.75 C 269.03541,181.0992 251.47405,176.1875 232.78125,176.1875 C 180.08295,176.1875 136.5702,215.4472 129.875,266.3125 L 129.84375,266.25 L 110.03125,276.28125 L 110.09375,276.1875 C 112.12065,210.17008 166.26985,157.25 232.78125,157.25 C 256.72445,157.25 279.0502,164.08009 297.9375,175.9375 L 297.90625,176.03125 C 299.89784,174.30462 301.9196,172.6658 304,171.0625 L 303.96875,171.03125 C 283.51276,157.65862 259.05005,149.84375 232.78125,149.84375 z M 387.96875,149.875 C 339.72866,149.87499 297.70025,176.12109 275.21875,215.09375 L 275.15625,215.125 C 262.98237,207.16132 248.4411,202.53125 232.8125,202.53125 C 189.999,202.53126 155.3125,237.23533 155.3125,280.03125 L 175.84375,293.71875 L 175.84375,293.75 C 182.02715,319.47335 205.1864,338.59375 232.8125,338.59375 C 265.1436,338.59374 291.375,312.37926 291.375,280.03125 L 291.4375,280.03125 C 291.43749,226.7698 334.70655,183.59375 387.96875,183.59375 C 437.07146,183.59376 477.6332,220.33 483.625,267.8125 L 483.59375,267.875 L 465.4375,280 L 465.46875,280.03125 C 465.46874,322.82717 430.76535,357.53125 387.96875,357.53125 C 374.98306,357.53124 362.7474,354.3255 352,348.6875 C 342.97919,364.31533 330.969,377.99227 316.75,388.96875 C 337.22301,402.35899 361.68155,410.1875 387.96875,410.1875 C 459.83626,410.1875 518.125,351.91571 518.125,280.03125 C 518.12502,208.16441 459.83625,149.875 387.96875,149.875 z M 387.96875,157.28125 C 455.04256,157.28124 509.55595,211.05111 510.71875,277.84375 L 510.65625,277.90625 L 490.9375,266.5625 C 484.33119,215.59149 440.73615,176.1875 387.96875,176.1875 C 330.61906,176.18751 284.0625,222.69987 284.0625,280.03125 C 284.06249,308.29171 261.073,331.21875 232.8125,331.21875 C 208.7284,331.21875 188.5244,314.58092 183.0625,292.1875 L 183.1875,292.15625 L 200.75,282.03125 L 200.8125,282.09375 C 201.3058,289.91647 204.5847,297.20974 210.1875,302.8125 C 216.26661,308.90858 224.37085,312.28125 232.96875,312.28125 C 250.78065,312.28126 265.21875,297.8438 265.21875,280.03125 C 265.21875,212.23434 320.17185,157.28125 387.96875,157.28125 z M 388.125,255.15625 C 401.85071,255.15626 412.96875,266.275 412.96875,280 C 412.96875,293.72499 401.8507,304.84375 388.125,304.84375 C 374.40071,304.84375 363.28125,293.725 363.28125,280 C 363.28124,266.27499 374.4007,255.15625 388.125,255.15625 z M 232.96875,255.1875 C 246.69305,255.1875 257.84375,266.30625 257.84375,280.03125 C 257.84375,293.75625 246.69305,304.875 232.96875,304.875 C 219.24305,304.87499 208.125,293.75625 208.125,280.03125 C 208.125,266.30625 219.24305,255.1875 232.96875,255.1875 z';
let rdsLoop: Path2D | undefined;
function srcIcon(g: CanvasRenderingContext2D, src: TefSrc | undefined, cx: number, cy: number) {
  g.save();
  g.strokeStyle = g.fillStyle as string; g.lineWidth = 1.3; g.lineCap = 'round'; g.lineJoin = 'round';
  if (src === 'user') {
    g.beginPath(); g.arc(cx, cy - 2.2, 2, 0, Math.PI * 2); g.fill();
    g.beginPath(); g.moveTo(cx - 4, cy + 4.3); g.quadraticCurveTo(cx - 4, cy + 0.6, cx, cy + 0.6); g.quadraticCurveTo(cx + 4, cy + 0.6, cx + 4, cy + 4.3); g.closePath(); g.fill();
  } else if (src === 'server') {
    // ★ 12-08 the VibeServer mark (assets/vibeserver-icon.png's badge): the node V — three dots joined in a triangle
    const pts: Array<[number, number]> = [[cx - 3.6, cy - 2.8], [cx + 3.6, cy - 2.8], [cx, cy + 3.6]];
    g.lineWidth = 1; g.beginPath(); g.moveTo(...pts[0]); g.lineTo(...pts[1]); g.lineTo(...pts[2]); g.closePath(); g.stroke();
    for (const [px, py] of pts) { g.beginPath(); g.arc(px, py, 1.6, 0, Math.PI * 2); g.fill(); }
  } else if (src === 'rds') {
    // ★ 12-08 (Stuart: "the RDS Infinity symbol without the R.D.S letters … vector it so it can be colour changed — the
    //   app has it done in this style") — the RDS mark's own loop path (src/components/rdsLogoPaths.ts, the app's
    //   RdsMark), filled in the label's colour, 7 px high
    const k = 7 / 260.34;
    g.translate(cx - (415.47 * k) / 2, cy - 3.5); g.scale(k, k); g.translate(-102.66, -149.84);
    g.fill(rdsLoop ??= new Path2D(RDS_LOOP));
  } else if (src === 'eibi') {
    g.lineWidth = 1.1; g.beginPath(); g.arc(cx, cy, 4.3, 0, Math.PI * 2); g.stroke();
    g.font = '800 7px ui-sans-serif,system-ui,sans-serif'; g.textAlign = 'center'; g.textBaseline = 'middle'; g.fillText('E', cx, cy + 0.4);
  } else g.fillRect(cx - 2.5, cy - 3, 5, 5);
  g.restore();
}
/* ★★ 12-08 THE DIAL IS AS TALL AS ITS NAMES (Stuart: "sized to accommodate large blocks of stations close together";
 *  screens from 720p up): the rows the names want → the height, at most HALF the view (a short screen drops the last rows,
 *  zoom brings them back). Grows at once; never shrinks (12-09, below) — the window caps it. */
let fitRows = 0;
const FOOT = 26;
let namesHidden = 0;
let dxKeyRgb: [number, number, number] = [255, 184, 51];   // ★ 12-09 the DX colour the last paint drew pointers in (the key's pointers)   // ★ 12-09 the names the last paint had no room for (tefNamesPaint → tefSmallPrint's footnote)   // ★ the boxed band label (24 px) and a gap
function dialFit(c: HTMLCanvasElement, want: number, below: number) {
  const view = c.parentElement;
  if (!view) return;
  /* ★★★ 12-09 SIZED FOR ITS LARGEST, NEVER SHRINKS ON ITS OWN (Stuart: "I zoomed in the dial so it decided to shrink and then
   *     the whole spectrum shifted … a good few seconds after"): the 15 s shrink moved every block below. The tallest the
   *     names have needed stays for the session. */
  const n = Math.min(24, Math.max(3, want));
  //    ★ No reset at all (Stuart, again: "dial still shrinks when zoomed"): the first fix reset on any change of the column's
  //      height, and fitAboveDeck moves the column's foot whenever the deck's VTS text changes — so it still shrank a few
  //      seconds after a zoom. The window is already the cap below (half the view, and what the column has free).
  if (n > fitRows) fitRows = n;
  /* ★★ 12-09 NEVER MAKES THE PAGE SCROLL (Stuart: "dial has forced the page to be too big and need scrolling"): at most what the
   *  column has left once every other block has its height — the analyser counted at its floor (min-height), the one block
   *  that gives way — and never under 200 px. Rows that do not fit are dropped (fit, above); zoom brings them back. */
  let used = 0, blocks = 0;
  for (const k of Array.from(view.children) as HTMLElement[]) {
    if (k === c || k.offsetParent === null || getComputedStyle(k).position === 'absolute') continue;
    ++blocks;
    if (k.classList.contains('tefSa')) { used += parseFloat(getComputedStyle(k).minHeight) || 150; continue; }
    /* ★★ 12-10 (Stuart: the dial SHRANK by itself on a tall phone) a block that GROWS into the leftover space (the RDS
     *  block, tefUi's gap fix) is measured at its own size, not its grown one — grown, it already holds the dial's room,
     *  so every pass gave the dial less and the block took it, down to the 200 px floor. */
    if (getComputedStyle(k).flexGrow !== '0') { k.style.flexGrow = '0'; used += k.offsetHeight; k.style.flexGrow = ''; }
    else used += k.offsetHeight;
  }
  const vs = getComputedStyle(view);
  const free = view.clientHeight - used - (parseFloat(vs.paddingTop) || 0) - (parseFloat(vs.paddingBottom) || 0)
             - blocks * (parseFloat(vs.rowGap) || 0) - 2;
  const px = Math.round(Math.max(200, Math.min(view.clientHeight * 0.5, free, 58 + (fitRows - 1) * 16 + 10 + FOOT + below)));
  if (Math.abs(c.clientHeight - px) > 1) c.style.height = px + 'px';
}
/** ★★ 12-08 the dial's small print over the bars — the hint bottom left, the DX Log's state top right, the snapshot's
 *  footnote top left: a heavy dark shadow, drawn twice, a touch brighter (Stuart: "some shadowing over this text as it's
 *  really hard to read … same for all of the extra text too"). */
type DxShow = 'both' | 'local' | 'dx';
let dxShow: DxShow = (() => { try { const v = localStorage.getItem('tefDxShow'); return v === 'local' || v === 'dx' ? v : 'both'; } catch { return 'both'; } })();
let keyShown = false;
let dxSw: HTMLElement | null = null;
/** ★ 12-08 the dial's LOCAL · DX · BOTH switch — a DOM chip over the canvas, right edge at `right` (css px), text baseline
 *  `base`; right < 0 hides it. The listener's own choice, saved in this browser. Returns its width (0 hidden). */
function tefDxSwitch(c: HTMLCanvasElement, right: number, base: number, ink: [number, number, number]): number {
  const host = c.parentElement;
  if (!host) return 0;
  if (!dxSw) {
    if (!document.getElementById('tefDxSwStyle')) {
      const st = document.createElement('style'); st.id = 'tefDxSwStyle';
      st.textContent = '#tefView .tefDxSw{position:absolute;display:flex;gap:2px;z-index:3;font:600 10px ui-monospace,monospace;letter-spacing:.06em}'
        + '#tefView .tefDxSw button{all:unset;cursor:pointer;padding:1px 6px;border:1px solid currentColor;border-radius:3px;opacity:.45}'
        + '#tefView .tefDxSw button.on{opacity:1;background:rgba(255,255,255,.08)}';
      document.head.appendChild(st);
    }
    dxSw = document.createElement('div'); dxSw.className = 'tefDxSw';
    dxSw.title = 'Station names on the dial: the DX Log\'s locals, its DX catches, or both';
    for (const [k, t] of [['local', 'LOCAL'], ['dx', 'DX'], ['both', 'BOTH']] as Array<[DxShow, string]>) {
      const b = document.createElement('button'); b.type = 'button'; b.textContent = t; b.dataset.k = k;
      b.addEventListener('click', () => {
        dxShow = k; try { localStorage.setItem('tefDxShow', k); } catch { /* private mode */ }
        dxSw!.querySelectorAll('button').forEach((x) => x.classList.toggle('on', x.dataset.k === dxShow));
      });
      dxSw.append(b);
    }
  }
  if (dxSw.parentElement !== host) { if (getComputedStyle(host).position === 'static') host.style.position = 'relative'; host.append(dxSw); }
  if (right < 0) { dxSw.style.display = 'none'; return 0; }
  dxSw.style.display = 'flex';
  dxSw.style.color = `rgb(${ink[0]},${ink[1]},${ink[2]})`;
  dxSw.querySelectorAll('button').forEach((x) => x.classList.toggle('on', (x as HTMLElement).dataset.k === dxShow));
  const wd = dxSw.offsetWidth || 120;
  dxSw.style.left = `${c.offsetLeft + right - wd}px`;
  dxSw.style.top = `${c.offsetTop + base - 11}px`;
  return wd;
}
export function tefSmallPrint(g: CanvasRenderingContext2D, w: number, h: number, ink: [number, number, number], hint: string, dx: string, foot: string,
                              footY: number) {
  g.save();
  g.fillStyle = `rgba(${ink[0]},${ink[1]},${ink[2]},0.6)`; g.font = '11px ui-monospace,monospace';
  g.shadowColor = '#000'; g.shadowBlur = 4; g.shadowOffsetX = 1; g.shadowOffsetY = 1;
  // ★ 12-09 (Stuart: the key "needs shadowing so it doesn't blend into the green bar behind") — a solid black HALO under
  //   every line of small print (stroked, round joins), then the shadowed fill: legible over the brightest bar
  const put = (t: string, x: number, y: number, al: CanvasTextAlign) => {
    if (!t) return;
    g.textAlign = al;
    g.save(); g.shadowColor = 'transparent'; g.strokeStyle = 'rgba(0,0,0,0.9)'; g.lineWidth = 3.5; g.lineJoin = 'round';
    g.strokeText(t, x, y); g.restore();
    g.fillText(t, x, y); g.fillText(t, x, y);
  };
  // ★★ 12-08 (Stuart: the hint "should go to the top like the DX Log info"): with the band strip drawn, the hint and the
  //    snapshot's footnote sit in its top-left corner, the DX Log's state top right; without it (AM) the hint stays at the foot.
  //    ★ the footnote was never drawn before — a comment had swallowed its put() on this line
  // ★ 12-08 (Stuart: "the little tiny MW could be a nice bigger bolder one to show the band") — the band in bold at the
  //   strip's corner (FM) or the dial's foot (AM), the footnote small after it; the DX Log's state right, hidden if they'd meet
  // ★ 12-08 (Stuart: "this little FM label should be in a box and a little bigger to show it's the band label") — 20 px
  //   bold in an outlined, rounded box in the ink colour; the footnote and the DX key line up after the box
  const big = '700 20px ui-monospace,monospace', small = '11px ui-monospace,monospace';
  const y = footY > 0 ? footY + 6 : h - 11;
  const PX = 6, BH = 24;
  g.font = big; const tw = hint ? g.measureText(hint).width : 0, bw = hint ? tw + PX * 2 : 0;
  if (hint) {
    g.save(); g.shadowColor = 'transparent';
    g.fillStyle = 'rgba(0,0,0,0.55)'; g.strokeStyle = `rgba(${ink[0]},${ink[1]},${ink[2]},0.75)`; g.lineWidth = 1.5;
    g.beginPath(); g.roundRect(8.5, y - 18.5, bw, BH, 4); g.fill(); g.stroke(); g.restore();
  }
  g.fillStyle = `rgba(${ink[0]},${ink[1]},${ink[2]},0.95)`; put(hint, 8 + PX, y, 'left');
  g.font = small; g.fillStyle = `rgba(${ink[0]},${ink[1]},${ink[2]},0.85)`;
  // ★ 12-08 (Stuart: "a little toggle to show Local / DX only / Both") — beside the key, only when the key shows
  keyShown = dx.startsWith('(L)') && footY > 0;
  const sw = tefDxSwitch(g.canvas as HTMLCanvasElement, keyShown ? w - 8 : -1, y - 3, ink);
  const kx = w - 8 - (sw ? sw + 10 : 0);
  // ★★ 12-09 names left off for want of room are SAID, never silently gone (Stuart: two saved stations "missing")
  // ★★ 12-09 (Stuart's phone: the footnote ran under the switch) FITTED to the room before the switch — shorter forms on a
  //    narrow dial, never drawn under it (src/utils/tefBand.ts tefFootFit)
  const fx = 8 + bw + (hint ? 10 : 0);
  if (foot && footY > 0) foot = tefFootFit(foot, namesHidden, kx - 10 - fx, (t) => g.measureText(t).width);
  const fw = foot ? g.measureText(foot).width : 0;
  if (foot && footY > 0) put(foot, fx, y - 3, 'left');
  const usedL = footY > 0 && foot ? fx + fw : 8 + bw;
  if (dx && usedL + g.measureText(dx).width + 24 <= kx) put(dx, kx, y - 3, 'right');
  /* ★★ 12-09 THE KEY'S OTHER LINES (Stuart's wording): the pointers and the 24 h window, under the first line, right-aligned
   *  — two little pointers drawn as the dial draws them (solid fresh, outline older) in the DX colour */
  if (keyShown) {
    // ★ 12-09 ONE line, Stuart's wording ("the legend … covering the band spectrum too much")
    const l2 = 'DX: No RDS, fades with age, Log only after 24 h';
    const x2 = kx + (sw ? sw + 10 : 0);   // ★ under the switch too: nothing else is there
    put(l2, x2, y + 11, 'right');
    const tx = x2 - g.measureText(l2).width - 8, ty = y + 11;
    const tri = (cx: number, solid: boolean) => {
      g.beginPath(); g.moveTo(cx - 4, ty - 8.5); g.lineTo(cx + 4, ty - 8.5); g.lineTo(cx, ty - 0.5); g.closePath();
      g.strokeStyle = g.fillStyle = `rgb(${dxKeyRgb[0]},${dxKeyRgb[1]},${dxKeyRgb[2]})`; g.lineWidth = 1;
      if (solid) { g.globalAlpha = 1; g.fill(); } else { g.globalAlpha = 0.45; g.stroke(); }
      g.globalAlpha = 1;
    };
    g.save(); g.shadowColor = 'transparent'; tri(tx - 12, true); tri(tx, false); g.restore();
  }
  g.restore();
}
/** ★★ 12-08 THE VFO IN THE WATERFALL'S ACRYLIC (Stuart: "the VFO could have its acrylic look and the currently tuned
 *  station sit above the VFO like it does in waterfall view") — waterfall.ts _drawNeedle at its default intensity:
 *  sideband panels across the receiver's IF bandwidth rising toward the needle, glowing edges, an LED needle of three
 *  glow layers and a crisp core; then the tuned station in the waterfall's label box over it. */
let vfoHalf = -1, vfoHalfAt = 0;   // the DRAWN half-width (Hz) and when it last moved
export function tefVfoPaint(g: CanvasRenderingContext2D, w: number, h: number, nx: number, halfHz: number, pxPerHz: number, needle: string,
                            rgb: [number, number, number], name: string, tag: string): boolean {
  /* ★★ 12-08 (Stuart: "smooth over the auto bandwidth … this looks very erratic"): AUTO moves the TEF's filter on every
   *  reading on a weak or crowded channel, so the panels jumped wider and narrower each frame. The DRAWN width eases toward
   *  the receiver's over ~1.5 s (time-based, so a fast redraw while dragging eases no faster); the BW readout stays exact.
   *  In Hz, so zooming the dial never makes it lag. */
  const now = performance.now();
  vfoHalf = vfoHalf < 0 ? halfHz : vfoHalf + (halfHz - vfoHalf) * (1 - Math.exp(-Math.max(0, now - vfoHalfAt) / 1500));
  vfoHalfAt = now;
  const loX = nx - Math.max(4, vfoHalf * pxPerHz), hiX = nx + Math.max(4, vfoHalf * pxPerHz);
  const [nr, ng, nb] = rgb;
  const col = (al: number) => `rgba(${nr},${ng},${nb},${al})`;
  const loC = Math.max(0, loX), hiC = Math.min(w, hiX);
  if (nx > loC) {
    const gr = g.createLinearGradient(loC, 0, nx, 0);
    gr.addColorStop(0, col(0.03)); gr.addColorStop(0.15, col(0.06)); gr.addColorStop(0.55, col(0.14)); gr.addColorStop(1, col(0.28));
    g.fillStyle = gr; g.fillRect(loC, 0, nx - loC, h);
  }
  if (hiC > nx) {
    const gr = g.createLinearGradient(nx, 0, hiC, 0);
    gr.addColorStop(0, col(0.28)); gr.addColorStop(0.45, col(0.14)); gr.addColorStop(0.85, col(0.06)); gr.addColorStop(1, col(0.03));
    g.fillStyle = gr; g.fillRect(nx, 0, hiC - nx, h);
  }
  const vline = (xx: number) => { g.beginPath(); g.moveTo(xx, 0); g.lineTo(xx, h); g.stroke(); };
  for (const ex of [loX, hiX]) {
    if (ex <= 0 || ex >= w) continue;
    g.strokeStyle = col(0.35); g.lineWidth = 0.75; g.shadowColor = col(0.35); g.shadowBlur = 8;
    vline(Math.round(ex) + 0.5); g.shadowBlur = 0; vline(Math.round(ex) + 0.5);
  }
  if (nx >= 0 && nx <= w) {
    for (const [al, blur, lw] of [[0.35, 28, 1.5], [0.7, 16, 0.8], [0.8, 6, 0.8]]) {
      g.strokeStyle = col(al); g.lineWidth = lw; g.shadowColor = col(al); g.shadowBlur = blur; vline(nx);
    }
    g.shadowBlur = 0; g.strokeStyle = needle; g.lineWidth = 0.75; vline(nx);
  }
  if (!name) return true;   // ★★ 12-08 the tuned station is boxed in its own place on the dial (tefNamesPaint)
  const nameFont = '600 12px ui-monospace,monospace', tagFont = '500 10px ui-monospace,monospace';
  // ★★ 12-08 ONE line at the very top, over the numbers (Stuart's sketch): "Flex FM (Local)"
  g.font = nameFont; const nw = g.measureText(name).width;
  const tg = tag ? ' ' + tag : '';
  let tw = nw; if (tg) { g.font = tagFont; tw += g.measureText(tg).width; }
  const bw = tw + 12, bh = 19;
  const bx = Math.max(2, Math.min(w - bw - 2, nx - bw / 2)), by = 4;
  g.fillStyle = 'rgba(0,0,0,0.65)'; g.fillRect(bx, by, bw, bh);
  g.strokeStyle = col(0.35); g.lineWidth = 1; g.strokeRect(bx + 0.5, by + 0.5, bw - 1, bh - 1);
  g.textAlign = 'left'; g.fillStyle = needle;
  g.font = nameFont; g.fillText(name, bx + 6, by + 14);
  if (tg) { g.font = tagFont; g.globalAlpha = 0.7; g.fillText(tg, bx + 6 + nw, by + 14); g.globalAlpha = 1; }
  g.textAlign = 'center';
  return true;
}
export function tefBandFrame(b: TefBand | null, loHz: number, hiHz: number, nowMs: number, live: { hz: number; dbf: number } | null)
  : { bars: TefBar[]; foot: string; stepHz: number } | null {
  b = tefBandForView(b, loHz, hiHz);   // ★ 12-09 OIRT / extended / the main band — the strip in view
  if (!b || !tefBandInView(b, loHz, hiHz)) return null;
  const clock = (d: Date) => d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
  return { bars: tefBandBars(b, loHz, hiHz, nowMs, live), foot: tefBandFootnote(b, nowMs, clock), stepHz: b.stepKhz * 1e3 };
}

/** ★ 12-08 src: where the name came from — the dial draws its icon (user / server / RDS / EiBi) */
export type TefSrc = 'user' | 'server' | 'rds' | 'eibi';
export interface TefDialStation { hz: number; name: string; prio: number; tag?: string; src?: TefSrc }
export interface TefDxEntry { freqKhz?: number; ps?: string; pi?: string; class?: string; timesHeard?: number; lastHeard?: number; unid?: boolean }
interface Bm { frequency: number; name?: string; manual?: boolean }
interface Sta { frequency: number; name?: string; source?: string; comment?: string }

const TEF_DIAL_DX_SEC = 24 * 3600;
export function tefDialList(srv: Bm[], mine: Bm[], sta: Sta[], eibiOnAir: (comment: string | undefined, nowMin: number) => boolean,
                            dx: TefDxEntry[], d: Date): TefDialStation[] {
  const inBand = (hz: number) => (hz >= 64e6 && hz <= 108e6) || (hz >= 144e3 && hz <= 27e6);
  const list: TefDialStation[] = [];
  // ★ 12-08 the receiver's own: the owner's saved (manual) = SERVER, learnt from RDS (manual false) = RDS; this browser's = USER
  for (const b of srv) if (b.name && inBand(b.frequency)) list.push({ hz: b.frequency, name: b.name, prio: 1, src: b.manual === false ? 'rds' : 'server' });
  for (const b of mine) if (b.name && inBand(b.frequency)) list.push({ hz: b.frequency, name: b.name, prio: 1, src: 'user' });
  const nowMin = d.getUTCHours() * 60 + d.getUTCMinutes();
  for (const r of sta) {
    if (r.source !== 'eibi' || !r.name || !(r.frequency >= 144e3 && r.frequency <= 27e6) || !eibiOnAir(r.comment, nowMin)) continue;
    if (list.some((x) => Math.abs(x.hz - r.frequency) <= 1000)) continue;
    list.push({ hz: r.frequency, name: r.name, prio: 3, src: 'eibi' });
  }
  /* ★★ 12-08 CO-CHANNEL (Stuart: "if multiple stations on one frequency, they sit as a 2-tier block"): a channel where the
   *  DX Log has TWO OR MORE stations with different PIs shows EACH as its own line with its own verdict (the dial stacks
   *  them under one marker) — the log's own evidence, so a bookmark spelled unlike the RDS name never makes a phantom
   *  second station. Such a channel's other names give way to the log's lines. */
  // ★ 12-08 (Stuart: "the log should keep all DX, the dial maybe shows the last 24 h") — a DX catch leaves the DIAL a day
  //   after it was last heard (the log keeps it; it returns the moment it is heard again, by the scanner or a listener).
  //   Locals always show. The tag carries the age, so a night-old catch reads as one: (DX 3|20h).
  const nowS = Date.now() / 1000;
  dx = dx.filter((e) => e.class !== 'dx' || !(Number(e.lastHeard) > 0) || nowS - Number(e.lastHeard) <= TEF_DIAL_DX_SEC);
  const chan = (hz: number) => Math.round(hz / 1e5);
  const byChan = new Map<number, TefDxEntry[]>();
  for (const e of dx) {
    const hz = (Number(e.freqKhz) || 0) * 1000;
    if (!(hz >= 64e6 && hz <= 108e6) || (e.class !== 'dx' && e.class !== 'local') || !e.pi) continue;
    const k = chan(hz), arr = byChan.get(k) ?? [];
    if (!arr.some((x) => x.pi === e.pi)) arr.push(e);
    byChan.set(k, arr);
  }
  const multi = new Set([...byChan].filter(([, a]) => a.length > 1).map(([k]) => k));
  for (let i = list.length - 1; i >= 0; i--) if (list[i].hz >= 64e6 && multi.has(chan(list[i].hz))) list.splice(i, 1);
  for (const k of multi) {
    for (const e of byChan.get(k)!) {
      const n = Number(e.timesHeard) || 1;
      const name = (e.ps || '').trim() || `PI: ${e.pi}`;
      list.push({ hz: k * 1e5, name, prio: 1, src: 'rds', tag: tefDxTag(e.class, n, e.lastHeard) });
    }
  }
  // ★★ the DX Log's verdicts: tag the station on that channel, or add it when nothing else names it
  for (const e of dx) {
    if ((Number(e.freqKhz) || 0) * 1000 >= 64e6 && multi.has(chan((Number(e.freqKhz) || 0) * 1000))) continue;   // (above)
    const hz = (Number(e.freqKhz) || 0) * 1000;
    if (!(hz > 0) || !inBand(hz) || (e.class !== 'dx' && e.class !== 'local')) continue;
    const n = Number(e.timesHeard) || 1;
    const tag = tefDxTag(e.class, n, e.lastHeard);
    const tol = hz >= 30e6 ? 20000 : 1000;
    const had = list.find((x) => Math.abs(x.hz - hz) <= tol && x.prio < 3);
    if (had) { if (!had.tag || e.class === 'dx') had.tag = tag; }
    else {
      // ★★ 12-10 the weak-signal path's catch has no name to show and is never given one: UNIDENTIFIED, in the DX colour
      const name = (e.ps || '').trim() || (e.unid ? 'UNIDENTIFIED' : e.pi ? `PI: ${e.pi}` : '');
      if (name) list.push({ hz, name, prio: 2, tag, src: 'rds' });
    }
  }
  return list;
}

/** The dial's corner: "DX Log learning locals · DX ready in 21 h" while the first day builds the baseline, then the counts. */
/** ★ 12-08 (Stuart: "(L)" / "(DX 4)" — the long "(Local)" / "(DX heard 4 times)" made the labels too wide); the dial's
 *  foot carries the key (tefDxStatusText). */
// ★ 12-08 (Stuart: "(DX7|1h) — DX, heard n times, last heard") — how long since it was last heard: now · 25m · 1h · 3d
//   (the dial's list is rebuilt each minute — main.ts tefDialStations — so the age keeps up)
const tefAge = (t?: number) => {
  const s = t ? Date.now() / 1000 - t : NaN;
  if (!(s >= 0)) return '';
  return s < 120 ? 'now' : s < 3600 ? `${Math.floor(s / 60)}m` : s < 172800 ? `${Math.floor(s / 3600)}h` : `${Math.floor(s / 86400)}d`;
};
const tefDxTag = (cls: string | undefined, n: number, last?: number) => {
  if (cls === 'local') return '(L)';
  const a = tefAge(last);
  return a ? `(DX ${n}|${a})` : `(DX ${n})`;
};
export function tefDxStatusText(dx: { entries: TefDxEntry[]; bootstrap: boolean; ends: number; now: number; at: number }, nowMs: number): string {
  if (dx.bootstrap) {
    const left = dx.ends - (dx.now + (nowMs - dx.at) / 1000);
    const h = Math.max(1, Math.ceil(left / 3600));
    // ★ 12-08 (Stuart: "no stations show (L) yet, so either both show or neither — don't show the key until the DX Log is
    //   ready") — while it learns, no tags and no key: only when it will be ready
    return `DX Log learning · ready ${left > 0 ? `in ${h} h` : 'soon'}`;
  }
  // ★ 12-08 the KEY to the labels' tags (Stuart: "a little legend … word it better and more compact"); n counts the
  //   scanner's catches AND a listener's (vibe_dxscan.h noteListenerFm — at most one per 10 minutes a station)
  return '(L) local \u00b7 (DX n|age) DX, heard n times, last heard';
}

export interface TefDx { entries: TefDxEntry[]; bootstrap: boolean; ends: number; now: number; at: number; band: TefBand | null }
/** ★★ The receiver's DX Log (GET /vibeserver/dxlog.json — the DX LOG view's request and gate), fetched while a TEF is shown
 *  and the server has one: at once, then every five minutes (the scanner works only while nobody listens), never under the
 *  page's floor, skipped while the tab is hidden. Returns the stop. */
let dxSoonAt = 0;
export function tefDxRun(o: { ok: () => boolean; url: () => string; floorMs: number; got: (d: TefDx) => void }): () => void {
  let last = 0, dead = false;
  const go = async () => {
    // ★★ 12-08 (Stuart: no bars after a reload) the page learns "this server has a DX Log" (hwinfo) AFTER this starts, so
    //    the first round used to find ok() false and wait the whole 5 minutes. Now it looks every 5 s until it has fetched,
    //    and then once every 5 minutes as before — never more often (the 11-24 Workers storm).
    // ★ 12-08 …or once, ~30 s after a listener settles on a new station (tefLearnSeen): the server files a listener's catch
    //   after 20 s of a held PI, and the dial should tag it then, not up to 5 minutes later. Never twice a minute.
    const soon = dxSoonAt > 0 && Date.now() >= dxSoonAt && Date.now() - last >= 60_000;
    if (dead || !o.ok() || document.hidden || (last > 0 && !soon && Date.now() - last < Math.max(o.floorMs, 300_000))) return;
    if (soon) dxSoonAt = 0;
    last = Date.now();
    try {
      const r = await fetch(o.url(), { cache: 'no-store' });
      // ★ 12-08 not ready (503 while the server loads the log after a restart): try again on the next 5-s tick, not in 5 min
      if (!r.ok && r.status === 503) { last = 0; return; }
      if (!r.ok || dead) return;
      const j = await r.json() as { entries?: TefDxEntry[]; bootstrap?: boolean; bootstrapEnds?: number; now?: number };
      const at = Date.now();
      // ★★ 12-08 the band snapshot rides this same answer (`tefBand`) — so bars exist only where the DX Log does
      o.got({ entries: Array.isArray(j.entries) ? j.entries.slice(0, 500) : [], bootstrap: !!j.bootstrap,
              ends: Number(j.bootstrapEnds) || 0, now: Number(j.now) || 0, at, band: parseTefBand(j, at) });
    } catch { /* offline — the next round */ }
  };
  void go();
  const t = window.setInterval(() => { void go(); }, 5_000);
  return () => { dead = true; clearInterval(t); };
}

/* ★★ (Stuart 12-07: "any RDS learnt after the scan, by a user or the DX Log, updates the bookmarks and the dial"): the server
 *  learns a station once its name has settled — so a NEW settled name asks for the server's list again 8 s later
 *  (refreshServerBookmarks floors itself at 10 s); the dial and an open Bookmarks panel follow. */
let learnKey = '', learnTimer: number | null = null;
export function tefLearnSeen(m: unknown, st: { freq: number } | null, refresh: () => void): void {
  tefProgSeen(m);   // ★★ 12-08 every tefRds passes here — RadioVIS's "prog" with it (lazy/tefRadioVis.ts: no first-visit bytes)
  const ps = String((m as { ps?: unknown })?.ps ?? '').trim();
  const key = st ? `${Math.round(st.freq / 1e4)}|${ps}` : '';
  if (ps.length < 2 || /[?_]/.test(ps) || key === learnKey) return;
  learnKey = key;
  dxSoonAt = Date.now() + 30_000;   // ★ 12-08 and the DX Log again — a listener's catch is a DX spot too (tefDxRun)
  if (learnTimer != null) clearTimeout(learnTimer);
  learnTimer = window.setTimeout(() => { learnTimer = null; refresh(); }, 8000);
}
export { tefBandKeep };

/** ★ 12-08 the European PTY names — moved out of tefUi (first visit) into this chunk; the TEF screen asks via its host. */
const PTY_EU = [
  'None', 'News', 'Current Affairs', 'Information', 'Sport', 'Education', 'Drama',
  'Culture', 'Science', 'Varied', 'Pop Music', 'Rock Music', 'Easy Listening',
  'Light Classical', 'Serious Classical', 'Other Music', 'Weather', 'Finance',
  "Children's", 'Social Affairs', 'Religion', 'Phone In', 'Travel', 'Leisure',
  'Jazz Music', 'Country Music', 'National Music', 'Oldies Music', 'Folk Music',
  'Documentary', 'Alarm Test', 'Alarm',
];
export function tefPtyName(n: number): string { return PTY_EU[n] ?? ''; }

/** ★★ 12-08 (Stuart) THE RDS QUALITY METER a TEF radio's display has: the RECENT good-block share (BLER's total is the whole
 *  visit), a segmented bar beside "PS" in the PS colour; it empties when RDS stops and starts again on a retune. */
const rq = { f: 0, g: 0, b: 0, q: 0, t: 0 };
export function tefRdsMeter(key: HTMLElement, freq: number, groups: number, bad: number): void {
  if (!document.getElementById('tefRdsqStyle')) {
    // ★★ 12-08 (Stuart: "called RDS signal and be a little mobile phone style signal bar — it looked like a glitch")
    const s = document.createElement('style'); s.id = 'tefRdsqStyle';
    s.textContent = '#tefView .rdsq{display:inline-flex;align-items:flex-end;gap:2px;height:11px;margin-left:6px;vertical-align:-1px}'
      + '#tefView .rdsq i{width:3px;background:rgba(255,255,255,.18);border-radius:1px}'
      // ★ 12-08 (Stuart: "red amber green too please") — the lit bars all take the level's colour, as a phone's do,
      //   the multipath/noise bars' palette: 1 bar red, 2-3 amber, 4-5 green
      + '#tefView .rdsq.r i.on{background:#ff4a3d}#tefView .rdsq.a i.on{background:#ffb833}#tefView .rdsq.g i.on{background:#3fd45a}'
      + '#tefView .rdsqL{margin-left:16px}';
    document.head.appendChild(s);
  }
  const now = performance.now(), dG = groups - rq.g;
  if (freq !== rq.f || dG < 0) rq.q = 0;
  else if (dG > 0) rq.q += (1 - (bad - rq.b) / dG - rq.q) * 0.35;
  else if (now - rq.t > 2500) rq.q *= 0.5;
  if (dG || freq !== rq.f) rq.t = now;
  Object.assign(rq, { f: freq, g: groups, b: bad });
  const q = Math.max(0, Math.min(1, rq.q));
  const lab = document.createElement('span'); lab.className = 'rdsqL'; lab.textContent = 'RDS SIGNAL';
  const m = document.createElement('span'); m.className = 'rdsq';
  const lit = q < 0.05 ? 0 : Math.max(1, Math.round(q * 5));   // 0-5 bars, a phone's
  m.className = 'rdsq ' + (lit >= 4 ? 'g' : lit >= 2 ? 'a' : 'r');
  for (let k = 0; k < 5; k++) { const b = document.createElement('i'); b.style.height = `${(k + 1) * 20}%`; if (k < lit) b.className = 'on'; m.append(b); }
  m.title = lab.title = `RDS signal: ${Math.round(q * 100)} % of recent blocks good`;
  key.append(lab, m);
}

/** ★★ 12-08 (Stuart: "a little bar that goes green amber and red the higher it goes … those numbers change so quickly
 *  it's hard to read them") — multipath / ultrasonic noise (AM: co-channel / noise) as "NN %" + a segmented bar each, the
 *  number padded so it never shifts the bar. Green to 15 %, amber to 40 %, red above. */
export function tefPctBars(v: HTMLElement, a: number, b: number): void {
  if (!document.getElementById('tefPctStyle')) {
    const s = document.createElement('style'); s.id = 'tefPctStyle';
    // ★ 12-08 (Stuart: "a line of room here as the signal is already on 2 lines") — each bar on the second line, under its %
    s.textContent = '#tefView .pctc{display:inline-block;margin-right:22px}'
      + '#tefView .pctb{display:block;width:56px;height:8px;margin-top:6px;'
      + 'background:linear-gradient(90deg,var(--c) calc(var(--q)*100%),rgba(255,255,255,.14) 0);'
      + '-webkit-mask:repeating-linear-gradient(90deg,#000 0 4px,transparent 0 6px);mask:repeating-linear-gradient(90deg,#000 0 4px,transparent 0 6px)}';
    document.head.appendChild(s);
  }
  v.textContent = '';
  for (const n of [a, b]) {
    const p = Math.max(0, Math.min(100, Math.round(n)));
    const bar = document.createElement('i'); bar.className = 'pctb';
    bar.style.setProperty('--q', String(p / 100));
    bar.style.setProperty('--c', p <= 15 ? '#3fd45a' : p <= 40 ? '#ffb833' : '#ff4a3d');
    const c = document.createElement('span'); c.className = 'pctc';
    c.append(`${String(p).padStart(3, '\u2007')} %`, bar);
    v.append(c);
  }
}
