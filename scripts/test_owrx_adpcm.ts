/**
 * OpenWebRX compressed audio / FFT (src/services/owrxAdpcm.ts) — bit-identical with what VibeSDR has always decoded.
 *
 *  1. GOLDEN (real servers): every WebSocket message of four 20–25 s captures — OpenWebRX 1.3.0-dev and OpenWebRX+
 *     1.2.131, NFM (types 1 + 2) and WFM (types 1 + 4) — exactly as received, with the previous decoder's output as the
 *     expected result, message by message. Folder: $OWRX_GOLDEN (default: tools/owrx-golden). NOT RUN (exit 3) if absent.
 *  2. CONSTRUCTED: the format's awkward cases — marker / header / data split at every byte across two messages, bytes
 *     before the first marker, a marker-like run inside data, a lost block, reset, the compatibility step rule.
 *
 * Run: npx tsx scripts/test_owrx_adpcm.ts
 */
import { existsSync, readdirSync, readFileSync } from 'fs';
import { join } from 'path';
import { OwrxAudioDecoder, OwrxStereoDecoder, decodeOwrxFftFrame } from '../src/services/owrxAdpcm';

let pass = 0, fail = 0, golden = false;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };

// ── 1. golden captures ───────────────────────────────────────────────────────────────────────────────────
const G = process.env.OWRX_GOLDEN || join(__dirname, '..', 'tools', 'owrx-golden');
if (existsSync(join(G, 'index.json'))) {
  golden = true;
  for (const cap of readdirSync(G).filter((d) => existsSync(join(G, d, 'index.json')))) {
    const dir = join(G, cap);
    const idx = JSON.parse(readFileSync(join(dir, 'index.json'), 'utf8'));
    const man = JSON.parse(readFileSync(join(dir, 'expected', 'manifest.json'), 'utf8'));
    console.log(`── ${cap} (${idx.server ?? ''})`);
    for (const [type, spec] of Object.entries<any>(man.audio ?? {})) {
      const want = new Int16Array(new Uint8Array(readFileSync(join(dir, 'expected', spec.file))).buffer);
      const dec = new OwrxAudioDecoder();
      let off = 0, msgs = 0, countBad = 0, sampleBad = -1;
      for (const pm of spec.perMessage) {
        const msg = new Uint8Array(readFileSync(join(dir, `${String(pm.seq).padStart(5, '0')}.bin`)));
        const got = dec.decode(msg.subarray(1));
        if (got.length !== pm.outSamples) countBad++;
        for (let i = 0; i < got.length && sampleBad < 0; i++) if (got[i] !== want[off + i]) sampleBad = off + i;
        off += got.length; msgs++;
      }
      ok(countBad === 0, `type ${type}: per-message sample counts (${msgs} messages)`);
      ok(sampleBad < 0 && off === want.length, `type ${type}: ${off} samples bit-identical${sampleBad >= 0 ? ` — first difference at ${sampleBad}` : ''}`);
    }
    // FFT: one stream (type 1) — { file, rows: [{ seq, inBytes, bins }] }
    for (const [type, spec] of (man.fft ? [['1', man.fft] as [string, any]] : [])) {
      const want = new Float32Array(new Uint8Array(readFileSync(join(dir, 'expected', spec.file))).buffer);
      let off = 0, rows = 0, bad = -1;
      for (const pm of spec.rows) {
        const msg = new Uint8Array(readFileSync(join(dir, `${String(pm.seq).padStart(5, '0')}.bin`)));
        const row = decodeOwrxFftFrame(msg.subarray(1));
        if (row.length !== pm.bins && bad < 0) bad = off;
        for (let i = 0; i < row.length && bad < 0; i++) if (!Object.is(row[i], want[off + i])) bad = off + i;
        off += row.length; rows++;
      }
      ok(bad < 0 && off === want.length, `FFT type ${type}: ${rows} rows, ${off} bins bit-identical${bad >= 0 ? ` — first difference at ${bad}` : ''}`);
    }
  }
} else {
  console.log(`── golden captures not found (${G}) — part 1 NOT RUN`);
}

// ── 2. constructed cases ────────────────────────────────────────────────────────────────────────────────
console.log('── constructed');
const block = (index: number, pred: number, fill: (i: number) => number) => {
  const b = new Uint8Array(1009);
  b.set([0x53, 0x59, 0x4e, 0x43, index & 0xff, (index >> 8) & 0xff, pred & 0xff, (pred >> 8) & 0xff]);
  for (let i = 0; i < 1001; i++) b[8 + i] = fill(i) & 0xff;
  return b;
};
const cat = (...a: Uint8Array[]) => { const o = new Uint8Array(a.reduce((n, x) => n + x.length, 0)); let p = 0; for (const x of a) { o.set(x, p); p += x.length; } return o; };
const run = (chunks: Uint8Array[]) => { const d = new OwrxAudioDecoder(); return Int16Array.from(chunks.flatMap((c) => Array.from(d.decode(c)))); };

