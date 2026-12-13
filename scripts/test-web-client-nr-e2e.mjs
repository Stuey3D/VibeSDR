#!/usr/bin/env node
// test-web-client-nr-e2e.mjs — ★★★ b101 THE WEB PAGE'S OWN NR + AUTO NOTCH on a shared tuner, end to end in headless MUTED Edge:
// the off-air Shannon VOLMET IQ (~/VibeSDR-test-audio/offair-2026-12-02/volmet-5505.u8, upsampled ×5 here to the fake
// dongle's 240 kS/s) → a real VibeServer (shared dial, users 4, USB) → format 6 → the page's audio Worker → the WebAssembly
// engine (web/wasm/built, the simd128 build and — with WebAssembly SIMD reported missing — the scalar build).
// Proves, per build:
//   1. the page asks nrside=1, loads the engine only when NR is switched on, says "at":"client", and the server runs nothing;
//   2. ★ the engine's output = the NATIVE engine (test-nr-client-match --replay) on the same frames and values: level within
//      ±0.2 dB, noise removed within ±0.3 dB, samples within float tolerance;
//   3. ★ NEVER BLIND: with the values withheld, no frame is processed, and within ~1 s the page says "at":"server" (the
//      server then runs this listener's NR); with them back, "at":"client" again;
//   4. the auto notch runs in the page too, before NR, as on the server;
//   5. the cost, % of one core per 48 kHz stream, from the Worker's own timing.
// And in node, on the frames build 1 captured: the simd and scalar modules agree within float tolerance.
//   VIBESERVER_BIN=…/vibeserver NRM_BIN=…/test-nr-client-match node scripts/test-web-client-nr-e2e.mjs   (silent)
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';

const BIN = process.env.VIBESERVER_BIN, NRM = process.env.NRM_BIN;
const ROOT = path.resolve(new URL('..', import.meta.url).pathname);
const IQ = process.env.VIBE_NR_IQ_FILE || path.join(os.homedir(), 'VibeSDR-test-audio/offair-2026-12-02/volmet-5505.u8');
const BROWSER = process.env.EDGE || process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell';
for (const [what, p] of [['VIBESERVER_BIN', BIN], ['NRM_BIN (test-nr-client-match)', NRM], ['the off-air IQ', IQ], ['Edge', BROWSER]])
  if (!p || !fs.existsSync(p)) { console.error(`not run — no ${what}`); process.exit(3); }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
let fails = 0;
const ok = (c, what) => { console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fails++; };
const T = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-web-cnr-'));
const RATE = 240000, DIAL = 5505000, SECS = 75;

// ── the clip: 48 kS/s u8 → 240 kS/s u8, ×5 polyphase windowed sinc (20 kHz), as the dongle would deliver it ──
const clip = path.join(T, 'volmet240k.u8');
{
  const src = fs.readFileSync(IQ).subarray(0, SECS * 96000);
  const n = src.length / 2, L = 5, TAPS = 161;
  const h = new Float64Array(2 * TAPS + 1); let sum = 0;
  for (let k = -TAPS; k <= TAPS; k++) { const x = 2 * 20000 / RATE * k; const s = k === 0 ? 1 : Math.sin(Math.PI * x) / (Math.PI * x);
    const w = 0.42 + 0.5 * Math.cos(Math.PI * k / TAPS) + 0.08 * Math.cos(2 * Math.PI * k / TAPS); h[k + TAPS] = s * w; sum += h[k + TAPS]; }
  for (let k = 0; k < h.length; k++) h[k] *= L / sum;
  const out = Buffer.alloc(n * L * 2);
  for (let m = 0; m < n * L; m++) {
    let re = 0, im = 0;
    for (let k = ((m % L) + TAPS) % L - TAPS; k <= TAPS; k += L) {   // only the taps that land on a real sample
      const j = (m - k) / L; if (j < 0 || j >= n) continue;
      const g = h[k + TAPS]; re += g * (src[2 * j] - 127.5); im += g * (src[2 * j + 1] - 127.5);
    }
    out[2 * m] = Math.max(0, Math.min(255, Math.round(re + 127.5))); out[2 * m + 1] = Math.max(0, Math.min(255, Math.round(im + 127.5)));
  }
  fs.writeFileSync(clip, out);
}

