/**
 * captureQuality — WAS IT THE SIGNAL OR US? A gallery item's SNR and capture health, for the app and the web client alike
 * (beta98, Stuart 2026-11-28: "colour coded snr for all gallery items would be useful so i can see if poor images are us or
 * the signal. on the open image page and the list" — and the strip down the left of every picture, line by line).
 * DISPLAY ONLY. The server writes the record (android/app/src/main/cpp/vibe_capture_quality.h Quality::json) on the item's
 * index line as "cq"; an item without one (an older server, a kind that measures nothing) shows NOTHING — never a fake value.
 *
 * ★ The record (all optional but v):
 *     v 1 · sm the SNR scale (src/utils/snrColour.ts SNR_SCALES key) · a / lo / hi the mean / lowest / highest second, dB ·
 *     n seconds measured · t0 / t1 received from / to (UTC s) · ls seconds OUR side lost, by source lr (the radio's driver)
 *     lc (our capture queue) lb (background decoding's front end) lt (an IQ slice tap) ld (the decoder fell behind) · gp holes
 *     that reached the DSP · st the STRIP, base64url, a byte a line group (bit 7 = we lost capture there; bits 0–6: 0 = no
 *     measure, else dB + 40) spanning `rows` picture lines · lg / le lines received / expected · tg / tgn / tgx the time graph
 *     (mean / lowest / highest per point, the same bytes) · tgs seconds a point.
 * ★ OURS: ≥ OURS_BAD_SEC lost on our side = the ⚠ badge (a bad picture from a good signal is obviously ours). Keep the
 *   figure with vibe_capture_quality.h kOursBadSec.
 * ★ Colours: the SNR chip is THE chip (snrColour.ts — the margin over that mode's threshold, red < +3, amber to +6, green);
 *   the strip uses the same three, grey for a line group with no measure, and STRIPES (black) where we lost capture.
 */
import { SNR_COLOURS, SNR_CHIP_TEXT, SNR_SCALES, snrBandFor, snrChip, snrModeOf, snrText, type SnrBand, type SnrMode } from './snrColour.ts';

export const OURS_BAD_SEC = 0.5;
/** A strip group with no measurement (a line the decoder never sent, a gap before the meter spoke). */
export const STRIP_NONE = '#5a5a5a';
/** The stripes laid over a group where OUR side lost capture. */
export const STRIP_OURS = '#000000';

export interface StripCell { db: number | null; lost: boolean }
export interface GraphPoint { db: number | null; lo: number | null; hi: number | null; lost: boolean }
export interface LostSource { key: 'lr' | 'lc' | 'lb' | 'lt' | 'ld'; sec: number; words: string }
export interface CaptureQuality {
  /** The scale key, or null when the server named none / one this client does not know (then: the number, no colour). */
  mode: SnrMode | null;
  avg: number | null; lo: number | null; hi: number | null; secs: number;
  t0: number | null; t1: number | null;
  lost: number; sources: LostSource[]; gaps: number;
  strip: StripCell[] | null; rows: number;
  got: number | null; expect: number | null;
  graph: GraphPoint[] | null; graphSec: number;
  /** ★★ b101 where the interference clean-up was ACTIVE, a byte per line group (the strip's groups): bit 0 the radar
   *  canceller, bit 1 the FM tracking filter — removed 12-04, so only an OLDER item has it (cq "ca"); null = none recorded (an older item, or nothing ever engaged). */
  act: number[] | null;
}
const SOURCE_WORDS: Record<LostSource['key'], string> = {
  lr: 'the radio’s driver dropped IQ',
  lc: 'our capture queue overflowed (the server was behind)',
  lb: 'background decoding’s front end was behind',
  lt: 'the IQ slice tap was behind',
  ld: 'the decoder fell behind',
};
const num = (v: unknown): v is number => typeof v === 'number' && Number.isFinite(v);

const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
/** base64url (also + and /), no padding → bytes. Stops at the first character that is not one. */
export function unb64(s: string): Uint8Array {
  const out: number[] = [];
  let acc = 0, bits = 0;
  for (const ch of s) {
    let v = B64.indexOf(ch);
    if (v < 0) v = ch === '+' ? 62 : ch === '/' ? 63 : -1;
    if (v < 0) break;
    acc = ((acc << 6) | v) & 0xffffff; bits += 6;
    if (bits >= 8) { bits -= 8; out.push((acc >> bits) & 0xff); }
  }
  return Uint8Array.from(out);
}
export function cellOf(b: number): StripCell { return { db: (b & 0x7f) ? (b & 0x7f) - 40 : null, lost: (b & 0x80) !== 0 }; }

