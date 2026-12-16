// skyPlot.ts — V12 2026-11-24 THE SKY PLOT, the clients' half (docs/v12/SKY-PLOT.md; the server is
// android/app/src/main/cpp/vibe_skyplot.h). One copy for the app (SatellitePanel, GalleryOverlay — react-native-svg) and
// the web page (web/client/src/satellites.ts and the gallery — an SVG string), so both draw the same dome.
//
// ★★★ WHAT IT IS: a polar dome — the outer ring the horizon, the centre the zenith, north up, east right (a map's view),
//     rings at 30° and 60° — with one dot per 5 s of decodes at the satellite's azimuth / elevation, coloured by SNR. It
//     ACCUMULATES across passes, so after a few days it shows where this station's aerial really hears: a loop's nulls, a
//     vertical's overhead hole, the house in the way. A bird tracked while NOTHING decoded leaves GREY dots — the blocked
//     directions are the point, so grey is drawn first, underneath.
// ★★ THE SNR RAMP is the server's (vibe_skyplot.h snrColour) — the same four stops, so the app, the web page and the
//    gallery's PNG agree: 0 dB deep blue · 6 teal · 12 green · 18+ yellow; linear between, clamped 0…18.
// ★ Pure (no React, no DOM) — scripts/test_orbcomm_app.ts.
import { logRadioChoices, type LogRadio } from './logRadio';

/** One dot: where the bird was, how well it was heard (null = tracked, nothing decoded), when, which bird. */
export interface SkyDot {
  az: number; el: number; snr: number | null; t: number; norad: number;
  /** decodes in the 5 s bucket (the stored view only) */
  count?: number;
  /** the radio id that heard it ('' = unknown — written before radios were recorded) */
  radio?: string;
  /** ★★★ b100 what was measured (SKY_KINDS: 'orbcomm', 'meteor', 'funcube', 'aprs', 'cw', 'carrier'); absent = orbcomm (a live
   *  ORBCOMM dot, an older server) */
  kind?: SkyKind;
  /** ★★★ b100 which aerial heard it ('hf' | 'vhf' | 'uhf' | 'shf') */
  band?: SkyBand;
  /** ★★★ b100 FEC-corrected bytes in the bucket (FUNcube's RS, an AX.25 frame's FX.25 / IL2P) */
  fec?: number;
}

/* ══ ★★★ b100 THE SKY PLOT FOR EVERY BIRD (Stuart 11-29: "shouldnt the heatmap apply to all satellites we can get a reading
 *  off such as meteor etc?" · "funcube telemetry is another good metric for the heatmap"). The server keeps ONE store for
 *  every source (vibe_skyplot.h), each dot tagged with what was measured (its KIND) and which aerial heard it (its BAND).
 *  The plot shows every source by default and offers a chip per source and per band THE STORE HOLDS (never a dead chip);
 *  the legend says what each source's dots mean. ══ */
export type SkyKind = 'orbcomm' | 'meteor' | 'aprs' | 'funcube' | 'cw' | 'carrier';
export type SkyBand = 'hf' | 'vhf' | 'uhf' | 'shf';
/** The wire's kind numbers (vibe_skyplot.h Kind) */
export const SKY_KINDS: SkyKind[] = ['orbcomm', 'meteor', 'aprs', 'funcube', 'cw', 'carrier'];
const kindOfNum = (k: unknown): SkyKind | undefined => (fin(k) && k >= 1 && k <= SKY_KINDS.length ? SKY_KINDS[Math.floor(k) - 1] : undefined);
const BANDS: SkyBand[] = ['hf', 'vhf', 'uhf', 'shf'];
const bandOfNum = (b: unknown): SkyBand | undefined => (fin(b) && b >= 1 && b <= 4 ? BANDS[Math.floor(b) - 1] : undefined);
export const isSkyKind = (k: unknown): k is SkyKind => typeof k === 'string' && (SKY_KINDS as string[]).includes(k);
export const isSkyBand = (b: unknown): b is SkyBand => typeof b === 'string' && (BANDS as string[]).includes(b);
/** The band a downlink is heard in (vibe_skyplot.h bandOfHz): 137 and 145 MHz are both VHF — one aerial on most stations. */
export function skyBandOfHz(hz: number): SkyBand {
  return !(hz > 0) ? 'vhf' : hz < 30e6 ? 'hf' : hz < 300e6 ? 'vhf' : hz < 1000e6 ? 'uhf' : 'shf';
}
/** A source DECODED something (frames, lines, packets, Morse) — the pass rating weighs these above a bare carrier. */
export const skyKindDecoded = (k: SkyKind) => k !== 'carrier';
/** The chips' names */
export const SKY_KIND_LABEL: Record<SkyKind, string> = {
  orbcomm: 'ORBCOMM', meteor: 'METEOR', aprs: 'AX.25', funcube: 'FUNCUBE', cw: 'CW BEACON', carrier: 'CARRIER',
};
export const SKY_BAND_LABEL: Record<SkyBand, string> = { hf: 'HF', vhf: 'VHF', uhf: 'UHF', shf: '1 GHz+' };
/** ★★ THE LEGEND'S WORDS — what a dot of each source MEANS (one line each, shown for the sources present). */
export const SKY_KIND_WHAT: Record<SkyKind, string> = {
  orbcomm: 'ORBCOMM: packets decoded in the 5 s (137 MHz), coloured by the carrier’s SNR',
  meteor: 'METEOR: LRPT frames and picture lines decoded, coloured by the demodulator’s SNR',
  aprs: 'AX.25: a packet bird’s frames decoded (a quiet bird leaves no grey: silence is not a miss)',
  funcube: 'FUNCUBE: telemetry frames decoded, coloured by SNR (the RS bytes they needed are counted)',
  cw: 'CW BEACON: the beacon’s Morse read, coloured by its SNR',
  carrier: 'CARRIER: the downlink or beacon heard over the floor but NOTHING decoded — the weakest evidence',
};
/** What the store holds for the radio (skyplot.json "sources"): the chips and the legend come from this. */
export interface SkySource { kind: SkyKind; band: SkyBand; n: number; grey: number; last: number }
export function parseSkySources(v: unknown): SkySource[] {
  if (!Array.isArray(v)) return [];
  const out: SkySource[] = [];
  for (const x of v.slice(0, 64)) {
    const o = x as Record<string, unknown> | null;
    if (!o || !isSkyKind(o.kind) || !isSkyBand(o.band)) continue;
    out.push({ kind: o.kind, band: o.band, n: fin(o.n) && o.n > 0 ? Math.floor(o.n) : 0, grey: fin(o.grey) && o.grey > 0 ? Math.floor(o.grey) : 0, last: fin(o.last) ? o.last : 0 });
  }
  return out;
}
/** The plot's choice: every source ('all') or one kind; every band ('') or one. */
export interface SkySel { kind: SkyKind | 'all'; band: SkyBand | '' }
export const SKY_SEL_ALL: SkySel = { kind: 'all', band: '' };
/** The chips to offer: a kind row only when the store holds two or more kinds, a band row only with two or more bands
 *  (one source = nothing to choose: no chips). Counts are the 30-day dots (heard + grey). */
