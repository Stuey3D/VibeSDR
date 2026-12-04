/**
 * captureQualityDom — beta98 (Stuart 2026-11-28): a gallery item's SNR + capture health, drawn in the web client. The rules
 * (record, colours, words, strip runs, graph) are src/utils/captureQuality.ts — the app draws the same from the same file.
 *
 *  · capChipEl   — the LIST's compact chip: THE SNR chip (.snrChip, the map LIST's) and the ⚠ "ours" badge beside it.
 *  · paintStrip  — the strip down the LEFT of a picture: runs placed as FRACTIONS of the picture's height (it spans the
 *                  picture's lines, as the picture does), so it lines up row for row at any size; striped where we lost
 *                  capture. A click / tap names the lines under the pointer (the detail).
 *  · paintGraph  — the SNR-over-time graph (the open item's DETAILS): the mean line, the lowest–highest band, our losses
 *                  shaded, the scale's red / green edges dotted.
 * Text from the server is set with textContent, never as HTML.
 */
import { ACT_HINT, ACT_RADAR, ACT_TRACK, actRuns, actWords, captureChip, graphGeometry, stripAt, stripCellWords, stripRuns,
         type CaptureQuality } from '../../../src/utils/captureQuality';

export function capChipEl(q: CaptureQuality | null): HTMLElement | null {
  const c = captureChip(q);
  if (!c) return null;
  const w = document.createElement('span'); w.className = 'capChip';
  if (c.snr) {
    const s = document.createElement('span'); s.className = `snrChip ${c.snr.band}`; s.textContent = c.snr.text;
    s.title = c.snr.title; s.setAttribute('role', 'img'); s.setAttribute('aria-label', c.snr.title);
    w.appendChild(s);
  }
  if (c.ours) {
    const b = document.createElement('span'); b.className = 'capOurs'; b.textContent = '⚠';
    b.title = c.oursTitle; b.setAttribute('role', 'img'); b.setAttribute('aria-label', c.oursTitle);
    w.appendChild(b);
  }
  return w;
}

/** Fill `strip` (absolutely placed over the picture's left edge, top 0 / bottom 0 of the picture's box). Empty → hidden. */
export function paintStrip(strip: HTMLElement, q: CaptureQuality | null, onPick?: (words: string) => void): void {
  strip.textContent = '';
  const runs = stripRuns(q);
  strip.hidden = !runs.length;
  if (!runs.length || !q) return;
  const frag = document.createDocumentFragment();
  for (const r of runs) {
    const i = document.createElement('i');
    i.style.top = `${(r.top * 100).toFixed(4)}%`; i.style.height = `${(r.height * 100).toFixed(4)}%`;
    i.style.backgroundColor = r.colour;
    if (r.lost) i.className = 'ours';
    frag.appendChild(i);
  }
  strip.appendChild(frag);
  strip.setAttribute('role', 'img');
  const bad = runs.filter((r) => r.lost).length;
  strip.setAttribute('aria-label', `SNR strip, line by line: ${runs.length} section${runs.length === 1 ? '' : 's'}`
    + (bad ? `, ${bad} where capture was lost on our side (striped)` : ''));
  strip.title = 'SNR line by line — red weak, amber marginal, green good, grey not measured; striped = capture lost on our side. Tap for the lines.';
  strip.onclick = (e) => {
    const rc = strip.getBoundingClientRect();
    const at = stripAt(q, rc.height > 0 ? (e.clientY - rc.top) / rc.height : 0);
    if (at && onPick) onPick(stripCellWords(q, at));
  };
}

/** ★★ b101 The ACTIVITY BAR beside the strip (absolutely placed like it): where the radar canceller (violet, left half) and,
 *  on an OLDER item, the since-removed tracking filter (teal, right half) were active. No record of it → hidden (returns false). */
export function paintAct(bar: HTMLElement, q: CaptureQuality | null, onPick?: (words: string) => void): boolean {
  bar.textContent = '';
  const runs = actRuns(q);
  bar.hidden = !runs.length;
  if (!runs.length || !q) return false;
  const frag = document.createDocumentFragment();
  for (const r of runs) {
    for (const [on, colour, left] of [[r.radar, ACT_RADAR, '0'], [r.track, ACT_TRACK, '50%']] as const) {
      if (!on) continue;
      const i = document.createElement('i');
      i.style.top = `${(r.top * 100).toFixed(4)}%`; i.style.height = `${(r.height * 100).toFixed(4)}%`;
      i.style.left = left; i.style.backgroundColor = colour;
      frag.appendChild(i);
    }
  }
  bar.appendChild(frag);
  bar.setAttribute('role', 'img');
  bar.setAttribute('aria-label', `Interference clean-up, line by line: active in ${runs.length} section${runs.length === 1 ? '' : 's'}`);
  bar.title = ACT_HINT;
  bar.onclick = (e) => {
    const rc = bar.getBoundingClientRect();
    if (onPick) onPick(actWords(q, rc.height > 0 ? (e.clientY - rc.top) / rc.height : 0));
  };
  return true;
}

const NS = 'http://www.w3.org/2000/svg';
export function paintGraph(svg: SVGSVGElement, q: CaptureQuality | null, w: number, h = 64): boolean {
  while (svg.firstChild) svg.removeChild(svg.firstChild);
  const g = graphGeometry(q, w, h);
  if (!g) { svg.setAttribute('hidden', ''); return false; }
  svg.removeAttribute('hidden');
  svg.setAttribute('viewBox', `0 0 ${w} ${h}`); svg.setAttribute('width', String(w)); svg.setAttribute('height', String(h));
  const add = (tag: string, a: Record<string, string>) => { const e = document.createElementNS(NS, tag); for (const k in a) e.setAttribute(k, a[k]); svg.appendChild(e); return e; };
  for (const [x0, x1] of g.lost) add('rect', { x: x0.toFixed(1), y: '0', width: Math.max(1, x1 - x0).toFixed(1), height: String(h), class: 'lost' });
  for (const e of g.edges) add('line', { x1: '0', x2: String(w), y1: e.y.toFixed(1), y2: e.y.toFixed(1), stroke: e.colour, class: 'edge' });
  if (g.band) add('polygon', { points: g.band, class: 'band' });
  if (g.line) add('polyline', { points: g.line, class: 'mean' });
  const lab = add('text', { x: '2', y: '10', class: 'lab' }); lab.textContent = `${g.yMax} dB`;
  const lab2 = add('text', { x: '2', y: String(h - 2), class: 'lab' }); lab2.textContent = `${g.yMin} dB`;
  svg.setAttribute('role', 'img');
  svg.setAttribute('aria-label', 'SNR over the time it was received: the line is the mean, the band the lowest to highest; shaded where capture was lost on our side');
  return true;
}
