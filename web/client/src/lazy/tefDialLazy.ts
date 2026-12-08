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
import { parseTefBand, tefBandKeep, tefBandBars, tefBandFootnote, tefBandInView, type TefBand, type TefBar } from '../../../../src/utils/tefBand';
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
export function tefNamesPaint(g: CanvasRenderingContext2D, items: Array<{ hz: number; name: string; tag?: string }>,
                              x: (hz: number) => number, scaleY: number, tunedHz: number, bottom: number, rgb: [number, number, number],
                              ink: [number, number, number], needle: string) {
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
  const PITCH = 16, MK = 5, GAP = 3, PAD = 4;   // PAD: every name reserves the tuned BOX's margin, so tuning never moves one
  const face = "'Avenir Next Condensed','Roboto Condensed','sans-serif-condensed','Arial Narrow',sans-serif";
  const nameFont = `600 13px ${face}`, tagFont = `500 11px ${face}`;
  /* ★★ 12-08 (Stuart: "the dial needs to be sized to accommodate large blocks of stations close together"): placed in as
   *  many rows as the names need (to 24); drawn while they fit above `bottom`; the rows wanted are RETURNED and the dial
   *  grows to them, up to its share of the window (tefUi drawDial) — a short screen drops the last rows, zoom brings them */
  const rows: Array<Array<[number, number]>> = Array.from({ length: 24 }, () => []);
  const fit = Math.max(1, Math.floor((bottom - scaleY - 24) / PITCH) + 1);
  const W = g.canvas.width / (window.devicePixelRatio || 1);
  let want = 0;
  g.textBaseline = 'alphabetic'; g.textAlign = 'left';
  // ★★ 12-08 stations sharing a frequency (co-channel DX) are ONE BLOCK: their lines in consecutive rows under one marker
  const groups = new Map<number, Array<{ hz: number; name: string; tag?: string }>>();
  for (const s of items) { const gr = groups.get(s.hz); if (gr) gr.push(s); else groups.set(s.hz, [s]); }
  for (const [hz, gr] of groups) {
    const xx = Math.round(x(hz));
    const lines = gr.map((s) => {
      g.font = nameFont; const nw = g.measureText(s.name).width;
      const tag = s.tag ? ' ' + s.tag : '';
      let tw = 0; if (tag) { g.font = tagFont; tw = g.measureText(tag).width; }
      return { name: s.name, tag, nw, w: nw + tw };
    });
    const mw = Math.max(...lines.map((l) => l.w));
    // ★ 12-08 at the right edge the name reads LEFT of its marker, so it is never cut off ("Greatest |", "Ca")
    const flip = xx + MK / 2 + GAP + mw + PAD > W - 2;
    const a = flip ? xx - MK / 2 - GAP - mw - PAD : xx - MK / 2 - PAD, b = flip ? xx + MK / 2 + PAD : xx + MK / 2 + GAP + mw + PAD;
    const free = (r: number) => r < rows.length && rows[r].every(([l, rr]) => b + 2 < l || a - 2 > rr);
    let r = -1;
    for (let i = 0; i + lines.length <= rows.length; i++) if (lines.every((_, j) => free(i + j))) { r = i; break; }
    const tuned = hz === tunedHz;
    if (r >= 0) { want = Math.max(want, r + lines.length); for (let j = 0; j < lines.length; j++) rows[r + j].push([a, b]); }
    if ((r < 0 || r + lines.length > fit) && !tuned) continue;
    const y0 = scaleY + 24 + (r >= 0 && r + lines.length <= fit ? r : 0) * PITCH;   // ★ a tuned name with no room still shows, boxed, in the first row
    if (tuned) {   // ★★ 12-08 the TUNED station in its own box in the VFO colour, where it always is: [Flex FM (Local)]
      const bh = lines.length * PITCH + 1;
      g.fillStyle = 'rgba(0,0,0,0.75)'; g.fillRect(a, y0 - 13, b - a, bh);
      g.strokeStyle = needle; g.lineWidth = 1; g.strokeRect(a + 0.5, y0 - 12.5, b - a - 1, bh - 1);
    }
    g.fillStyle = tuned ? needle : `rgba(${ink[0]},${ink[1]},${ink[2]},0.75)`;
    g.fillRect(xx - MK / 2, y0 - 8, MK, 5);   // the marker, at the exact frequency
    lines.forEach((l, j) => {
      const y = y0 + j * PITCH, tx = flip ? xx - MK / 2 - GAP - l.w : xx + MK / 2 + GAP;
      g.font = nameFont; g.fillStyle = tuned ? needle : `rgba(${sr},${sg},${sb},0.9)`; g.fillText(l.name, tx, y);
      if (l.tag) { g.font = tagFont; g.fillStyle = tuned ? needle : `rgba(${sr},${sg},${sb},0.55)`; g.fillText(l.tag, tx + l.nw, y); }
    });
  }
  g.textAlign = 'center';
  dialFit(g.canvas, want, g.canvas.clientHeight - bottom);
}
/* ★★ 12-08 THE DIAL IS AS TALL AS ITS NAMES (Stuart: "sized to accommodate large blocks of stations close together";
 *  screens from 720p up): the rows the names want → the height, at most HALF the view (a short screen drops the last rows,
 *  zoom brings them back). Grows at once; shrinks only after 15 s lower, so tuning or a passing PS never makes it bounce. */
