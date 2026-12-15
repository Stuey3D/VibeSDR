/**
 * test-web-client-nr.ts — the WEB client's own NR on a shared tuner (web/client/src/clientNr.ts and the audio Worker's copy
 * in audio.ts WORKER_SRC), against the wire format of android/app/src/main/cpp/vibe_nr_side.h.
 *   Run: node --no-warnings scripts/test-web-client-nr.ts
 * Proves:
 *   1. format 6 unwraps to the ordinary frame (header + the same payload) with the values (NaN carrier/SNR, a longer side
 *      block from a later version is skipped), and a short frame is refused;
 *   2. ★★★ NEVER BLIND: the client NR runs only on a frame that carried values, on mono, where the server did not already;
 *      the mode is 'client' only while the engine is loaded AND values arrived within 1 s — no engine, no values, or
 *      values gone stale for >1 s → 'server';
 *   3. the `nr` / `notch` messages carry `at` only when the page has said where (null = today's message exactly);
 *   4. the Worker's copy (a blob with no imports) parses and decides exactly as clientNr.ts does (ONE RULE, TWO READERS);
 *   5. the SIMD probe the page uses is valid WebAssembly; the committed engine module is from today's sources when built;
 *   6. ★★ b101 AGC NEW: side info v2's shelf (dB, corner) is read, a v1 frame has none; the shelf runs only when chosen,
 *      sent and not already applied; the TS shelf is the C++ one (test-hiss-ease's response figures) and the Worker's
 *      copy designs and filters exactly as clientNr.ts's HissShelf; at 0 dB the samples are untouched.
 * ★ SILENT: no audio, no network.
 */
import fs from 'node:fs';
import crypto from 'node:crypto';
import { clientNrPlan, ClientNrMode, NR_STALE_MS, clientShouldRunNr, clientShouldRunNotch, notchMsg, nrMsg, parseNrFrame,
  clientShouldRunHiss, hissDesign, HissShelf } from '../web/client/src/clientNr.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { (c ? pass++ : fail++); console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };

function frame(gainDb: number, carrierDb: number, snrDb: number, flags: number, payload = [0xfc, 1, 2, 3], sideLen = 8,
               hissDb = 0, hissHz = 0): ArrayBuffer {
  const b = new Uint8Array(8 + sideLen + payload.length);
  b[0] = 2; b[1] = 6; b[2] = 0x80; b[3] = 0xbb; b[4] = 0; b[5] = 0; b[6] = 3; b[7] = sideLen;
  const dv = new DataView(b.buffer);
  const q = (v: number) => (Number.isFinite(v) ? Math.round(v * 100) : -32768);
  dv.setInt16(8, q(gainDb), true); dv.setInt16(10, q(carrierDb), true); dv.setInt16(12, q(snrDb), true);
  b[14] = flags; b[15] = sideLen >= 12 ? 2 : 1;
  if (sideLen >= 12) { dv.setInt16(16, Math.round(hissDb * 100), true); dv.setUint16(18, hissHz, true); }
  b.set(payload, 8 + sideLen);
  return b.buffer;
}

console.log('── 1. format 6 ──');
{
  const p = parseNrFrame(frame(41.42, NaN, 12.3, 2));
  ok(!!p && Math.abs(p.side.gainDb - 41.42) < 1e-9 && Number.isNaN(p.side.carrierDb) && Math.abs(p.side.snrDb - 12.3) < 1e-9, 'the values (NaN carrier)');
  const inner = new Uint8Array(p!.inner);
  ok(inner[0] === 2 && inner[1] === 3 && new DataView(p!.inner).getUint32(2, true) === 48000, 'the inner frame header: ch, Opus, 48000');
  ok(inner.length === 10 && inner[6] === 0xfc && inner[9] === 3, 'the payload unchanged');
  const longer = parseNrFrame(frame(-3, -20.5, NaN, 3, [9, 9], 12));
  ok(!!longer && longer.side.carrierDb === -20.5 && new Uint8Array(longer.inner)[6] === 9, 'a longer side block (a later version) is skipped');
  ok(parseNrFrame(frame(0, 0, 0, 2).slice(0, 12)) === null, 'a truncated frame is refused');
  const f3 = new Uint8Array([2, 3, 0x80, 0xbb, 0, 0, 1, 2]).buffer;
  ok(parseNrFrame(f3) === null, 'a plain format-3 frame is not format 6');
}