export function skySourceChips(src: SkySource[], keep: SkyKind | null = null): { kinds: { id: SkyKind | 'all'; label: string; n: number }[]; bands: { id: SkyBand | ''; label: string; n: number }[] } {
  const byKind = new Map<SkyKind, number>(), byBand = new Map<SkyBand, number>();
  for (const s of src) { byKind.set(s.kind, (byKind.get(s.kind) ?? 0) + s.n + s.grey); byBand.set(s.band, (byBand.get(s.band) ?? 0) + s.n + s.grey); }
  const total = [...byKind.values()].reduce((a, b) => a + b, 0);
  // ★★★ b100 the PICKED bird's kind keeps its key with nothing stored yet ("No dots yet" under it), so ALL stays one tap
  //   away beside the other birds' history — the one chip that may read 0 (it is the plot of what the box is decoding)
  if (keep && !byKind.has(keep) && byKind.size >= 1) byKind.set(keep, 0);
  const kinds = byKind.size >= 2
    ? [{ id: 'all' as const, label: 'ALL', n: total }, ...SKY_KINDS.filter((k) => byKind.has(k)).map((k) => ({ id: k, label: SKY_KIND_LABEL[k], n: byKind.get(k)! }))]
    : [];
  const bands = byBand.size >= 2
    ? [{ id: '' as const, label: 'ALL BANDS', n: total }, ...BANDS.filter((b) => byBand.has(b)).map((b) => ({ id: b, label: SKY_BAND_LABEL[b], n: byBand.get(b)! }))]
    : [];
  return { kinds, bands };
}
/** A choice the store can still answer (a chip that went away falls back to ALL). ★★★ b100 `keep` = the picked bird's kind
 *  (skyPickSel): kept with nothing stored, so a Meteor pick on a store of ORBCOMM only says "No dots yet", not ORBCOMM's. */
export function skySelValid(sel: SkySel, src: SkySource[], keep: SkyKind | null = null): SkySel {
  const kind = sel.kind === 'all' || sel.kind === keep || src.some((s) => s.kind === sel.kind) ? sel.kind : 'all';
  const band = !sel.band || src.some((s) => s.band === sel.band) ? sel.band : '';
  return { kind, band };
}
/** The legend's source lines for what is shown (the sources present under the choice). */
export function skyLegendSources(src: SkySource[], sel: SkySel = SKY_SEL_ALL): { kind: SkyKind; text: string; n: number }[] {
  const by = new Map<SkyKind, number>();
  for (const s of src) if ((sel.kind === 'all' || s.kind === sel.kind) && (!sel.band || s.band === sel.band)) by.set(s.kind, (by.get(s.kind) ?? 0) + s.n + s.grey);
  return SKY_KINDS.filter((k) => by.has(k)).map((k) => ({ kind: k, text: SKY_KIND_WHAT[k], n: by.get(k)! }));
}
/** A dot passes the choice (live ORBCOMM dots carry no kind: orbcomm, VHF). */
export function skyDotIn(d: SkyDot, sel: SkySel): boolean {
  return (sel.kind === 'all' || (d.kind ?? 'orbcomm') === sel.kind) && (!sel.band || (d.band ?? 'vhf') === sel.band);
}
/** "ORBCOMM 12,300 · METEOR 420 · FUNCUBE 96 (1.4 RS bytes fixed a frame)" — the dots shown, by source (tracks view). */
export function skySourcesLine(dots: SkyDot[]): string {
  const by = new Map<SkyKind, { n: number; fec: number; units: number }>();
  for (const d of dots) {
    const k = d.kind ?? 'orbcomm';
    const x = by.get(k) ?? { n: 0, fec: 0, units: 0 };
    x.n++; if (d.snr != null) { x.fec += d.fec ?? 0; x.units += d.count ?? 0; }
    by.set(k, x);
  }
  if (by.size < 2 && !by.has('funcube')) return '';
  return SKY_KINDS.filter((k) => by.has(k)).map((k) => {
    const x = by.get(k)!;
    const fec = k === 'funcube' && x.units > 0 ? ` (${(x.fec / x.units).toFixed(1)} RS bytes fixed a frame)` : '';
    return `${SKY_KIND_LABEL[k]} ${x.n.toLocaleString('en-GB')}${fec}`;
  }).join(' · ');
}

export type Rgb = [number, number, number];
/** The server's four stops (dB → colour). */
export const SKY_SNR_STOPS: ReadonlyArray<readonly [number, Rgb]> = [
  [0, [50, 60, 200]], [6, [30, 170, 190]], [12, [60, 200, 80]], [18, [250, 225, 40]],
];
/** Tracked, nothing decoded. */
export const SKY_GREY: Rgb = [110, 110, 110];

/** The colour of an SNR (dB), exactly as the server's PNG draws it (its uint8 conversion truncates). */
export function skySnrRgb(snr: number | null | undefined): Rgb {
  if (snr == null || !Number.isFinite(snr)) return [...SKY_GREY] as Rgb;
  const s = Math.max(0, Math.min(18, snr));
  let k = 0;
  while (k < SKY_SNR_STOPS.length - 2 && s > SKY_SNR_STOPS[k + 1][0]) k++;
  const [s0, c0] = SKY_SNR_STOPS[k], [s1, c1] = SKY_SNR_STOPS[k + 1];
  const f = (s - s0) / (s1 - s0);
  return [0, 1, 2].map((i) => Math.floor(c0[i] + f * (c1[i] - c0[i]))) as Rgb;
}
export const rgbCss = (c: Rgb) => `rgb(${c[0]},${c[1]},${c[2]})`;
export const skySnrCss = (snr: number | null | undefined) => rgbCss(skySnrRgb(snr));

