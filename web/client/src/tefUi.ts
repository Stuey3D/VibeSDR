/* tefUi.ts — the page for a TEF6686 receiver (hwinfo radio.driver "tef"; server side tef_source.h).
 *
 * ★★★ A TEF HAS NO SPECTRUM. It gives us its own demodulated stereo audio and its RDS groups, so instead of the waterfall
 *     the page draws, top to bottom (Stuart, 2026-12-06):
 *       1. a LARGE TUNING DIAL — the app's FM-DX dial (src/components/FmdxDial.tsx) on a canvas: a horizontal band scale,
 *          a red needle, RDS station names at the frequencies this browser has heard them; tap to tune, drag to turn the
 *          dial, wheel to step (ctrl/⌘ + wheel or the − / + keys to zoom);
 *       2. a VINTAGE HI-FI SPECTRUM ANALYSER of the decoded programme, LEFT and RIGHT banks of segmented bars with peak-hold
 *          dots (Technics SH-8055 style), in the page's own display colour — only where the WINDOW has room for it;
 *       3. as much RDS as the groups carry (PS, RT, RT+, PI, PTY/PTYN, TP/TA, M/S, AF, CT, ECC, BLER) and the signal;
 *       4. the station LOGO — the page's existing RadioDNS path (main.ts rdsLogoUrl), fed by the same `rds` message.
 *     The VTS strip and the S-meter beside the main controls keep working as on every radio (the `rds` message and
 *     main.ts's radio-own meter).
 *  ★ Controls are only those the receiver really has (AGENTS.md: no dead controls): FM/AM band, bandwidth (AUTO + the 16
 *    FM filters; 3/4/6/8 kHz in AM — no AM auto), iMS and cEQ (FM), stereo/mono (FM), de-emphasis (FM), RF AGC, antenna.
 *  ★ Layout follows the WINDOW, never the device: the analyser drops out first where there is no room.
 */

export interface TefCaps {
  ranges: Array<[number, number]>;
  fmBw: number[];
  amBw: number[];
  linkUp: boolean;
  linkWhy: string;
  audio: string;
  audioProblem: string;
}
export interface TefStatus {
  freq: number; fm: boolean; level: number; stereo: boolean; mono: boolean; wam: number; usn: number; carrier: boolean | null;
  bwKhz: number; bw: number; eq: boolean; ims: boolean; deemph: number; agc: number; antenna: number; link: boolean;
  pi: number; piDoubt: number; groups: number; groupsBad: number; linkWhy: string; audioProblem: string;
  nrSnr: number;   // ★★ 12-09 Adaptive NR's SNR ESTIMATE (level + noise %), NaN on an older server
}
export interface TefRds {
  ps: string; rt: string; pi: number; ecc: number; pty: number; ptyn: string; tp: number; ta: number; ms: number; di: number;
  ctMin: number; ctOff: number; rtpTitle: string; rtpArtist: string; longPs: string; afList: number[]; ber: number;
}
import { lazyModule } from './lazy/lazyModule';
import { syncReads } from './deckStatus';

export interface TefHost {
  tune: (hz: number) => void;
  control: (f: Record<string, unknown>) => void;
  analysers: () => { l: AnalyserNode; r: AnalyserNode } | null;
  logoUrl: (pi: number) => string;
  /** ★★★ 12-09 the receiver CHANGED BAND (FM ⇄ AM) — the page adopts the mode. A tune across the band edge (the dial, a
   *  station name, a typed frequency) switches the TEF's band, but nothing told the page: it stayed in AM on 99.7 and every
   *  FM-only display (logo, PI/name line, RDS) stayed dark until a refresh (Stuart: "logo missing after entering and exiting AM"). */
  bandMode?: (fm: boolean) => void;
  /** The menu's waterfall PALETTE (colormapUtils getColorLUT: 256 × RGBA) — on a TEF it colours the meters. */
  lut: () => Uint8Array | null;
  /** The menu's VFO NEEDLE COLOUR — on a TEF, the dial's needle. */
  needle: () => string;
  /** MENU › DISPLAY's DIAL COLOUR / LOCAL STATIONS COLOUR (a TEF only); null = the page's ink, the dial's own look. */
  dialColour: () => string | null;
  stnColour: () => string | null;
  /** ★ 12-09 the DX catches' colour on the dial (MENU › DISPLAY › DX STATIONS COLOUR) — null = the stations' colour */
  dxColour?: () => string | null;
  /** The receiver's settings are the owner's for this listener now (hwinfo ownerOnly "tefHw", not signed in). */
  locked: () => boolean;
  lockTip: () => string;
  /** The RF AGC is the owner's (hwinfo ownerOnly "tefAgc") and this listener is not signed in: shown, not settable. */
  agcLocked: () => boolean;
  /** FM stations to name on the dial: the receiver's bookmarks (learned from RDS + the owner's) and this browser's. */
  knownStations: () => Array<{ hz: number; name: string; prio?: number; tag?: string; src?: 'user' | 'server' | 'rds' | 'eibi' }>;
  /** ★ b103 the DX Log's state for the dial's corner ("DX Log learning locals · DX ready in 21 h"), "" without one. */
  dxStatus?: () => string;
  /** ★★ 12-08 the BAND SNAPSHOT under the dial (src/utils/tefBand.ts; painted by the TEF-only chunk, lazy/tefDialLazy
   *  tefBandPaint): draws the bars + sets the layer shadow; returns the footnote, null = nothing drawn. */
  /** ★ 12-08 the PTY name (the table lives in the lazy chunk: first-visit budget) */
  pty?: (n: number) => string;
  /** ★ 12-08 the RDS quality meter into the PS row's key (lazy) */
  rdsq?: (key: HTMLElement, freq: number, groups: number, bad: number) => void;
  /** ★★ 12-12 the app's HEADER ROW (lazy tefRdsHead): RDS mark · flag · PI · TP TA AF · RDS SIGNAL (q: freq/groups/bad, null = the
   *  meter stays in the PS row — a phone, as the app's) */
  rdsHead?: (h: HTMLElement, pi: number, piText: string, tp: number, ta: number, af: boolean, q: number[] | null) => void;
  /** ★ 12-08 the two quality figures as % + a coloured bar each (lazy) */
  pctBars?: (v: HTMLElement, a: number, b: number) => void;
  band?: (g: CanvasRenderingContext2D, lo: number, hi: number, w: number, scaleY: number, rgb: [number, number, number],
          live: { hz: number; dbf: number } | null) => string | null;
  /** MENU › DISPLAY's BAND BARS COLOUR (its own layer); null = the default blue. */
  barColour?: () => string | null;
  /** ★★ 12-08 keep a settled live reading on the chart (tefBandKeep) when the dial moves on. */
  bandKeep?: (khz: number, dbf: number) => void;
  /** ★★ 12-08 the VFO in the waterfall's acrylic + the tuned station over it (lazy/tefDialLazy tefVfoPaint); false = not loaded. */
  /** ★★ 12-08 the station names above AND below the scale (lazy/tefDialLazy tefNamesPaint). */
  names?: (g: CanvasRenderingContext2D, items: Array<{ hz: number; name: string; tag?: string; src?: Src }>, x: (hz: number) => number,
           scaleY: number, tunedHz: number, bottom: number, rgb: [number, number, number], ink: [number, number, number], needle: string,
           dx?: [number, number, number]) => void;
  small?: (g: CanvasRenderingContext2D, w: number, h: number, ink: [number, number, number], hint: string, dx: string, foot: string, footY: number) => void;
  vfo?: (g: CanvasRenderingContext2D, w: number, h: number, nx: number, halfHz: number, pxPerHz: number, needle: string,
         rgb: [number, number, number], name: string, tag: string) => boolean;
}
/** The bars' default — a colour of their own so the chart reads as a layer apart from the amber dial (Stuart 12-08). */
export const TEF_BAR_DEFAULT = '#3a9fd8';
let liveBar: { khz: number; dbf: number; since: number } | null = null;   // ★ the tuned channel's smoothed live level + when the dial landed

/** dB over S9 from the TEF's level, as the receiver's own screen converts it: dBm = dBµV − 10·log10(75) − 90, and the
 *  S line's level is dBµV + 10.875 (firmware comms.cpp / ShowSignalLevel unit 2). IARU S9: −93 dBm above 30 MHz,
 *  −73 dBm below. 6 dB per S-unit. */
export function tefDbm(levelDbf: number): number { return levelDbf - 10.875 - 10 * Math.log10(75) - 90; }
export function tefSDbOverS9(levelDbf: number, fm: boolean): number { return tefDbm(levelDbf) - (fm ? -93 : -73); }

export function parseTefCaps(caps: unknown): TefCaps | null {
  const c = caps as Record<string, unknown> | null;
  if (!c || c.driver !== 'tef') return null;
  const nums = (x: unknown) => (Array.isArray(x) ? x.map(Number).filter((n) => Number.isFinite(n)) : []);
  return {
    ranges: Array.isArray(c.ranges) ? (c.ranges as unknown[]).map((r) => [Number((r as number[])[0]), Number((r as number[])[1])] as [number, number]) : [],
    fmBw: nums(c.fmBw), amBw: nums(c.amBw),
    linkUp: c.linkUp === true, linkWhy: String(c.linkWhy ?? ''), audio: String(c.audio ?? ''), audioProblem: String(c.audioProblem ?? ''),
  };
}
export function parseTefStatus(m: Record<string, unknown>): TefStatus {
  const n = (k: string, d = 0) => (Number.isFinite(Number(m[k])) ? Number(m[k]) : d);
  return {
    freq: n('freq'), fm: m.fm === true, level: n('level', -99), stereo: m.stereo === true, mono: m.mono === true,
    wam: n('wam', -1), usn: n('usn', -1), carrier: typeof m.carrier === 'boolean' ? m.carrier : null, bwKhz: n('bwKhz', -1), bw: n('bw'), eq: m.eq === true, ims: m.ims === true,
    deemph: n('deemph', 50), agc: n('agc'), antenna: n('antenna'), link: m.link === true, pi: n('pi', -1), piDoubt: n('piDoubt', -1),
    groups: n('groups'), groupsBad: n('groupsBad'), linkWhy: String(m.linkWhy ?? ''), audioProblem: String(m.audioProblem ?? ''),
    nrSnr: n('nrSnr', NaN),
  };
}
export function parseTefRds(m: Record<string, unknown>): TefRds {
  const n = (k: string, d = -1) => (Number.isFinite(Number(m[k])) ? Number(m[k]) : d);
  return {
    ps: String(m.ps ?? ''), rt: String(m.rt ?? ''), pi: n('pi'), ecc: n('ecc', 0), pty: n('pty'), ptyn: String(m.ptyn ?? ''),
    tp: n('tp'), ta: n('ta'), ms: n('ms'), di: n('di'), ctMin: n('ctMin'), ctOff: n('ctOff', 0),
    rtpTitle: String(m.rtpTitle ?? ''), rtpArtist: String(m.rtpArtist ?? ''), longPs: String(m.longPs ?? ''),
    afList: Array.isArray(m.afList) ? (m.afList as unknown[]).map(Number).filter((x) => x > 0) : [], ber: n('ber'),
  };
}


