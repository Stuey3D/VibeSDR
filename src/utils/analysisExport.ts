/**
 * ★★ V12 EXPORT FOR ANALYSIS (Stuart 12-11) — the parts of the export the web page and the app share.
 *
 * A listener hands a signal to an AI assistant: one .zip with a minute of audio, a picture of the view drawn from the
 * SERVER'S RAW spectrum rows (the dB bins as they arrived — never the screen, so colours, palettes and the waterfall's
 * own smoothing play no part), the bins as CSV, and a text file saying exactly what was tuned and which listener DSP was on.
 *
 *  · ExportRows collects the rows while the minute records (one row every ≥ 200 ms, the newest kept on top).
 *  · renderView → an indexed image (palette + one byte a pixel); the web turns it into a canvas PNG, the app encodes it
 *    with pngStore. Greyscale waterfall, a black trace of the last row and a grey peak hold, the passband edges and the
 *    dial marked, a frequency axis and a dB axis, a title line — drawn with a built-in 5 × 7 font.
 *  · spectrumCsv, analysisText, exportZipName.
 */

export interface SpecRow { db: Float32Array; centreHz: number; spanHz: number; t: number }

export class ExportRows {
  rows: SpecRow[] = [];
  private last = -Infinity;
  constructor(private minGapMs = 200, private max = 400) {}
  /** A spectrum frame (bins low → high, dB). Copied; frames closer than minGapMs to the last kept one are skipped. */
  push(db: ArrayLike<number>, centreHz: number, spanHz: number, now = Date.now()) {
    if (!db.length || !(spanHz > 0) || now - this.last < this.minGapMs) return;
    this.last = now;
    this.rows.push({ db: Float32Array.from(db), centreHz, spanHz, t: now });
    if (this.rows.length > this.max) this.rows.splice(0, this.rows.length - this.max);
  }
}

// ── a 5 × 7 font: digits, capitals and the few signs the labels use ──────────────────────────────────────────────────
const F: Record<string, string> = {
  '0': '01110100011001110101110011000101110', '1': '00100011000010000100001000010001110',
  '2': '01110100010000100010001000100011111', '3': '11111000100010000010000011000101110',
  '4': '00010001100101010010111110001000010', '5': '11111100001111000001000011000101110',
  '6': '00110010001000011110100011000101110', '7': '11111000010001000100010000100001000',
  '8': '01110100011000101110100011000101110', '9': '01110100011000101111000010001001100',
  'A': '01110100011000111111100011000110001', 'B': '11110100011000111110100011000111110',
  'C': '01110100011000010000100001000101110', 'D': '11100100101000110001100011001011100',
  'E': '11111100001000011110100001000011111', 'F': '11111100001000011110100001000010000',
  'G': '01110100011000010111100011000101111', 'H': '10001100011000111111100011000110001',
  'I': '01110001000010000100001000010001110', 'J': '00111000100001000010000101001001100',
  'K': '10001100101010011000101001001010001', 'L': '10000100001000010000100001000011111',
  'M': '10001110111010110101100011000110001', 'N': '10001100011100110101100111000110001',
  'O': '01110100011000110001100011000101110', 'P': '11110100011000111110100001000010000',
  'Q': '01110100011000110001101011001001101', 'R': '11110100011000111110101001001010001',
  'S': '01111100001000001110000010000111110', 'T': '11111001000010000100001000010000100',
  'U': '10001100011000110001100011000101110', 'V': '10001100011000110001100010101000100',
  'W': '10001100011000110101101011010101010', 'X': '10001100010101000100010101000110001',
  'Y': '10001100010101000100001000010000100', 'Z': '11111000010001000100010001000011111',
  '.': '00000000000000000000000000110001100', '-': '00000000000000011111000000000000000',
  '+': '00000001000010011111001000010000000', ':': '00000011000110000000011000110000000',
  '/': '00001000010001000100010001000010000', '(': '00010001000100001000010000010000010',
  ')': '01000001000001000010000100010001000', ',': '00000000000000000000011000010001000',
  '%': '11000110010001000100010001001100011', '=': '00000000001111100000111110000000000',
  '<': '00010001000100010000010000010000010', '>': '01000001000001000001000100010001000',
  '_': '00000000000000000000000000000011111', "'": '00100001000100000000000000000000000',
};
/** Draw `text` (upper-cased) at x, y in colour `c`; returns the width drawn. Unknown characters are a space. */
function drawText(img: Img, x: number, y: number, text: string, c: number): number {
  let cx = x;
  for (const ch of text.toUpperCase()) {
    const g = F[ch];
    if (g) for (let r = 0; r < 7; r++) for (let k = 0; k < 5; k++) if (g[r * 5 + k] === '1') img.set(cx + k, y + r, c);
    cx += 6;
  }
  return cx - x;
}
const textW = (s: string) => s.length * 6 - 1;

