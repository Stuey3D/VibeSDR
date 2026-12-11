/**
 * ★★ V12 EXPORT FOR ANALYSIS — the shared zip / PNG / view / text utilities (src/utils/zipStore.ts, pngStore.ts,
 * analysisExport.ts). The zip must pass `unzip -t` and unpack byte for byte; the PNG must be read by a real decoder
 * (`sips` on a Mac, else the chunk CRCs + zlib inflate); the view must put the passband edges and the dial where they are.
 *   ./node_modules/.bin/esbuild scripts/test-analysis-export.ts --bundle --platform=node --format=esm --outfile=scripts/.t.mjs && node scripts/.t.mjs
 */
import { execFileSync } from 'node:child_process';
import { mkdtempSync, writeFileSync, readFileSync, rmSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { inflateSync } from 'node:zlib';
import { crc32, zipStore } from '../src/utils/zipStore';
import { encodeIndexedPng } from '../src/utils/pngStore';
import { ExportRows, renderView, spectrumCsv, analysisText, exportBaseName, freqLabel, VIEW_PALETTE } from '../src/utils/analysisExport';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { (c ? pass++ : fail++); console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const dir = mkdtempSync(join(tmpdir(), 'vibe-export-'));

console.log('── CRC-32 ──');
ok(crc32(new TextEncoder().encode('123456789')) === 0xcbf43926, 'the standard check value (0xCBF43926)');
ok(crc32(new Uint8Array(0)) === 0, 'empty = 0');
{
  const a = new TextEncoder().encode('hello '), b = new TextEncoder().encode('world');
  ok(crc32(b, crc32(a)) === crc32(new TextEncoder().encode('hello world')), 'a running CRC continues across pieces');
}

console.log('── zip (STORED) ──');
{
  const big = new Uint8Array(300_000); for (let i = 0; i < big.length; i++) big[i] = (i * 7919) & 0xff;
  const files = [
    { name: 'signal-info.txt', data: new TextEncoder().encode('Dial: 14.074 MHz\nMode: USB — “quoted” ünïcode\n') },
    { name: 'audio.wav', data: big },
    { name: 'empty.csv', data: new Uint8Array(0) },
  ];
  const z = zipStore(files, new Date(2026, 11, 11, 14, 3, 22));
  const zp = join(dir, 't.zip');
  writeFileSync(zp, z);
  let t = '';
  try { t = execFileSync('unzip', ['-t', zp], { encoding: 'utf8' }); } catch (e) { t = String((e as { stdout?: string }).stdout || e); }
  ok(/No errors detected/.test(t), '`unzip -t` passes');
  const out = join(dir, 'x'); execFileSync('unzip', ['-q', '-o', zp, '-d', out]);
  ok(files.every((f) => Buffer.compare(readFileSync(join(out, f.name)), Buffer.from(f.data)) === 0), 'every file unpacks byte for byte (incl. an empty one)');
  const l = execFileSync('unzip', ['-l', zp], { encoding: 'utf8' });
  ok(/12-11-2026 14:03/.test(l), 'the date and time are kept');
}

console.log('── PNG (indexed, stored deflate) ──');
{
  const w = 333, h = 201, px = new Uint8Array(w * h);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) px[y * w + x] = (x + y) & 0xff;
  const png = encodeIndexedPng(w, h, px, VIEW_PALETTE);
  const pp = join(dir, 't.png'); writeFileSync(pp, png);
  // chunk walk: every CRC right, IDAT inflates to (w + 1) × h with the pixels in place
  let o = 8, crcOk = true, idat: Buffer[] = [];
  const b = Buffer.from(png);
  while (o < b.length) {
    const len = b.readUInt32BE(o), type = b.toString('latin1', o + 4, o + 8);
    if (crc32(png.subarray(o + 4, o + 8 + len)) !== b.readUInt32BE(o + 8 + len)) crcOk = false;
    if (type === 'IDAT') idat.push(b.subarray(o + 8, o + 8 + len));
    o += 12 + len;
  }
  ok(crcOk, 'every chunk CRC is right');
  const raw = inflateSync(Buffer.concat(idat));
  ok(raw.length === (w + 1) * h && raw[0] === 0 && raw[1 + 5] === 5 && raw[(w + 1) * 7 + 1 + 3] === 10, 'zlib inflates it (adler-32 checked) to the rows as given');
  if (existsSync('/usr/bin/sips')) {
    const s = execFileSync('/usr/bin/sips', ['-g', 'pixelWidth', '-g', 'pixelHeight', pp], { encoding: 'utf8' });
    ok(/pixelWidth: 333/.test(s) && /pixelHeight: 201/.test(s), 'macOS ImageIO (sips) reads it: 333 × 201');
  }
}

console.log('── the view, from raw rows ──');
{
  // a 24 kHz view around 14.074 MHz, 1024 bins: noise at −120, a carrier at 14.075 MHz at −60
  const rows = new ExportRows(0);
  const n = 1024, centre = 14_074_000, span = 24_000;
  for (let k = 0; k < 120; k++) {
    const db = new Float32Array(n);
    for (let i = 0; i < n; i++) db[i] = -120 + ((i * 31 + k * 17) % 7);
    const ci = Math.floor(((14_075_000 - (centre - span / 2)) / span) * n);
    db[ci] = -60;
    rows.push(db, centre, span, 1000 + k * 250);
  }
  ok(rows.rows.length === 120, 'ExportRows keeps every row past the minimum gap');
  const r2 = new ExportRows(200); r2.push([1], 1, 1, 0); r2.push([1], 1, 1, 100); r2.push([1], 1, 1, 250);
  ok(r2.rows.length === 2, '…and skips a frame closer than 200 ms to the last kept one');
  const img = renderView({ rows: rows.rows, vfoHz: 14_074_000, passLoHz: 14_074_200, passHiHz: 14_076_900, title: 'TEST 14.074000 MHZ USB' })!;
  ok(!!img && img.width === 52 + 1024 + 12 && img.pixels.length === img.width * img.height, `an image ${img.width} × ${img.height}`);
  const L = 52, hzPx = span / 1024, x = (f: number) => L + Math.round((f - (centre - span / 2)) / hzPx);
  const col = (cx: number, c: number) => { let k = 0; for (let y = 0; y < img.height; y++) if (img.pixels[y * img.width + cx] === c) k++; return k; };
  ok(col(x(14_074_200), 4) > 200 && col(x(14_076_900), 4) > 200, 'the passband edges are drawn (blue) where they are');
  ok(col(x(14_074_000), 5) > 200, 'the dial is drawn (red) where it is');
  const wfTop = 30 + 220 + 6;
  const carrierX = x(14_075_000);
  let bright = 0; for (let dx = -1; dx <= 1; dx++) { const v = img.pixels[(wfTop + 10) * img.width + carrierX + dx]; if (v > 200) bright++; }
  ok(bright >= 1, 'the carrier is a bright line in the waterfall');
  const png = encodeIndexedPng(img.width, img.height, img.pixels, img.palette);
  writeFileSync(join(dir, 'view.png'), png);
  if (process.env.VIBE_EXPORT_OUT) writeFileSync(join(process.env.VIBE_EXPORT_OUT, 'view.png'), png);
  ok(png.length < 2_000_000, `the PNG is ${(png.length / 1024).toFixed(0)} KB`);
  const csv = spectrumCsv(rows.rows).trim().split('\n');
  ok(csv.length === 1025 && csv[0] === 'frequency_hz,last_db,mean_db,peak_db', 'CSV: a header and one line per bin');
  ok(csv.some((l) => /,-60\.0,/.test(l)), 'CSV: the carrier bin reads −60 dB');
  ok(renderView({ rows: [], vfoHz: 0, passLoHz: 0, passHiHz: 0, title: '' }) === null, 'no rows = no image');
  ok(freqLabel(14_074_000, 2000) === '14.074' && freqLabel(648_000, 5000) === '648', 'labels: MHz to the step, kHz below 1 MHz');
}

console.log('── the text file ──');
{
  const rows = new ExportRows(0); rows.push(new Float32Array(2048).fill(-110), 7_100_000, 48_000, 1);
  const base = { appName: 'VibeSDR web page', serverName: 'Test', serverKind: 'VibeServer', radio: 'RX888', vfoHz: 7_074_000,
    mode: 'usb', passLoHz: 200, passHiHz: 2900, startUtc: new Date('2026-12-11T14:03:22Z'), endUtc: new Date('2026-12-11T14:04:22Z'),
    audioFile: 'audio.wav', audioFormat: 'WAV, 16-bit PCM, 48000 Hz, mono', dsp: [{ name: 'NR', value: 'on (strength 0.6)' }],
    rows: rows.rows, imageFile: 'view.png', csvFile: 'spectrum.csv' };
  const clean = analysisText({ ...base, clean: true, nbInClean: true });
  ok(/Dial \(VFO\):\s+7\.074000 MHz \(7074000 Hz\)/.test(clean) && /Demodulator:\s+USB/.test(clean), 'dial and demodulator');
  ok(/Passband:\s+200 Hz to 2900 Hz/.test(clean) && /7\.074200 MHz .* to 7\.076900 MHz/.test(clean) && /Bandwidth:\s+2700 Hz/.test(clean), 'passband edges, absolute too, and the bandwidth');
  ok(/CLEAN copy/.test(clean) && /NOISE BLANKER was on/.test(clean) && /NR:\s+on \(strength 0\.6\)/.test(clean), 'clean: says what is excluded, the blanker, every setting');
  ok(/View span:\s+48\.000 kHz/.test(clean) && /Bins:\s+2048, 23\.44 Hz per bin/.test(clean) && /\(60\.0 s\)/.test(clean), 'the view and the times');
  const heard = analysisText({ ...base, clean: false });
  ok(/AS HEARD/.test(heard) && !/CLEAN copy/.test(heard), 'as heard: says so');
  ok(exportBaseName(14_074_000, 'usb', new Date('2026-12-11T14:03:22.123Z')) === 'VibeSDR_2026-12-11T14-03-22Z_14.074000MHz_USB_analysis', 'the file name');
}

rmSync(dir, { recursive: true, force: true });
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