// ── state ───────────────────────────────────────────────────────────────────────────────────
let host: TefHost | null = null;
let tefLogoWant = '';   // the logo URL last asked for (the <img>'s own src is the resolved form)
let caps: TefCaps | null = null;
let st: TefStatus | null = null;
let rds: TefRds | null = null;
let root: HTMLElement | null = null;
let dial: HTMLCanvasElement | null = null;
let sa: HTMLCanvasElement | null = null;
let view: { lo: number; hi: number } | null = null;
let viewBand = '';
let raf = 0;
let pendingTuneHz = 0, pendingTuneAt = 0;

export function tefActive(): boolean { return !!caps; }
export function tefStatusNow(): TefStatus | null { return st; }

function ink(): string {
  const v = getComputedStyle(document.body).getPropertyValue('--freq').trim();
  return v || '#ffb833';
}
/** ★★ The meters wear the listener's PALETTE (MENU › DISPLAY › palette): a segment's colour is the palette at its height,
 *  from 30 % up (the bottom of most palettes is near-black — a segment there would never read as lit). Unlit = the same
 *  colour as a dim ghost, as on a VFD. Falls back to the display colour. */
function segColour(frac: number, on: boolean): string {
  const lut = host?.lut();
  let r: number, g: number, b: number;
  if (lut && lut.length >= 1024) {
    const i = Math.max(0, Math.min(255, Math.round((0.3 + 0.7 * frac) * 255))) * 4;
    r = lut[i]; g = lut[i + 1]; b = lut[i + 2];
  } else [r, g, b] = inkRgb();
  return on ? `rgb(${r},${g},${b})` : `rgba(${r},${g},${b},0.11)`;
}
/** ★★ The PEAK-HOLD CAPS' colour (Stuart 12-06): the chosen palette's TOP colour (white on Sonar Green, its hottest
 *  colour on the others) — the analyser's caps and the L / R meters' alike. */
function capColour(): string {
  const lut = host?.lut();
  if (lut && lut.length >= 1024) return `rgb(${lut[1020]},${lut[1021]},${lut[1022]})`;
  const [r, g, b] = inkRgb();
  return `rgb(${r},${g},${b})`;
}
function cssHex(c: string): string | null {
  const m = /rgba?\(([^)]+)\)/.exec(c);
  if (!m) return null;
  const p = m[1].split(',').map((x) => Math.round(parseFloat(x)) || 0);
  return '#' + p.slice(0, 3).map((v) => Math.max(0, Math.min(255, v)).toString(16).padStart(2, '0')).join('');
}
function hexRgb(c: string | null): [number, number, number] | null {
  const m = c ? /^#([0-9a-f]{6})$/i.exec(c) : null;
  if (!m) return null;
  const x = parseInt(m[1], 16);
  return [(x >> 16) & 255, (x >> 8) & 255, x & 255];
}
/** A dial colour changed in the menu. */
export function tefRedraw() { if (caps) drawDial(); }
/** MENU › DISPLAY's two dial colour rows: shown on a TEF only; an unset one shows the ink it is drawn in. */
function syncColourRows(on: boolean) {
  for (const r of Array.from(document.querySelectorAll('.tefOnlyRow')) as HTMLElement[]) r.hidden = !on;
  if (!on) return;
  const [r, g, b] = inkRgb();
  const hex = '#' + [r, g, b].map((v) => Math.round(v).toString(16).padStart(2, '0')).join('');
  for (const id of ['tefDialColor', 'tefStnColor']) {
    const e = document.getElementById(id) as HTMLInputElement | null;
    if (e && e.dataset.unset) e.value = hex;
  }
  // ★ 12-08 the bars' unset row shows their default, not the ink — they are a layer of their own
  const bc = document.getElementById('tefBarColor') as HTMLInputElement | null;
  if (bc && bc.dataset.unset) bc.value = TEF_BAR_DEFAULT;
  // ★ the text colours' unset rows show what the name / radiotext are drawn in now
  for (const [id, cls] of [['tefPsColor', '.tefRds .ps .v'], ['tefNpColor', '.tefRds .np .v'], ['tefRtColor', '.tefRds .v']] as const) {
    const e = document.getElementById(id) as HTMLInputElement | null;
    const t = root?.querySelector(cls) as HTMLElement | null;
    if (e && e.dataset.unset && t) { const h = hexRgb(cssHex(getComputedStyle(t).color)); if (h) e.value = '#' + h.map((v) => v.toString(16).padStart(2, '0')).join(''); }
  }
}
function inkRgb(): [number, number, number] {
  const c = ink();
  const m = /^#([0-9a-f]{6})$/i.exec(c);
  if (m) { const x = parseInt(m[1], 16); return [(x >> 16) & 255, (x >> 8) & 255, x & 255]; }
  const r = /rgba?\(([^)]+)\)/.exec(c);
  if (r) { const p = r[1].split(',').map((s) => parseFloat(s)); return [p[0] || 255, p[1] || 184, p[2] || 51]; }
  return [255, 184, 51];
}

// ── bands and the dial's window ─────────────────────────────────────────────────────────────
interface Band { id: string; lo: number; hi: number; step: number; fm: boolean }
const BANDS: Band[] = [
  { id: 'LW', lo: 144e3, hi: 288e3, step: 9e3, fm: false },
  { id: 'MW', lo: 522e3, hi: 1710e3, step: 9e3, fm: false },
  { id: 'SW', lo: 1.7e6, hi: 27e6, step: 5e3, fm: false },
  { id: 'OIRT', lo: 64e6, hi: 87.5e6, step: 10e3, fm: true },
  { id: 'FM', lo: 87.5e6, hi: 108e6, step: 100e3, fm: true },
];
function bandOf(hz: number): Band {
  if (hz >= 87.5e6) return BANDS[4];
  if (hz >= 64e6) return BANDS[3];
  if (hz >= 1.7e6) return BANDS[2];
  if (hz >= 514e3) return BANDS[1];
  return BANDS[0];
}
function stepFor(hz: number, span: number): number {
  const b = bandOf(hz);
  if (b.fm) return span <= 3e6 ? 10e3 : b.step;
  return b.step;
}
function defaultView(hz: number): { lo: number; hi: number } {
  const b = bandOf(hz);
  if (b.id === 'SW') { const half = 250e3; return { lo: Math.max(b.lo, hz - half), hi: Math.min(b.hi, hz + half) }; }
  return { lo: b.lo, hi: b.hi };
}
function ensureView() {
  if (!st || !st.freq) return;
  const b = bandOf(st.freq);
  if (!view || viewBand !== b.id) { view = defaultView(st.freq); viewBand = b.id; return; }
  // ★ The needle never leaves the window: a tune past its edge pans it.
  const span = view.hi - view.lo;
  if (st.freq < view.lo || st.freq > view.hi) {
    let lo = st.freq - span / 2;
    lo = Math.max(b.lo, Math.min(b.hi - span, lo));
    view = { lo, hi: lo + span };
  }
}
function zoom(factor: number, atHz?: number) {
  if (!st || !view) return;
  const b = bandOf(st.freq);
  const minSpan = b.fm ? 1e6 : b.id === 'SW' ? 50e3 : 45e3;
  const span = Math.max(minSpan, Math.min(b.hi - b.lo, (view.hi - view.lo) * factor));
  const c = atHz ?? st.freq;
  const f = (c - view.lo) / (view.hi - view.lo);
  let lo = c - f * span;
  lo = Math.max(b.lo, Math.min(b.hi - span, lo));
  view = { lo, hi: lo + span };
  drawDial();
}

// ── station names on the dial ───────────────────────────────────────────────────────────────
/* ★★ THE RECEIVER'S OWN BOOKMARKS — the stations its RDS learning filed (the server's bmLearn: the same store, votes and
 *  expiry as every other radio), plus the owner's and this browser's FM bookmarks; and the station on air now, from its
 *  live PS, so a new one is named before the list is next fetched. */
/** ★ The channel a frequency names: 10 kHz on FM (the raster), 1 kHz on AM (9 and 10 kHz rasters both fit). */
function chanKey(hz: number): number { return hz >= 30e6 ? Math.round(hz / 1e4) * 1e4 : Math.round(hz / 1e3) * 1e3; }
type Src = 'user' | 'server' | 'rds' | 'eibi';
function stationsInView(lo: number, hi: number): Array<{ hz: number; name: string; prio: number; tag?: string; src?: Src }> {
  /* ★★ 12-08 one name per channel — EXCEPT co-channel stations the DX Log tells apart (tefDialList: each its own line):
   *  those all stay, and the dial stacks them as a block. */
  const out = new Map<number, Array<{ name: string; prio: number; tag?: string; src?: Src }>>();
  for (const s of host?.knownStations() ?? []) {
    if (!(s.hz >= lo && s.hz <= hi && s.name)) continue;
    const k = chanKey(s.hz), p = s.prio ?? 1, had = out.get(k);
    if (!had) out.set(k, [{ name: s.name, prio: p, tag: s.tag, src: s.src }]);
    else if (s.tag && had.some((h) => h.tag) && !had.some((h) => h.name === s.name)) had.push({ name: s.name, prio: p, tag: s.tag, src: s.src });   // co-channel
    else if (p < had[0].prio) had[0] = { name: s.name, prio: p, tag: s.tag ?? had[0].tag, src: s.src };   // ★ a bookmark wins over EiBi
    else if (s.tag && !had[0].tag) had[0].tag = s.tag;
  }
  // ★ the station on air now names its channel from its live PS — unless the channel is a co-channel block, where it is
  //   one of the lines already or joins them
  if (st && st.fm && rds && rds.ps.trim()) {
    const k = chanKey(st.freq), ps = rds.ps.trim(), had = out.get(k);
    if (!had || had.length < 2) out.set(k, [{ name: ps, prio: 0, tag: had?.[0]?.tag, src: 'rds' }]);
    else if (!had.some((h) => h.name.trim() === ps)) had.push({ name: ps, prio: 0, src: 'rds' });
  }
  return [...out].flatMap(([hz, v]) => v.map((e) => ({ hz, ...e }))).sort((a, b) => a.hz - b.hz);
}