interface Img { w: number; h: number; px: Uint8Array; set(x: number, y: number, c: number): void }
function makeImg(w: number, h: number): Img {
  const px = new Uint8Array(w * h);
  return { w, h, px, set(x, y, c) { if (x >= 0 && y >= 0 && x < w && y < h) px[(y | 0) * w + (x | 0)] = c; } };
}

/** Palette: 0 background, 1 ink, 2 grid, 3 peak hold, 4 passband edge, 5 dial, 6 passband shade, 7 note; 16…255 the
 *  waterfall's grey ramp (dark = quiet, light = strong). */
export const VIEW_PALETTE: number[][] = (() => {
  const p: number[][] = [
    [255, 255, 255], [0, 0, 0], [205, 205, 205], [150, 150, 150],
    [0, 110, 255], [230, 0, 0], [228, 238, 255], [120, 120, 120],
  ];
  while (p.length < 16) p.push([255, 255, 255]);
  for (let i = 16; i < 256; i++) { const v = Math.round(((i - 16) / 239) * 255); p.push([v, v, v]); }
  return p;
})();

export interface ViewInput {
  rows: SpecRow[];             // oldest first; the LAST is the current view
  vfoHz: number;
  passLoHz: number;            // absolute edges (Hz)
  passHiHz: number;
  title: string;
}
export interface ViewImage { width: number; height: number; pixels: Uint8Array; palette: number[][] }

/** One row's dB at frequency f (nearest bin), or NaN outside it. */
function dbAt(r: SpecRow, f: number): number {
  const n = r.db.length;
  const lo = r.centreHz - r.spanHz / 2;
  const i = Math.floor(((f - lo) / r.spanHz) * n);
  return i >= 0 && i < n ? r.db[i] : NaN;
}

function niceStep(span: number, target: number): number {
  const raw = span / Math.max(1, target);
  const p = Math.pow(10, Math.floor(Math.log10(raw)));
  for (const m of [1, 2, 2.5, 5, 10]) if (m * p >= raw) return m * p;
  return 10 * p;
}
/** A frequency label: MHz above 1 MHz, else kHz — as few decimals as the step needs. */
export function freqLabel(hz: number, stepHz: number): string {
  if (Math.abs(hz) >= 1e6) {
    const d = Math.max(0, Math.min(6, Math.ceil(-Math.log10(stepHz / 1e6) - 1e-9)));
    return (hz / 1e6).toFixed(d);
  }
  const d = Math.max(0, Math.min(3, Math.ceil(-Math.log10(stepHz / 1e3) - 1e-9)));
  return (hz / 1e3).toFixed(d);
}