/** az/el (degrees) → x/y on a dome of radius R centred at (cx, cy): el 90 = the centre, el 0 = the rim, az 0 = up (north),
 *  az 90 = right (east). Below the horizon is held on the rim. */
export function skyPlotXY(azDeg: number, elDeg: number, cx: number, cy: number, R: number): [number, number] {
  const r = R * (90 - Math.max(0, Math.min(90, elDeg))) / 90;
  const a = (azDeg * Math.PI) / 180;
  return [cx + r * Math.sin(a), cy - r * Math.cos(a)];
}

const fin = (v: unknown): v is number => typeof v === 'number' && Number.isFinite(v);
/** A dot from the wire's tenths of a degree; null when it is not one. */
function dotOf(az10: unknown, el10: unknown, snr: unknown, t: unknown, norad: unknown): SkyDot | null {
  if (!fin(az10) || !fin(el10)) return null;
  const az = ((az10 / 10) % 360 + 360) % 360, el = el10 / 10;
  if (el < -1 || el > 90) return null;
  return { az, el: Math.max(0, el), snr: fin(snr) ? Math.max(-127, Math.min(127, snr)) : null,
           t: fin(t) && t > 0 ? t : 0, norad: fin(norad) && norad > 0 ? Math.floor(norad) : 0 };
}

/** The LIVE dots an orbcomm_status carries — [[az10, el10, snr|null, t, norad], …], the ones new since the last status. */
export function parseSkyDotsLive(v: unknown, max = 64): SkyDot[] {
  if (!Array.isArray(v)) return [];
  const out: SkyDot[] = [];
  for (const d of v.slice(0, max)) {
    if (!Array.isArray(d)) continue;
    const x = dotOf(d[0], d[1], d[2], d[3], d[4]);
    if (x) out.push(x);
  }
  return out;
}

/** /vibeserver/skyplot.json's answer, checked. */
export interface SkyPlotData {
  kind: string; dots: SkyDot[];
  /** the radios worth a filter (logRadio.ts — two or more holding dots), else null: no chips */
  radios: LogRadio[] | null;
  /** dots the server holds that carry no radio */
  radioUnknown: number;
  count: number; truncated: boolean;
  /** ★★★ beta94 the sky by POSITION (30 days, whatever the dot log still holds) — null = an older server */
  cells: SkyCells | null;
  /** ★★★ b100 what the store holds, every kind and band ([] = an older server: ORBCOMM only) */
  sources: SkySource[];
  /** ★★★ b100 the band asked for ('' = every band) */
  band: SkyBand | '';
  /** ★★★ b100 ?split=1 — the cells a kind at a time; null = not asked / an older server */
  cellsByKind: Map<SkyKind, SkyCells> | null;
}
/** The stored view's cap (vibe_skyplot.h kMaxOut). */
export const SKY_MAX_DOTS = 20000;
/** {"v":1,"kind","dots":[[az10,el10,snr|null,t,kind,norad,count,radioIndex]…],"radioIds":[…],"radios":[…],"count","truncated"}
 *  → the dots (newest first, as sent), each with its radio id ('' where radioIndex is −1 or out of range). null = not one. */
export function parseSkyPlotJson(j: unknown): SkyPlotData | null {
  const o = j as Record<string, unknown> | null;
  if (!o || typeof o !== 'object' || !Array.isArray(o.dots)) return null;
  const ids = Array.isArray(o.radioIds) ? (o.radioIds as unknown[]).map((x) => (typeof x === 'string' && /^[0-9a-z]{1,16}$/.test(x) ? x : '')) : [];
  const dots: SkyDot[] = [];
  for (const d of (o.dots as unknown[]).slice(0, SKY_MAX_DOTS)) {
    if (!Array.isArray(d)) continue;
    const x = dotOf(d[0], d[1], d[2], d[3], d[5]);
    if (!x) continue;
    if (fin(d[6]) && d[6] >= 0) x.count = Math.floor(d[6]);
    const ri = fin(d[7]) ? Math.floor(d[7]) : -1;
    x.radio = ri >= 0 && ri < ids.length ? ids[ri] : '';
    // ★★★ b100 kind, band, FEC (an older server sends the kind only; its dots are ORBCOMM's, VHF)
    const k = kindOfNum(d[4]); if (k) x.kind = k;
    x.band = bandOfNum(d[8]) ?? 'vhf';
    if (fin(d[9]) && d[9] > 0) x.fec = Math.floor(d[9]);
    dots.push(x);
  }
  // ★★★ b100 the cells a kind at a time (?split=1 — the pass rating)
  let byKind: Map<SkyKind, SkyCells> | null = null;
  if (o.cellsByKind && typeof o.cellsByKind === 'object') {
    byKind = new Map();
    for (const [k, v] of Object.entries(o.cellsByKind as Record<string, unknown>)) { const c = isSkyKind(k) ? parseSkyCells(v) : null; if (c) byKind.set(k as SkyKind, c); }
  }
  return {
    kind: typeof o.kind === 'string' ? o.kind.replace(/[^a-z]/g, '').slice(0, 16) : '',
    dots, radios: logRadioChoices(o.radios),
    radioUnknown: fin(o.radioUnknown) && o.radioUnknown > 0 ? Math.floor(o.radioUnknown) : 0,
    count: fin(o.count) && o.count >= 0 ? Math.floor(o.count) : dots.length, truncated: o.truncated === true,
    cells: parseSkyCells(o.cells),
    sources: parseSkySources(o.sources),
    band: isSkyBand(o.band) ? o.band : '',
    cellsByKind: byKind,
  };
}

/* ══ ★★★ beta94 THE HEATMAP (Stuart 11-25: "could keep it as tracks when less data then a heatmap when it gets more" ·
 *  "when in user mode you still see a track for the satellite being tracked, once the pass ends it goes to the heatmap").
 *  The server keeps every dot counted into a CELL of the sky for 30 days (vibe_skyplot.h namespace cells — an
 *  equal-area-ish grid, its per-band counts sent here, never copied). A cell is coloured by the MEAN of its dots' SNRs
 *  (each dot already the best of its 5 s, so the mean of those maxima is a high-percentile figure one freak burst cannot
 *  repaint); a cell tracked with nothing decoded is grey. AUTO (the default) = the server's rule: tracks until ≥ 30 % of
 *  the sky's cells are heard, averaging ≥ 3 dots each, then the heatmap — and while a pass is LIVE (its newest dot under
 *  SKY_LIVE_SEC old) that pass is drawn as a track on top; at LOS it has been merged into the cells and the heatmap is
 *  all that shows. TRACKS / HEATMAP override. ══ */