// ── DOM ─────────────────────────────────────────────────────────────────────────────────────
function el<K extends keyof HTMLElementTagNameMap>(tag: K, cls?: string, text?: string): HTMLElementTagNameMap[K] {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text != null) e.textContent = text;
  return e;
}
/* ★★ 12-08 (Stuart): the view's name / chips / radiotext rows are never shown — the VTS (always on in the TEF screen,
 *  main.ts) carries name, RT, RDS / TP / TA, the deck FM / ST / S-meter. */
// ★ 12-09 the stylesheet's notes live HERE, not in the string (a CSS comment ships to every visitor — 0.7 KB gz):
//   #tefView > * — ★ a scrolling column: its blocks keep their height, never squeezed under the deck
//   (next rule) — ★★ A TEF: what only the IQ path powers is HIDDEN, not greyed (AGENTS.md) — the Icom's list (index.html body.icom), plus our FM weak-signal NR and FM noise blanker (IQ-side; the BROADCAST FM block itself — the Icom's .icomHide.fmBand — STAYS: iMS / cEQ / AUTO BW / de-emphasis / stereo drive the TEF), the noise blanker (an IQ blanker), VFO A/B (one receiver, one frequency), the waterfall settings and the spectrum / waterfall split, the binaural rows (TUNING leans by the offset from a spectrum peak; AM and I/Q are made from IQ) and our AUTO BW style (the TEF's own filter is its bandwidth, in the mode menu). MENU keeps the PALETTE (it colours the meters), the NEEDLE COLOUR and the dial's two colours.
//   #tefView .tefRds .ps .v — ★ 12-08 one line, sized to the font: the name rendering in never grows it
//   #tefView .tefRdsSec — ★★★ b104 (Stuart 12-13: "dial shrank … even though there is loads of room") the block no longer RESERVES a
//     fixed height (it ended in an empty band while the dial said "11 more names — zoom in"): the dial takes its room first
//     (tefDialLazy dialFit counts this block at its 180 px floor), then THIS block takes what is left (flex-grow 1000 — Stuart 12-13 "shrink it
//     please as the RDS block needs scrolling"): the analyser stays at its 150 px floor beside it, and grows only when the block is docked; its height still
//     follows the WINDOW only (flex-basis 0), never the rows or art in it — it scrolls inside, the logo / art shrink to fit
//   (next rule) — ★ 12-08 (Stuart): the logo fills the reserved column until a programme image arrives, then shrinks to make room for it
//   #tefView .tefLogo — ★ 12-08 no panel of its own, and a logo's own black ground melts into the RDS box (lighten: only pixels darker than it change) — Stuart
const STYLE = `
#tefView{position:absolute;inset:0;z-index:5;display:flex;flex-direction:column;gap:10px;overflow-y:auto;overflow-x:hidden;
  padding:10px 12px 10px;background:var(--bg,#080601);color:var(--btn-text);}
#tefView > *{flex-shrink:0}
body.tef #wf, body.tef #bands, body.tef #scale, body.tef #ptrFreq { visibility:hidden; }

body.tef .icomHide:not(.fmBand), body.tef #wspBtn, body.tef #nbBtn, body.tef #rowRate, body.tef #rateLocked, body.tef #rowGain, body.tef #rowAgc, body.tef #rowTunerBw,
body.tef .rtlOnly, body.tef .rtlRspOnly, body.tef #rspCtls, body.tef #ahfCtls, body.tef #hrfCtls, body.tef #usrpCtls,
body.tef #aspCtls, body.tef #nbxRow, body.tef #nfmVoiceRow, body.tef #iqRow, body.tef #iqNote, body.tef #mSqlLine,
body.tef #mModeMenu .mBwSep:not(.tefBwSep), body.tef #mModeMenu .bwRow, body.tef #mAbKey, body.tef #freqAbRow, body.tef .tefWfHide,
body.tef .mrow:has(#specRatio, #vfoGlow, #vfoFrost, #ppm, #biasT, #agc, #dsSeg),
body.tef #afcRow, body.tef #dsNote, body.tef #dsAutoNote, body.tef.tefAm .fmBand,
body.tef #binTuneRow, body.tef #binAmRow, body.tef #binIqRow, body.tef #autoStyleRow,
body.tef #decodersPanel > h2, body.tef #decBandTabs, body.tef #decGroups, body.tef #wholeRadioSec, body.tef #spotsSection { display:none !important; }
#tefView .tefRds .ps .v{color:var(--tef-ps,var(--tef-rt,var(--btn-text)));font:700 clamp(22px,2.6vw,32px)/1.2 var(--mono,ui-monospace,monospace);letter-spacing:.06em;white-space:pre;display:block;height:1.2em;overflow:hidden}
#tefView .tefRdsSec{display:flex;gap:14px;align-items:flex-start;flex:1000 1 0;min-height:180px;overflow:hidden}
#tefView .tefLogo[hidden]{display:block;visibility:hidden}

#tefView .tefRdsSec:has(.tefProg:not([hidden])) .tefLogo{height:clamp(90px,9vw,150px)}
#tefView .tefRdsSec .tefRds{flex:1;align-self:stretch;overflow-y:auto;min-height:0;align-content:start}
#tefView .tefLogo{height:calc(clamp(90px,9vw,150px) + clamp(135px,15vw,240px) + 8px);transition:height .4s ease;width:clamp(180px,20vw,320px);max-height:calc(100% - 8px);flex:none;object-fit:contain;margin-top:8px;border-radius:6px;mix-blend-mode:lighten}
#tefView .tefAf{background:none;border:1px solid currentColor;opacity:.85;color:inherit;font:inherit;padding:1px 6px;margin:0 6px 4px 0;border-radius:4px;cursor:pointer}#tefView .tefAf:hover{opacity:1}
#tefView canvas.tefDial{width:100%;height:clamp(240px,36vh,380px);display:block;border-radius:8px;cursor:pointer;touch-action:none;
  background:linear-gradient(#0b0a07,#050403);box-shadow:inset 0 0 0 1px var(--bar-border)}
#tefView canvas.tefSa{width:100%;flex:1 1 0px;height:auto;min-height:150px;max-height:340px;display:block;border-radius:8px;background:#030302;
  box-shadow:inset 0 0 0 1px var(--bar-border)}
#tefView .tefRds{display:grid;grid-template-columns:repeat(auto-fill,minmax(200px,1fr));gap:6px 14px;
  font:13px ui-monospace,monospace;border-top:1px solid var(--bar-border);padding-top:8px}
#tefView .tefRds .k{color:var(--text-dim);font-size:11px;display:block}
#tefView .tefRds .v{color:var(--tef-rt,var(--btn-text));word-break:break-word}
#tefView .tefRds .wide{grid-column:1/-1}
#tefView .tefRds .np .v{color:var(--tef-np,var(--tef-rt,var(--btn-text)))}
#tefView .tefWhy{color:#f0b060;font:13px ui-monospace,monospace}
`;

function btn(label: string, on: () => void, title?: string): HTMLButtonElement {
  const b = el('button', '', label);
  b.type = 'button';
  if (title) b.title = title;
  b.onclick = on;
  return b;
}

let ui: {
  logo: HTMLImageElement; why: HTMLElement;
  rdsGrid: HTMLElement; rdsSec: HTMLElement;
} | null = null;

function build(parent: HTMLElement) {
  if (!document.getElementById('tefStyle')) {
    const s = el('style'); s.id = 'tefStyle'; s.textContent = STYLE; document.head.appendChild(s);
  }
  root = el('div'); root.id = 'tefView';
  const logo = el('img', 'tefLogo'); logo.alt = ''; logo.hidden = true;
  // ★★ b103 (Stuart 12-07: "logo only in the VTS"): shown once it has DECODED, hidden on a failure — the VTS's rule
  logo.onload = () => { logo.hidden = false; };
  logo.onerror = () => { logo.hidden = true; };
  dial = el('canvas', 'tefDial');
  sa = el('canvas', 'tefSa');
  const why = el('div', 'tefWhy');
  const rdsGrid = el('div', 'tefRds');
  const rdsSec = el('div', 'tefRdsSec');
  rdsSec.append(rdsGrid, logo);
  root.append(dial, sa, why, rdsSec);
  parent.appendChild(root);
  ui = { logo, why, rdsGrid, rdsSec };
  tefLogoWant = '';   // a new <img>: the next paint loads it
  wireDial(dial);
  window.addEventListener('resize', layout);
  mqShort?.addEventListener?.('change', placeRds);
  placeRds();
  document.addEventListener('visibilitychange', () => { if (!document.hidden) startLoop(); });
}

/** ★★ THE VIEW ENDS ABOVE THE DECK. The VTS pill and the control deck float over the waterfall's area; a waterfall can
 *  run under them, text cannot — on a phone the RDS block showed through both. So the scrolling view's bottom edge is the
 *  top of whichever of the two is higher (measured, as both change height with the window and the VTS comes and goes). */