/** The view as an indexed image: title, spectrum (dB axis), waterfall (newest on top), frequency axis. Null without rows. */
export function renderView(v: ViewInput): ViewImage | null {
  const rows = v.rows;
  if (!rows.length) return null;
  const cur = rows[rows.length - 1];
  const plotW = Math.max(600, Math.min(2048, cur.db.length));
  const L = 52, R = 12, T = 30, specH = 220, gap = 6, axisH = 34;
  const wfRows = rows.length, rowPx = wfRows < 150 ? 2 : 1, wfH = wfRows * rowPx;
  const W = L + plotW + R, H = T + specH + gap + wfH + axisH;
  const img = makeImg(W, H);
  const fLo = cur.centreHz - cur.spanHz / 2, hzPerPx = cur.spanHz / plotW;
  const fAt = (x: number) => fLo + (x + 0.5) * hzPerPx;
  const xOf = (f: number) => Math.round((f - fLo) / hzPerPx);

  // the dB range: the floor (10th percentile of the current row) to the strongest bin anywhere, on 10 dB lines
  const sorted = Float32Array.from(cur.db).sort();
  let peak = -Infinity;
  for (const r of rows) for (let i = 0; i < r.db.length; i++) if (r.db[i] > peak) peak = r.db[i];
  const floor = sorted[Math.floor(sorted.length * 0.1)];
  const dbMin = Math.floor((floor - 10) / 10) * 10, dbMax = Math.max(dbMin + 20, Math.ceil((peak + 5) / 10) * 10);
  const yOf = (db: number) => T + Math.round((1 - (db - dbMin) / (dbMax - dbMin)) * (specH - 1));

  // passband shade on the spectrum, then the grid
  const pbL = xOf(Math.min(v.passLoHz, v.passHiHz)), pbR = xOf(Math.max(v.passLoHz, v.passHiHz));
  for (let x = Math.max(0, pbL); x <= Math.min(plotW - 1, pbR); x++) for (let y = T; y < T + specH; y++) img.set(L + x, y, 6);
  for (let d = dbMin; d <= dbMax; d += 10) {
    const y = yOf(d);
    for (let x = 0; x < plotW; x++) if (x % 3 === 0) img.set(L + x, y, 2);
    const s = String(d);
    drawText(img, L - 6 - textW(s), y - 3, s, 1);
  }
  drawText(img, 4, T - 12, 'DB', 7);
  const fStep = niceStep(cur.spanHz, plotW / 110);
  const f0 = Math.ceil(fLo / fStep) * fStep;
  for (let f = f0; f <= fLo + cur.spanHz; f += fStep) {
    const x = xOf(f);
    for (let y = T; y < T + specH; y++) if (y % 3 === 0) img.set(L + x, y, 2);
  }

  // peak hold over the minute (grey), then the last row (black) — joined columns, by frequency
  const hold = new Float32Array(plotW).fill(-Infinity), last = new Float32Array(plotW);
  for (let x = 0; x < plotW; x++) {
    const f = fAt(x);
    last[x] = dbAt(cur, f);
    for (const r of rows) { const d = dbAt(r, f); if (d > hold[x]) hold[x] = d; }
  }
  const trace = (vals: Float32Array, c: number) => {
    let py = -1;
    for (let x = 0; x < plotW; x++) {
      if (!Number.isFinite(vals[x])) { py = -1; continue; }
      const y = Math.max(T, Math.min(T + specH - 1, yOf(vals[x])));
      const a = py < 0 ? y : Math.min(py, y), b = py < 0 ? y : Math.max(py, y);
      for (let yy = a; yy <= b; yy++) img.set(L + x, yy, c);
      py = y;
    }
  };
  trace(hold, 3);
  trace(last, 1);

  // the waterfall: newest on top, each row mapped by frequency onto the current view (a tune or zoom mid-minute is drawn
  // where it really was; outside a row's own span is background)
  const wfTop = T + specH + gap;
  const wfLo = floor - 3, wfHi = Math.max(wfLo + 10, peak);
  for (let k = 0; k < wfRows; k++) {
    const r = rows[wfRows - 1 - k];
    for (let x = 0; x < plotW; x++) {
      const d = dbAt(r, fAt(x));
      if (!Number.isFinite(d)) continue;
      const t = Math.max(0, Math.min(1, (d - wfLo) / (wfHi - wfLo)));   // the waterfall's own range: floor → strongest
      const c = 16 + Math.round(t * 239);
      for (let p = 0; p < rowPx; p++) img.set(L + x, wfTop + k * rowPx + p, c);
    }
  }

  // the passband edges (blue) and the dial (red) through both
  const vline = (x: number, c: number) => {
    if (x < 0 || x >= plotW) return;
    for (let y = T; y < wfTop + wfH; y++) if (y < T + specH || y >= wfTop) img.set(L + x, y, c);
  };
  vline(pbL, 4); vline(pbR, 4); vline(xOf(v.vfoHz), 5);

  // frames, the frequency axis, the title
  for (let x = -1; x <= plotW; x++) { img.set(L + x, T - 1, 1); img.set(L + x, T + specH, 1); img.set(L + x, wfTop + wfH, 1); }
  for (let y = T - 1; y <= T + specH; y++) { img.set(L - 1, y, 1); img.set(L + plotW, y, 1); }
  const axisY = wfTop + wfH + 1;
  const unit = Math.abs(cur.centreHz) >= 1e6 ? 'MHZ' : 'KHZ';
  for (let f = f0; f <= fLo + cur.spanHz; f += fStep) {
    const x = xOf(f);
    for (let y = 0; y < 5; y++) img.set(L + x, axisY + y, 1);
    const s = freqLabel(f, fStep);
    drawText(img, L + x - (textW(s) >> 1), axisY + 8, s, 1);
  }
  drawText(img, L + plotW - textW(unit), axisY + 20, unit, 7);
  drawText(img, L, axisY + 20, 'BLUE = PASSBAND EDGES   RED = DIAL   GREY = PEAK HOLD   WATERFALL NEWEST ON TOP', 7);
  drawText(img, L, 8, v.title.slice(0, Math.floor((plotW) / 6)), 1);
  return { width: W, height: H, pixels: img.px, palette: VIEW_PALETTE };
}