export interface SkyCell { n: number; grey: number; mean: number | null; max: number | null; lastT: number }
export interface SkyCells {
  elStep: number; az: number[]; start: number[]; total: number; days: number; bucketDays: number;
  /** the server's verdict, and its rule (re-judged here after live dots join) */
  auto: 'heatmap' | 'tracks'; heatCoverage: number; heatDotsPerCell: number;
  cells: Map<number, SkyCell>;
}
/** A newest dot younger than this = the pass is live (a status every second; a dot per 5 s; LOS leaves it to age out). */
export const SKY_LIVE_SEC = 60;
export type SkyMode = 'auto' | 'tracks' | 'heatmap';
export const SKY_MODES: { id: SkyMode; label: string }[] = [{ id: 'auto', label: 'AUTO' }, { id: 'tracks', label: 'TRACKS' }, { id: 'heatmap', label: 'HEATMAP' }];

export function parseSkyCells(v: unknown): SkyCells | null {
  const o = v as Record<string, unknown> | null;
  if (!o || typeof o !== 'object' || !Array.isArray(o.az) || !Array.isArray(o.c)) return null;
  const az = (o.az as unknown[]).map((x) => (fin(x) && x >= 1 && x <= 720 ? Math.floor(x) : 0));
  if (!az.length || az.some((x) => !x) || az.length > 90) return null;
  const elStep = fin(o.elStep) && o.elStep > 0 ? o.elStep : 90 / az.length;
  const start: number[] = []; let k = 0; for (const n of az) { start.push(k); k += n; } start.push(k);
  const cells = new Map<number, SkyCell>();
  for (const r of (o.c as unknown[]).slice(0, k)) {
    if (!Array.isArray(r) || !fin(r[0]) || r[0] < 0 || r[0] >= k) continue;
    const n = fin(r[1]) && r[1] > 0 ? Math.floor(r[1]) : 0, grey = fin(r[2]) && r[2] > 0 ? Math.floor(r[2]) : 0;
    if (!n && !grey) continue;
    cells.set(Math.floor(r[0]), { n, grey, mean: n && fin(r[3]) ? r[3] / 10 : null, max: n && fin(r[4]) ? r[4] : null, lastT: fin(r[5]) ? r[5] : 0 });
  }
  return {
    elStep, az, start, total: k, days: fin(o.days) && o.days > 0 ? Math.floor(o.days) : 30, bucketDays: fin(o.bucketDays) && o.bucketDays > 0 ? Math.floor(o.bucketDays) : 3,
    auto: o.auto === 'heatmap' ? 'heatmap' : 'tracks',
    heatCoverage: fin(o.heatCoverage) && o.heatCoverage > 0 ? o.heatCoverage : 0.3,
    heatDotsPerCell: fin(o.heatDotsPerCell) && o.heatDotsPerCell > 0 ? o.heatDotsPerCell : 3,
    cells,
  };
}
/** The cell of an az/el on the server's grid. */
export function skyCellIndex(c: SkyCells, azDeg: number, elDeg: number): number {
  const b = Math.max(0, Math.min(c.az.length - 1, Math.floor(Math.max(0, elDeg) / c.elStep)));
  const n = c.az[b];
  const a = ((azDeg % 360) + 360) % 360;
  return c.start[b] + Math.max(0, Math.min(n - 1, Math.floor(a / 360 * n)));
}
/** A cell's corners (degrees). */
export function skyCellBounds(c: SkyCells, idx: number): { az0: number; az1: number; el0: number; el1: number } {
  let b = 0; while (b + 1 < c.az.length && c.start[b + 1] <= idx) b++;
  const n = c.az[b], k = idx - c.start[b];
  return { az0: 360 * k / n, az1: 360 * (k + 1) / n, el0: b * c.elStep, el1: (b + 1) * c.elStep };
}
/** Live dots counted into a copy of the cells (the box's own pass joins the heatmap as it is heard — at LOS it is in). */
export function skyCellsAddDots(c: SkyCells | null, dots: SkyDot[]): SkyCells | null {
  if (!c || !dots.length) return c;
  const cells = new Map(c.cells);
  for (const d of dots) {
    const i = skyCellIndex(c, d.az, d.el);
    const x = { ...(cells.get(i) ?? { n: 0, grey: 0, mean: null, max: null, lastT: 0 }) };
    if (d.snr == null) x.grey++;
    else { x.mean = ((x.mean ?? 0) * x.n + d.snr) / (x.n + 1); x.n++; x.max = Math.max(x.max ?? -128, d.snr); }
    x.lastT = Math.max(x.lastT, d.t);
    cells.set(i, x);
  }
  return { ...c, cells, auto: skyCellsHeatDue({ ...c, cells }) ? 'heatmap' : 'tracks' };
}
/** The server's AUTO rule (vibe_skyplot.h cells::heatmapDue), with the figures it sent. */
export function skyCellsHeatDue(c: SkyCells): boolean {
  let heard = 0, dots = 0;
  for (const x of c.cells.values()) if (x.n + x.grey > 0) { heard++; dots += x.n + x.grey; }
  return heard > 0 && heard >= c.heatCoverage * c.total && dots / heard >= c.heatDotsPerCell;
}
/** The pass being heard NOW: the dots of `norad` (0 = the newest dot's bird), newest back through gaps under 2 min — only
 *  when its newest dot is under SKY_LIVE_SEC old. [] = nothing live (after LOS). */
