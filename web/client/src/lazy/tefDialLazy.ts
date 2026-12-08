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

/** ★★ 12-08 one frame of the band snapshot for the dial (tefUi draws it): the bars in view and the footnote — here, in the
 *  TEF-only chunk, so no other radio's first visit carries it. null = nothing to draw (no DX Log, AM, out of the band). */
/** Paints the bars rising from the scale line (top margin 22 px) in rgb, the live bar strongest, stale ones faint; then sets
 *  the dark LAYER SHADOW everything drawn after carries (Stuart 12-08: the dial and stations read as a layer above the
 *  chart). Returns the footnote, or null when there was nothing to draw (no shadow set). */
export function tefBandPaint(g: CanvasRenderingContext2D, b: TefBand | null, lo: number, hi: number, w: number, scaleY: number,
                             rgb: [number, number, number], live: { hz: number; dbf: number } | null): string | null {
  const f = tefBandFrame(b, lo, hi, Date.now(), live);
  if (!f || !f.bars.length) return null;
  const x = (hz: number) => ((hz - lo) / (hi - lo)) * w;
  const bw = Math.max(1, Math.min(14, (f.stepHz / (hi - lo)) * w * 0.6));
  /* ★★ 12-08 (Stuart: "the bars should be full height of the dial with the dial/vfo/stations overlaid above it … a higher
   *  space to grow to really show the difference between say flex and heart"): from the dial's BOTTOM edge to just under
   *  the footnote, behind the scale, names and needle (they carry the layer shadow). */
  const h = (g.canvas as HTMLCanvasElement).clientHeight || scaleY * 2;
  const top = 22, base = h - 1, room = Math.max(1, base - top);
  const [r, gg, bb] = rgb;
  for (const bar of f.bars) {
    const bh = Math.max(1, bar.frac * room);
    g.fillStyle = `rgba(${r},${gg},${bb},${(bar.live ? 1 : bar.stale ? 0.32 : 0.85) * bar.edge})`;   // ★ edge: the fade at a cut-off end
    g.fillRect(Math.round(x(bar.hz) - bw / 2), base - bh, Math.max(1, Math.round(bw)), bh);
  }
  /* ★★ 12-08 THE SHADOW LAYER between the chart and the dial (Stuart: "looking crowded"): a dark veil over the bars,
   *  deepest across the scale and names in the middle, lighter at the top and bottom where the tall bars show. The bars
   *  are drawn brighter above so they keep their strength through it. */
  const veil = g.createLinearGradient(0, 0, 0, h);
  const mid = Math.min(0.9, Math.max(0.1, scaleY / h));
  veil.addColorStop(0, 'rgba(0,0,0,0.2)');
  veil.addColorStop(Math.max(0, mid - 0.25), 'rgba(0,0,0,0.5)');
  veil.addColorStop(Math.min(1, mid + 0.25), 'rgba(0,0,0,0.5)');
  veil.addColorStop(1, 'rgba(0,0,0,0.2)');
  g.fillStyle = veil; g.fillRect(0, 0, w, h);
  g.shadowColor = 'rgba(0,0,0,0.95)'; g.shadowBlur = 5; g.shadowOffsetX = 1; g.shadowOffsetY = 1;
  return f.foot;
}
/** ★★ STATION NAMES IN ROWS THAT NEVER OVERPRINT (Stuart 12-06: crowded at full-band zoom), ABOVE AND BELOW the scale
 *  (12-08: "allowing the stations to sit both sides of the dial to prevent overcrowding"): each name takes the first free
 *  slot of above-1, below-1, above-2, below-2, … so neighbours split between the sides. @p items come in PRIORITY order
 *  (names, then bare "PI: …", then EiBi); what finds no room is left off and comes back as the dial zooms in. A DX Log
 *  verdict ("(Local)") is a smaller second line under its name (Stuart 12-07). */