const procs = [];
const rtlPort = await freePort();
procs.push(spawn(process.execPath, [path.join(ROOT, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE), '--hf', clip, '--hf-centre', String(DIAL)], { stdio: 'ignore' }));
await sleep(400);
const D = path.join(T, 'srv');
for (const d of ['data', 'run']) fs.mkdirSync(path.join(D, d), { recursive: true });
fs.writeFileSync(path.join(D, 'config.json'), JSON.stringify({ configured: true, name: 'Web client NR', locator: 'IO92nh', adminPass: 'web-cnr-admin',
  radios: [{ serial: 'webcnr', label: 'T', enabled: true, configured: true, users: 4 }] }));
const port = await freePort();
procs.push(spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE), '--freq', String(DIAL), '--mode', 'usb', '--users', '4'], {
  env: { ...process.env, VIBESERVER_CONFIG: path.join(D, 'config.json'), VIBESERVER_DATA_DIR: path.join(D, 'data'), VIBESERVER_RUNTIME_DIR: path.join(D, 'run'), HOME: D },
  stdio: ['ignore', fs.openSync(path.join(T, 'server.log'), 'w'), fs.openSync(path.join(T, 'server.log'), 'a')] }));
for (let i = 0; i < 80; i++) { try { await fetch(`http://127.0.0.1:${port}/vibeserver.json`); break; } catch { await sleep(250); } }