export function skyLivePass(dots: SkyDot[], nowSec: number, norad = 0, anyAge = false): SkyDot[] {
  const mine = dots.filter((d) => d.t > 0 && (norad ? d.norad === norad : true));
  if (!mine.length) return [];
  let newest = mine[0]; for (const d of mine) if (d.t > newest.t) newest = d;
  if (!anyAge && nowSec - newest.t > SKY_LIVE_SEC) return [];
  const bird = norad || newest.norad;
  const v = mine.filter((d) => d.norad === bird).sort((a, b) => b.t - a.t);
  const out: SkyDot[] = [];
  for (const d of v) { if (out.length && out[out.length - 1].t - d.t > 120) break; out.push(d); }
  return out;
}
/** What to draw: the base (tracks of every dot, or the heatmap) and the track on top (the live pass). */
export function skyViewOf(choice: SkyMode, cells: SkyCells | null, dots: SkyDot[], nowSec: number, norad = 0): { base: 'tracks' | 'heatmap'; overlay: SkyDot[]; live: boolean } {
  const live = skyLivePass(dots, nowSec, norad);
  const heat = !!cells && (choice === 'heatmap' || (choice === 'auto' && cells.auto === 'heatmap'));
  return heat ? { base: 'heatmap', overlay: live, live: live.length > 0 } : { base: 'tracks', overlay: [], live: live.length > 0 };
}
const COMPASS8 = ['north', 'north-east', 'east', 'south-east', 'south', 'south-west', 'west', 'north-west'];
/** The 40° azimuth window (10° steps) whose heard cells have the best n-weighted mean SNR (≥ 20 dots) — the server's
 *  cells::strongest. null = not enough yet. */
export function skyStrongest(c: SkyCells): { azLo: number; azHi: number; name: string } | null {
  let best = -1e9, at = -1;
  for (let ctr = 0; ctr < 360; ctr += 10) {
    let sum = 0, n = 0;
    for (const [i, x] of c.cells) {
      if (!x.n || x.mean == null) continue;
      const b = skyCellBounds(c, i), mid = (b.az0 + b.az1) / 2;
      const d = Math.abs(((mid - ctr + 540) % 360) - 180);
      if (d <= 20) { sum += x.mean * x.n; n += x.n; }
    }
    if (n < 20) continue;
    if (sum / n > best + 1e-9) { best = sum / n; at = ctr; }
  }
  if (at < 0) return null;
  const azLo = (at - 20 + 360) % 360, azHi = (at + 20) % 360;
  return { azLo, azHi, name: COMPASS8[Math.floor((at + 22) / 45) % 8] };
}
/** "heatmap · 30 days · 1,240 cells heard · strongest east (az 70–110°) · 12,345 dots" (tracks: the dot summary). */
export function skyHeatSummary(c: SkyCells, dotCount: number): string {
  let heard = 0; for (const x of c.cells.values()) if (x.n + x.grey > 0) heard++;
  const st = skyStrongest(c);
  return [`heatmap · ${c.days} days · ${heard.toLocaleString('en-GB')} cell${heard === 1 ? '' : 's'} heard`,
          st ? `strongest ${st.name} (az ${st.azLo}–${st.azHi}°)` : '',
          `${dotCount.toLocaleString('en-GB')} dot${dotCount === 1 ? '' : 's'}`].filter(Boolean).join(' · ');
}
/** The heatmap as SVG paths, ONE PER COLOUR (a dB step each, and grey) — a phone draws ~20 paths, not 2,000 cells. */
export function skyHeatPaths(c: SkyCells, cx: number, cy: number, R: number): { d: string; fill: string }[] {
  const by = new Map<string, string[]>();
  const f = (n: number) => n.toFixed(1);
  for (const [i, x] of c.cells) {
    if (!(x.n + x.grey)) continue;
    const fill = skySnrCss(x.n && x.mean != null ? Math.round(x.mean) : null);
    const b = skyCellBounds(c, i);
    const ro = R * (90 - b.el0) / 90, ri = R * (90 - Math.min(90, b.el1)) / 90;
    const p = (az: number, r: number) => { const a = az * Math.PI / 180; return `${f(cx + r * Math.sin(a))} ${f(cy - r * Math.cos(a))}`; };
    const seg = `M${p(b.az0, ro)}A${f(ro)} ${f(ro)} 0 0 1 ${p(b.az1, ro)}L${p(b.az1, ri)}` + (ri > 0.05 ? `A${f(ri)} ${f(ri)} 0 0 0 ${p(b.az0, ri)}` : '') + 'Z';
    const list = by.get(fill) ?? []; list.push(seg); by.set(fill, list);
  }
  // grey first (underneath, as the grey dots), then the ramp low → high
  return [...by.entries()].sort((a, b) => (a[0] === skySnrCss(null) ? -1 : b[0] === skySnrCss(null) ? 1 : 0)).map(([fill, segs]) => ({ fill, d: segs.join('') }));
}

/** Live dots joined to what is shown: newest first, bounded. */
export function skyPlotMerge(prev: SkyDot[], add: SkyDot[], max = SKY_MAX_DOTS): SkyDot[] {
  if (!add.length) return prev;
  const out = [...add].sort((a, b) => b.t - a.t).concat(prev);
  return out.length > max ? out.slice(0, max) : out;
}

/** "/vibeserver/skyplot.json?kind=orbcomm&radio=a1b2c3d4" (radio '' = every radio; days 0 = all kept). ★★★ b100 kind
 *  'all' = every source; `x.band` one band; `x.split` the cells a kind at a time (the pass rating). */
export function skyPlotQuery(kind: string, radio = '', days = 0, norad = 0, png = false, mode: SkyMode = 'auto', cellsOnly = false,
                             x: { band?: SkyBand | ''; split?: boolean } = {}): string {
  let q = `/vibeserver/skyplot.${png ? 'png' : 'json'}?kind=${encodeURIComponent(kind || 'orbcomm')}`;
  if (x.band && isSkyBand(x.band)) q += `&band=${x.band}`;
  if (x.split && !png) q += '&split=1';
  if (cellsOnly && !png) q += '&dots=0';   // ★★★ beta97 the pass preview's verdict: the heat map's cells, no dots (an older server sends them anyway)
  if (png && mode !== 'auto') q += `&mode=${mode}`;   // ★★★ beta94 the server's picture in the view chosen
  if (radio && /^[0-9a-z]{1,16}$/.test(radio)) q += `&radio=${radio}`;
  if (days > 0) q += `&days=${Math.floor(days)}`;
  if (norad > 0) q += `&norad=${Math.floor(norad)}`;
  return q;
}

/** The radio a client is on, from its base URL / path: a radio behind a front door lives at …/r/<id>. '' = the root
 *  (a one-radio server: its dots are its own, the filter is not needed). */
