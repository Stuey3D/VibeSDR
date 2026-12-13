// test-server-paging.mjs — ★★★ b104 POCSAG / FLEX PAGING ON A VIBESERVER, through the REAL binary (Stuart 12-13: "Paging
// decoder: Off / Admin only / Everybody", default Off, no middle ground; vibe_paging_gate.h). A fake rtl_tcp replays
// test-paging's synthetic POCSAG 1200 clip (our own transmitter: "VIBE PAGE TEST ALPHA" to 1234567 and "0123456789" to
// 654321, 25 kHz above the clip's centre). Pinned:
//   1. OFF (the default): no `paging` anywhere — vibeserver.json, hwinfo (the signed-in owner's too), decoderInput — and the
//      owner's attach is refused;
//   2. ADMIN ONLY, a shared dial: a listener who is not signed in sees NO trace (no `paging` in vibeserver.json or hwinfo,
//      a refusal that does not name it, no frame of the owner's run on their decoder socket, raw IQ refusal that does not
//      name PAGE); the owner signs in → hwinfo offers PAGE with its modes, the attach runs, the pages arrive WITH their
//      text; the audio of the one pipeline is silent while PAGE runs;
//   3. EVERYBODY: a listener who never signed in gets the key, starts it, and reads the pages, text and all;
//   4. a PER-LISTENER radio (range-locked), Admin only: the owner's own audio is silent while PAGE runs, another listener's
//      is not; never in the gallery (no file under the data folder holds a page).
// Silent: the audio frames are decoded and measured, never played.
//   VIBESERVER_BIN=…/vibeserver VIBE_PAGING_CLIP=…/clip.cu8 node scripts/test-server-paging.mjs   (test-paging clip clip.cu8 288000 30)
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
const CLIP = process.env.VIBE_PAGING_CLIP || '';
if (!BIN || !fs.existsSync(BIN) || !CLIP || !fs.existsSync(CLIP)) {
  console.log('   not run — set VIBESERVER_BIN and VIBE_PAGING_CLIP (make one: test-paging clip clip.cu8 288000 30)');
  process.exit(3);
}
const RATE = 288000, PASS = 'paging-test-admin';
/* ★★★ b104 THE VFO PAGE SETS (src/services/paging.ts PAGING_DEMOD / PAGING_PASSBAND — read from the one copy; the app and
 *  the web page send exactly this tune when PAGE is pressed: pagingVfoFor). */
const pagingSrc = fs.readFileSync(path.join(root, 'src/services/paging.ts'), 'utf8');
const PB = /export const PAGING_PASSBAND[^=]*=\s*\[\s*(-?\d+)\s*,\s*(-?\d+)\s*\]/.exec(pagingSrc);
const PDEMOD = /export const PAGING_DEMOD = '(\w+)'/.exec(pagingSrc)?.[1];
if (!PB || !PDEMOD) { console.log('   FAIL paging.ts: PAGING_PASSBAND / PAGING_DEMOD not found'); process.exit(1); }
const PAGING_LO = Number(PB[1]), PAGING_HI = Number(PB[2]);
/** What the PAGE key does to the VFO (pagingVfoFor): NFM at the paging width. */
const pagingTune = (L) => L.spec.send({ type: 'tune', frequency: DIAL, mode: PDEMOD, low_cut: PAGING_LO, high_cut: PAGING_HI });
const DIAL = 153350000;   // ★ the clip's channel is 25 kHz above its centre
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const until = async (f, ms) => { for (let i = 0; i < ms / 200; i++) { if (await f()) return true; await sleep(200); } return !!(await f()); };