/** The record of an item ({ cq: {…} } from gallery.json), or null. */
export function captureOf(item: { cq?: unknown } | null | undefined): CaptureQuality | null {
  const c = item?.cq as Record<string, unknown> | undefined;
  if (!c || typeof c !== 'object' || c.v !== 1) return null;
  const sources: LostSource[] = [];
  for (const k of ['lr', 'lc', 'lb', 'lt', 'ld'] as const) if (num(c[k]) && (c[k] as number) > 0) sources.push({ key: k, sec: c[k] as number, words: SOURCE_WORDS[k] });
  const strip = typeof c.st === 'string' && num(c.rows) && (c.rows as number) > 0 ? Array.from(unb64(c.st), cellOf) : null;
  let graph: GraphPoint[] | null = null;
  if (typeof c.tg === 'string') {
    const m = unb64(c.tg), lo = typeof c.tgn === 'string' ? unb64(c.tgn) : new Uint8Array(), hi = typeof c.tgx === 'string' ? unb64(c.tgx) : new Uint8Array();
    graph = Array.from(m, (b, i) => ({ db: cellOf(b).db, lost: cellOf(b).lost, lo: i < lo.length ? cellOf(lo[i]).db : null, hi: i < hi.length ? cellOf(hi[i]).db : null }));
    if (!graph.length) graph = null;
  }
  return {
    mode: snrModeOf(c.sm),
    avg: num(c.a) ? c.a : null, lo: num(c.lo) ? c.lo : null, hi: num(c.hi) ? c.hi : null, secs: num(c.n) ? c.n : 0,
    t0: num(c.t0) ? c.t0 : null, t1: num(c.t1) ? c.t1 : null,
    lost: num(c.ls) ? c.ls : 0, sources, gaps: num(c.gp) ? c.gp : 0,
    strip: strip && strip.length ? strip : null, rows: num(c.rows) ? c.rows : 0,
    got: num(c.lg) ? c.lg : null, expect: num(c.le) && (c.le as number) > 0 ? c.le : null,
    graph, graphSec: num(c.tgs) && (c.tgs as number) > 0 ? c.tgs : 1,
    act: actOf(c.ca),
  };
}
function actOf(ca: unknown): number[] | null {
  if (typeof ca !== 'string' || !ca) return null;
  const a = Array.from(unb64(ca), (b) => b & 3);
  return a.some((b) => b) ? a : null;
}

// ── ★★ b101 THE ACTIVITY BAR: beside the strip, where the radar canceller was working ──
// ★ (12-04) The FM tracking filter is gone from the server (no measurable benefit on real weak charts): a new item never
//   has bit 1; an older item that does still draws it in teal, and its words say the filter has since been removed.
export const ACT_RADAR = '#b06cff';   // the radar canceller: violet
export const ACT_TRACK = '#2ec4d6';   // the tracking filter (older items only): teal
export const ACT_HINT = 'Interference clean-up line by line — violet: the radar canceller was taking pulses off; teal (older pictures only): the tracking filter, since removed. Tap for the lines.';
/** The bar as runs of one state — top and height as FRACTIONS of the picture, as the strip's. Inactive runs are left out. */
export interface ActRun { top: number; height: number; radar: boolean; track: boolean }
export function actRuns(q: CaptureQuality | null | undefined): ActRun[] {
  if (!q || !q.act || !q.act.length) return [];
  const n = q.act.length, out: ActRun[] = [];
  let prev = -1;
  for (let i = 0; i < n; i++) {
    const b = q.act[i] & 3;
    if (b && b === prev) { out[out.length - 1].height = (i + 1) / n - out[out.length - 1].top; continue; }
    if (b) out.push({ top: i / n, height: 1 / n, radar: (b & 1) !== 0, track: (b & 2) !== 0 });
    prev = b;
  }
  return out;
}
/** The tap-for-detail words at a fraction of the picture's height: "Lines 120–127: the radar canceller was active". */
export function actWords(q: CaptureQuality, frac: number): string {
  if (!q.act || !q.act.length || !(q.rows > 0)) return '';
  const n = q.act.length, i = Math.max(0, Math.min(n - 1, Math.floor(frac * n))), per = q.rows / n;
  const a = Math.floor(i * per) + 1, b = Math.max(a, Math.floor((i + 1) * per));
  const bits = q.act[i] & 3;
  const what = bits === 3 ? 'the radar canceller and the tracking filter (since removed) were active' : bits === 1 ? 'the radar canceller was active'
    : bits === 2 ? 'the tracking filter (since removed) was active' : 'no clean-up was needed';
  return `${a === b ? `Line ${a}` : `Lines ${a}–${b}`}: ${what}`;
}
export const captureOurs = (q: CaptureQuality | null | undefined): boolean => !!q && q.lost >= OURS_BAD_SEC;
const whole = (v: number) => { const r = Math.round(v); return r < 0 ? `−${-r}` : String(r); };
const one = (v: number) => { const r = Math.round(v * 10) / 10; return r < 0 ? `−${(-r).toFixed(1)}` : r.toFixed(1); };