let deckRo: ResizeObserver | null = null;
function fitAboveDeck() {
  if (!root) return;
  const wrap = root.parentElement;
  if (!wrap) return;
  const wr = wrap.getBoundingClientRect();
  let top = wr.bottom;
  for (const id of ['vts', 'mcard']) {
    const e = document.getElementById(id);
    if (!e || e.hidden) continue;
    const r = e.getBoundingClientRect();
    if (r.height > 0 && r.width > 0 && getComputedStyle(e).display !== 'none' && getComputedStyle(e).visibility !== 'hidden') top = Math.min(top, r.top);
  }

  root.style.bottom = `${Math.max(0, Math.round(wr.bottom - top + 6))}px`;
  // ★★ 12-08 up into the waterfall's band strip + scale rows (hidden on a TEF, 42 px — Stuart: "gap at the top can move up")
  root.style.top = `${Math.round((wrap.parentElement?.getBoundingClientRect().top ?? wr.top) - wr.top)}px`;
  if (!deckRo && typeof ResizeObserver !== 'undefined') {
    deckRo = new ResizeObserver(() => fitAboveDeck());
    for (const id of ['vts', 'mcard']) { const e = document.getElementById(id); if (e) deckRo.observe(e); }
    if (wrap) deckRo.observe(wrap);   // ★ 12-08 and the view's own frame (a resize that moves the deck without resizing it)
  }
}
/** ★ The analyser needs a desktop-sized WINDOW (width and height) — dropped where there is no room. ★★ 12-08 KEPT OFF PHONES
 *  on purpose (Stuart: with it, a phone has to scroll to reach the advanced RDS). Where it shows it FLEXES into the space
 *  the rest leaves, so a desktop window holds it all on one page. */
/* ★★ 12-10 (Stuart) A SHORT, WIDE WINDOW — a phone on its side, or a desktop browser made tiny: the details panel no longer
 *  sits under the dial (you could not scroll down to it: every touch landed on the dial and RETUNED). The dial keeps centre
 *  stage, and the RDS block lives in a side card — the edge dock the server-health pill and the map's chips use, its tab
 *  wearing the RDS mark. Open, it slides over the dial; › or a flick tucks it back to the tab. Tucked by default.
 *  The window decides, never the device: a taller window puts the block back under the dial. */
const mqShort = typeof matchMedia === 'function' ? matchMedia('(max-height:500px) and (min-aspect-ratio:4/3)') : null;
/* ★★ 12-10 (Stuart) and THE SERVER BOX: the health chips + the guaranteed time, which sat over the dial's top right (or
 *  under the view, unseen) — a SERVER row in normal flow right after the RDS block (desktop, phone portrait; 12-12 it had
 *  sat over the block's PI cell); b104 the last row INSIDE the RDS block, and the RDS card is on the RIGHT edge (as the app). Both in the TEF-only chunk lazy/tefRdsDock.ts. */
const tefDock = lazyModule(() => import('./lazy/tefRdsDock'), "the TEF screen's cards");
function placeRds() {
  if (root && ui) tefDock.need(placeRds)?.place(root, ui.rdsSec, !!mqShort?.matches);
}

function layout() {
  fitAboveDeck();
  // ★ 12-08 (Stuart: maximised the window, then "the whole layout shifted" on the next tune) — the deck settles into its new
  //   place AFTER the resize event, so the first measure was stale until a VTS change re-ran it: measure again once it has
  requestAnimationFrame(fitAboveDeck); setTimeout(fitAboveDeck, 350);
  if (!sa) return;
  const roomy = window.innerWidth >= 820 && window.innerHeight >= 640;
  sa.style.display = roomy ? '' : 'none';
  drawDial();
}

// ── controls ────────────────────────────────────────────────────────────────────────────────
/** ★★ THE RECEIVER'S SETTINGS, in MENU › SDR HARDWARE (#tefCtls) — the menu's own rows and keys, like every radio's
 *  hardware. Only what XDR sets and the receiver echoed (verified on the Beast's DP-666, 2026-12-06; the bandwidth W — AUTO
 *  = W0, FM only — is in the MODE MENU, tefBwRow): iMS / cEQ G, stereo / forced mono B, de-emphasis D, RF AGC A (the owner's). No antenna key: Z echoes, but nothing
 *  showed a second input on this receiver (AGENTS.md: no dead controls). The FM / AM band is the dial (free under the
 *  shared-dial contract); the rest are the owner's on a shared receiver (hwinfo ownerOnly tefHw → greyed, with the tip). */
let ctlKey = '';
function renderControls() {
  const c = document.getElementById('tefCtls');
  if (!c || !st || !caps || !host) return;
  const h = host;
  const locked = h.locked(), agcLocked = h.agcLocked();
  /* ★★★ REBUILT ONLY WHEN WHAT IT SHOWS CHANGES, AND NEVER UNDER AN OPEN CONTROL (Stuart 12-06: the dropdowns "close
   *  immediately" — the panel was rebuilt on every status line, several a second, and a rebuilt <select> drops its
   *  list). The key is the drawn state; the AUTO filter's moving width is not in it (that is the deck's BW readout). */
  const key = [st.fm, st.ims, st.eq, st.mono, st.deemph, st.agc, locked, agcLocked].join('|');
  if (key === ctlKey && c.childElementCount) return;
  if (c.contains(document.activeElement) && document.activeElement?.tagName === 'SELECT') return;   // the next status redraws it
  ctlKey = key;
  const tip = locked ? h.lockTip() : '';
  c.hidden = false;
  c.textContent = '';
  const row = (label: string, ...kids: HTMLElement[]) => {
    const r = el('div', 'mrow');
    const l = el('label', '', label);
    const seg = el('div', 'seg');
    seg.style.flexWrap = 'wrap';
    seg.append(...kids);
    r.append(l, seg);
    c.append(r);
  };
  const key2 = (label: string, on: boolean, f: () => void, title: string, owner = true) => {
    const b = btn(label, f, owner && locked ? tip : title);
    b.className = 'btn' + (on ? ' on' : '');
    if (owner && locked) { b.disabled = true; b.classList.add('ownerLocked'); }
    return b;
  };
  row('BAND',
    key2('FM', st.fm, () => h.control({ band: 'fm' }), 'FM broadcast, 64–108 MHz — the receiver goes to its last FM frequency', false),
    key2('AM', !st.fm, () => h.control({ band: 'am' }), 'AM: LW, MW and SW to 27 MHz — the receiver goes to its last AM frequency', false));
  // ★ The IF BANDWIDTH is the receiver's PASSBAND: read on the deck (BW … kHz, AUTO), chosen in the mode menu — not here.
  if (st.fm) {
    row('MULTIPATH (iMS)', key2(st.ims ? 'ON' : 'OFF', st.ims, () => h.control({ ims: !st!.ims }), 'iMS — the tuner\'s multipath suppression'));
    row('CHANNEL EQ (cEQ)', key2(st.eq ? 'ON' : 'OFF', st.eq, () => h.control({ eq: !st!.eq }), 'cEQ — the tuner\'s channel equaliser'));
    row('STEREO', key2('STEREO', !st.mono, () => h.control({ mono: false }), 'Stereo where the station sends it'),
                  key2('MONO', st.mono, () => h.control({ mono: true }), 'Forced mono — quieter on a weak station'));
    row('DE-EMPHASIS', ...[50, 75, 0].map((us) => key2(us ? `${us} µs` : 'OFF', st!.deemph === us, () => h.control({ deemph: us }),
      us === 50 ? 'Europe, Asia, Africa, Oceania' : us === 75 ? 'The Americas and South Korea' : 'Off — for measuring')));
  }
  // ★★ RF AGC: THE OWNER'S (a front-end setting, like an SDR's gain — Stuart 12-06). A listener reads it; the signed-in
  //    admin sets it (kept in the radio's config, sent again whenever the receiver reconnects).
  const agcLab = st.fm ? ['92', '90', '87', '84'] : ['102', '99', '96', '94'];
  if (agcLocked) {
    const v = el('span', 'btn on', `${agcLab[Math.max(0, Math.min(3, st.agc))]} dBµV`);
    v.title = 'The tuner\'s RF AGC threshold — the server owner\'s setting';
    v.classList.add('ownerLocked');
    row('RF AGC', v);
  } else {
    const agcSel = el('select');
    agcSel.className = 'btn';
    agcLab.forEach((l, i) => { const o = el('option', '', `${l} dBµV`); o.value = String(i); agcSel.append(o); });
    agcSel.value = String(st.agc);
    agcSel.title = 'The tuner\'s RF AGC threshold — lower holds strong neighbours off. Saved for this receiver.';
    agcSel.onchange = () => h.control({ agc: Number(agcSel.value) });
    agcSel.onblur = () => { ctlKey = ''; };
    row('RF AGC', agcSel);
  }
}
/** ★★ THE TEF's BANDWIDTH, IN THE MODE MENU (main.ts modeExtra) — where every other radio's width lives: AUTO (FM; the
 *  same state as the FM menu's AUTO BW key) and the receiver's own filters (16 on FM, 3 / 4 / 6 / 8 kHz on AM). Lit by
 *  the receiver's report, never by the tap. A listener's control on the shared dial (ask to tune; the owner's tune lock). */