/** The current view's bins as CSV: frequency, the last row, and the mean and peak over the minute (by frequency). */
export function spectrumCsv(rows: SpecRow[]): string {
  if (!rows.length) return '';
  const cur = rows[rows.length - 1];
  const n = cur.db.length, lo = cur.centreHz - cur.spanHz / 2, bin = cur.spanHz / n;
  const out = ['frequency_hz,last_db,mean_db,peak_db'];
  for (let i = 0; i < n; i++) {
    const f = lo + (i + 0.5) * bin;
    let sum = 0, cnt = 0, pk = -Infinity;
    for (const r of rows) { const d = dbAt(r, f); if (Number.isFinite(d)) { sum += d; cnt++; if (d > pk) pk = d; } }
    out.push(`${Math.round(f)},${cur.db[i].toFixed(1)},${cnt ? (sum / cnt).toFixed(1) : ''},${cnt ? pk.toFixed(1) : ''}`);
  }
  return out.join('\n') + '\n';
}

export interface DspLine { name: string; value: string }
export interface AnalysisMeta {
  appName: string;                 // e.g. "VibeSDR web page" / "VibeSDR app (iOS)"
  serverName: string;
  serverKind: string;              // "VibeServer", "KiwiSDR", "OpenWebRX"…
  radio?: string;
  vfoHz: number;
  mode: string;
  passLoHz: number;                // relative to the dial (Hz, negative below)
  passHiHz: number;
  startUtc: Date;
  endUtc: Date;
  audioFile: string;
  audioFormat: string;             // e.g. "WAV, 16-bit PCM, 48000 Hz, mono"
  clean: boolean;                  // the server's clean feed (true) or the stream as heard (false)
  cleanTap?: string;               // the server's own words for where the clean feed was taken
  nbInClean?: boolean;             // the channel noise blanker was on in the clean feed's pipeline
  dsp: DspLine[];                  // every listener DSP setting at the start
  rows: SpecRow[];
  imageFile: string;
  csvFile: string;
  notes?: string[];
}