/** The SNR's band on its scale (null: no number or no scale). */
export function captureBand(q: CaptureQuality | null | undefined): SnrBand | null {
  return q && q.mode && q.avg !== null ? snrBandFor(q.mode, q.avg) : null;
}
/** "Signal 18 dB · clean capture" · "Signal 4 dB · weak signal" · "Signal 19 dB · 22 s of IQ lost on our side" ·
 *  "Clean capture" (no SNR) — the server's capq::verdict, word for word. */
export function captureVerdict(q: CaptureQuality | null | undefined): string {
  if (!q) return '';
  const sig = q.avg !== null ? `Signal ${whole(q.avg)} dB` : '';
  if (captureOurs(q)) return `${sig ? `${sig} · ` : ''}${Math.max(1, Math.round(q.lost))} s of IQ lost on our side`;
  const b = captureBand(q);
  const what = b === 'red' ? 'weak signal' : b === 'amber' ? 'marginal signal' : 'clean capture';
  return sig ? `${sig} · ${what}` : what[0].toUpperCase() + what.slice(1);
}
/** The LIST chip: the SNR (THE chip's colours, from snrChip) — or null without one — and whether to draw the ⚠ "ours". */
export function captureChip(q: CaptureQuality | null | undefined):
    { snr: { text: string; bg: string; fg: string; title: string; band: SnrBand } | null; ours: boolean; oursTitle: string } | null {
  if (!q) return null;
  const snr = q.mode && q.avg !== null ? snrChip(q.mode, q.avg) : null;
  const ours = captureOurs(q);
  if (!snr && !ours) return null;
  return { snr, ours, oursTitle: ours ? `${Math.max(1, Math.round(q.lost))} s of capture lost on OUR side while this was received — the server, not the signal` : '' };
}
/** The number alone, when the scale is unknown to this client (an older app, a newer server's mode): "12 dB". */
export function captureSnrText(q: CaptureQuality): string { return q.mode && q.avg !== null ? snrText(q.mode, q.avg) : q.avg !== null ? `${whole(q.avg)} dB` : ''; }

/** A strip cell's colour on the record's scale. */
export function stripColour(cell: StripCell, mode: SnrMode | null): string {
  if (cell.db === null || !mode) return STRIP_NONE;
  return SNR_COLOURS[snrBandFor(mode, cell.db)];
}
/** ★ The strip as RUNS of one colour + one loss state — top and height as FRACTIONS of the picture (0…1), so it lines up
 *  row for row at any scale: the strip spans the picture's full height, as the picture's `rows` lines do. Fewer nodes to
 *  draw than one per group. */