console.log('── 2. never blind ──');
{
  const s = (flags: number) => parseNrFrame(frame(10, NaN, 20, flags))!.side;
  ok(clientShouldRunNr(s(2)) && clientShouldRunNotch(s(2)), 'mono with values: runs');
  ok(!clientShouldRunNr(null) && !clientShouldRunNotch(null), '★ no values (format 3): REFUSES');
  ok(!clientShouldRunNr(s(0)), 'stereo content: no');
  ok(!clientShouldRunNr(s(2 | 4)) && clientShouldRunNotch(s(2 | 4)), 'the server already ran NR: not again (the notch still may)');
  ok(!clientShouldRunNotch(s(2 | 8)), 'the server already ran the notch: not again');
  const m = new ClientNrMode();
  ok(m.at === 'server', 'starts on the server');
  ok(!m.frame(true, false, 0) && m.at === 'server', '★ values but no engine yet: stays on the server');
  const m0 = new ClientNrMode();
  ok(!m0.frame(false, true, 100) && !m0.frame(false, true, 5000) && m0.at === 'server', '★ the engine but never any values: stays on the server');
  ok(m.frame(true, true, 200) && m.at === 'client', 'engine + values: the client');
  ok(!m.frame(false, true, 200 + NR_STALE_MS) && m.at === 'client', 'audio without values for exactly 1 s: still client');
  ok(m.frame(false, true, 201 + NR_STALE_MS) && m.at === 'server', '★ >1 s of audio without values: back to the server');
  ok(m.frame(true, true, 3000) && m.at === 'client', 'values again: the client');
}

console.log('── 3. the messages ──');
{
  ok(JSON.stringify(nrMsg(true, 1.4, undefined, null)) === '{"type":"nr","on":true,"strength":1.4}', 'no `at` said: today\'s message exactly');
  ok(JSON.stringify(nrMsg(true, 1.4, true, 'client')) === '{"type":"nr","on":true,"strength":1.4,"auto":true,"at":"client","stereo":1}', 'with `at` (and b103 `stereo`: the page runs two ears itself)');
  // ★★★ b103 the frame plan (a TEF: plain audio, two ears LINKED, ELECTRIC NOTCH here, Adaptive aside at full quieting)
  {
    const S = (flags: number) => ({ gainDb: 0, carrierDb: 0, snrDb: 20, flags, ver: 2, hissDb: 0, hissHz: 0 });
    const W = { nr: true, strength: 0.75, auto: true, notch: true, mains: true, mainsHz: 50 };
    const tefSt = clientNrPlan(S(1 | 32 | 128), W, 2);
    ok(tefSt.stereo && tefSt.nr && tefSt.mains && !tefSt.notch, 'TEF stereo: NR linked + EN here, no LMS notch on two ears');
    ok(!clientNrPlan(S(1 | 32 | 64 | 128), W, 2).nr, 'full quieting: Adaptive stands aside');
    ok(clientNrPlan(S(1 | 32 | 64 | 128), { ...W, auto: false }, 2).nr, '…but a fixed NR the listener set still runs');
    const sdrSt = clientNrPlan(S(1), W, 2);
    ok(!sdrSt.nr && !sdrSt.mains, 'two ears WITHOUT the flag (SDR AM stereo / Binaural AM): nothing here — the server runs it');
    ok(!clientNrPlan(S(2 | 4), W, 1).nr, 'the server ran NR (4): never twice');
    const sdrMono = clientNrPlan(S(2), W, 1);
    ok(sdrMono.nr && sdrMono.notch && !sdrMono.mains, 'SDR mono: NR + notch as before, EN stays the server\'s (no 128)');
  }
  ok(JSON.stringify(notchMsg(true, null)) === '{"type":"notch","on":true}' && JSON.stringify(notchMsg(false, 'server')) === '{"type":"notch","on":false,"at":"server"}', 'the notch the same');
}

