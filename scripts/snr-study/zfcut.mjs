// zf2cf32.mjs — UberSDR pcm-zstd frames (uberiq.mjs file) → cf32. usage: node zf2cf32.mjs in.zf out.cf32 [hdr=37] [be=1]
import fs from 'node:fs'; import z from 'node:zlib';
const [inp, out, hdrS = '37', beS = '1'] = process.argv.slice(2); const H = +hdrS, BE = beS === '1';
// ★ streamed (a 2 h 45 min recording is ~4 GB — readFileSync stops at 2 GiB)
const fin = fs.openSync(inp, 'r'); const size = fs.fstatSync(fin).size; const f = fs.openSync(out, 'w');
let o = 0, n = 0, first = null, samples = 0, rate = 0; const hb = Buffer.alloc(12);
const MAXF = Number(process.env.MAXF || 1e12), SKIPF = Number(process.env.SKIPF || 0); let seen = 0;
while (o + 12 <= size && n < MAXF) {
  fs.readSync(fin, hb, 0, 12, o); const len = hb.readUInt32LE(0);
  if (len <= 0 || o + 12 + len > size) break;
  const fr = Buffer.alloc(len); fs.readSync(fin, fr, 0, len, o + 12); o += 12 + len;
  if (seen++ < SKIPF) continue; let d; try { d = z.zstdDecompressSync(fr); } catch { continue; }
  if (first === null) { first = Number(d.readBigUInt64LE(4)) / 1e9; rate = d.readUInt32LE(20); }
  const m = (d.length - H) >> 1; const fl = new Float32Array(m);
  for (let i = 0; i < m; i++) fl[i] = (BE ? d.readInt16BE(H + 2 * i) : d.readInt16LE(H + 2 * i)) / 32768;
  fs.writeSync(f, Buffer.from(fl.buffer)); n++; samples += m / 2;
}
console.log(JSON.stringify({ frames: n, start: first, rate, samples, secs: samples / rate }));
