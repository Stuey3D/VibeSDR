/**
 * rx888Chart.ts — the RX888's gain history, drawn on the SERVER ADMIN page (admin.ts renderRx888).
 *
 * ★★ b101 MOVED OFF THE HARDWARE PANEL (Stuart 12-03, on the RX888's SDR HARDWARE panel: "keep the readout but move
 *    the graph to the actual admin page above the map, as here it is too small to be readable"). The AGC STATUS line
 *    stays where it was (main.ts applyRx888Status); the charts live here, full width, 240 px tall, one block per RX888.
 * ★ The data is the radio's own fixed-size history (GET /r/<serial>/vibeserver/rx888-history, vibe_rx888_caps.h
 *   FrontEndHistory): [epochS, gainDb, rmsDbfs, overRangesPerSec, clipWindows, peakDbfs] per minute for an hour and per
 *   hour for a day. Gain and RMS are lines on one 40 dB height so their moves compare; over-ranges a second are bars.
 * ★ PURE: a string of SVG from the records and a width, so scripts/test-admin-page.mjs can check it in jsdom.
 *   Drawn at the container's own pixel width (viewBox = px), so the type is real 11 px text on a phone and on a desktop
 *   alike — a fixed viewBox scaled to 100 % made it 4 px on a phone, which was the whole complaint.
 * ★ Hover: one invisible column per record carrying a <title> (time, gain, level, over-ranges, peak) — the browser's own
 *   tooltip, no script, no listeners to leak on every redraw.
 */

export type Rx888Rec = [number, number, number, number, number, number];   // [epochS, gainDb, rmsDbfs, ovr/s, clipWins, peakDbfs]

export const RX888_COL = { gain: '#e8b04a', level: '#4fc3e0', ovr: '#e05050' };
export const RX888_CHART_H = 240;

const esc = (s: unknown) => String(s ?? '').replace(/[&<>"]/g, (c) =>
  ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]!));
const hhmm = (t: number) => {
  const d = new Date(t * 1000);
  return `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`;
};

/** Records from the server's JSON, only well-formed rows, numbers throughout. */
export function rx888Recs(a: unknown): Rx888Rec[] {
  return Array.isArray(a)
    ? a.filter((r: any) => Array.isArray(r) && r.length >= 6).map((r: any) => r.slice(0, 6).map(Number) as Rx888Rec)
       .filter((r) => Number.isFinite(r[0]))
    : [];
}