export { skyRadioFromBase } from './skyRadio';   // ★ b100 its own small file (the web page's start-up code asks it)

// ── the picture (one geometry, drawn by react-native-svg in the app and as an SVG string on the web page) ──────────────
export interface SkyScene {
  size: number; cx: number; cy: number; R: number;
  /** ★★★ beta94 the heatmap's cells (one path per colour), under the rings; [] in TRACKS */
  cells: { d: string; fill: string }[];
  mode: 'tracks' | 'heatmap';
  rings: { r: number; el: number }[];
  /** the N–S and E–W lines through the zenith */
  cross: string;
  labels: { text: string; x: number; y: number; anchor: 'start' | 'middle' | 'end' }[];
  /** in draw order: grey first (underneath), then the decodes oldest first (the newest on top) */
  dots: { x: number; y: number; r: number; fill: string; grey: boolean }[];
}
/** The scene in a size×size box (the dome inset by `pad` for the N/E/S/W labels). Dots past `maxDraw` (the oldest) are left
 *  out — a phone draws a few thousand circles comfortably, not twenty thousand. */
export function skyPlotScene(dots: SkyDot[], size = 300, maxDraw = 4000,
                             heat?: { cells: SkyCells; overlay: SkyDot[] } | null): SkyScene {
  const pad = Math.round(size * 0.07);
  const cx = size / 2, cy = size / 2, R = size / 2 - pad;
  const rings = [0, 30, 60].map((el) => ({ el, r: R * (90 - el) / 90 }));
  const cross = `M${(cx - R).toFixed(1)} ${cy.toFixed(1)}H${(cx + R).toFixed(1)}M${cx.toFixed(1)} ${(cy - R).toFixed(1)}V${(cy + R).toFixed(1)}`;
  const off = pad * 0.55;
  const labels: SkyScene['labels'] = [
    { text: 'N', x: cx, y: cy - R - off, anchor: 'middle' }, { text: 'S', x: cx, y: cy + R + off, anchor: 'middle' },
    { text: 'E', x: cx + R + off, y: cy, anchor: 'middle' }, { text: 'W', x: cx - R - off, y: cy, anchor: 'middle' },
    { text: '30°', x: cx + 3, y: cy - R * 60 / 90 - 3, anchor: 'start' }, { text: '60°', x: cx + 3, y: cy - R * 30 / 90 - 3, anchor: 'start' },
  ];
  // ★★★ beta94 HEATMAP: the cells, and on top only the live pass's track (Stuart: "you still see a track for the satellite
  //     being tracked, once the pass ends it goes to the heatmap")
  const src = heat ? heat.overlay : dots;
  const shown = src.length > maxDraw ? src.slice(0, maxDraw) : src;   // newest first → the newest kept
  const rd = Math.max(1.6, size / 150), rg = Math.max(1, rd * 0.6);
  const out: SkyScene['dots'] = [];
  for (const pass of [0, 1])
    for (let i = shown.length - 1; i >= 0; i--) {   // oldest first, so the newest sit on top
      const d = shown[i];
      if ((d.snr == null) !== (pass === 0)) continue;
      const [x, y] = skyPlotXY(d.az, d.el, cx, cy, R);
      out.push({ x, y, r: pass === 0 ? rg : rd, fill: skySnrCss(d.snr), grey: pass === 0 });
    }
  return { size, cx, cy, R, rings, cross, labels, dots: out, cells: heat ? skyHeatPaths(heat.cells, cx, cy, R) : [], mode: heat ? 'heatmap' : 'tracks' };
}
/* ══ ★★ 12-16 CURRENT / ALL — ONE PASS OR THE WHOLE HISTORY (Mac Ha 12-16: "could the historical tracks be temporarily turned
 *  off, showing only the current, live tracked sat?" · Stuart: "a simple toggle Current/All and in the gallery after a satellite
 *  has passed … Most Recent/All"). AUTO / TRACKS / HEATMAP say HOW the history is drawn; this says WHICH: 'all' = as before,
 *  'pass' = only the most recent pass (the live one while it is up, else the last one heard) as a plain track — no heatmap,
 *  no older passes. Never saved: the history is hidden for a look, and the next visit opens on ALL. ══ */
export type SkyScope = 'all' | 'pass';
/** The buttons: the live plot says CURRENT, the gallery (looking back) MOST RECENT. */
export const skyScopes = (gallery: boolean): { id: SkyScope; label: string }[] =>
  [{ id: 'pass', label: gallery ? 'MOST RECENT' : 'CURRENT' }, { id: 'all', label: 'ALL' }];
/** The most recent pass: the dots of `norad` (0 = the newest dot's bird), newest back through gaps under 2 min — the live
 *  pass's rule (skyLivePass) without its age limit, so after LOS it is the pass just heard. Newest first. */
export function skyRecentPass(dots: SkyDot[], norad = 0): SkyDot[] {
  return skyLivePass(dots, Number.POSITIVE_INFINITY, norad, true);
}
export const skyScopeOf = (v: string | undefined): SkyScope => (v === 'pass' ? 'pass' : 'all');
/** The web page's CURRENT / ALL (MOST RECENT / ALL in the gallery) buttons (data-act="skyscope", data-v = the scope). */
export function skyScopesHtml(scope: SkyScope, gallery = false): string {
  return '<div class="sky-modes" role="group" aria-label="Sky plot: which passes">'
    + skyScopes(gallery).map((m) => `<button type="button" data-act="skyscope" data-v="${m.id}" class="btn${m.id === scope ? ' on' : ''}" aria-pressed="${m.id === scope}"`
      + ` title="${m.id === 'pass' ? (gallery ? 'Only the most recent pass — the history hidden' : 'Only the satellite being tracked now (or the pass just heard) — the history hidden') : 'Every pass this aerial has heard'}">${m.label}</button>`).join('')
    + '</div>';
}
/** "the most recent pass · 14:02–14:13 UTC · 132 dots" ("the pass now · 14:02–now · …" while live) for the 'pass' scope ('' when there is none). */
export function skyPassSummary(pass: SkyDot[], nowSec: number, gallery = false): string {
  if (!pass.length) return '';
  let t0 = Infinity, t1 = 0; for (const d of pass) { if (d.t < t0) t0 = d.t; if (d.t > t1) t1 = d.t; }
  const hm = (t: number) => { const d = new Date(t * 1000); return `${String(d.getUTCHours()).padStart(2, '0')}:${String(d.getUTCMinutes()).padStart(2, '0')}`; };
  const live = nowSec - t1 <= SKY_LIVE_SEC;
  const what = live && !gallery ? 'the pass now' : 'the most recent pass';
  return `${what} · ${hm(t0)}–${live && !gallery ? 'now' : hm(t1) + ' UTC'} · ${pass.length.toLocaleString('en-GB')} dot${pass.length === 1 ? '' : 's'}`;
}