export function tefBwRow(): HTMLElement | null {
  if (!caps || !st || !host) return null;
  const h = host;
  const locked = h.locked();
  const wrap = el('div');
  const sep = el('div', 'mBwSep tefBwSep', 'BANDWIDTH');
  wrap.append(sep);
  const g = el('div', 'mModeGrid');
  g.id = 'mTefBw';
  const list = st.fm ? caps.fmBw : caps.amBw;
  const cur = curBw(list);
  const opt = (label: string, w: number, title: string) => {
    const b = el('button', 'mModeOpt' + (cur === w ? ' on' : ''), label);
    b.dataset.w = String(w);
    b.title = locked ? h.lockTip() : title;
    b.disabled = locked;
    b.onclick = () => h.control({ bw: w });
    g.append(b);
  };
  if (st.fm) opt('AUTO', 0, 'AUTO — the tuner chooses its width station by station (the FM menu\'s AUTO BW)');
  for (const w of list) opt(`${w / 1000}`, w, `${w / 1000} kHz filter`);
  wrap.append(g);
  return wrap;
}
function curBw(list: number[]): number {
  if (!st) return -1;
  return st.fm ? st.bw : (list.includes(st.bw) ? st.bw : (list.find((w) => Math.abs(w / 1000 - st!.bwKhz) < 0.6) ?? -1));
}
/** An open mode menu's BANDWIDTH keys follow the receiver's answer (the tap only asks). */
function relightBwRow() {
  const g = document.getElementById('mTefBw');
  if (!g || !caps || !st) return;
  const cur = curBw(st.fm ? caps.fmBw : caps.amBw);
  for (const b of Array.from(g.children) as HTMLElement[]) b.classList.toggle('on', Number(b.dataset.w) === cur);
}
/** The receiver's IF width for the deck's frequency box (#mAmSync, where an SDR's "SYNC +4.7 Hz" sits): "BW 236k AUTO". */
export function tefBwText(): string {
  if (!st || !(st.bwKhz > 0)) return '';
  // ★ 12-08 (Stuart: "wobbling like mad" under AUTO, 56k ↔ 236k): always three digits wide — a FIGURE SPACE is one tabular digit
  return `BW ${String(st.bwKhz).padStart(3, '\u2007')}k${st.fm && st.bw === 0 ? ' AUTO' : ''}`;
}
function paintBwRead() {
  const el = document.getElementById('mAmSync');
  if (!el) return;
  const t = tefBwText();
  if (el.textContent !== t) { el.textContent = t; el.title = t ? 'The receiver\'s IF bandwidth — choose it in the mode menu' : ''; }
  if (el.hidden !== !t) { el.hidden = !t; syncReads(); }
}
/** The owner-only list or the admin sign-in changed (main.ts applyOwnerLocks). ★ The page's own FM keys (iMS, cEQ, AUTO
 *  BW, de-emphasis, stereo) DRIVE THE RECEIVER on a TEF (local_sdr_shim.cpp tefControl), so the owner's lock greys them
 *  too — the same state as SDR HARDWARE's, both painted from the receiver's report. */
export function tefLocksChanged() {
  if (!caps || !host) return;
  ctlKey = '';
  renderControls();
  const locked = host.locked(), tip = host.lockTip();
  const keys = ['imsBtn', 'ceqBtn', 'autoBwBtn', 'bwAuto', 'stereoBtn'].map((id) => document.getElementById(id))
    .concat([...document.querySelectorAll('#deemphSeg button')] as HTMLElement[]);
  for (const e of keys) {
    if (!e) continue;
    const b = e as HTMLButtonElement;
    if (locked) { b.disabled = true; b.classList.add('ownerLocked'); b.dataset.tefTitle ??= b.title; b.title = tip; }
    else if (b.classList.contains('ownerLocked') && b.dataset.tefTitle != null) {
      b.disabled = false; b.classList.remove('ownerLocked'); b.title = b.dataset.tefTitle; delete b.dataset.tefTitle;
    }
  }
}

function fmtFreq(hz: number): { v: string; u: string } {
  if (hz >= 30e6) return { v: (hz / 1e6).toFixed(hz % 1e5 ? 2 : 1), u: 'MHz' };
  return { v: String(Math.round(hz / 1e3)), u: 'kHz' };
}
function piHex(pi: number) { return pi >= 0 ? pi.toString(16).toUpperCase().padStart(4, '0') : '—'; }
function sText(db: number): string {
  if (!Number.isFinite(db)) return 'S—';
  if (db >= 1) return `S9+${Math.round(db)}`;
  return `S${Math.max(0, Math.min(9, Math.round(9 + db / 6)))}`;
}

function renderReadout() {
  if (!ui || !st) return;
  // ★ 12-08 the name / chips / radiotext rows are gone from the TEF screen (the VTS and the deck carry them)
  const why = !st.link ? (st.linkWhy || 'The TEF receiver is not answering') : st.audioProblem ? 'Audio: ' + st.audioProblem : '';
  ui.why.textContent = why;
  ui.why.hidden = !why;
  // ★★ 12-08 only while the TUNED station sends a PI (Stuart: "station logo stuck when I tuned from an RDS station to a
  //    faint non-RDS station" — the page's logo outlived the station; the TEF's PI goes to -1 on a retune)
  // ★★★ 12-09 (Stuart: "still got the random logo on weak stations" — BBC R1's on 106.5 at PI 6186 ??, BLER 100 %): a SURE PI
  //     only (no '?'), and the logo must be THAT PI's — the page's logo belongs to the PI it was found for (logoUrl(pi))
  const url = st.fm && st.pi >= 0 && st.piDoubt <= 0 && host ? host.logoUrl(st.pi) : '';
  if (url !== tefLogoWant) {   // ★★ a change only: '' clears the image, so the same station again loads (and shows) it again
    tefLogoWant = url;
    ui.logo.hidden = true;
    if (url) ui.logo.src = url; else ui.logo.removeAttribute('src');
  }
}

// ★★ 12-09 the phone's RDS ticker lives in its own chunk (lazy/tefMarquee.ts) — fetched only on a phone-width screen
const mqPhone = typeof matchMedia === 'function' ? matchMedia('(max-width:640px)') : null;
const tefMq = lazyModule(() => import('./lazy/tefMarquee'), 'the RDS ticker');
const scrollLong = (g: HTMLElement) => { if (mqPhone?.matches) tefMq.need(renderRds)?.scrollLong(g, el); };

/* ★★ 12-10 (Stuart, phone video): the details panel SNAPPED BACK TO THE TOP a second after you scrolled it to PI / PTY / ECC.
 *  Every RDS update empties the grid and rebuilds it, and the phone ticker (scrollLong) measures the half-built grid — a
 *  layout with only the PS / RT rows, so the browser clamps the panel's scroll to 0. Keep the reader where they were. */
function renderRds() {
  if (!ui) return;
  const g = ui.rdsGrid, top = g.scrollTop;
  renderRdsRows();
  g.scrollTop = top;
}

function renderRdsRows() {
  if (!ui || !st) return;
  const g = ui.rdsGrid;
  // ★★★ b104 the SERVER row lives in this grid now (lazy/tefRdsDock) — kept across the rebuild, put back as the last row
  const srv = g.querySelector<HTMLElement>(':scope>.tefSrv');
  g.textContent = '';
  const add = (k: string, v: string, wide = false) => {
    const d = el('div', wide ? 'wide' : '');
    d.append(el('span', 'k', k), el('span', 'v', v || '—'));
    g.append(d);
  };
  const r = st.fm ? rds : null;
  // ★★ 12-08 (Stuart): the STATION NAME and its RADIOTEXT together at the top, the name bigger and bolder — a radio's display;
  //    the technical rows follow. Long PS / RT+ sit with them (they are the same story, longer).
  if (st.fm) {
    // ★★ 12-12 (Stuart) the app's HEADER ROW first: RDS mark · flag · PI · TP TA AF · RDS SIGNAL, then ADVANCED RDS (lazy)
    const ph = !!mqPhone?.matches, hd = el('div', 'wide tefHd'), q = [st.freq, st.groups, st.groupsBad];
    g.append(hd);
    host?.rdsHead?.(hd, st.pi, st.pi >= 0 ? piHex(st.pi) + (st.piDoubt > 0 ? ' ' + '?'.repeat(st.piDoubt) : '') : '',
      r?.tp ?? -1, r?.ta ?? -1, !!r?.afList.length, ph ? null : q);
    add('PS', r?.ps ?? '', true); g.lastElementChild!.classList.add('ps');   // STATION NAME COLOUR
    // ★★ 12-08 (Stuart) the RDS QUALITY METER a TEF radio's display has — beside "PS" on a phone (lazy/tefDialLazy tefRdsMeter)
    if (ph) host?.rdsq?.(g.lastElementChild!.firstElementChild as HTMLElement, q[0], q[1], q[2]);
    // ★ 12-08 (Stuart) the now-playing rows take NOW PLAYING COLOUR; the technical rows keep DETAILS COLOUR
    const np = (k: string, v: string) => { add(k, v, true); g.lastElementChild!.classList.add('np'); };
    np('RADIOTEXT', r?.rt ?? '');
    if (r && (r.rtpTitle || r.rtpArtist)) np('RT+ · NOW PLAYING', `${r.rtpArtist}${r.rtpArtist && r.rtpTitle ? ' — ' : ''}${r.rtpTitle}`);
    if (r && r.longPs) np('LONG PS', r.longPs);
    scrollLong(g);
  }
  const dbm = tefDbm(st.level);
  // ★ 12-09 (Stuart: "the whole block wobbles" S9 → S9+13) each figure a FIXED slot, as wide as its widest, unbreakable — the
  //   line wraps at the same places whatever the reading (monospace: padding = width)
  const fx = (v: string, w: number) => v.padStart(w).replace(/ /g, '\u00a0');
  add('SIGNAL', levelKnown() ? `${fx(sText(tefSDbOverS9(st.level, st.fm)), 5)} · ${fx(dbm.toFixed(1), 6)} dBm · ${fx(st.level.toFixed(1), 5)} dBf · ${fx((st.level - 10.875).toFixed(1), 5)}\u00a0dBµV` : '\u2014');
  add(st.fm ? 'MULTIPATH · ULTRASONIC NOISE' : 'CO-CHANNEL · NOISE', st.wam >= 0 ? `${fx(String(st.wam), 3)}\u00a0% · ${fx(String(st.usn), 3)}\u00a0%` : '');
  // ★★ 12-08 (Stuart) each figure gets a little green / amber / red bar: they change too fast to read as numbers (lazy)
  if (st.wam >= 0) host?.pctBars?.(g.lastElementChild!.lastElementChild as HTMLElement, st.wam, st.usn);
  add('IF BANDWIDTH', st.bwKhz > 0 ? `${fx(String(st.bwKhz), 3)}\u00a0kHz${st.fm && st.bw === 0 ? ' (auto)' : ''}` : '');
  if (!st.fm) return;
  // ★★ 12-12 PI, TP and TA live in the header row now — not twice; M/S keeps its cell
  add('PTY', r && r.pty >= 0 ? `${r.pty} · ${host?.pty?.(r.pty) ?? ''}${r.ptyn ? ' · ' + r.ptyn : ''}` : '');
  add('M/S', r ? (r.ms === 1 ? 'Music' : r.ms === 0 ? 'Speech' : '') : '');
  add('ECC', r && r.ecc > 0 ? r.ecc.toString(16).toUpperCase().padStart(2, '0') : '');
  add('DI', r && r.di >= 0 ? [r.di & 1 ? 'stereo' : 'mono', r.di & 2 ? 'art. head' : '', r.di & 4 ? 'compressed' : '', r.di & 8 ? 'dynamic PTY' : ''].filter(Boolean).join(', ') : '');
  if (r && r.ctMin >= 0) {
    // ctMin = minutes since UTC midnight (vibedsp RdsDecoder::ctMinutes), offset in half-hours
    const hh = String(Math.floor(r.ctMin / 60)).padStart(2, '0'), mm = String(r.ctMin % 60).padStart(2, '0');
    add('CLOCK TIME (CT)', `${hh}:${mm} ${r.ctOff === 0 ? 'UTC' : `UTC${r.ctOff > 0 ? '+' : '−'}${Math.abs(r.ctOff) / 2}`}`);
  } else add('CLOCK TIME (CT)', st.groups ? 'waiting… (sent once a minute)' : '');
  add('BLER', st.groups ? `${fx(String(Math.round((100 * st.groupsBad) / st.groups)), 3)}\u00a0% of ${st.groups} groups` : '');
  // ★★ b103 (Stuart 12-07): each AF is a key — tap to tune to it
  if (r && r.afList.length) {
    const d = el('div', 'wide'), v = el('span', 'v');
    for (const k of r.afList) {
      const b = el('button', 'tefAf', (k / 1000).toFixed(1));
      b.title = `Tune to ${(k / 1000).toFixed(1)} MHz`;
      // ★ on PRESS: the panel is redrawn with each status (several a second), so the key under the pointer is often a new
      //   one by the time the button comes up and the click is lost (Stuart 12-07: "lots of clicking"). Keyboard = click.
      b.onpointerdown = (e) => { if (e.button === 0) { e.preventDefault(); host?.tune(k * 1000); } };
      b.onclick = (e) => { if (e.detail === 0) host?.tune(k * 1000); };
      v.append(b);
    }
    d.append(el('span', 'k', 'AF'), v);
    g.append(d);
  } else add('AF', '', true);
  if (srv) g.append(srv);
}