function ws(port, pathq) {
  const key = crypto.randomBytes(16).toString('base64');
  const s = net.connect(port, '127.0.0.1');
  const st = { bin: [], txt: [], open: false };
  let hs = false, buf = Buffer.alloc(0);
  s.on('connect', () => s.write(`GET ${pathq} HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
  s.on('error', () => {});
  s.on('data', (d) => {
    buf = Buffer.concat([buf, d]);
    if (!hs) { const j = buf.indexOf('\r\n\r\n'); if (j < 0) return; hs = true; st.open = true; buf = buf.subarray(j + 4); }
    for (;;) {
      if (buf.length < 2) break;
      const op = buf[0] & 0x0f; let len = buf[1] & 0x7f, off = 2;
      if (len === 126) { if (buf.length < 4) break; len = buf.readUInt16BE(2); off = 4; }
      else if (len === 127) { if (buf.length < 10) break; len = Number(buf.readBigUInt64BE(2)); off = 10; }
      if (buf.length < off + len) break;
      const p = buf.subarray(off, off + len); buf = buf.subarray(off + len);
      if (op === 0x9) { const q = Buffer.alloc(6 + p.length); q[0] = 0x8a; q[1] = 0x80 | p.length; q.writeUInt32BE(0, 2); p.copy(q, 6); s.write(q); continue; }
      if (op === 0x2 && !st.dropBin) st.bin.push(Buffer.from(p));
      if (op === 0x1) st.txt.push(p.toString());
    }
  });
  st.send = (o) => {
    const b = Buffer.from(JSON.stringify(o));
    const h = Buffer.alloc(b.length < 126 ? 6 : 8);
    h[0] = 0x81;
    if (b.length < 126) { h[1] = 0x80 | b.length; h.writeUInt32BE(0, 2); } else { h[1] = 0x80 | 126; h.writeUInt16BE(b.length, 2); h.writeUInt32BE(0, 4); }
    s.write(Buffer.concat([h, b]));
  };
  const keep = setInterval(() => { if (st.open) st.send({ type: 'ping' }); }, 8000);
  s.on('close', () => clearInterval(keep));
  st.close = () => { clearInterval(keep); try { s.write(Buffer.from([0x88, 0x80, 0, 0, 0, 0])); } catch {} s.end(); };
  return st;
}
const jsons = (st, type) => st.txt.filter((t) => t.includes(`"type":"${type}"`)).map((t) => { try { return JSON.parse(t); } catch { return null; } }).filter(Boolean);
const lastOf = (st, type) => jsons(st, type).at(-1) || null;
const text01 = (st) => st.bin.filter((b) => b[0] === 0x01 && b.length >= 13).map((b) => b.subarray(13, 13 + b.readUInt32BE(9)).toString()).join('');
/** Everything a socket was sent, as one string — for "no trace" checks. */
const everything = (st) => st.txt.join('\n') + '\n' + st.bin.map((b) => b.toString('latin1')).join('\n');
const TRACE = /paging|pocsag|flex|PAGE\b|1234567|VIBE PAGE TEST/i;

/** Audio frames → the left channel's RMS ([1] codec: 0 PCM, 3 Opus — decoded with the web client's own decoder). */
async function rmsOf(bins) {
  let e = 0, n = 0, dec = null;
  for (const b of bins) {
    if (b.length < 7) continue;
    if (b[1] === 0) { const ch = b[0] || 1, k = (b.length - 6) / 2; for (let i = 0; i < k; i += ch) { const v = b.readInt16LE(6 + 2 * i) / 32768; e += v * v; n++; } continue; }
    if (b[1] !== 3) continue;
    if (!dec) { const { OpusDecoder } = await import('opus-decoder'); dec = new OpusDecoder({ channels: 2 }); await dec.ready; }
    let r; try { r = dec.decodeFrame(new Uint8Array(b.subarray(6))); } catch { continue; }
    if (r && r.samplesDecoded) for (let i = 0; i < r.samplesDecoded; i++) { const v = r.channelData[0][i]; e += v * v; n++; }
  }
  try { dec?.free(); } catch {}
  return n > 4800 ? Math.sqrt(e / n) : NaN;
}

async function server(args, tag, radioExtra = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `vs-paging-${tag}-`));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({
    configured: true, name: 'Paging test', locator: 'IO92nh', adminPass: PASS,
    radios: [{ serial: `paging-${tag}`, label: 'Test radio', enabled: true, configured: true, ...radioExtra }],
  }));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE),
                                       '--hf', CLIP, '--hf-centre', String(DIAL - 25000)], { stdio: 'ignore' });
  await sleep(400);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
                VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const log = fs.openSync(path.join(dir, 'server.log'), 'w');
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE), '--admin-pass', PASS, ...args],
                    { env, stdio: ['ignore', log, log] });
  const getJson = async (p) => { try { const r = await fetch(`http://127.0.0.1:${port}${p}`, { signal: AbortSignal.timeout(3000) }); return await r.json(); } catch { return null; } };
  const getText = async (p) => { try { const r = await fetch(`http://127.0.0.1:${port}${p}`, { signal: AbortSignal.timeout(3000) }); return await r.text(); } catch { return ''; } };
  const status = () => getJson('/vibeserver.json');
  await until(async () => !!(await status()), 15000);
  return { port, dir, status, getJson, getText, stop: () => { srv.kill('SIGTERM'); rtl.kill('SIGTERM'); } };
}
async function listener(port, sid, dial = DIAL, mode = 'nfm', lo = null, hi = null) {
  const L = {};
  L.spec = ws(port, `/ws/user-spectrum?user_session_id=${sid}&bins=256&proto=1`);
  await sleep(400);
  L.aud = ws(port, `/ws/audio?user_session_id=${sid}`);
  L.dx = ws(port, `/ws/dxcluster?user_session_id=${sid}`);
  await sleep(400);
  L.spec.send({ type: 'tune', frequency: dial, mode, low_cut: lo ?? (mode === 'nfm' ? PAGING_LO : mode === 'usb' ? 50 : -5000), high_cut: hi ?? (mode === 'nfm' ? PAGING_HI : mode === 'usb' ? 2700 : 5000) });
  await until(() => !!lastOf(L.spec, 'hwinfo'), 5000);
  await sleep(600);
  return L;
}
async function signIn(S, sock) {
  const nonce = (await S.getJson('/vibeserver/auth'))?.nonce || '';
  sock.send({ type: 'admin_unlock', nonce, token: crypto.createHmac('sha256', PASS).update(nonce).digest('hex') });
  return until(() => sock.txt.some((m) => m.includes('"type":"admin","ok":true')), 4000);
}
const close = (L) => { for (const k of ['spec', 'aud', 'dx']) L[k]?.close(); };
const refusal = (st) => jsons(st, 'decoder_refused').at(-1) || null;
const attachPaging = (L) => L.dx.send({ type: 'audio_extension_attach', extension_name: 'paging', mode: 'auto' });
const gotPages = (st) => /\[POCSAG 1200 · 1234567 · F3\] VIBE PAGE TEST ALPHA/.test(text01(st)) && /\[POCSAG 1200 · 0654321 · F0\] 0123456789/.test(text01(st));
const offered = (st) => { const h = lastOf(st, 'hwinfo'); return !!h && h.paging === true && Array.isArray(h.pagingModes) && h.pagingModes.length > 0; };
const decIn = (h) => JSON.stringify(h?.decoderInput ?? {});
/** The audio a socket is sent over `ms`, as RMS — the frames before it dropped. */
async function audioRms(L, ms) { L.aud.bin.length = 0; await sleep(ms); return rmsOf(L.aud.bin.slice()); }

// ── 1. OFF (the default) ──
{
  console.log('── Off (the default): nobody, the owner included ──');
  const S = await server(['--freq', String(DIAL), '--mode', 'nfm', '--users', '4'], 'off', { users: 4 });
  try {
    const st = await S.status();
    ok(st && !('paging' in st) && !('pagingModes' in st) && !/paging/.test(JSON.stringify(st)), 'vibeserver.json: no paging, anywhere in it');
    const O = await listener(S.port, 'pgoff-own');
    ok(await signIn(S, O.spec), 'the owner signs in');
    await sleep(800);
    ok(!offered(O.spec) && !/paging/.test(decIn(lastOf(O.spec, 'hwinfo'))), 'the signed-in owner: no PAGE key in hwinfo (Off = nobody)');
    attachPaging(O);
    ok(await until(() => !!refusal(O.dx), 4000), 'the owner’s attach is refused');
    await sleep(3000);
    ok(!/POCSAG/.test(text01(O.dx)), '…and decodes nothing');
    close(O);
  } finally { S.stop(); }
}

// ── 2. ADMIN ONLY, a shared dial ──
{
  console.log('── Admin only, a shared dial (one pipeline, 4 listeners) ──');
  const S = await server(['--freq', String(DIAL), '--mode', 'nfm', '--users', '4'], 'adm', { users: 4, blockedModes: 'paging+owner' });
  try {
    const st = await S.status();
    ok(st && !/paging|pocsag/i.test(JSON.stringify(st)), 'vibeserver.json (anybody can read it): no trace of paging');
    const G = await listener(S.port, 'pgadm-gst');
    const O = await listener(S.port, 'pgadm-own');
    ok(!offered(G.spec) && !/paging/.test(decIn(lastOf(G.spec, 'hwinfo'))), 'a listener: no PAGE key, no `paging` in decoderInput');
    ok(!offered(O.spec), 'the owner before signing in: no key either');
    attachPaging(G);
    ok(await until(() => !!refusal(G.dx), 4000), 'a listener’s hand-rolled attach is refused (the server never trusts the client)');
    const r = refusal(G.dx);
    ok(r && !/pag|pocsag|flex/i.test(r.message || '') && !/pag/i.test(r.reason || ''), `…in words that do not name it: "${r && r.message}"`);
    ok(await signIn(S, O.spec), 'the owner signs in');
    ok(await until(() => offered(O.spec), 4000), 'the owner: hwinfo now offers PAGE, with its modes (AUTO first)');
    ok(lastOf(O.spec, 'hwinfo')?.pagingModes?.[0]?.id === 'auto' && /paging/.test(decIn(lastOf(O.spec, 'hwinfo'))), '…AUTO first; decoderInput lists paging for the owner');
    ok(!offered(G.spec), '…and still nothing for the listener');
    const before = await audioRms(O, 2500);
    ok(before > 1e-3, `the dial's audio before PAGE: not silent (rms ${before.toExponential(2)})`);
    G.dx.bin.length = 0; G.dx.txt.length = 0;
    attachPaging(O);
    ok(await until(() => gotPages(O.dx), 25000), 'the owner: both pages, WITH their text (Admin only = the owner sees everything)');
    if (!gotPages(O.dx)) console.log('      [debug] lines:', JSON.stringify(text01(O.dx).slice(0, 400)));
    const sts = jsons(O.dx, 'paging_status');
    ok(sts.some((x) => /POCSAG 1200/.test(JSON.stringify(x))), `paging_status: AUTO named "POCSAG 1200" (${sts.length} status messages)`);
    const during = await audioRms(O, 2500), duringG = await audioRms(G, 2500);
    ok(during === 0 || during < 1e-5, `one pipeline: the owner's audio is silent while PAGE runs (rms ${during})`);
    ok(duringG === 0 || duringG < 1e-5 || Number.isNaN(duringG), `…the shared dial's stream is silent for every listener of it (rms ${duringG})`);
    G.spec.send({ type: 'iqout', on: 1, rate: 48000 });
    await sleep(1500);
    const iq = lastOf(G.spec, 'iqout');
    ok(!iq || !/PAGE|pag/i.test(iq.why || ''), `a listener's raw IQ out refusal (if any) does not name PAGE: ${JSON.stringify(iq && iq.why)}`);
    await sleep(3000);
    ok(!TRACE.test(everything(G.dx)), '★ the listener’s decoder socket was sent NO trace — no page, no state, no paging_status');
    { const m = /.{0,80}(paging|pocsag|1234567).{0,80}/i.exec(everything(G.spec));
      ok(!m, `★ …nor their spectrum socket${m ? ' — found: ' + JSON.stringify(m[0]) : ''}`); }
    O.dx.send({ type: 'audio_extension_detach' });
    await sleep(1500);
    const after = await audioRms(O, 2500);
    ok(after > 1e-3, `PAGE closed: the audio is back (rms ${after.toExponential(2)})`);
    close(O); close(G);
    const gal = (d) => { try { return fs.readdirSync(d, { recursive: true }).some((f) => { try { const x = path.join(d, f); if (/geoip/i.test(f)) return false; /* ★ the GeoIP download is somebody else's data (it can hold any digits) */ return fs.statSync(x).isFile() && /VIBE PAGE TEST|1234567/.test(fs.readFileSync(x, 'latin1')); } catch { return false; } }); } catch { return false; } };
    ok(!gal(path.join(S.dir, 'data')), '★ never in the gallery or a file (nothing under the data folder holds a page)');
  } finally { S.stop(); }
}

// ── 3. EVERYBODY ──
{
  console.log('── Everybody: a listener who never signed in ──');
  const S = await server(['--freq', String(DIAL), '--mode', 'nfm', '--users', '1'], 'all', { blockedModes: 'paging+owner,paging+public' });
  try {
    const st = await S.status();
    ok(st && !/paging/.test(JSON.stringify(st)), 'vibeserver.json still says nothing (the key comes in hwinfo)');
    const L = await listener(S.port, 'pgall-1');
    ok(await until(() => offered(L.spec), 4000), 'a listener (not signed in): hwinfo offers PAGE');
    attachPaging(L);
    ok(await until(() => gotPages(L.dx), 25000), 'they start it and read both pages, text and all');
    L.dx.send({ type: 'audio_extension_attach', extension_name: 'paging', mode: 'auto', vfo: 'B' });
    ok(await until(() => !!refusal(L.dx), 4000), 'VFO B: refused');
    close(L);
  } finally { S.stop(); }
}

// ── 4. A PER-LISTENER radio (range-locked), Admin only ──
{
  console.log('── a range-locked radio (per-listener channels), Admin only ──');
  const C = DIAL - 25000;
  const S = await server(['--freq', String(C), '--lock-freq', String(C), '--users', '4', '--mode', 'nfm', '--idle-grace', '0'], 'lock',
                         { users: 4, blockedModes: 'paging+owner' });
  try {
    const O = await listener(S.port, 'pglck-own', DIAL);
    const G = await listener(S.port, 'pglck-gst', DIAL);
    ok(await signIn(S, O.spec), 'the owner signs in');
    ok(await until(() => offered(O.spec), 4000) && !offered(G.spec), 'the key: the owner’s, not the listener’s');
    attachPaging(O);
    ok(await until(() => gotPages(O.dx), 25000), 'the owner’s own channel: both pages, text and all');
    const o = await audioRms(O, 2500), g = await audioRms(G, 2500);
    ok(o === 0 || o < 1e-5, `the owner's own audio: silent while PAGE runs (rms ${o})`);
    ok(g > 1e-3, `★ another listener's own channel: NOT silenced (rms ${Number.isNaN(g) ? 'none' : g.toExponential(2)})`);
    ok(!TRACE.test(everything(G.dx)) && !/paging|pocsag/i.test(everything(G.spec)), '★ the other listener was sent no trace');
    close(O); close(G);
  } finally { S.stop(); }
}

// ── 5. ★★★ b104 PAGE FROM ANOTHER MODE: the engine reads the listener's own channel, so the key must set the VFO ──
{
  console.log('── PAGE started from USB / AM: the key switches to NFM at the paging width (paging.ts pagingVfoFor) ──');
  const S = await server(['--freq', String(DIAL), '--mode', 'usb', '--users', '1'], 'mode', { blockedModes: 'paging+owner,paging+public' });
  try {
    // USB, NOT switched: proves the engine depends on the listener's demodulator and passband (why the key sets them)
    const U = await listener(S.port, 'pgmode-usb', DIAL, 'usb');
    ok(await until(() => offered(U.spec), 4000), 'a USB listener is offered PAGE');
    attachPaging(U);
    await sleep(12000);
    ok(!gotPages(U.dx) && !/POCSAG 1200 · 1234567/.test(text01(U.dx)), 'left in USB (2.7 kHz, one-sided): the engine decodes no page — the VFO must be set');
    // …now what the PAGE key does: NFM at the paging width (the decoder keeps running; a new channel rate rebuilds it)
    U.dx.bin.length = 0; U.dx.txt.length = 0;
    pagingTune(U);
    ok(await until(() => gotPages(U.dx), 40000), `switched to ${PDEMOD.toUpperCase()} ${(PAGING_HI - PAGING_LO) / 1000} kHz: both pages, with their text`);
    const st = jsons(U.dx, 'paging_status').at(-1)?.data;
    ok(st && st.rate >= 24000 && st.short === false, `…the channel it is fed at the paging width: ${st && st.rate} Hz (≥ 24 kHz, no "filter narrow" warning)`);
    close(U);
    // AM → the key sets the VFO BEFORE the attach (the web PAGE key's order): decodes from the first batch
    await sleep(800);
    const A = await listener(S.port, 'pgmode-am', DIAL, 'am');
    pagingTune(A);
    await sleep(600);
    attachPaging(A);
    ok(await until(() => gotPages(A.dx), 40000), 'from AM: the key sets NFM at the paging width, then attaches — both pages decode');
    close(A);
  } finally { S.stop(); }
}

console.log(`\n${fail ? '✗' : '✓'} test-server-paging: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