console.log('── 4. the Worker\'s copy ──');
{
  const src = fs.readFileSync(new URL('../web/client/src/audio.ts', import.meta.url), 'utf8');
  const grab = (name: string) => { const i = src.indexOf(`function ${name}(`); const j = src.indexOf('\n}\n', i); return src.slice(i, j + 2); };
  const posted: unknown[] = [];
  // eslint-disable-next-line no-new-func
  const W = new Function('self', 'Date', `const cnr = { ex: null, lastSideAt: -1e12, at: 'server' };\n${grab('cnrParse')}\n${grab('cnrFrame')}\nreturn { cnrParse, cnrFrame, cnr };`)(
    { postMessage: (m: unknown) => posted.push(m) }, { now: () => clock }) as { cnrParse: (b: ArrayBuffer) => { side: { gainDb: number; carrierDb: number; snrDb: number; flags: number }; inner: ArrayBuffer } | null; cnrFrame: (h: boolean) => void; cnr: { ex: unknown; at: string } };
  let clock = 0;
  for (const f of [frame(41.42, NaN, 12.3, 2), frame(-3, -20.5, NaN, 7, [9, 9], 12), frame(0, 0, 0, 2).slice(0, 12), frame(10, NaN, 9, 2, [1], 12, -6.25, 2000)]) {
    const a = W.cnrParse(f), b = parseNrFrame(f);
    const same = (!a && !b) || (!!a && !!b && JSON.stringify(a.side) === JSON.stringify({ gainDb: b.side.gainDb, carrierDb: b.side.carrierDb, snrDb: b.side.snrDb, flags: b.side.flags, hissDb: b.side.hissDb, hissHz: b.side.hissHz })
      && Buffer.from(a.inner).equals(Buffer.from(b.inner)));
    ok(same, `the Worker parses as clientNr.ts does (${b ? 'gain ' + b.side.gainDb : 'refused'})`);
  }
  const m = new ClientNrMode();
  const steps: Array<[boolean, boolean, number]> = [[true, false, 0], [false, true, 100], [true, true, 200], [false, true, 1200], [false, true, 1201], [true, true, 3000]];
  let agree = true;
  for (const [side, engine, t] of steps) {
    clock = t; W.cnr.ex = engine ? {} : null;
    W.cnrFrame(side); m.frame(side, engine, t);
    if (W.cnr.at !== m.at) agree = false;
  }
  ok(agree, `the Worker's freshness rule = ClientNrMode's over ${steps.length} steps (${posted.length} changes posted)`);
}