const fmtHz = (hz: number) => `${(hz / 1e6).toFixed(6)} MHz (${Math.round(hz)} Hz)`;

/** The text file: everything an analyst needs to read the audio and the picture. Plain ASCII-friendly English. */
export function analysisText(m: AnalysisMeta): string {
  const cur = m.rows.length ? m.rows[m.rows.length - 1] : null;
  const lo = m.vfoHz + m.passLoHz, hi = m.vfoHz + m.passHiHz;
  const L: string[] = [];
  L.push('VibeSDR - EXPORT FOR ANALYSIS');
  L.push('==============================');
  L.push('');
  L.push(`Made by:            ${m.appName}`);
  L.push(`Server:             ${m.serverName || '(unnamed)'} (${m.serverKind})`);
  if (m.radio) L.push(`Radio:              ${m.radio}`);
  L.push(`Recorded (UTC):     ${m.startUtc.toISOString()}  to  ${m.endUtc.toISOString()}  (${((m.endUtc.getTime() - m.startUtc.getTime()) / 1000).toFixed(1)} s)`);
  L.push('');
  L.push('TUNING');
  L.push(`  Dial (VFO):       ${fmtHz(m.vfoHz)}`);
  L.push(`  Demodulator:      ${m.mode.toUpperCase()}`);
  L.push(`  Passband:         ${Math.round(m.passLoHz)} Hz to ${Math.round(m.passHiHz)} Hz from the dial`);
  L.push(`                    = ${fmtHz(lo)} to ${fmtHz(hi)}`);
  L.push(`  Bandwidth:        ${Math.round(Math.abs(m.passHiHz - m.passLoHz))} Hz`);
  L.push('');
  L.push(`AUDIO (${m.audioFile})`);
  L.push(`  Format:           ${m.audioFormat}`);
  if (m.clean) {
    L.push('  Source:           a CLEAN copy sent by the server for this export, separate from what the listener heard.');
    L.push(`  Taken:            ${m.cleanTap || 'after the demodulator, before the listener\'s noise reduction and notches'}`);
    L.push('  Not in it:        noise reduction (NR), auto notch (AN), whistle notch, electric notch (EN), hiss ease,');
    L.push('                    loudness leveller and squelch - whatever the listener had on (listed below).');
    if (m.nbInClean) L.push('  Note:             the NOISE BLANKER was on. It acts on the radio signal before the demodulator, so it IS in this audio.');
    else L.push('  Noise blanker:    off in the receiver that made this audio.');
  } else {
    L.push('  Source:           the audio AS HEARD by the listener. This server could not send a clean copy, so every');
    L.push('                    setting listed below that was on IS in this audio.');
  }
  L.push('  Still in it:      the receiver\'s passband filter and automatic gain control (AGC).');
  L.push('');
  L.push('LISTENER DSP SETTINGS AT THE START');
  if (m.dsp.length) for (const d of m.dsp) L.push(`  ${(d.name + ':').padEnd(18)}${d.value}`);
  else L.push('  (none reported)');
  L.push('');
  L.push(`SPECTRUM (${m.imageFile}, ${m.csvFile})`);
  if (cur) {
    L.push(`  Drawn from the server's raw spectrum rows (dB per bin), not a screenshot. ${m.rows.length} rows over the recording.`);
    L.push(`  View centre:      ${fmtHz(cur.centreHz)}`);
    L.push(`  View span:        ${(cur.spanHz / 1e3).toFixed(3)} kHz  (${fmtHz(cur.centreHz - cur.spanHz / 2)} to ${fmtHz(cur.centreHz + cur.spanHz / 2)})`);
    L.push(`  Bins:             ${cur.db.length}, ${(cur.spanHz / cur.db.length).toFixed(2)} Hz per bin`);
    L.push('  Picture:          top, the last spectrum row (black) and the peak over the recording (grey), dB on the left;');
    L.push('                    below, the waterfall, newest row at the top, brighter = stronger. Blue lines = passband edges,');
    L.push('                    red line = the dial. The levels are the server\'s dB figures (relative, not calibrated dBm).');
    L.push(`  CSV:              frequency_hz, last_db, mean_db, peak_db - one line per bin of the last view.`);
  } else L.push('  (no spectrum rows arrived during the recording)');
  if (m.notes?.length) { L.push(''); L.push('NOTES'); for (const n of m.notes) L.push(`  ${n}`); }
  L.push('');
  return L.join('\n');
}