export interface StripRun { top: number; height: number; colour: string; lost: boolean; db: number | null }
export function stripRuns(q: CaptureQuality | null | undefined): StripRun[] {
  if (!q || !q.strip || !q.strip.length) return [];
  const n = q.strip.length, out: StripRun[] = [];
  for (let i = 0; i < n; i++) {
    const c = q.strip[i], colour = stripColour(c, q.mode);
    const last = out[out.length - 1];
    if (last && last.colour === colour && last.lost === c.lost) { last.height = (i + 1) / n - last.top; if (c.db !== null && (last.db === null || c.db < last.db)) last.db = c.db; continue; }
    out.push({ top: i / n, height: 1 / n, colour, lost: c.lost, db: c.db });
  }
  return out;
}
/** The picture line (0-based, of `rows`) a fraction of its height falls on, and the strip cell there — the tap-for-detail
 *  readout ("Lines 120–127 · 2 dB · lost on our side"). */
export function stripAt(q: CaptureQuality, frac: number): { line: number; lineTo: number; cell: StripCell } | null {
  if (!q.strip || !q.strip.length || !(q.rows > 0)) return null;
  const n = q.strip.length, i = Math.max(0, Math.min(n - 1, Math.floor(frac * n)));
  const per = q.rows / n;
  return { line: Math.floor(i * per) + 1, lineTo: Math.max(Math.floor(i * per) + 1, Math.floor((i + 1) * per)), cell: q.strip[i] };
}
export function stripCellWords(q: CaptureQuality, at: { line: number; lineTo: number; cell: StripCell }): string {
  const lines = at.lineTo > at.line ? `Lines ${at.line}–${at.lineTo}` : `Line ${at.line}`;
  const snr = at.cell.db === null ? 'no measure' : `${q.mode ? snrText(q.mode, at.cell.db) : `${whole(at.cell.db)} dB`}${q.mode ? ` (${snrBandFor(q.mode, at.cell.db)})` : ''}`;
  return `${lines} · ${snr}${at.cell.lost ? ' · capture lost on our side here' : ''}`;
}

const hm = (t: number) => { const d = new Date(t * 1000); const p = (v: number) => String(v).padStart(2, '0'); return `${p(d.getUTCHours())}:${p(d.getUTCMinutes())}:${p(d.getUTCSeconds())}`; };
const dur = (s: number) => (s >= 3600 ? `${Math.floor(s / 3600)} h ${Math.round((s % 3600) / 60)} min` : s >= 60 ? `${Math.floor(s / 60)} min ${Math.round(s % 60)} s` : `${Math.round(s)} s`);
/** The open item's full lines (the detail behind the verdict): SNR avg / lowest / highest, the time received, the lines,
 *  what we lost and where. */
export function captureDetail(q: CaptureQuality | null | undefined): string[] {
  if (!q) return [];
  const o: string[] = [];
  if (q.avg !== null) o.push(`SNR ${one(q.avg)} dB avg · ${q.lo !== null ? one(q.lo) : '?'} lowest · ${q.hi !== null ? one(q.hi) : '?'} highest${q.secs ? ` (${q.secs} s measured)` : ''}`);
  if (q.t0 !== null && q.t1 !== null && q.t1 >= q.t0) o.push(`Received ${hm(q.t0)}–${hm(q.t1)} UTC (${dur(q.t1 - q.t0)})`);
  if (q.got !== null && q.expect !== null) o.push(`Lines ${q.got} of ${q.expect} (${Math.round(100 * q.got / q.expect)} %)`);
  else if (q.got !== null && q.rows > 0) o.push(`Lines ${q.got} received of ${q.rows}`);
  if (q.lost >= 0.05) o.push(`Lost on our side: ${one(q.lost)} s${q.sources.length ? ` — ${q.sources.map((s) => `${one(s.sec)} s ${s.words}`).join('; ')}` : ''}`);
  else o.push('Nothing lost on our side');
  if (q.gaps > 0) o.push(`${q.gaps} hole${q.gaps === 1 ? '' : 's'} in the IQ reached the DSP while it came`);
  return o;
}

/** The SNR-over-time graph in a w × h box: the mean as a polyline, the lowest–highest band as a polygon, our losses as
 *  x spans, and the colour edges of the scale (where red ends, where green begins) as y values. null without a graph. */