/** The scene for a view choice — skyViewOf + skyPlotScene in one (every client calls this). */
export function skySceneFor(choice: SkyMode, cells: SkyCells | null, dots: SkyDot[], nowSec: number, size = 300, maxDraw = 4000, norad = 0,
                            scope: SkyScope = 'all'): SkyScene {
  if (scope === 'pass') return skyPlotScene(skyRecentPass(dots, norad), size, maxDraw, null);   // ★★ 12-16 one pass, as a track
  const v = skyViewOf(choice, cells, dots, nowSec, norad);
  return skyPlotScene(dots, size, maxDraw, v.base === 'heatmap' && cells ? { cells, overlay: v.overlay } : null);
}

/** The scene as an SVG string (the web page) — the dome and its lines in `ink` (currentColor by default, so it follows
 *  the panel's text colour on every faceplate), the dots in the ramp's own colours. */
export function skyPlotSvg(s: SkyScene, label = 'Sky plot', ink = 'currentColor'): string {
  const f = (n: number) => n.toFixed(1);
  let h = `<svg viewBox="0 0 ${s.size} ${s.size}" xmlns="http://www.w3.org/2000/svg" role="img" aria-label="${label.replace(/[<>&"]/g, '')}">`;
  h += `<circle cx="${f(s.cx)}" cy="${f(s.cy)}" r="${f(s.R)}" fill="${ink}" fill-opacity="0.07"/>`;
  // ★★★ beta94 the heatmap, under the lines — each path stroked in its own colour so no hairline seams show between cells
  for (const c of s.cells) h += `<path d="${c.d}" fill="${c.fill}" stroke="${c.fill}" stroke-width="0.6" stroke-linejoin="round" data-heat="1"/>`;
  h += `<path d="${s.cross}" stroke="${ink}" stroke-opacity="0.18" stroke-width="1" fill="none"/>`;
  for (const r of s.rings) h += `<circle cx="${f(s.cx)}" cy="${f(s.cy)}" r="${f(r.r)}" fill="none" stroke="${ink}" stroke-opacity="${r.el === 0 ? 0.6 : 0.28}" stroke-width="1"/>`;
  for (const d of s.dots) h += `<circle cx="${f(d.x)}" cy="${f(d.y)}" r="${f(d.r)}" fill="${d.fill}"/>`;
  const fs = Math.max(9, s.size / 26);
  for (const l of s.labels) {
    const small = /°$/.test(l.text);
    h += `<text x="${f(l.x)}" y="${f(l.y)}" font-size="${f(small ? fs * 0.8 : fs)}" text-anchor="${l.anchor}" dominant-baseline="middle" fill="${ink}" fill-opacity="${small ? 0.55 : 0.85}" font-family="system-ui,sans-serif">${l.text}</text>`;
  }
  return h + '</svg>';
}

/** The legend: the ramp's stops and the grey (the same words in both clients). */
export const SKY_LEGEND: { label: string; css: string }[] = [
  { label: '0 dB', css: skySnrCss(0) }, { label: '6', css: skySnrCss(6) }, { label: '12', css: skySnrCss(12) },
  { label: '18+ dB SNR', css: skySnrCss(18) }, { label: 'tracked, nothing decoded', css: skySnrCss(null) },
];
/** What the plot is, in one line (under it, both clients). */
export const SKY_PLOT_WHAT = 'Where this aerial hears the satellites: one dot per bird per 5 s at its place in the sky, coloured by SNR — N up, E right, the rim is the horizon. Every bird with a decoder feeds it (ORBCOMM, Meteor, FUNcube, AX.25, CW beacons; a carrier heard with nothing decoded counts too, marked CARRIER). Grey = tracked, nothing decoded.';
/** ★★★ b100 the selection as the server's query kind ('all' or the kind) */
export const skySelKind = (sel: SkySel) => (sel.kind === 'all' ? 'all' : sel.kind);

/** "1,240 dots · 3 satellites · since 21 Nov" — '' when empty. */
export function skyPlotSummary(dots: SkyDot[], truncated = false): string {
  if (!dots.length) return '';
  const birds = new Set(dots.map((d) => d.norad).filter((n) => n > 0)).size;
  const grey = dots.filter((d) => d.snr == null).length;
  let first = Infinity;
  for (const d of dots) if (d.t > 0 && d.t < first) first = d.t;
  const since = Number.isFinite(first) ? new Date(first * 1000).toLocaleDateString('en-GB', { day: 'numeric', month: 'short' }) : '';
  return [`${dots.length.toLocaleString('en-GB')} dot${dots.length === 1 ? '' : 's'}${truncated ? ' (the newest)' : ''}`,
          birds ? `${birds} satellite${birds === 1 ? '' : 's'}` : '', grey ? `${grey.toLocaleString('en-GB')} grey` : '',
          since ? `since ${since}` : ''].filter(Boolean).join(' · ');
}

/** ★★★ beta94 the line under the plot for a view choice: the heatmap's ("heatmap · 30 days · 1,240 cells heard · strongest
 *  east (az 70–110°) · 12,345 dots", "· the live pass on top" while one is), or the tracks' dot summary. */