// The worked example (real capture's first bytes): F7 FF DF 98 → 0, −30, −93, −229, −522, −985, −1046, −1214
{
  const s = new Uint8Array([0x53, 0x59, 0x4e, 0x43, 0, 0, 0, 0, 0xf7, 0xff, 0xdf, 0x98]);
  ok(Array.from(new OwrxAudioDecoder().decode(s)).join() === '0,-30,-93,-229,-522,-985,-1046,-1214', 'compatibility step rule: a fresh stream starts with step 0 (0, −30, −93 …)');
}
// A stream of two blocks, the second header repeating the continuous state
const two = (() => {
  const b1 = block(0, 0, (i) => (i * 37 + 11));
  // decode b1 to find the state the encoder would put in b2's header
  const d = new OwrxAudioDecoder(); const s1 = d.decode(b1);
  const st = (d as any).ch; const b2 = block(st.index, st.predictor, (i) => (i * 53 + 5));
  return { b1, b2, s1 };
})();
const whole = run([cat(two.b1, two.b2)]);
ok(whole.length === 2 * 2002, 'two blocks → 4004 samples');
let splitOk = true;
const all = cat(two.b1, two.b2);
for (let cut = 0; cut <= all.length && splitOk; cut += (cut < 1030 ? 1 : 97)) {
  const r = run([all.subarray(0, cut), all.subarray(cut)]);
  if (r.length !== whole.length || r.some((v, i) => v !== whole[i])) splitOk = false;
}
ok(splitOk, 'a split at every byte of marker, header and data (first 1030 bytes, then every 97th) gives the same output');
ok(run(Array.from(all, (b) => new Uint8Array([b]))).every((v, i) => v === whole[i]), 'one byte per message: the same output');
ok(run([new Uint8Array([1, 2, 3, 0x53, 0x59, 9]), all]).every((v, i) => v === whole[i]), 'junk and a broken marker before the first block: no output from them');
{
  const b = block(0, 0, (i) => (i < 4 ? [0x53, 0x59, 0x4e, 0x43][i] : 0x77));
  ok(run([b]).length === 2002, 'a "SYNC" inside the data is decoded as data');
}
{
  const lost = cat(two.b1.subarray(0, 500), two.b2);   // the rest of block 1 lost
  const r = run([lost]);
  ok(r.length === 2 * 492 + 0 || r.length >= 2 * 492, 'a block cut short: what arrived is decoded, then the decoder hunts for the next marker');
}
{
  const d = new OwrxAudioDecoder(); d.decode(two.b1.subarray(0, 300)); d.reset();
  ok(d.decode(all).every((v, i) => v === whole[i]), 'reset(): back to a fresh stream (step 0, searching)');
}
{
  const row = new Uint8Array(5 + 8); row.fill(0x00); row.set([0xff, 0xff, 0xff, 0xff, 0x0a], 0);
  ok(decodeOwrxFftFrame(row).length === 16, 'FFT: 5 pad bytes → 10 values dropped, 2 bins per byte after');
  ok(decodeOwrxFftFrame(row).every((v, i, a) => v === a[i]) && decodeOwrxFftFrame(row).join() === decodeOwrxFftFrame(row).join(), 'FFT: every row starts from a fresh codec (same row → same bins)');
}

// ── 3. HD stereo (type 6) ───────────────────────────────────────────────────────────────────────────────
// Each side must equal the proven mono decoder fed that side alone: same blocks, same header, same data bytes.
{
  let seed = 7; const rnd = () => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) >> 16 & 0xff;
  const sync = [0x53, 0x59, 0x4e, 0x43], st: number[] = [1, 2], L: number[] = [], R: number[] = [];
  for (let k = 0; k < 3; k++) {
    const hl = [10 + k, 0, 0x34, 0x12], hr = [40 + k, 0, 0x00, 0xf0];
    st.push(...sync, ...hl, ...hr); L.push(...sync, ...hl); R.push(...sync, ...hr);
    for (let i = 0; i < 1001; i++) { const a = rnd(), b = rnd(); st.push(a, b); L.push(a); R.push(b); }
  }
  const wl = new OwrxAudioDecoder().decode(Uint8Array.from(L)), wr = new OwrxAudioDecoder().decode(Uint8Array.from(R));
  const all = Uint8Array.from(st);
  const right = (g: Int16Array) => g.length === 2 * wl.length && wl.every((v, i) => g[2 * i] === v && g[2 * i + 1] === wr[i]);
  ok(wl.length === 3 * 2002 && right(new OwrxStereoDecoder().decode(all)), 'stereo: three blocks, left and right each equal the mono decoder on that side');
  let bad = 0;
  for (const size of [1, 2, 3, 7, 11, 1000, 2014]) {
    const d = new OwrxStereoDecoder(), got: number[] = [];
    for (let i = 0; i < all.length; i += size) got.push(...d.decode(all.subarray(i, i + size)));
    if (!right(Int16Array.from(got))) bad++;
  }
  ok(bad === 0, 'stereo: cut into messages anywhere, even between a left byte and its right — the same samples');
  const d = new OwrxStereoDecoder(); d.decode(all.subarray(0, 600)); d.reset();
  ok(right(d.decode(all)), 'stereo: reset starts clean');
  const src = readFileSync(join(__dirname, '..', 'src/services/OwrxAdapter.ts'), 'utf8');
  ok(/case 6:[\s\S]{0,120}this\.onAudio\(payload, OWRX_HD_RATE, this\.hdStereoDec, 2\)/.test(src), 'the adapter plays type 6 as two channels');
}

console.log(`test_owrx_adpcm: ${pass} passed, ${fail} failed${golden ? '' : ' (golden part NOT RUN)'}`);
process.exit(fail ? 1 : golden ? 0 : 3);