export function graphGeometry(q: CaptureQuality | null | undefined, w: number, h: number):
    { line: string; band: string; lost: Array<[number, number]>; edges: Array<{ y: number; colour: string }>; yMin: number; yMax: number } | null {
  if (!q || !q.graph || q.graph.length < 2 || !(w > 0) || !(h > 0)) return null;
  const g = q.graph;
  let yMin = Infinity, yMax = -Infinity;
  for (const p of g) for (const v of [p.db, p.lo, p.hi]) if (v !== null) { yMin = Math.min(yMin, v); yMax = Math.max(yMax, v); }
  if (!Number.isFinite(yMin)) return null;
  const thr = q.mode ? (snrScaleThr(q.mode)) : null;
  if (thr !== null) { yMin = Math.min(yMin, thr); yMax = Math.max(yMax, thr + 9); }
  yMin = Math.floor(yMin - 1); yMax = Math.ceil(yMax + 1);
  const X = (i: number) => (g.length === 1 ? w / 2 : (i * w) / (g.length - 1));
  const Y = (v: number) => h - ((v - yMin) / (yMax - yMin)) * h;
  const pts: string[] = [], up: string[] = [], dn: string[] = [];
  g.forEach((p, i) => {
    if (p.db !== null) pts.push(`${X(i).toFixed(1)},${Y(p.db).toFixed(1)}`);
    if (p.lo !== null && p.hi !== null) { up.push(`${X(i).toFixed(1)},${Y(p.hi).toFixed(1)}`); dn.unshift(`${X(i).toFixed(1)},${Y(p.lo).toFixed(1)}`); }
  });
  const lost: Array<[number, number]> = [];
  const half = g.length > 1 ? w / (g.length - 1) / 2 : w / 2;
  g.forEach((p, i) => { if (p.lost) lost.push([Math.max(0, X(i) - half), Math.min(w, X(i) + half)]); });
  const edges = thr !== null ? [{ y: Y(thr + 3), colour: SNR_COLOURS.red }, { y: Y(thr + 6), colour: SNR_COLOURS.green }] : [];
  return { line: pts.join(' '), band: [...up, ...dn].join(' '), lost, edges, yMin, yMax };
}
function snrScaleThr(m: SnrMode): number { return SNR_SCALES[m].thr; }

/** ★ The gallery's quality filters, drawn only when the server answered "qf":true. ★ Stuart 11-28: the signal filter is in
 *  WORDS — GOOD · MODERATE · POOR — each the item's OWN per-mode colour band (green / amber / red on its snrColour scale, so
 *  a mode that decodes fine at a low SNR is not "poor" for it); COMPLETE ONLY and NO LOSS ON OUR SIDE are switches of their
 *  own. gallery.json ?q=good|moderate|poor &complete=1 &clean=1. */
export type QualityFilter = '' | 'good' | 'moderate' | 'poor';
export const QUALITY_FILTERS: ReadonlyArray<{ id: QualityFilter; label: string; title: string }> = [
  { id: '', label: 'ALL', title: 'Every item, whatever its signal' },
  { id: 'good', label: 'GOOD', title: 'Only items received with a good signal (green on their own mode’s scale)' },
  { id: 'moderate', label: 'MODERATE', title: 'Only items received with a moderate signal (amber on their own mode’s scale)' },
  { id: 'poor', label: 'POOR', title: 'Only items received with a poor signal (red on their own mode’s scale)' },
];
/** The band each signal word stands for — the chip's colours. */
export const QUALITY_BAND: Readonly<Record<Exclude<QualityFilter, ''>, SnrBand>> = { good: 'green', moderate: 'amber', poor: 'red' };
export function qualityQuery(q: QualityFilter, completeOnly: boolean, noLoss = false): string {
  return `${completeOnly ? '&complete=1' : ''}${noLoss ? '&clean=1' : ''}${q ? `&q=${q}` : ''}`;
}
/** The help line under the gallery's filters / in the open item (the tour's words): what the chip and the badge mean. */
export const CAPTURE_HELP = 'The coloured chip is the signal’s SNR while it was received, graded on that mode’s own scale: '
  + 'green good, amber moderate, red poor (a mode that decodes at a low SNR is not marked poor for it). ⚠ means capture was lost '
  + 'on OUR side (the server or its radio fell behind) — a poor picture with ⚠ is ours, not the signal’s. On a picture, the '
  + 'strip down its left is the same colours line by line; striped lines are where we lost capture. A listener’s decode '
  + 'is measured through that listener’s own settings: a filter set narrower than about 350–2700 Hz can make a picture’s '
  + 'SNR read high.';
export { SNR_CHIP_TEXT };