/** One chart: `stepS` is the bucket (60 or 3600), `spanS` the window shown (3600 or 86400), `W` the width in px. */
export function rx888ChartSvg(recs: Rx888Rec[], stepS: number, spanS: number, title: string, W: number,
                              nowS = Date.now() / 1000): string {
  W = Math.max(280, Math.round(W));
  // ★ narrow (a phone): the over-range peak goes on its own line under the title — side by side they overprinted
  const narrow = W < 560;
  const H = RX888_CHART_H, padL = 40, padR = 36, top = narrow ? 44 : 30, bot = 26, ph = H - top - bot, pw = W - padL - padR;
  const x = (t: number) => padL + pw * Math.max(0, Math.min(1, 1 - (nowS - t) / spanS));
  // level (left): 0 … −40 dBFS RMS; gain (right): 0 … 40 dB — one 40 dB height, so a 6 dB gain step and a 6 dB level
  // step look the same size
  const yR = (v: number) => top + ph * Math.max(0, Math.min(1, -v / 40));
  const yG = (v: number) => top + ph * Math.max(0, Math.min(1, 1 - v / 40));
  const inWin = recs.filter((r) => nowS - r[0] <= spanS + stepS);
  const maxO = Math.max(1, ...inWin.map((r) => r[3]));
  const bw = Math.max(1.5, pw * stepS / spanS - 1);
  let bars = '', gl = '', rl = '', hov = '';
  let prevT = -1e12, prevRms = false;
  for (const r of inWin) {
    const cx = x(r[0]);
    const gap = r[0] - prevT > stepS * 1.5;     // ★ a missing bucket breaks the line rather than bridging it
    if (r[3] > 0) {
      const h = Math.max(2, ph * Math.sqrt(r[3] / maxO));
      bars += `<rect x="${Math.max(padL, Math.min(cx - bw / 2, W - padR - bw)).toFixed(1)}" y="${(top + ph - h).toFixed(1)}" width="${bw.toFixed(1)}" height="${h.toFixed(1)}" style="fill:${RX888_COL.ovr};fill-opacity:.5"/>`;
    }
    gl += `${gap || !gl ? 'M' : 'L'}${cx.toFixed(1)} ${yG(r[1]).toFixed(1)}`;
    const hasRms = r[2] > -150;
    if (hasRms) rl += `${gap || !prevRms ? 'M' : 'L'}${cx.toFixed(1)} ${yR(r[2]).toFixed(1)}`;
    prevRms = hasRms; prevT = r[0];
    const tip = `${hhmm(r[0])}${stepS >= 3600 ? '–' + hhmm(r[0] + stepS) : ''} · gain ${r[1].toFixed(1)} dB`
      + ` · level ${hasRms ? r[2].toFixed(1) + ' dBFS' : '—'}`
      + ` · over-ranges ${r[3] >= 10 ? Math.round(r[3]).toLocaleString('en-GB') : r[3].toFixed(1)}/s`
      + (r[5] > -150 ? ` · peak ${r[5].toFixed(1)} dBFS` : '');
    const hw = Math.max(bw + 1, 4);
    hov += `<rect class="rxHov" x="${(cx - hw / 2).toFixed(1)}" y="${top}" width="${hw.toFixed(1)}" height="${ph}" style="fill:transparent"><title>${esc(tip)}</title></rect>`;
  }
  const grid = [0, -10, -20, -30, -40].map((v) =>
    `<line x1="${padL}" x2="${W - padR}" y1="${yR(v)}" y2="${yR(v)}" style="stroke:currentColor;stroke-opacity:.13"/>`
    + `<text x="${padL - 5}" y="${yR(v) + 4}" text-anchor="end" style="fill:${RX888_COL.level}">${v < 0 ? '\u2212' + -v : v}</text>`
    + `<text x="${W - padR + 5}" y="${yR(v) + 4}" style="fill:${RX888_COL.gain}">${40 + v}</text>`).join('');
  // time ticks: every 10 min (hour) / 3 h (day), thinned on a narrow chart so the labels never touch
  const tickStep = stepS >= 3600 ? (pw < 420 ? 6 : 3) * 3600 : (pw < 420 ? 20 : 10) * 60;
  let ticks = '';
  for (let t = Math.ceil((nowS - spanS) / tickStep) * tickStep; t <= nowS - tickStep / 3; t += tickStep) {
    const tx = x(t);
    ticks += `<line x1="${tx.toFixed(1)}" x2="${tx.toFixed(1)}" y1="${top + ph}" y2="${top + ph + 4}" style="stroke:currentColor;stroke-opacity:.4"/>`
      + `<text x="${tx.toFixed(1)}" y="${H - 8}" text-anchor="middle" style="fill:currentColor;fill-opacity:.7">${hhmm(t)}</text>`;
  }
  ticks += `<text x="${W - padR}" y="${H - 8}" text-anchor="end" style="fill:currentColor;fill-opacity:.7">now</text>`;
  const peakTxt = `over-ranges/s, peak ${Math.round(maxO).toLocaleString('en-GB')}`;
  return `<svg class="rxChart" viewBox="0 0 ${W} ${H}" width="${W}" height="${H}" role="img" aria-label="${esc(title)}"`
    + ` style="display:block;width:100%;height:${H}px;font-size:11px;font-variant-numeric:tabular-nums">`
    + `<text x="${padL}" y="15" style="fill:currentColor;font-size:12px;letter-spacing:1px">${esc(title)}</text>`
    + `<text x="${narrow ? padL : W - padR}" y="${narrow ? 31 : 15}" text-anchor="${narrow ? 'start' : 'end'}" style="fill:${RX888_COL.ovr}">${esc(peakTxt)}</text>`
    + grid + ticks + bars
    + (gl ? `<path d="${gl}" style="fill:none;stroke:${RX888_COL.gain};stroke-width:2"/>` : '')
    + (rl ? `<path d="${rl}" style="fill:none;stroke:${RX888_COL.level};stroke-width:2"/>` : '')
    + hov + `</svg>`;
}

/** The legend line, once per radio block. */
export function rx888Legend(): string {
  return `<div class="rxLegend"><span style="color:${RX888_COL.gain}">━ gain, dB (right)</span>`
    + `<span style="color:${RX888_COL.level}">━ level, dBFS RMS (left)</span>`
    + `<span style="color:${RX888_COL.ovr}">▮ over-ranges a second</span>`
    + `<span class="dim">Over-ranges are counted, not acted on; if they come often, lower the VibeAGC level in Setup.</span></div>`;
}