/** VibeSDR_2026-12-11T14-03-22Z_14.074000MHz_USB_analysis — no extension. */
export function exportBaseName(vfoHz: number, mode: string, at: Date): string {
  const ts = at.toISOString().replace(/\.\d+Z$/, 'Z').replace(/:/g, '-');
  return `VibeSDR_${ts}_${(vfoHz / 1e6).toFixed(6)}MHz_${mode.toUpperCase()}_analysis`;
}

/** The listener DSP a VibeServer reports in hwinfo, as text-file lines (only the keys it sent — an older server omits some). */
export function dspFromHwinfo(hw: Record<string, unknown> | null | undefined): DspLine[] {
  if (!hw) return [];
  const out: DspLine[] = [];
  const onOff = (v: unknown) => (v === true ? 'on' : 'off');
  if (typeof hw.nr === 'boolean') {
    const bits: string[] = [];
    if (hw.nr && typeof hw.nrStrength === 'number') bits.push(`strength ${(hw.nrStrength as number).toFixed(2)}`);
    if (hw.nr && hw.nrAuto === true) bits.push('adaptive');
    if (hw.nr && typeof hw.nrAt === 'string') bits.push(`run by the ${hw.nrAt}`);
    out.push({ name: 'Noise reduction', value: onOff(hw.nr) + (bits.length ? ` (${bits.join(', ')})` : '') });
  }
  if (typeof hw.notch === 'boolean') out.push({ name: 'Auto notch', value: onOff(hw.notch) });
  if (typeof hw.hetNotch === 'boolean') out.push({ name: 'Whistle notch', value: onOff(hw.hetNotch) + ' (the AM family\'s auto notch)' });
  if (typeof hw.mainsNotch === 'boolean') out.push({ name: 'Electric notch', value: onOff(hw.mainsNotch) + (hw.mainsNotch && hw.mainsHz ? ` (${hw.mainsHz} Hz)` : '') });
  if (typeof hw.nbx === 'boolean') out.push({ name: 'Noise blanker', value: onOff(hw.nbx) + ' (every mode but WFM)' });
  if (typeof hw.nb === 'boolean') out.push({ name: 'FM noise blanker', value: onOff(hw.nb) + ' (WFM)' });
  if (typeof hw.autobw === 'boolean') out.push({ name: 'Auto bandwidth', value: onOff(hw.autobw) });
  if (typeof hw.wsp === 'boolean') out.push({ name: 'FM weak-signal', value: onOff(hw.wsp) + ' (WFM)' });
  if (typeof hw.ims === 'boolean') out.push({ name: 'FM IMS', value: onOff(hw.ims) + ' (WFM)' });
  if (typeof hw.ceq === 'boolean') out.push({ name: 'FM channel EQ', value: onOff(hw.ceq) + ' (WFM)' });
  if (typeof hw.deemph === 'number') out.push({ name: 'De-emphasis', value: hw.deemph > 0 ? `${Math.round((hw.deemph as number) * 1e6)} us (WFM)` : 'off' });
  if (typeof hw.stereo === 'boolean') out.push({ name: 'Stereo', value: onOff(hw.stereo) });
  const b = hw.binaural as { am?: boolean; iq?: boolean } | undefined;
  if (b && typeof b === 'object') out.push({ name: 'Binaural', value: `AM ${onOff(b.am)}, I/Q ${onOff(b.iq)}` });
  return out;
}