async function browser(tag) {
  const cdp = await freePort();
  const p = spawn(BROWSER, ['--headless=new', '--mute-audio', '--disable-audio-output', '--no-first-run', '--disable-extensions', '--autoplay-policy=no-user-gesture-required',
    `--remote-debugging-port=${cdp}`, `--user-data-dir=${path.join(T, 'browser-' + tag)}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
  procs.push(p);
  let target;
  for (let i = 0; i < 40 && !target; i++) { try { target = (await (await fetch(`http://127.0.0.1:${cdp}/json`)).json()).find((t) => t.type === 'page'); } catch { await sleep(250); } }
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((r) => (ws.onopen = r));
  let id = 0; const pending = new Map(); const errors = [];
  ws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); }
    if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text); };
  const call = (method, params = {}) => new Promise((r) => { const n = ++id; pending.set(n, r); ws.send(JSON.stringify({ id: n, method, params })); });
  const js = async (expr) => (await call('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const until = async (expr, ms = 10000) => { const end = Date.now() + ms; while (Date.now() < end) { if (await js(expr)) return true; await sleep(200); } return false; };
  const tap = async (x, y) => { for (const type of ['mousePressed', 'mouseReleased']) await call('Input.dispatchMouseEvent', { type, x, y, button: 'left', clickCount: 1 }); };
  return { ws, call, js, until, tap, errors, close: () => { try { ws.close(); } catch {} try { p.kill('SIGKILL'); } catch {} } };
}
const SNIFF = `(() => { window.__sent = []; const o = WebSocket.prototype.send;
  WebSocket.prototype.send = function (d) { try { if (typeof d === 'string') window.__sent.push(d); } catch {} return o.apply(this, arguments); }; })();`;
// ★ a browser without WebAssembly SIMD, as far as the page can tell: the 31-byte simd128 probe does not validate
const NO_SIMD = `(() => { const v = WebAssembly.validate; WebAssembly.validate = (b) => (b && b.byteLength === 31 ? false : v(b)); })();`;
/** Every tapped frame, pulled out of the page in base64 chunks: in, out, and per frame [n, gain, carrier, snr, flags, ran]. */
const PULL = (what, from, len) => `(() => { const t = window.__vibeAudio.cnrTaps; let n = 0; for (const f of t) n += f.inp.length;
  if ('${what}' === 'meta') { const m = new Float32Array(t.length * 6); t.forEach((f, i) => { const s = f.side || {}; m.set([f.inp.length, s.gainDb ?? 0, s.carrierDb ?? NaN, s.snrDb ?? NaN, s.flags ?? -1, f.ran ? 1 : 0], i * 6); });
    let b = ''; const u = new Uint8Array(m.buffer); for (let i = 0; i < u.length; i += 8192) b += String.fromCharCode.apply(null, u.subarray(i, i + 8192)); return btoa(b); }
  const all = new Float32Array(n); let p = 0; for (const f of t) { all.set(f['${what}'], p); p += f.inp.length; }
  const u = new Uint8Array(all.buffer, ${from} * 4, Math.max(0, Math.min(${len}, n - ${from})) * 4);
  let b = ''; for (let i = 0; i < u.length; i += 8192) b += String.fromCharCode.apply(null, u.subarray(i, i + 8192)); return btoa(b); })()`;
async function pull(B, what) {
  if (what === 'meta') return new Float32Array(Buffer.from(await B.js(PULL('meta', 0, 0)), 'base64').buffer.slice(0));
  const parts = []; const CH = 1 << 18;
  for (let from = 0; ; from += CH) { const b = Buffer.from(await B.js(PULL(what, from, CH)), 'base64'); if (!b.length) break; parts.push(b); if (b.length < CH * 4) break; }
  const all = Buffer.concat(parts); return new Float32Array(all.buffer, all.byteOffset, all.length / 4);
}

const pw = (x, a, n) => { let e = 0; for (let i = a; i < a + n; i++) e += x[i] * x[i]; return e / n; };
const db = (r) => 10 * Math.log10(Math.max(r, 1e-30));
/** level (loudest 30 % of 20 ms frames of the input) and noise removed (signal-free: quietest 20 %, no louder within ±8). */
function judge(inp, out) {
  const F = 960, pr = []; for (let a = 0; a + F <= inp.length; a += F) pr.push(pw(inp, a, F));
  const so = [...pr].sort((a, b) => a - b); const q20 = so[Math.floor(so.length / 5)], q70 = so[Math.floor(so.length * 0.7)];
  let ls = 0, ns = 0, pq = 0, rq = 0, nq = 0;
  for (let i = 8; i + 8 < pr.length; i++) {
    if (pr[i] >= q70) { ls += pw(out, i * F, F); ns++; }
    let quiet = true; for (let j = i - 8; j <= i + 8 && quiet; j++) quiet = pr[j] <= q20;
    if (quiet) { pq += pw(out, i * F, F); rq += pr[i]; nq++; }
  }
  return { level: db(ls / Math.max(1, ns)), removed: db(pq / Math.max(rq, 1e-30)), quietFrames: nq };
}

const results = {};
for (const build of ['simd', 'scalar']) {
  console.log(`── the ${build} engine ──`);
  const B = await browser(build);
  try {
    await B.call('Runtime.enable'); await B.call('Page.enable');
    await B.call('Page.addScriptToEvaluateOnNewDocument', { source: SNIFF + (build === 'scalar' ? NO_SIMD : '') });
    await B.call('Page.navigate', { url: `http://127.0.0.1:${port}/` });
    await B.until(`!!document.getElementById("btnConnect")`);
    await B.js(`document.getElementById("btnConnect").click(); 1`);
    await B.until(`!!document.getElementById("audioGate")`, 20000);
    for (let i = 0; i < 6; i++) {
      const at = await B.js(`(() => { const b = document.querySelector("#audioGate button"); if (!b) return null; const r = b.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()`);
      if (!at) break;
      await B.tap(at[0], at[1]);
      if (await B.until(`!document.getElementById("audioGate")`, 3000)) break;
    }
    ok(await B.until(`!!window.__vibeAudio && /nrside=1/.test(window.__vibeAudio.url || '')`, 15000), 'the audio socket asked nrside=1');
    ok(await B.js(`window.__vibeAudio.cnrBuild === ''`), 'no engine fetched before NR is switched on');
    // ★ the tap first, so the page's engine and the native one start on the SAME frame (the first the page runs)
    await B.js(`window.__vibeAudio.debugClientNr({ tap: true }); 1`);
    // ★ NR on at 75 % (the slider, as a listener would)
    await B.js(`(() => { const e = document.getElementById("nr"); e.value = "75"; e.dispatchEvent(new Event("input", { bubbles: true })); return 1; })()`);
    ok(await B.until(`window.__vibeAudio.cnrBuild === '${build}'`, 15000), `the ${build} engine loaded (${await B.js('window.__vibeAudio.cnrBuild')})`);
    ok(await B.until(`window.__vibeAudio.cnrAt === 'client'`, 15000), 'the page runs the NR ("at":"client")');
    ok(await B.until(`window.__sent.some(s => /"type":"nr"/.test(s) && /"at":"client"/.test(s))`, 5000), '…and told the server so');
    // ★★★ the page is always new: EVERY nr it sent — the first included — carries `at`, so the server never takes it for
    //     an older app (whose nr moves the older apps' shared master — Stuart 12-03)
    ok(await B.js(`(() => { const n = window.__sent.filter(s => /"type":"nr"/.test(s)); return n.length > 0 && n.every(s => /"at":"(client|server)"/.test(s)); })()`),
       `every nr the page sent carries "at" (first: ${await B.js(`window.__sent.find(s => /"type":"nr"/.test(s)) || ''`)})`);
    await sleep(40000);
    await B.js(`window.__vibeAudio.debugClientNr({ tap: false }); 1`);
    let meta = await pull(B, 'meta'), inp = await pull(B, 'inp'), out = await pull(B, 'out');
    // ★ from the first frame the page ran (before it, the engine was still loading — those frames were not touched)
    { let f0 = 0, s0 = 0; while (f0 < meta.length / 6 && !meta[f0 * 6 + 5]) { s0 += meta[f0 * 6]; f0++; }
      ok(f0 < 150, `the engine ran from frame ${f0} of the tap (${(s0 / 48000).toFixed(2)} s after NR was switched on)`);
      meta = meta.slice(f0 * 6); inp = inp.slice(s0); out = out.slice(s0); }
    const frames = meta.length / 6;
    let withSide = 0, ran = 0, srvNr = 0;
    for (let i = 0; i < frames; i++) { if (meta[i * 6 + 4] >= 0) withSide++; if (meta[i * 6 + 5]) ran++; if (meta[i * 6 + 4] >= 0 && (meta[i * 6 + 4] & 4)) srvNr++; }
    ok(frames > 1500 && withSide === frames && ran === frames && srvNr === 0,
       `${frames} frames tapped: ${withSide} with values, ${ran} run by the page, ${srvNr} already done by the server (want all, all, 0)`);
    // ★ the same frames through the NATIVE engine
    const dir = path.join(T, build); fs.mkdirSync(dir);
    fs.writeFileSync(path.join(dir, 'in.f32'), Buffer.from(inp.buffer, inp.byteOffset, inp.byteLength));
    const side = new Float32Array(frames * 5); for (let i = 0; i < frames; i++) side.set(meta.subarray(i * 6, i * 6 + 5), i * 5);
    fs.writeFileSync(path.join(dir, 'side.f32'), Buffer.from(side.buffer));
    const r = spawnSync(NRM, ['--replay', dir, String(75 / 80), '0', '1', '0']);   // vfoDsp.ts nrStrength(75) = 75/80
    ok(r.status === 0, 'the native engine replayed the frames');
    const nat = new Float32Array(fs.readFileSync(path.join(dir, 'native.f32')).buffer.slice(0));
    let se = 0, ss = 0, mx = 0; for (let i = 0; i < nat.length; i++) { const d = out[i] - nat[i]; se += d * d; ss += nat[i] * nat[i]; mx = Math.max(mx, Math.abs(d)); }
    const jb = judge(inp, out), jn = judge(inp, nat);
    console.log(`     page: level ${jb.level.toFixed(2)} dB, removed ${jb.removed.toFixed(2)} dB | native: level ${jn.level.toFixed(2)}, removed ${jn.removed.toFixed(2)} | diff/signal ${db(se / ss).toFixed(1)} dB, max |diff| ${mx.toExponential(1)} (${jb.quietFrames} pause frames)`);
    ok(Math.abs(jb.level - jn.level) <= 0.2, `level = native within ±0.2 dB (${(jb.level - jn.level).toFixed(3)})`);
    ok(Math.abs(jb.removed - jn.removed) <= 0.3, `noise removed = native within ±0.3 dB (${(jb.removed - jn.removed).toFixed(3)})`);
    ok(db(se / ss) < -60, `the samples agree with native (diff/signal ${db(se / ss).toFixed(1)} dB, max |diff| ${mx.toExponential(1)})`);
    let pk = 0; for (const v of out) pk = Math.max(pk, Math.abs(v));
    ok(pk <= 1.0, `never over 0 dBFS (peak ${pk.toFixed(3)})`);
    results[build] = { cpu: await B.until(`window.__vibeAudio.cnrCpuPct >= 0`, 5000) ? await B.js('window.__vibeAudio.cnrCpuPct') : NaN, inp, meta };
    console.log(`     cost: ${results[build].cpu.toFixed(3)} % of one core per 48 kHz stream`);

    // ★★★ NEVER BLIND: withhold the values
    await B.js(`window.__sent.length = 0; window.__vibeAudio.debugClientNr({ tap: true, dropSide: true }); 1`);
    const t0 = Date.now();
    ok(await B.until(`window.__vibeAudio.cnrAt === 'server'`, 4000), `values withheld → "at":"server" after ${((Date.now() - t0) / 1000).toFixed(1)} s`);
    ok(await B.until(`window.__sent.some(s => /"type":"nr"/.test(s) && /"at":"server"/.test(s))`, 3000), '…and the server is asked to run this listener\'s NR');
    await sleep(1500);
    const refused = await B.js(`(() => { const t = window.__vibeAudio.cnrTaps; return { n: t.length, ran: t.filter(f => f.ran).length, side: t.filter(f => f.side).length }; })()`);
    ok(refused.n > 50 && refused.ran === 0 && refused.side === 0, `★ ${refused.n} frames without values: the page processed NONE of them (${refused.ran})`);
    await B.js(`window.__vibeAudio.debugClientNr({ tap: false, dropSide: false }); 1`);
    ok(await B.until(`window.__vibeAudio.cnrAt === 'client'`, 4000), 'values back → "at":"client" again');

    // ★ the auto notch in the page, before NR
    await B.js(`window.__sent.length = 0; document.getElementById("notch")?.click(); 1`);
    ok(await B.until(`window.__sent.some(s => /"type":"notch"/.test(s) && /"on":true/.test(s) && /"at":"client"/.test(s))`, 4000), 'the auto notch: on, "at":"client"');
    await sleep(800);
    await B.js(`window.__vibeAudio.debugClientNr({ tap: true }); 1`);
    await sleep(8000);
    await B.js(`window.__vibeAudio.debugClientNr({ tap: false }); 1`);
    {
      const meta2 = await pull(B, 'meta'), inp2 = await pull(B, 'inp'), out2 = await pull(B, 'out');
      const fr = meta2.length / 6; const sd = new Float32Array(fr * 5); for (let i = 0; i < fr; i++) sd.set(meta2.subarray(i * 6, i * 6 + 5), i * 5);
      const dir2 = path.join(T, build + '-notch'); fs.mkdirSync(dir2);
      fs.writeFileSync(path.join(dir2, 'in.f32'), Buffer.from(inp2.buffer, inp2.byteOffset, inp2.byteLength)); fs.writeFileSync(path.join(dir2, 'side.f32'), Buffer.from(sd.buffer));
      // the page's engine was already running when the notch came on: the native one starts fresh, so compare after both settle (2 s)
      spawnSync(NRM, ['--replay', dir2, String(75 / 80), '0', '1', '1']);
      const nat2 = new Float32Array(fs.readFileSync(path.join(dir2, 'native.f32')).buffer.slice(0));
      let a = 0, b = 0; for (let i = 96000; i < nat2.length; i++) { a += out2[i] * out2[i]; b += nat2[i] * nat2[i]; }
      ok(Math.abs(db(a / b)) <= 0.2, `notch → NR in the page = native notch → NR (level ${db(a / b).toFixed(3)} dB after 2 s)`);
    }
    ok(B.errors.length === 0, `no page errors (${B.errors.slice(0, 2).join(' | ')})`);
  } finally { B.close(); }
}

// ── the MAIN-THREAD path (a plain-http LAN page: no AudioWorklet / WebCodecs → the WASM Opus decoder → _playPcm) ──
{
  console.log('── the main-thread path (#legacyaudio + #wasmopus, as a plain-http LAN page plays) ──');
  const B = await browser('main');
  try {
    await B.call('Runtime.enable'); await B.call('Page.enable');
    await B.call('Page.addScriptToEvaluateOnNewDocument', { source: SNIFF });
    await B.call('Page.navigate', { url: `http://127.0.0.1:${port}/#legacyaudio,wasmopus` });
    await B.until(`!!document.getElementById("btnConnect")`);
    await B.js(`document.getElementById("btnConnect").click(); 1`);
    await B.until(`!!document.getElementById("audioGate")`, 20000);
    for (let i = 0; i < 6; i++) {
      const at = await B.js(`(() => { const b = document.querySelector("#audioGate button"); if (!b) return null; const r = b.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()`);
      if (!at) break;
      await B.tap(at[0], at[1]);
      if (await B.until(`!document.getElementById("audioGate")`, 3000)) break;
    }
    ok(await B.until(`!!window.__vibeAudio && !window.__vibeAudio.worker && /nrside=1/.test(window.__vibeAudio.url || '')`, 15000), 'no Worker, and the socket asked nrside=1');
    await B.js(`(() => { const e = document.getElementById("nr"); e.value = "75"; e.dispatchEvent(new Event("input", { bubbles: true })); return 1; })()`);
    ok(await B.until(`!!window.__vibeAudio.cnrEngine && window.__vibeAudio.cnrAt === 'client'`, 15000), 'the page\'s own engine on the main thread: "at":"client"');
    ok(await B.js(`(() => { const n = window.__sent.filter(s => /"type":"nr"/.test(s)); return n.length > 0 && n.every(s => /"at":"(client|server)"/.test(s)); })()`), 'every nr carries "at"');
    ok(B.errors.length === 0, `no page errors (${B.errors.slice(0, 2).join(' | ')})`);
  } finally { B.close(); }
}

// ── the two builds on the SAME frames, in node ──
{
  console.log('── simd vs scalar on the same frames (node) ──');
  const { inp, meta } = results.simd;
  const run = async (f) => {
    const { instance } = await WebAssembly.instantiate(fs.readFileSync(path.join(ROOT, 'web/wasm/built', f)), {});
    const ex = instance.exports; if (ex._initialize) ex._initialize();
    const h = ex.vnr_create(48000); const out = new Float32Array(inp.length); let p = 0;
    for (let i = 0; i < meta.length / 6; i++) {
      const n = meta[i * 6]; const ptr = ex.vnr_buffer(h, n);
      ex.vnr_set(h, 75 / 80, 0, meta[i * 6 + 1], meta[i * 6 + 2], meta[i * 6 + 3], meta[i * 6 + 4] & 1);
      new Float32Array(ex.memory.buffer, ptr, n).set(inp.subarray(p, p + n));
      ex.vnr_process(h, n, 1, 0);
      out.set(new Float32Array(ex.memory.buffer, ptr, n), p); p += n;
    }
    return out;
  };
  const a = await run('voicenr-simd.wasm'), b = await run('voicenr-scalar.wasm');
  let se = 0, ss = 0, mx = 0; for (let i = 0; i < a.length; i++) { const d = a[i] - b[i]; se += d * d; ss += b[i] * b[i]; mx = Math.max(mx, Math.abs(d)); }
  ok(mx < 1e-3 && db(se / ss) < -80, `simd and scalar agree within float tolerance (max |diff| ${mx.toExponential(1)}, diff/signal ${db(se / ss).toFixed(1)} dB)`);
}
console.log(`  cost per 48 kHz stream (Edge, this Mac): simd ${results.simd?.cpu?.toFixed(3)} %, scalar ${results.scalar?.cpu?.toFixed(3)} % of one core`);
for (const p of procs) try { p.kill('SIGKILL'); } catch {}
await sleep(300);
if (!fails) try { fs.rmSync(T, { recursive: true, force: true }); } catch {} else console.log(`  (left for inspection: ${T})`);
console.log(fails ? `FAIL  web client NR: ${fails} failed` : 'ok  web client NR (Edge, end to end)');
process.exit(fails ? 1 : 0);