// ── the dial ────────────────────────────────────────────────────────────────────────────────
function niceTick(span: number, px: number): number {
  const want = span / Math.max(4, px / 90);
  const p = Math.pow(10, Math.floor(Math.log10(want)));
  for (const m of [1, 2, 5, 10]) if (p * m >= want) return p * m;
  return p * 10;
}
function drawDial() {
  if (!dial || !st || !view) return;
  ensureView();
  const dpr = window.devicePixelRatio || 1;
  const w = dial.clientWidth, h = dial.clientHeight;
  if (!w || !h) return;
  if (dial.width !== Math.round(w * dpr) || dial.height !== Math.round(h * dpr)) { dial.width = Math.round(w * dpr); dial.height = Math.round(h * dpr); }
  const g = dial.getContext('2d')!;
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, h);
  const [ir, ig, ib] = hexRgb(host?.dialColour() ?? null) ?? inkRgb();
  const INK = `rgb(${ir},${ig},${ib})`, DIM = `rgba(${ir},${ig},${ib},0.35)`;
  const [sr, sg, sb] = hexRgb(host?.stnColour() ?? null) ?? inkRgb();
  const { lo, hi } = view;
  const x = (f: number) => ((f - lo) / (hi - lo)) * w;
  /* ★★ 12-08 THE BAND SNAPSHOT IN ITS OWN STRIP UNDER THE DIAL (Stuart: "the under the dial look is a bit crowded so shift
   *  the dial up and make the spectrum a separate element below it"): the bottom 40 %, framed, on the dial's frequency axis
   *  so a bar stands straight under its station; the VFO runs down through both. No chart (AM, no DX Log) = the dial has
   *  the whole height. The tuned channel's bar is the LIVE level, smoothed (vibe_tef_band.h kEma). */
  const khz = Math.round(st.freq / 1e3);
  const nowMs = Date.now();
  // ★★ 12-08 a settled reading is KEPT on the chart when the dial moves on (tefBand.ts tefBandKeep — the server's 3 s rule)
  if (liveBar && liveBar.khz !== khz && nowMs - liveBar.since >= 3000) host?.bandKeep?.(liveBar.khz, liveBar.dbf);
  liveBar = st.fm && st.level > -90
    ? (liveBar && liveBar.khz === khz ? { khz, dbf: liveBar.dbf + 0.3 * (st.level - liveBar.dbf), since: liveBar.since } : { khz, dbf: st.level, since: nowMs })
    : null;
  // ★★ 12-08 the strip keeps a fixed height; the dial above it is as tall as its names need (dialFit, below)
  const specTop = h - (h < 260 ? 80 : 100);
  const foot = st.fm ? host?.band?.(g, lo, hi, w, specTop, hexRgb(host?.barColour?.() ?? null) ?? hexRgb(TEF_BAR_DEFAULT)!,
                                    liveBar ? { hz: liveBar.khz * 1e3, dbf: liveBar.dbf } : null) ?? null : null;
  const dialH = foot != null ? specTop - 6 : h;
  // ★★ 12-08 (Stuart's sketch): the MHz numbers at the top, the scale line under them, then EVERY name
  //    below the scale, rows down to the dial's bottom (lazy/tefDialLazy tefNamesPaint)
  // ★★ 12-09 (Stuart: "3 stations are hidden but … a big strip of black between the dial and the band spectrum") — with the
  //   band strip the footnote + key are drawn INSIDE it, so the names' own footer reserve (FOOT, 26 px in tefNamesPaint +
  //   dialFit) would be counted twice: hand it back, the names may run down to the strip
  const NUM_Y = 26, scaleY = 34, TOP_Y = dialH - 4 + (foot != null ? 26 : 0);
  // ticks — they hang from the scale line, the numbers just above it
  const major = niceTick(hi - lo, w);
  const minor = major / 5;
  g.lineWidth = 1;
  for (let f = Math.ceil(lo / minor) * minor; f <= hi; f += minor) {
    const isMaj = Math.abs(f / major - Math.round(f / major)) < 1e-6;
    const xx = Math.round(x(f)) + 0.5;
    g.strokeStyle = isMaj ? INK : DIM;
    g.beginPath(); g.moveTo(xx, scaleY); g.lineTo(xx, scaleY + (isMaj ? 14 : 7)); g.stroke();
    if (isMaj) {
      g.fillStyle = INK; g.font = '700 17px ui-monospace,monospace'; g.textAlign = 'center';   // ★ 12-08 bigger (Stuart)
      const lab = hi > 30e6 ? (f / 1e6).toFixed(major < 1e6 ? 1 : 0) : String(Math.round(f / 1e3));
      g.fillText(lab, xx, NUM_Y);
    }
  }
  g.strokeStyle = DIM; g.beginPath(); g.moveTo(0, scaleY + 0.5); g.lineTo(w, scaleY + 0.5); g.stroke();
  /* ★★ 12-08 STATION NAMES (lazy/tefDialLazy tefNamesPaint): every name below the scale, from its frequency, by PRIORITY —
   *  names from RDS / bookmarks, then the bare "PI: …" placeholders, then EiBi. The placement never depends on what is
   *  TUNED (Stuart: "so the dial doesn't have to keep repositioning things"): the tuned station keeps its place and is
   *  drawn as a box in the VFO colour. Drawn AFTER the VFO, so that box sits on top of the glow. */
  const tunedK = String(chanKey(st.freq));
  const rank = (s: { hz: number; name: string; prio: number }) => (/^PI[: ]/i.test(s.name) ? 2 : s.prio >= 3 ? 3 : 1);
  const items = stationsInView(lo, hi).map((s) => ({ ...s, r: rank(s) })).sort((a, b) => a.r - b.r || a.hz - b.hz);
  // the VFO in the waterfall's acrylic (lazy/tefDialLazy tefVfoPaint)
  g.shadowOffsetX = 0; g.shadowOffsetY = 0; g.shadowBlur = 0;
  const needle = host?.needle() || '#ff2020';   // ★ the menu's VFO NEEDLE COLOUR
  const nx = Math.round(x(st.freq)) + 0.5;
  const half = st.bwKhz > 0 ? (st.bwKhz * 1e3) / 2 : 0;
  if (!host?.vfo?.(g, w, h, nx, half, w / (hi - lo), needle, hexRgb(needle) ?? [255, 32, 32], '', '')) {
    g.strokeStyle = needle; g.lineWidth = 2; g.beginPath(); g.moveTo(nx, 4); g.lineTo(nx, h - 4); g.stroke();   // (chunk still loading)
  }
  host?.names?.(g, items, (hz) => x(hz), scaleY, Number(tunedK), TOP_Y, [sr, sg, sb], [ir, ig, ib], needle,
                hexRgb(host?.dxColour?.() ?? null) ?? [sr, sg, sb]);   // (sizes the dial too)
  // band name + zoom hint
  // ★★ 12-08 the small print — the hint for the hand in use (touch has no wheel), the DX Log's state top right, the
  //    snapshot's footnote top left — shadowed over the bars (lazy/tefDialLazy tefSmallPrint)
  //    ★ 12-08 (Stuart: "maybe the instruction doesn't need to be there") — the band only, no how-to
  host?.small?.(g, w, h, [ir, ig, ib], bandOf(st.freq).id,
                // ★ 12-08 (Stuart: "dx log learning isn't needed for AM, just FM — that's where the DX log applies")
                (st.freq >= 64e6 ? host?.dxStatus?.() : '') || '', foot || '', foot != null ? specTop + 15 : -1);
}
function wireDial(c: HTMLCanvasElement) {
  let down: { x: number; hz: number; moved: boolean } | null = null;
  const hzAt = (px: number) => (view ? view.lo + (px / c.clientWidth) * (view.hi - view.lo) : 0);
  const send = (hz: number, force = false) => {
    if (!host || !st || !view) return;
    const b = bandOf(st.freq);
    const step = stepFor(hz, view.hi - view.lo);
    let f = Math.round(hz / step) * step;
    f = Math.max(b.lo, Math.min(b.hi, f));
    st.freq = f; drawDial(); renderReadout();
    const now = performance.now();
    pendingTuneHz = f;
    if (force || now - pendingTuneAt > 120) { pendingTuneAt = now; host.tune(f); pendingTuneHz = 0; }
  };
  // ★ Two fingers = PINCH: the dial zooms about their midpoint (the touch form of ctrl+wheel); one finger tunes.
  const touches = new Map<number, number>();
  let pinchD = 0;
  const spread = () => { const xs = [...touches.values()]; return xs.length >= 2 ? Math.abs(xs[0] - xs[1]) : 0; };
  c.addEventListener('pointerdown', (e) => {
    if (!st) return;
    c.setPointerCapture(e.pointerId);
    touches.set(e.pointerId, e.clientX);
    if (touches.size >= 2) { down = null; pinchD = spread(); return; }
    down = { x: e.clientX, hz: st.freq, moved: false };
  });
  c.addEventListener('pointercancel', (e) => { touches.delete(e.pointerId); down = null; });
  c.addEventListener('pointermove', (e) => {
    if (touches.has(e.pointerId)) touches.set(e.pointerId, e.clientX);
    if (touches.size >= 2 && view) {
      const d = spread();
      if (pinchD > 20 && d > 20 && Math.abs(d / pinchD - 1) > 0.08) {
        const r = c.getBoundingClientRect(), xs = [...touches.values()];
        zoom(pinchD / d, hzAt((xs[0] + xs[1]) / 2 - r.left));
        pinchD = d;
      }
      return;
    }
    if (!down || !view) return;
    const dx = e.clientX - down.x;
    if (Math.abs(dx) > 4) down.moved = true;
    if (down.moved) send(down.hz + (dx / c.clientWidth) * (view.hi - view.lo) * 0.5);
  });
  c.addEventListener('pointerup', (e) => {
    touches.delete(e.pointerId);
    if (!down) return;
    const r = c.getBoundingClientRect();
    if (!down.moved) send(hzAt(e.clientX - r.left), true);
    else if (pendingTuneHz) send(pendingTuneHz, true);
    down = null;
  });
  c.addEventListener('wheel', (e) => {
    if (!st || !view) return;
    e.preventDefault();
    const r = c.getBoundingClientRect();
    if (e.ctrlKey || e.metaKey) { zoom(e.deltaY > 0 ? 1.25 : 0.8, hzAt(e.clientX - r.left)); return; }
    const step = stepFor(st.freq, view.hi - view.lo);
    send(st.freq + (e.deltaY > 0 ? -step : step), true);
  }, { passive: false });
  c.addEventListener('dblclick', () => { if (st) { view = defaultView(st.freq); drawDial(); } });
}

