// Replay recorded spectrum frames through TODAY's signalProcessor (origin/b101-local47) and the PROTOTYPE, frame by
// frame with the recorded clock. Reports bit-identity per frame and renders a labelled before/after PNG.
//   node compare.mjs <worktree> <frames.bin> <out.png|-> <title> [rows]
// TODAY's processor: OLD=<path> (or ./old/assets/signalProcessor.ts beside this script, with ./old/utils/wfBright.ts),
// e.g. git show origin/b101-local47:src/assets/signalProcessor.ts > old/assets/signalProcessor.ts
import { readFileSync, writeFileSync } from 'node:fs';
import { deflateSync } from 'node:zlib';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
const here = dirname(fileURLToPath(import.meta.url));
const [wt, binPath, outPng, title, rowsArg] = process.argv.slice(2);

let clock = 0;
performance.now = () => clock;
Date.now = () => clock;
const { SignalProcessor: Old } = await import(process.env.OLD || join(here, 'old/assets/signalProcessor.ts'));
const { SignalProcessor: New } = await import(join(wt, 'src/assets/signalProcessor.ts'));
const { COLORMAPS_STOPS } = await import(join(wt, 'src/assets/colormaps.ts'));

// frames
const buf = readFileSync(binPath);
const frames = [];
for (let o = 0; o + 28 <= buf.length;) {
  const t = buf.readDoubleLE(o), c = buf.readDoubleLE(o + 8), span = buf.readDoubleLE(o + 16), n = buf.readUInt32LE(o + 24);
  o += 28;
  const f = new Float32Array(buf.buffer.slice(buf.byteOffset + o, buf.byteOffset + o + n * 4)); o += n * 4;
  frames.push({ t, c, span, f });
}
// the first ~0.8 s is the default full-span view, before the capture's zoom: keep only the requested view
if (!process.env.KEEP_ALL) { const lc = frames.at(-1).c; while (frames.length && frames[0].c !== lc) frames.shift(); }
const po = new Old(), pn = new New();
let traceDiff = 0, identical = 0, differ = 0, engagedFrames = 0, firstDiff = -1;
const rowsO = [], rowsN = [], specs = [], ranges = [];
for (let i = 0; i < frames.length; i++) {
  const { t, c, span, f } = frames[i];
  clock = 1_000_000 + t;
  const a = po.process(f, c, span, false), b = pn.process(f, c, span, false);
  let same = a.dbMin === b.dbMin && a.dbMax === b.dbMax && a.row.length === b.row.length;
  for (let j = 0; same && j < a.row.length; j++) if (a.row[j] !== b.row[j] || a.spec[j] !== b.spec[j] || a.peak[j] !== b.peak[j]) same = false;
  let tr = a.dbMin === b.dbMin && a.dbMax === b.dbMax; for (let j = 0; tr && j < a.spec.length; j++) if (a.spec[j] !== b.spec[j] || a.peak[j] !== b.peak[j]) tr = false;
  if (!tr) traceDiff++;
  if (same) identical++; else { differ++; if (firstDiff < 0) firstDiff = i; }
  if (b.wfDbMax !== b.dbMax) engagedFrames++;
  rowsO.push(Uint8Array.from(a.row)); rowsN.push(Uint8Array.from(b.row)); specs.push(Float32Array.from(b.spec));
  ranges.push([a.dbMin, a.dbMax, b.dbMin, b.wfDbMax]);
}
const last = ranges[ranges.length - 1];
const fmt = (v) => Math.round(v);
console.log(`${binPath.split('/').pop()}: frames=${frames.length} bit-identical=${identical} differ=${differ} firstDiff=${firstDiff} `
  + `wfCeilingEngaged=${engagedFrames} traceOrAxisDiffers=${traceDiff}  last: today ${fmt(last[0])}..${fmt(last[1])} (${fmt(last[1] - last[0])} dB) `
  + `proto-wf ${fmt(last[2])}..${fmt(last[3])} (${fmt(last[3] - last[2])} dB)`);
if (outPng === '-') process.exit(0);

// ── render ──────────────────────────────────────────────────────────────────
const stops = COLORMAPS_STOPS['Jet'].map((h) => [1, 3, 5].map((k) => parseInt(h.slice(k, k + 2), 16)));
const lut = (v) => { const x = v / 255 * (stops.length - 1), i = Math.min(stops.length - 2, Math.floor(x)), u = x - i;
  return stops[i].map((c, k) => Math.round(c + (stops[i + 1][k] - c) * u)); };