let fitRows = 0, fitLowSince = 0;
function dialFit(c: HTMLCanvasElement, want: number, below: number) {
  const view = c.parentElement;
  if (!view) return;
  const now = Date.now(), n = Math.min(24, Math.max(3, want));
  if (n > fitRows || !fitRows) { fitRows = n; fitLowSince = 0; }
  else if (n < fitRows) { if (!fitLowSince) fitLowSince = now; else if (now - fitLowSince > 15000) { fitRows = n; fitLowSince = 0; } }
  else fitLowSince = 0;
  const px = Math.round(Math.max(200, Math.min(view.clientHeight * 0.5, 58 + (fitRows - 1) * 16 + 10 + below)));
  if (Math.abs(c.clientHeight - px) > 1) c.style.height = px + 'px';
}
/** ★★ 12-08 the dial's small print over the bars — the hint bottom left, the DX Log's state top right, the snapshot's
 *  footnote top left: a heavy dark shadow, drawn twice, a touch brighter (Stuart: "some shadowing over this text as it's
 *  really hard to read … same for all of the extra text too"). */
export function tefSmallPrint(g: CanvasRenderingContext2D, w: number, h: number, ink: [number, number, number], hint: string, dx: string, foot: string,
                              footY: number) {
  g.save();
  g.fillStyle = `rgba(${ink[0]},${ink[1]},${ink[2]},0.6)`; g.font = '11px ui-monospace,monospace';
  g.shadowColor = '#000'; g.shadowBlur = 4; g.shadowOffsetX = 1; g.shadowOffsetY = 1;
  const put = (t: string, x: number, y: number, al: CanvasTextAlign) => { if (t) { g.textAlign = al; g.fillText(t, x, y); g.fillText(t, x, y); } };
  // ★★ 12-08 (Stuart: the hint "should go to the top like the DX Log info"): with the band strip drawn, the hint and the
  //    snapshot's footnote sit in its top-left corner, the DX Log's state top right; without it (AM) the hint stays at the foot.
  //    ★ the footnote was never drawn before — a comment had swallowed its put() on this line
  // ★ 12-08 (Stuart: "the little tiny MW could be a nice bigger bolder one to show the band") — the band in bold at the
  //   strip's corner (FM) or the dial's foot (AM), the footnote small after it; the DX Log's state right, hidden if they'd meet
  const big = '700 17px ui-monospace,monospace', small = '11px ui-monospace,monospace';
  const y = footY > 0 ? footY + 2 : h - 9;
  g.font = big; const bw = hint ? g.measureText(hint).width : 0;
  g.fillStyle = `rgba(${ink[0]},${ink[1]},${ink[2]},0.9)`; put(hint, 8, y, 'left');
  g.font = small; g.fillStyle = `rgba(${ink[0]},${ink[1]},${ink[2]},0.6)`;
  const fx = 8 + bw + (hint ? 14 : 0), fw = foot ? g.measureText(foot).width : 0;
  if (foot && footY > 0) put(foot, fx, y - 1, 'left');
  const usedL = footY > 0 && foot ? fx + fw : 8 + bw;
  if (dx && usedL + g.measureText(dx).width + 24 <= w) put(dx, w - 8, y - 1, 'right');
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
  if (!b || !tefBandInView(b, loHz, hiHz)) return null;
  const clock = (d: Date) => d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
  return { bars: tefBandBars(b, loHz, hiHz, nowMs, live), foot: tefBandFootnote(b, nowMs, clock), stepHz: b.stepKhz * 1e3 };
}

export interface TefDialStation { hz: number; name: string; prio: number; tag?: string }
export interface TefDxEntry { freqKhz?: number; ps?: string; pi?: string; class?: string; timesHeard?: number }
interface Bm { frequency: number; name?: string }
interface Sta { frequency: number; name?: string; source?: string; comment?: string }