// ── the hi-fi spectrum analyser ─────────────────────────────────────────────────────────────
const SA_BANDS = [25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000, 6300, 10000, 16000];
const SA_LABELS = ['25', '40', '63', '100', '160', '250', '400', '630', '1k', '1.6k', '2.5k', '4k', '6.3k', '10k', '16k'];   // ★ b103 (Stuart): 6.3k, not the engineers' 6k3
const SA_SEGS = 22, SA_TOP = -12, SA_FLOOR = -78;
const lvl = [new Float32Array(SA_BANDS.length), new Float32Array(SA_BANDS.length)];
const pk = [new Float32Array(SA_BANDS.length), new Float32Array(SA_BANDS.length)];
const pkAt = [new Float64Array(SA_BANDS.length), new Float64Array(SA_BANDS.length)];
let saBuf: Float32Array<ArrayBuffer> | null = null;
let lastFrame = 0;
function bandLevels(a: AnalyserNode, out: Float32Array) {
  if (!saBuf || saBuf.length !== a.frequencyBinCount) saBuf = new Float32Array(a.frequencyBinCount);
  a.getFloatFrequencyData(saBuf);
  const hzPerBin = a.context.sampleRate / a.fftSize;
  const k = Math.pow(2, 1 / 3);
  for (let i = 0; i < SA_BANDS.length; i++) {
    const f0 = SA_BANDS[i] / k, f1 = SA_BANDS[i] * k;
    let b0 = Math.max(1, Math.floor(f0 / hzPerBin)), b1 = Math.min(saBuf.length - 1, Math.ceil(f1 / hzPerBin));
    if (b1 < b0) b1 = b0;
    let p = 0;
    for (let b = b0; b <= b1; b++) p += Math.pow(10, saBuf[b] / 10);
    out[i] = p > 0 ? 10 * Math.log10(p) : -200;
  }
}
const tmp = new Float32Array(SA_BANDS.length);
// ★★ THE AUDIO LEVEL METERS (Stuart 12-06): L and R as two HORIZONTAL segmented bars above the analyser — peak level of
//    the decoded programme in dBFS, the same VFD segments, fast attack / slow fall and a peak-hold segment.
const LV_SEGS = 40, LV_FLOOR = -48, LV_TOP = 0;
const lv = new Float32Array(2), lvPk = new Float32Array([LV_FLOOR, LV_FLOOR]), lvPkAt = new Float64Array(2);
let tdBuf: Float32Array<ArrayBuffer> | null = null;
function peakDb(a: AnalyserNode): number {
  if (!tdBuf || tdBuf.length !== a.fftSize) tdBuf = new Float32Array(a.fftSize);
  a.getFloatTimeDomainData(tdBuf);
  let m = 0;
  for (let i = 0; i < tdBuf.length; i++) { const v = Math.abs(tdBuf[i]); if (v > m) m = v; }
  return m > 0 ? 20 * Math.log10(m) : -200;
}
/* ★★ b103 STEREO, MEASURED (Stuart 12-07: Heart at S9+37 plainly stereo, the ST chip dark — the DP-666's firmware stopped
 *  reporting its pilot, though it follows B0 / B1). The audio itself says it: the side (L − R) against the middle (L + R).
 *  A mono broadcast or forced mono is L = R (side ≈ nothing), so this can never light on mono. Smoothed, with hysteresis:
 *  on above −24 dB for ~1 s, off below −34 dB. Measured in the page (the analysers the meters already read): no server cost. */
let sdL: Float32Array<ArrayBuffer> | null = null, sdR: Float32Array<ArrayBuffer> | null = null;
let sideDb = -99, audioStereo = false, audioStereoAt = 0;
/* ★★ 12-08 (Stuart: "stereo icon coming on far too early" — 96.0 at 9.6 dBµV, the pilot found, the TEF blended to MONO: L = R
 *  in the analyser). The pilot alone lights nothing: some separation must reach us too (above −40 dB, off below −46, ~1 s).
 *  Fully blended, L and R are one signal through two ADC channels — far below that. Silence or no audio: the pilot's word. */