const LUT = Array.from({ length: 256 }, (_, v) => lut(v));
const R = Math.min(Number(rowsArg) || 700, frames.length);
const n = rowsN[rowsN.length - 1].length, GAP = 16, HEAD = 46, SPEC = 110;
const W = n * 2 + GAP, H = HEAD + SPEC + R;
const img = new Uint8Array(W * H * 3).fill(18);
const px = (x, y, rgb) => { if (x < 0 || y < 0 || x >= W || y >= H) return; const o = (y * W + x) * 3; img[o] = rgb[0]; img[o + 1] = rgb[1]; img[o + 2] = rgb[2]; };
// 5x7 font
const F = { 'A':'0E11111F111111','B':'1E11111E11111E','C':'0E11101010110E','D':'1E11111111111E','E':'1F10101E10101F','F':'1F10101E101010','G':'0F10101317110F','H':'1111111F111111','I':'0E04040404040E','J':'0702020202120C','K':'11121418141211','L':'1010101010101F','M':'111B1515111111','N':'11191513111111','O':'0E11111111110E','P':'1E11111E101010','Q':'0E11111115120D','R':'1E11111E141211','S':'0F10100E01011E','T':'1F040404040404','U':'1111111111110E','V':'11111111110A04','W':'11111115151B11','X':'11110A040A1111','Y':'11110A04040404','Z':'1F01020408101F','0':'0E11131519110E','1':'040C040404040E','2':'0E11010204081F','3':'1F02040201110E','4':'02060A121F0202','5':'1F101E0101110E','6':'0608101E11110E','7':'1F010204080808','8':'0E11110E11110E','9':'0E11110F01020C','-':'0000001F000000','.':'0000000000000C',':':'000C0C000C0C00','(':'02040808080402',')':'08040202020408','%':'18190204081303','/':'00010204081000','+':'0004041F040400','=':'00001F001F0000','>':'08040201020408','<':'02040810080402',',':'00000000000C08',' ':'00000000000000' };
const text = (s, x, y, sc = 2, rgb = [235, 235, 235]) => { for (const ch of s.toUpperCase()) { const g = F[ch] ?? F[' '];
  for (let r = 0; r < 7; r++) { const bits = parseInt(g.slice(r * 2, r * 2 + 2), 16); for (let c = 0; c < 5; c++) if (bits & (16 >> c)) for (let a = 0; a < sc; a++) for (let b = 0; b < sc; b++) px(x + c * sc + a, y + r * sc + b, rgb); }
  x += 6 * sc; } };
const panel = (rows, x0, label, rng) => {
  text(label, x0 + 6, 6, 2);
  text(`WATERFALL ${fmt(rng[0])} TO ${fmt(rng[1])} DBFS (${fmt(rng[1] - rng[0])} DB)`, x0 + 6, 26, 2, [190, 190, 190]);
  // spectrum trace (true scale, the same both sides)
  const sp = specs[specs.length - 1];
  for (let j = 0; j < n; j++) { const y = HEAD + SPEC - 2 - Math.round(sp[j] * (SPEC - 4)); for (let yy = y; yy < HEAD + SPEC - 1; yy++) px(x0 + j, yy, yy === y ? [255, 255, 255] : [40, 60, 90]); }
  for (let r = 0; r < R; r++) { const row = rows[rows.length - 1 - r]; for (let j = 0; j < n; j++) px(x0 + j, HEAD + SPEC + r, LUT[row[j]]); }
};
panel(rowsO, 0, `BEFORE: TODAY  ${title}`, [last[0], last[1]]);
panel(rowsN, n + GAP, `AFTER: PROTOTYPE  ${title}`, [last[2], last[3]]);
// PNG
const raw = Buffer.alloc((W * 3 + 1) * H);
for (let y = 0; y < H; y++) { raw[y * (W * 3 + 1)] = 0; Buffer.from(img.buffer, y * W * 3, W * 3).copy(raw, y * (W * 3 + 1) + 1); }
const crcT = new Int32Array(256).map((_, k) => { let c = k; for (let i = 0; i < 8; i++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c; });
const crc = (b) => { let c = -1; for (const v of b) c = crcT[(c ^ v) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };
const chunk = (type, data) => { const l = Buffer.alloc(4); l.writeUInt32BE(data.length); const td = Buffer.concat([Buffer.from(type), data]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); };
const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(W, 0); ihdr.writeUInt32BE(H, 4); ihdr[8] = 8; ihdr[9] = 2;
writeFileSync(outPng, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]));
console.log('wrote', outPng);