{ // ★★★ b103 the Worker's cnrPlan = clientNrPlan over every flag byte × want × channels (ONE RULE, TWO READERS)
  const src = fs.readFileSync(new URL('../web/client/src/audio.ts', import.meta.url), 'utf8');
  const grab = (name: string) => { const i = src.indexOf(`function ${name}(`); const j = src.indexOf('\n}\n', i); return src.slice(i, j + 2); };
  const P = new Function(`const cnr = { want: {} };\n${grab('cnrPlan')}\nreturn { cnrPlan, cnr };`)() as
    { cnrPlan: (side: unknown, ch: number) => null | { mains: boolean; stereo: boolean; nr: boolean; notch: boolean }; cnr: { want: unknown } };
  let same = true, n = 0;
  for (let f = 0; f < 256; f++) for (const ch of [1, 2]) for (let k = 0; k < 16; k++) {
    const want = { nr: !!(k & 1), strength: 0.5, auto: !!(k & 2), notch: !!(k & 4), mains: !!(k & 8), mainsHz: 50 };
    const side = { gainDb: 0, carrierDb: 0, snrDb: 20, flags: f, ver: 2, hissDb: 0, hissHz: 0 };
    P.cnr.want = want;
    const a = P.cnrPlan(side, ch) ?? { mains: false, stereo: false, nr: false, notch: false }, b = clientNrPlan(side, want, ch);
    const run = (x: typeof b) => x.mains || x.nr || x.notch;
    if (run(a) !== run(b) || (run(b) && (a.mains !== b.mains || a.stereo !== b.stereo || a.nr !== b.nr || a.notch !== b.notch))) same = false;
    n++;
  }
  ok(same, `the Worker's frame plan = clientNrPlan over ${n} cases`);
}
console.log('── 5. the engine module ──');
{
  const simdProbe = new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 5, 1, 96, 0, 1, 123, 3, 2, 1, 0, 10, 10, 1, 8, 0, 65, 0, 253, 15, 253, 98, 11]);
  ok(WebAssembly.validate(simdProbe), 'the page\'s SIMD probe is a valid simd128 module (node has simd)');
  const built = /VOICENR_WASM_BUILT: boolean = true|VOICENR_WASM_BUILT = true/.test(fs.readFileSync(new URL('../web/client/src/generated/voicenrWasmBuilt.ts', import.meta.url), 'utf8'));
  if (!built) console.log('  (the engine is not built yet — scripts/build-voicenr-wasm.sh needs wasi-sdk; the page then runs no NR of its own)');
  else {
    const g = fs.readFileSync(new URL('../web/client/src/generated/voicenrWasm.ts', import.meta.url), 'utf8');
    const C = 'android/app/src/main/cpp', V = `${C}/vibedsp`;
    // ★ the build's own order (build-voicenr-wasm.sh HASH): side_nr.h joined it with G (5b602cf66) but not this list, so the
    //   check could never pass again even on a fresh build
    const files = ['web/wasm/voicenr_wasm.cpp', `${V}/voice_clean.cpp`, `${C}/decoders/auto_notch.cpp`, `${V}/mains_notch.cpp`, `${V}/fft.cpp`, `${V}/side_nr.h`, `${V}/voice_clean.h`, `${V}/simd_internal.h`, `${V}/third_party/pffft/pffft.c`, `${C}/decoders/auto_notch.h`];
    const h = crypto.createHash('sha256'); for (const f of files) h.update(fs.readFileSync(new URL(`../${f}`, import.meta.url)));
    ok(g.includes(`'${h.digest('hex').slice(0, 16)}'`), 'the committed engine is built from today\'s sources');
  }
}
console.log('── 6. AGC New (the hiss ease) ──');
{
  const p = parseNrFrame(frame(10, NaN, 9, 2, [1, 2], 12, -6.25, 2000));
  ok(!!p && p.side.hissDb === -6.25 && p.side.hissHz === 2000 && p.side.ver === 2, 'v2: the shelf and its corner are read');
  const p1 = parseNrFrame(frame(10, NaN, 9, 2));
  ok(!!p1 && p1.side.hissDb === 0 && p1.side.hissHz === 0, 'a v1 frame: no shelf');
  const sd = p!.side;
  ok(clientShouldRunHiss(sd, true) && !clientShouldRunHiss(sd, false), 'runs only when the listener chose NEW');
  ok(!clientShouldRunHiss({ ...sd, flags: 2 | 16 }, true), 'not where the server already applied it');
  ok(!clientShouldRunHiss({ ...sd, hissDb: 0 }, true) && !clientShouldRunHiss(null, true), 'not at 0 dB, never without values');
  const resp = (fs: number, hz: number, g: number, f: number) => {
    const [b0, b1, b2, a1, a2] = hissDesign(fs, hz, g);
    const w = 2 * Math.PI * f / fs, c1 = Math.cos(w), s1 = Math.sin(w), c2 = Math.cos(2 * w), s2 = Math.sin(2 * w);
    const nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2), dr = 1 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
    return 10 * Math.log10((nr * nr + ni * ni) / (dr * dr + di * di));
  };
  // test-hiss-ease prints the C++ shelf at -8 dB / 2 kHz: 500 Hz -0.03, 1 kHz -0.52, 2 kHz -4.00, 4 kHz -7.51
  const r = [500, 1000, 2000, 4000].map((f) => resp(48000, 2000, -8, f));
  ok(Math.abs(r[0] + 0.03) < 0.01 && Math.abs(r[1] + 0.52) < 0.01 && Math.abs(r[2] + 4.0) < 0.01 && Math.abs(r[3] + 7.51) < 0.01,
     `the TS shelf is the C++ one (${r.map((x) => x.toFixed(2)).join(', ')} dB)`);
  const x = new Float32Array(4800); for (let i = 0; i < x.length; i++) x[i] = Math.sin(i * 0.37) * 0.3 + Math.sin(i * 1.9) * 0.2;
  const y = x.slice(); const h = new HissShelf(); h.apply(y, null, 48000, 0, 2000);
  ok(y.every((v, i) => v === x[i]), 'at 0 dB the samples are untouched');
  // the Worker's copy against clientNr.ts
  const src = fs.readFileSync(new URL('../web/client/src/audio.ts', import.meta.url), 'utf8');
  const grab = (name: string) => { const i = src.indexOf(`function ${name}(`); const j = src.indexOf('\n}\n', i); return src.slice(i, j + 2); };
  const hissDecl = src.slice(src.indexOf('const hiss = {'), src.indexOf('\n', src.indexOf('const hiss = {')));
  // eslint-disable-next-line no-new-func
  const W = new Function(`const cnr = { want: { hiss: true } };\n${hissDecl}\n${grab('hissDesign')}\n${grab('hissRun')}\n${grab('hissApply')}\nreturn { hissDesign, hissApply, cnr };`)() as
    { hissDesign: typeof hissDesign; hissApply: (l: Float32Array, r: Float32Array | null, side: unknown) => boolean; cnr: { want: { hiss: boolean } } };
  const d1 = W.hissDesign(48000, 3300, -3.5), d2 = hissDesign(48000, 3300, -3.5);
  ok(d1.every((v, i) => v === d2[i]), 'the Worker designs the shelf as clientNr.ts does');
  const a = x.slice(), b = x.slice(), ar = x.slice(), br = x.slice();
  const side2 = { ...sd, hissDb: -5.5, hissHz: 2000 };
  const ran = W.hissApply(a, ar, side2); const hs = new HissShelf(); hs.apply(b, br, 48000, -5.5, 2000);
  ok(ran && a.every((v, i) => v === b[i]) && ar.every((v, i) => v === br[i]), 'the Worker filters exactly as HissShelf (both channels)');
  W.cnr.want.hiss = false; const c = x.slice();
  ok(!W.hissApply(c, null, side2) && c.every((v, i) => v === x[i]), 'the Worker with AGC Old: untouched');
}
console.log(`web client NR: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