export function tefNamesPaint(g: CanvasRenderingContext2D, items: Array<{ hz: number; name: string; tag?: string }>,
                              x: (hz: number) => number, scaleY: number, numY: number, topY: number, rgb: [number, number, number],
                              ink: [number, number, number]) {
  const [sr, sg, sb] = rgb;
  const pitch = items.some((s) => s.tag) ? 28 : 16;
  const tagFont = '500 10px ui-monospace,monospace', nameFont = '600 12px ui-monospace,monospace';
  const slots: Array<{ above: boolean; row: number; used: Array<[number, number]> }> = [];
  for (let r = 0; r < 3; r++) slots.push({ above: true, row: r, used: [] }, { above: false, row: r, used: [] });
  // the baseline of a slot's name; a tag is the line 12 px under it
  const nameY = (sl: { above: boolean; row: number }, tagged: boolean) =>
    sl.above ? scaleY - 10 - sl.row * pitch - (tagged ? 12 : 0) : scaleY + 28 + sl.row * pitch;
  g.font = nameFont; g.textAlign = 'center';
  for (const s of items) {
    const xx = x(s.hz);
    let tw = g.measureText(s.name).width + 8;
    if (s.tag) { g.font = tagFont; tw = Math.max(tw, g.measureText(s.tag).width + 8); g.font = nameFont; }
    const a = xx - tw / 2, b = xx + tw / 2;
    const sl = slots.find((sl) => {
      const y = nameY(sl, !!s.tag);
      if (sl.above ? y - 10 < topY : y + (s.tag ? 12 : 0) > numY - 22) return false;   // ★ clear of the tuned label + the numbers
      return sl.used.every(([l, r]) => b < l || a > r);
    });
    if (!sl) continue;
    sl.used.push([a, b]);
    const y = nameY(sl, !!s.tag);
    g.fillStyle = `rgba(${sr},${sg},${sb},0.85)`;
    g.fillText(s.name, xx, y);
    if (s.tag) { g.font = tagFont; g.fillStyle = `rgba(${sr},${sg},${sb},0.6)`; g.fillText(s.tag, xx, y + 12); g.font = nameFont; }
    const lx = Math.round(xx) + 0.5;   // the leader line to the scale — in the DIAL's colour (Stuart 12-08)
    g.strokeStyle = `rgba(${ink[0]},${ink[1]},${ink[2]},0.6)`; g.beginPath();
    if (sl.above) { g.moveTo(lx, y + 3 + (s.tag ? 12 : 0)); g.lineTo(lx, scaleY); } else { g.moveTo(lx, scaleY + 15); g.lineTo(lx, y - 11); }
    g.stroke();
  }
}
/** ★★ 12-08 the dial's small print over the bars — the hint bottom left, the DX Log's state top right, the snapshot's
 *  footnote top left: a heavy dark shadow, drawn twice, a touch brighter (Stuart: "some shadowing over this text as it's
 *  really hard to read … same for all of the extra text too"). */
export function tefSmallPrint(g: CanvasRenderingContext2D, w: number, h: number, ink: [number, number, number], hint: string, dx: string, foot: string) {
  g.save();
  g.fillStyle = `rgba(${ink[0]},${ink[1]},${ink[2]},0.6)`; g.font = '11px ui-monospace,monospace';
  g.shadowColor = '#000'; g.shadowBlur = 4; g.shadowOffsetX = 1; g.shadowOffsetY = 1;
  const put = (t: string, x: number, y: number, al: CanvasTextAlign) => { if (t) { g.textAlign = al; g.fillText(t, x, y); g.fillText(t, x, y); } };
  put(hint, 8, h - 8, 'left'); put(dx, w - 8, 16, 'right'); put(foot, 8, 16, 'left');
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
  const nameFont = '600 12px ui-monospace,monospace', tagFont = '500 10px ui-monospace,monospace';
  g.font = nameFont; let tw = g.measureText(name).width;
  if (tag) { g.font = tagFont; tw = Math.max(tw, g.measureText(tag).width); }
  const bw = tw + 12, bh = tag ? 30 : 18;
  const bx = Math.max(2, Math.min(w - bw - 2, nx - bw / 2)), by = 22;
  g.fillStyle = 'rgba(0,0,0,0.65)'; g.fillRect(bx, by, bw, bh);
  g.strokeStyle = col(0.35); g.lineWidth = 1; g.strokeRect(bx + 0.5, by + 0.5, bw - 1, bh - 1);
  g.textAlign = 'center'; g.fillStyle = needle;
  g.font = nameFont; g.fillText(name, bx + bw / 2, by + 13);
  if (tag) { g.font = tagFont; g.fillText(tag, bx + bw / 2, by + 25); }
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
  // ★★ the DX Log's verdicts: tag the station on that channel, or add it when nothing else names it
  for (const e of dx) {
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
  const ps = String((m as { ps?: unknown })?.ps ?? '').trim();
  const key = st ? `${Math.round(st.freq / 1e4)}|${ps}` : '';
  if (ps.length < 2 || /[?_]/.test(ps) || key === learnKey) return;
  learnKey = key;
  if (learnTimer != null) clearTimeout(learnTimer);
  learnTimer = window.setTimeout(() => { learnTimer = null; refresh(); }, 8000);
}
export { tefBandKeep };