let audioSep = false, sepAt = 0, sideAt = 0;
function measureSide(an: { l: AnalyserNode; r: AnalyserNode }, now: number) {
  const n = an.l.fftSize;
  if (!sdL || sdL.length !== n) { sdL = new Float32Array(n); sdR = new Float32Array(n); }
  an.l.getFloatTimeDomainData(sdL); an.r.getFloatTimeDomainData(sdR!);
  let sd = 0, md = 0;
  for (let i = 0; i < n; i++) { const a = sdL[i], b = sdR![i]; sd += (a - b) * (a - b); md += (a + b) * (a + b); }
  if (md < 1e-6) return;   // silence says nothing
  const db = 10 * Math.log10(sd / md + 1e-12);
  sideDb += (db - sideDb) * 0.08;
  const want = audioStereo ? sideDb > -34 : sideDb > -24;
  if (want !== audioStereo) { if (now - audioStereoAt > 1000) { audioStereo = want; audioStereoAt = now; stLight(); } }
  else audioStereoAt = now;
  sideAt = now;
  const sep = audioSep ? sideDb > -46 : sideDb > -40;
  if (sep !== audioSep) { if (now - sepAt > 1000) { audioSep = sep; sepAt = now; stLight(); } } else sepAt = now;
}
/** A real carrier, not noise: the scanner's own test (local_sdr_shim tefDwell — kTefLookDbf / kTefQuietUsn). */
function carrierOk(st: { level: number; usn: number; carrier: boolean | null }): boolean {
  // ★ the server's verdict, reading by reading (the light follows the stereo — Stuart 12-07); an older server: the same test here
  return st.carrier ?? (st.level >= 10 && st.usn >= 0 && st.usn <= 14);
}
/** The deck's stereo light on a TEF: the pilot (on a real carrier) AND separation in the audio, or plainly stereo audio alone. */
export function tefStereoLit(pilot: boolean): boolean {
  // ★ 12-08 (Stuart: one step up from Corby Radio, "takes ages to go even though it's just noise"): nothing lights without a
  //   real carrier — the measured path had no such test, and the light repainted only when the pilot or separation flipped
  return !!st && carrierOk(st) && (audioStereo || (pilot && (audioSep || performance.now() - sideAt > 3000)));
}
let pilotNow = false;
function stLight() { document.getElementById('mStereo')?.classList.toggle('on', tefStereoLit(pilotNow)); }
/** The programme is reaching us in stereo (measured) — the ST chip's second witness. */
export function tefAudioStereo(): boolean { return audioStereo; }
function drawSa(now: number, dt: number) {
  if (!sa || sa.style.display === 'none' || !host) return;
  const an = host.analysers();
  if (an) measureSide(an, now);
  const dpr = window.devicePixelRatio || 1;
  const w = sa.clientWidth, h = sa.clientHeight;
  if (!w || !h) return;
  if (sa.width !== Math.round(w * dpr) || sa.height !== Math.round(h * dpr)) { sa.width = Math.round(w * dpr); sa.height = Math.round(h * dpr); }
  const g = sa.getContext('2d')!;
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, h);
  const [ir, ig, ib] = inkRgb();
  const fall = ((SA_TOP - SA_FLOOR) / 0.45) * dt;   // ★ full scale in ~450 ms: a real analyser's decay
  for (let ch = 0; ch < 2; ch++) {
    if (an) bandLevels(ch ? an.r : an.l, tmp); else tmp.fill(-200);
    for (let i = 0; i < SA_BANDS.length; i++) {
      const v = Math.max(SA_FLOOR, Math.min(SA_TOP, tmp[i]));
      lvl[ch][i] = v > lvl[ch][i] ? v : Math.max(v, lvl[ch][i] - fall);   // fast attack, slow fall
      if (lvl[ch][i] >= pk[ch][i]) { pk[ch][i] = lvl[ch][i]; pkAt[ch][i] = now; }
      else if (now - pkAt[ch][i] > 900) pk[ch][i] = Math.max(SA_FLOOR, pk[ch][i] - ((SA_TOP - SA_FLOOR) / 2.2) * dt);
    }
  }
  // ── the L / R level meters (Stuart 12-08): ONE row over the two banks — L fills from the left edge over LEFT, R from
  //    the right edge over RIGHT, full scale MEETING IN THE MIDDLE. Two rows + their own scale cost the analyser ~60 px.
  const gap = 24, labH = 18, lvTop = 3, lvRowH = 12;
  const bankW = (w - gap - 16) / 2;
  const lvSegW = bankW / LV_SEGS, lvFill = Math.max(2, lvSegW * 0.72), lvScale = lvTop + lvRowH + 11;
  const lvX = (ch: number, f: number) => (ch ? w - 8 - f * bankW : 8 + f * bankW);   // f: 0 = the floor, 1 = 0 dBFS
  g.font = '10px ui-monospace,monospace';
  for (let ch = 0; ch < 2; ch++) {
    const v = an ? Math.max(LV_FLOOR, Math.min(LV_TOP, peakDb(ch ? an.r : an.l))) : LV_FLOOR;
    lv[ch] = v > lv[ch] ? v : Math.max(v, lv[ch] - ((LV_TOP - LV_FLOOR) / 0.45) * dt);
    if (lv[ch] >= lvPk[ch]) { lvPk[ch] = lv[ch]; lvPkAt[ch] = now; }
    else if (now - lvPkAt[ch] > 1200) lvPk[ch] = Math.max(LV_FLOOR, lvPk[ch] - ((LV_TOP - LV_FLOOR) / 2.5) * dt);
    const lit = Math.round(((lv[ch] - LV_FLOOR) / (LV_TOP - LV_FLOOR)) * LV_SEGS);
    const pseg = Math.round(((lvPk[ch] - LV_FLOOR) / (LV_TOP - LV_FLOOR)) * LV_SEGS) - 1;
    const segX = (k: number) => (ch ? lvX(1, k / LV_SEGS) - lvFill : lvX(0, k / LV_SEGS));
    for (let k = 0; k < LV_SEGS; k++) { g.fillStyle = segColour(k / (LV_SEGS - 1), k < lit); g.fillRect(segX(k), lvTop, lvFill, lvRowH); }
    // ★ the peak-hold cap, as the analyser's: held ~1.2 s, then falls; the palette's top colour
    if (pseg >= 0 && pseg >= lit - 1) { g.fillStyle = capColour(); g.fillRect(segX(Math.min(LV_SEGS - 1, pseg)), lvTop, lvFill, lvRowH); }
    // the scale under it: the bank's name at its outer end, the dB marks running in to 0 in the middle
    g.fillStyle = `rgba(${ir},${ig},${ib},0.75)`; g.textAlign = ch ? 'right' : 'left';
    g.fillText(ch ? 'RIGHT' : 'LEFT', lvX(ch, 0), lvScale);
    g.fillStyle = `rgba(${ir},${ig},${ib},0.55)`; g.textAlign = 'center';
    for (const d of [-36, -24, -12, -6]) g.fillText(String(d), lvX(ch, (d - LV_FLOOR) / (LV_TOP - LV_FLOOR)), lvScale);
  }
  g.fillText('0', w / 2, lvScale);
  const saTop = lvScale + 4;
  const n = SA_BANDS.length;
  const colW = bankW / n;
  const barW = Math.max(3, colW * 0.68);
  const top = saTop + 2, bottom = h - labH;
  const segH = (bottom - top) / SA_SEGS;
  const segFill = Math.max(1.5, segH * 0.72);
  g.font = '600 10px ui-monospace,monospace'; g.textAlign = 'center';
  for (let ch = 0; ch < 2; ch++) {
    const x0 = 8 + ch * (bankW + gap);
    for (let i = 0; i < n; i++) {
      const cx = x0 + i * colW + (colW - barW) / 2;
      const lit = Math.round(((lvl[ch][i] - SA_FLOOR) / (SA_TOP - SA_FLOOR)) * SA_SEGS);
      const pSeg = Math.min(SA_SEGS - 1, Math.round(((pk[ch][i] - SA_FLOOR) / (SA_TOP - SA_FLOOR)) * SA_SEGS) - 1);
      for (let s = 0; s < SA_SEGS; s++) {
        const y = bottom - (s + 1) * segH + (segH - segFill) / 2;
        const on = s < lit;
        // ★ A VFD: the unlit segments are a dim ghost of the lit colour.
        g.fillStyle = segColour(s / (SA_SEGS - 1), on);
        g.fillRect(cx, y, barW, segFill);
      }
      if (pSeg >= 0 && pSeg >= lit - 1) {
        const y = bottom - (pSeg + 1) * segH + (segH - segFill) / 2;
        g.fillStyle = capColour();
        g.fillRect(cx, y, barW, segFill);
      }
      g.fillStyle = `rgba(${ir},${ig},${ib},0.6)`;
      g.fillText(SA_LABELS[i], cx + barW / 2, h - 5);
    }
  }
}
function startLoop() {
  if (raf || !caps) return;
  const tick = (t: number) => {
    raf = 0;
    if (!caps || document.hidden) return;   // ★ paused with the tab; visibilitychange restarts it
    if (t - lastFrame >= 33) {               // ~30 fps
      const dt = lastFrame ? Math.min(0.2, (t - lastFrame) / 1000) : 0.033;
      lastFrame = t;
      drawSa(t, dt);
    }
    raf = requestAnimationFrame(tick);
  };
  raf = requestAnimationFrame(tick);
}

/** MENU › DISPLAY's WATERFALL settings, from its heading to the VFO heading: hidden on a TEF (body.tef .tefWfHide). */
function markWaterfallSettings() {
  const h = [...document.querySelectorAll('h2')].find((x) => x.textContent?.trim() === 'WATERFALL');
  for (let e: Element | null = h ?? null; e && !(e.tagName === 'H2' && e.textContent?.trim() === 'VFO'); e = e.nextElementSibling)
    e.classList.add('tefWfHide');
}

// ── entry points from main.ts ───────────────────────────────────────────────────────────────
/** hwinfo.radio → on (a TEF) or off (anything else: the waterfall comes back). */
export function tefApplyCaps(c: unknown, h: TefHost, parent: HTMLElement | null): boolean {
  const next = parseTefCaps(c);
  if (!next) {
    if (caps) {
      caps = null; st = null; rds = null; document.body.classList.remove('tef', 'tefAm'); syncColourRows(false); tefDock.now()?.release(); root?.remove(); root = null; ui = null;
      const c = document.getElementById('tefCtls'); if (c) { c.hidden = true; c.textContent = ''; }
      ctlKey = '';
      const rd = document.getElementById('mAmSync'); if (rd) { rd.textContent = ''; rd.hidden = true; syncReads(); }
    }
    return false;
  }
  caps = next; host = h;
  document.body.classList.add('tef');
  syncColourRows(true);
  markWaterfallSettings();
  if (!root && parent) build(parent);
  layout();
  startLoop();
  return true;
}
export function tefOnStatus(m: Record<string, unknown>) {
  if (!caps) return;
  const prev = st;
  st = parseTefStatus(m);
  // a retune forgets the last station's stereo at once; every status repaints the light (carrier gone ⇒ dark)
  if (prev && prev.freq !== st.freq) { sideDb = -99; audioStereo = audioSep = false; audioStereoAt = sepAt = 0; }
  pilotNow = st.stereo; stLight();
  // ★ A drag in progress owns the needle until the receiver catches up.
  if (pendingTuneHz) st.freq = pendingTuneHz;
  if (!prev || prev.freq !== st.freq) { if (prev && Math.abs(prev.freq - st.freq) > 1) rds = null; }
  ensureView();
  fitAboveDeck();
  // ★ On AM the BROADCAST FM keys (iMS, cEQ, AUTO BW, de-emphasis, stereo) mean nothing to the receiver: hidden, not inert.
  document.body.classList.toggle('tefAm', !st.fm);
  if (prev && prev.fm !== st.fm) host?.bandMode?.(st.fm);   // ★ the EDGE only: a mode key pressed is already the page's
  drawDial();
  renderReadout();
  renderControls();   // ★ redraws only when what it shows changed (ctlKey)
  paintBwRead();
  relightBwRow();
  renderRds();
}
export function tefOnRds(m: Record<string, unknown>) {
  if (!caps) return;
  rds = parseTefRds(m);
  renderReadout();
  renderRds();
  drawDial();
}
/** The S-meter beside the main controls (main.ts radio-own meter): dB over S9, or null when not a TEF. */
export function tefSDb(): number | null {
  return caps && levelKnown() ? tefSDbOverS9(st!.level, st!.fm) : null;
}
/** ★★ 12-09 the readout's SNR on a TEF: Adaptive NR's estimate (the server's nrSnr), NaN when there is none. */
export function tefSnrEst(): number { return caps && levelKnown() && st ? st.nrSnr : NaN; }
/** ★ A level only once the receiver has sent one: the server's "none yet" is −99 dBf (TefState), which drew
 *  "S0 · −218.6 dBm · −99.0 dBf" while the link was down. Below −90 dBf is no reading the firmware can give. */
function levelKnown(): boolean { return !!st && st.link && st.level > -90; }

/** ★★ The steps a TEF really lands on — XDR T is kHz; AM tunes to 1 kHz, FM to 10 kHz (T96105 → stays 96.100, T65001 →
 *  65.000: verified on the Beast's receiver 2026-12-06). LW/MW 9 kHz (Region 1), SW 5 kHz, FM 100 kHz by default. */
export function tefSteps(hz: number): number[] {
  return hz >= 64e6 ? [10e3, 50e3, 100e3, 200e3] : [1e3, 5e3, 9e3, 10e3];
}
export function tefDefaultStep(hz: number): number {
  return hz >= 64e6 ? 100e3 : hz >= 1.7e6 ? 5e3 : 9e3;
}
/** The deck's zoom − / + on a TEF: they zoom the TUNING DIAL (there is no waterfall to zoom). */
export function tefZoom(dir: -1 | 1) { zoom(dir > 0 ? 0.6 : 1 / 0.6); }