export function skySummaryFor(choice: SkyMode, cells: SkyCells | null, dots: SkyDot[], nowSec: number, truncated = false, norad = 0,
                              scope: SkyScope = 'all', gallery = false): string {
  if (scope === 'pass') return skyPassSummary(skyRecentPass(dots, norad), nowSec, gallery);
  const v = skyViewOf(choice, cells, dots, nowSec, norad);
  if (v.base === 'heatmap' && cells) return skyHeatSummary(cells, dots.length) + (v.live ? ' · the live pass on top' : '');
  return skyPlotSummary(dots, truncated);
}
/** ★★★ beta94 the web page's AUTO / TRACKS / HEATMAP buttons (data-act="skymode", data-v = the mode). */
export function skyModesHtml(mode: SkyMode): string {
  return '<div class="sky-modes" role="group" aria-label="Sky plot view">'
    + SKY_MODES.map((m) => `<button type="button" data-act="skymode" data-v="${m.id}" class="btn${m.id === mode ? ' on' : ''}" aria-pressed="${m.id === mode}"`
      + ` title="${m.id === 'auto' ? 'Tracks until there is enough data, then the heatmap — with a live pass drawn on top' : m.id === 'tracks' ? 'Every dot along each pass' : 'Each patch of sky coloured by its average SNR over 30 days'}">${m.label}</button>`).join('')
    + '</div>';
}
/** The SKY_MODES value of a button's data-v ('auto' when not one). */
export const skyModeOf = (v: string | undefined): SkyMode => (v === 'tracks' || v === 'heatmap' ? v : 'auto');

/** ★★★ b100 the web page's source chips (data-act="skysrc" data-k = 'all' | a kind; data-act="skyband" data-b = '' | a
 *  band) — only what the store holds, and nothing at all for a single source. Same rules as the app (skySourceChips). */
export function skySourceChipsHtml(src: SkySource[], sel: SkySel, keep: SkyKind | null = null): string {
  const c = skySourceChips(src, keep);
  const e = (t: string) => t.replace(/[<>&"]/g, '');
  let h = '';
  if (c.kinds.length) h += '<div class="sky-modes sky-src" role="group" aria-label="Which satellites the plot shows">'
    + c.kinds.map((k) => `<button type="button" data-act="skysrc" data-k="${k.id}" class="btn${k.id === sel.kind ? ' on' : ''}" aria-pressed="${k.id === sel.kind}"`
      + ` title="${e(k.id === 'all' ? 'Every satellite this aerial has heard' : SKY_KIND_WHAT[k.id])} · ${k.n.toLocaleString('en-GB')} dots">${k.label}</button>`).join('') + '</div>';
  if (c.bands.length) h += '<div class="sky-modes sky-band" role="group" aria-label="Which band the plot shows">'
    + c.bands.map((b) => `<button type="button" data-act="skyband" data-b="${b.id}" class="btn${b.id === sel.band ? ' on' : ''}" aria-pressed="${b.id === sel.band}"`
      + ` title="${b.id ? `Only what was heard in ${SKY_BAND_LABEL[b.id]} (another aerial on most stations)` : 'Every band'} · ${b.n.toLocaleString('en-GB')} dots">${b.label}</button>`).join('') + '</div>';
  return h;
}
/** ★★★ b100 the legend's source lines under the plot (web): what each shown source's dots mean. '' = one ORBCOMM source
 *  (the plot as before — its one-line "what" says it). */
export function skyLegendSourcesHtml(src: SkySource[], sel: SkySel): string {
  const l = skyLegendSources(src, sel);
  if (!l.length || (l.length === 1 && l[0].kind === 'orbcomm')) return '';
  return '<div class="sky-srcleg">' + l.map((x) => `<div data-k="${x.kind}">${x.text.replace(/[<>&"]/g, '')} · ${x.n.toLocaleString('en-GB')}</div>`).join('') + '</div>';
}
/** ★★★ b100 a chip's click → the new choice (the web page and the app). */
export function skySelWith(sel: SkySel, what: 'kind' | 'band', v: string | undefined): SkySel {
  if (what === 'kind') return { ...sel, kind: isSkyKind(v) ? v : 'all' };
  return { ...sel, band: isSkyBand(v) ? v : '' };
}

/* ★★★ b100 THE SATELLITE BOX'S SKY PLOT FOR EVERY BIRD THAT FEEDS IT (Stuart 11-29: "shouldnt the heatmap apply to all
 *  satellites we can get a reading off such as meteor etc?"). ORBCOMM's pick had the SKY PLOT key; a METEOR (LRPT) pick and a
 *  FUNcube telemetry pick (fctlm, or the transponder finder decoding the telemetry) have it too, one dome (the web page's
 *  satellites.ts skyDomeHtml, the app's SkyPlotView). ORBCOMM opens on ALL (Meteor beside it, as before); the others open
 *  on their own kind, ALL one key away. */
/** The sky kind a pick feeds (null = none: no SKY PLOT key). `tlm` = the pick decodes FUNcube telemetry (satPickTlm). */
export function skyPickKind(decoder: string | null | undefined, tlm = false): SkyKind | null {
  if (decoder === 'orbcomm') return 'orbcomm';
  if (decoder === 'lrpt') return 'meteor';
  if (decoder === 'fctlm' || tlm) return 'funcube';
  return null;
}
/** The plot's opening choice for a pick: ORBCOMM's ALL, the others their own kind. */
export function skyPickSel(kind: SkyKind | null): SkySel {
  return !kind || kind === 'orbcomm' ? SKY_SEL_ALL : { kind, band: '' };
}
/** The key's title / accessibility label for the pick's kind. */
export function skyPickTitle(kind: SkyKind | null): string {
  const who = kind === 'meteor' ? 'the Meteor satellites' : kind === 'funcube' ? 'FUNcube’s telemetry' : 'the ORBCOMM satellites';
  return `The sky plot: where this aerial hears ${who} (ALL: every satellite it has heard)`;
}
/** ★★★ b100 how often a Meteor / FUNcube pick's dome is read again DURING its pass (ORBCOMM's gets live dots; these only
 *  reach the store in the Feeder's 30 s batches). Floored at 2 min: one skyplot.json a listener a 2 min, a pass only. */
export const SKY_PICK_REREAD_MS = 120_000;
export function skyRereadDue(kind: SkyKind | null, passLive: boolean, lastAt: number, nowMs: number): boolean {
  return (kind === 'meteor' || kind === 'funcube') && passLive && lastAt > 0 && nowMs - lastAt >= SKY_PICK_REREAD_MS;
}
/** ★★★ b100 an answer for the choice asked: a server from before b100 answers ORBCOMM's to a kind it does not know (its
 *  "kind" says so) — a METEOR / FUNCUBE plot then holds nothing, never ORBCOMM's dots under another bird's name. */
export function skyAnswerFits(d: SkyPlotData, sel: SkySel): boolean {
  return sel.kind === 'all' || d.kind === sel.kind;
}