export function tefDialList(srv: Bm[], mine: Bm[], sta: Sta[], eibiOnAir: (comment: string | undefined, nowMin: number) => boolean,
                            dx: TefDxEntry[], d: Date): TefDialStation[] {
  const inBand = (hz: number) => (hz >= 64e6 && hz <= 108e6) || (hz >= 144e3 && hz <= 27e6);
  const list: TefDialStation[] = [];
  for (const b of [...srv, ...mine]) if (b.name && inBand(b.frequency)) list.push({ hz: b.frequency, name: b.name, prio: 1 });
  const nowMin = d.getUTCHours() * 60 + d.getUTCMinutes();
  for (const r of sta) {
    if (r.source !== 'eibi' || !r.name || !(r.frequency >= 144e3 && r.frequency <= 27e6) || !eibiOnAir(r.comment, nowMin)) continue;
    if (list.some((x) => Math.abs(x.hz - r.frequency) <= 1000)) continue;
    list.push({ hz: r.frequency, name: r.name, prio: 3 });
  }
  /* ★★ 12-08 CO-CHANNEL (Stuart: "if multiple stations on one frequency, they sit as a 2-tier block"): a channel where the
   *  DX Log has TWO OR MORE stations with different PIs shows EACH as its own line with its own verdict (the dial stacks
   *  them under one marker) — the log's own evidence, so a bookmark spelled unlike the RDS name never makes a phantom
   *  second station. Such a channel's other names give way to the log's lines. */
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
      list.push({ hz: k * 1e5, name, prio: 1, tag: e.class === 'local' ? '(Local)' : `(DX heard ${n} time${n === 1 ? '' : 's'})` });
    }
  }
  // ★★ the DX Log's verdicts: tag the station on that channel, or add it when nothing else names it
  for (const e of dx) {
    if ((Number(e.freqKhz) || 0) * 1000 >= 64e6 && multi.has(chan((Number(e.freqKhz) || 0) * 1000))) continue;   // (above)
    const hz = (Number(e.freqKhz) || 0) * 1000;
    if (!(hz > 0) || !inBand(hz) || (e.class !== 'dx' && e.class !== 'local')) continue;
    const n = Number(e.timesHeard) || 1;
    const tag = e.class === 'local' ? '(Local)' : `(DX heard ${n} time${n === 1 ? '' : 's'})`;
    const tol = hz >= 30e6 ? 20000 : 1000;
    const had = list.find((x) => Math.abs(x.hz - hz) <= tol && x.prio < 3);
    if (had) { if (!had.tag || e.class === 'dx') had.tag = tag; }
    else {
      const name = (e.ps || '').trim() || (e.pi ? `PI: ${e.pi}` : '');
      if (name) list.push({ hz, name, prio: 2, tag });
    }
  }
  return list;
}

/** The dial's corner: "DX Log learning locals · DX ready in 21 h" while the first day builds the baseline, then the counts. */
export function tefDxStatusText(dx: { entries: TefDxEntry[]; bootstrap: boolean; ends: number; now: number; at: number }, nowMs: number): string {
  if (dx.bootstrap) {
    const left = dx.ends - (dx.now + (nowMs - dx.at) / 1000);
    const h = Math.max(1, Math.ceil(left / 3600));
    return left > 0 ? `DX Log learning locals · DX ready in ${h} h` : 'DX Log learning locals · DX ready soon';
  }
  const nDx = dx.entries.filter((e) => e.class === 'dx').length, lo = dx.entries.filter((e) => e.class === 'local').length;
  return `DX Log · ${nDx} DX · ${lo} local`;
}

export interface TefDx { entries: TefDxEntry[]; bootstrap: boolean; ends: number; now: number; at: number; band: TefBand | null }
/** ★★ The receiver's DX Log (GET /vibeserver/dxlog.json — the DX LOG view's request and gate), fetched while a TEF is shown
 *  and the server has one: at once, then every five minutes (the scanner works only while nobody listens), never under the
 *  page's floor, skipped while the tab is hidden. Returns the stop. */
export function tefDxRun(o: { ok: () => boolean; url: () => string; floorMs: number; got: (d: TefDx) => void }): () => void {
  let last = 0, dead = false;
  const go = async () => {
    // ★★ 12-08 (Stuart: no bars after a reload) the page learns "this server has a DX Log" (hwinfo) AFTER this starts, so
    //    the first round used to find ok() false and wait the whole 5 minutes. Now it looks every 5 s until it has fetched,
    //    and then once every 5 minutes as before — never more often (the 11-24 Workers storm).
    if (dead || !o.ok() || document.hidden || (last > 0 && Date.now() - last < Math.max(o.floorMs, 300_000))) return;
    last = Date.now();
    try {
      const r = await fetch(o.url(), { cache: 'no-store' });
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
      + '#tefView .rdsq i.on{background:var(--tef-ps,var(--btn-active-tx))}'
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
