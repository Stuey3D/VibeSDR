// test-server-wide-dc-offset.mjs — b101: a WIDE DC offset (250 kHz, the RSP's since b101; the HackRF's and USRP's before)
// through the REAL server, against the dongle's 15 kHz, so nothing that reads hwOffsetHz() lands anywhere but where asked.
//
// ★ Why a fake rtl_tcp and not an RSP: the offset is ONE function (hwOffsetHz) read in ~100 places; the RSP branch only
//   chooses its value. VIBE_TCP_DC_OFFSET_HZ sets that value for an rtl_tcp R820T, so every consumer runs with exactly the
//   number an RSP now gets — and the fake prints where the tuner went, which IS the physical centre.
// For each offset (15 kHz, 250 kHz) and rate (2.4, 2.048, 1.2 MS/s):
//   1. WFM at 96.6 (the fake's stereo station: 1 kHz LEFT, 1.7 kHz RIGHT): the tuner goes to dial + offset, and the left
//      tone is in the left ear, the right in the right — a carrier anywhere but where asked decodes neither;
//   2. a FREE VFO tuned to the station from a centre that leaves it near the capture's LOW edge — with a 250 kHz offset
//      that edge is 250 kHz higher than the window drawn around the logical centre: the server must re-centre, not play
//      silence (retune()'s capShift);
//   3. DAB on the bench clip's 12D (229.072 MHz): the tuner lands EXACTLY on the block for both offsets (the DAB plan puts
//      the block at the physical centre whatever the offset), and the ensemble decodes.
// Silent: audio is analysed in memory, never played.  VIBESERVER_BIN=…/vibeserver node scripts/test-server-wide-dc-offset.mjs
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   not run — set VIBESERVER_BIN'); process.exit(3); }
// ★ the bench clip is not in git (a worktree has none): VIBE_DAB_CLIP, else this tree's, else the main checkout's
const CLIP = process.env.VIBE_DAB_CLIP || [path.join(root, 'vibeserver/bench-clip/dab-bench-clean.vbu8'),
  path.join(os.homedir(), 'VibeSDR-v12/vibeserver/bench-clip/dab-bench-clean.vbu8')].find((f) => fs.existsSync(f)) || '';
const WFM = 96600000, D12 = 229072000;
const BLOCKS = ['5A','5B','5C','5D','6A','6B','6C','6D','7A','7B','7C','7D','8A','8B','8C','8D','9A','9B','9C','9D',
                '10A','10N','10B','10C','10D','11A','11N','11B','11C','11D','12A','12N','12B','12C','12D','13A','13B','13C','13D','13E','13F'];
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const until = async (f, ms) => { for (let i = 0; i < ms / 100; i++) { if (await f()) return true; await sleep(100); } return !!(await f()); };

function ws(port, pathq) {
  const key = crypto.randomBytes(16).toString('base64');
  const s = net.connect(port, '127.0.0.1');
  const st = { bin: [], msgs: [], keepBin: false };
  let hs = false, buf = Buffer.alloc(0);
  s.on('connect', () => s.write(`GET ${pathq} HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
  s.on('error', () => {});
  s.on('data', (d) => {
    buf = Buffer.concat([buf, d]);
    if (!hs) { const j = buf.indexOf('\r\n\r\n'); if (j < 0) return; hs = true; buf = buf.subarray(j + 4); }
    for (;;) {
      if (buf.length < 2) break;
      const op = buf[0] & 0x0f; let len = buf[1] & 0x7f, off = 2;
      if (len === 126) { if (buf.length < 4) break; len = buf.readUInt16BE(2); off = 4; }
      else if (len === 127) { if (buf.length < 10) break; len = Number(buf.readBigUInt64BE(2)); off = 10; }
      if (buf.length < off + len) break;
      const p = buf.subarray(off, off + len); buf = buf.subarray(off + len);
      if (op === 0x9) { const q = Buffer.alloc(6 + p.length); q[0] = 0x8a; q[1] = 0x80 | p.length; q.writeUInt32BE(0, 2); p.copy(q, 6); s.write(q); continue; }
      if (op === 0x2 && st.keepBin) st.bin.push(Buffer.from(p));
      if (op === 0x1) { try { const m = JSON.parse(p.toString()); if (m.type !== 'spectrum') { st.msgs.push(m); if (st.msgs.length > 400) st.msgs.splice(0, 100); } } catch {} }
    }
  });
  st.send = (o) => {
    const b = Buffer.from(JSON.stringify(o));
    const h = Buffer.alloc(b.length < 126 ? 6 : 8);
    h[0] = 0x81;
    if (b.length < 126) { h[1] = 0x80 | b.length; h.writeUInt32BE(0, 2); } else { h[1] = 0x80 | 126; h.writeUInt16BE(b.length, 2); h.writeUInt32BE(0, 4); }
    s.write(Buffer.concat([h, b]));
  };
  st.close = () => { try { s.write(Buffer.from([0x88, 0x80, 0, 0, 0, 0])); } catch {} s.destroy(); };
  return st;
}
/** PCM frames (codec 0) → [left, right] Float32. */
function stereoOf(bins) {
  const L = [], R = [];
  for (const b of bins) {
    if (b.length < 7 || b[1] !== 0) continue;
    const ch = b[0] || 1, n = (b.length - 6) / 2;
    for (let i = 0; i + ch - 1 < n; i += ch) { L.push(b.readInt16LE(6 + 2 * i) / 32768); R.push(b.readInt16LE(6 + 2 * (i + ch - 1)) / 32768); }
  }
  return [Float32Array.from(L), Float32Array.from(R)];
}
function goertzel(x, f, fs = 48000) {
  const n = x.length, w = (2 * Math.PI * f) / fs, cw = 2 * Math.cos(w);
  let s1 = 0, s2 = 0;
  for (let i = 0; i < n; i++) { const s = x[i] + cw * s1 - s2; s2 = s1; s1 = s; }
  return Math.sqrt(Math.max(0, s1 * s1 + s2 * s2 - cw * s1 * s2)) / Math.max(1, n);
}
const db = (a, b) => 20 * Math.log10((a + 1e-12) / (b + 1e-12));

const children = [];
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-widedc-'));
async function server(tag, { off, rate, centre, mode, dab = false }) {
  const dir = fs.mkdtempSync(path.join(tmp, `${tag}-`));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'wide DC test', locator: 'IO92nh', adminPass: 'widedc-test-admin',
    radios: [{ serial: 'widedc', label: 'Test radio', enabled: true, configured: true }] }));
  const rtlPort = await freePort(), port = await freePort();
  const tunes = [];
  const fakeArgs = ['--port', String(rtlPort), '--rate', String(rate), '--wfm', String(WFM / 1e6)];
  if (dab) { const raw = path.join(dir, 'clip.u8'); fs.writeFileSync(raw, fs.readFileSync(CLIP).subarray(28)); fakeArgs.push('--dab', raw); }
  const rtl = spawn(process.execPath, ['--max-old-space-size=256', path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), ...fakeArgs], { stdio: ['ignore', 'pipe', 'ignore'] });
  children.push(rtl);
  rtl.stdout.on('data', (d) => { for (const m of d.toString().matchAll(/tune ([0-9.]+) MHz/g)) { tunes.push(Math.round(Number(m[1]) * 1e6)); if (tunes.length > 500) tunes.shift(); } });
  await sleep(400);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
                VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), VIBE_TCP_DC_OFFSET_HZ: String(off) };
  const log = fs.openSync(path.join(dir, 'server.log'), 'w');
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(rate), '--freq', String(centre), '--mode', mode, '--users', '1'],
                    { env, stdio: ['ignore', log, log] });
  children.push(srv);
  const status = async () => { try { const r = await fetch(`http://127.0.0.1:${port}/vibeserver.json`, { signal: AbortSignal.timeout(3000) }); return await r.json(); } catch { return null; } };
  await until(async () => !!(await status()), 15000);
  return { port, tunes, tuner: () => (tunes.length ? tunes[tunes.length - 1] : NaN), log: () => fs.readFileSync(path.join(dir, 'server.log'), 'utf8'),
           stop: () => { srv.kill('SIGTERM'); rtl.kill('SIGTERM'); } };
}
async function listen(S) {
  const L = { spec: ws(S.port, '/ws/user-spectrum?user_session_id=widedc&bins=256') };
  await sleep(400);
  L.aud = ws(S.port, '/ws/audio?user_session_id=widedc');
  await sleep(600);
  L.close = () => { L.spec.close(); L.aud.close(); };
  return L;
}
/** 3 s of audio after a settle: is the left tone left and the right tone right? */
async function stereoCheck(L, label) {
  await sleep(2500);
  L.aud.bin = []; L.aud.keepBin = true; await sleep(3000); L.aud.keepBin = false;
  const [l, r] = stereoOf(L.aud.bin);
  const sepL = db(goertzel(l, 1000), goertzel(l, 1700)), sepR = db(goertzel(r, 1700), goertzel(r, 1000));
  const lvl = goertzel(l, 1000);
  ok(l.length > 48000 && lvl > 1e-3 && sepL > 15 && sepR > 15,
     `${label}: the station decodes in stereo — 1 kHz left by ${sepL.toFixed(1)} dB, 1.7 kHz right by ${sepR.toFixed(1)} dB (${l.length} samples, level ${lvl.toExponential(1)})`);
}

try {
  for (const off of [15000, 250000]) {
    for (const rate of [2400000, 2048000, 1200000]) {
      const tag = `${off / 1000}k @ ${rate / 1e6} MS/s`;
      console.log(`── offset ${off / 1000} kHz, ${rate / 1e6} MS/s`);
      // 1. WFM, the dial on the station
      let S = await server(`wfm-${off}-${rate}`, { off, rate, centre: WFM, mode: 'wfm' });
      let L = await listen(S);
      L.spec.send({ type: 'tune', frequency: WFM, mode: 'wfm' });
      ok(await until(() => Math.abs(S.tuner() - (WFM + off)) <= 100, 5000), `${tag}: the tuner is at dial + offset (${(S.tuner() / 1e6).toFixed(4)} MHz, want ${((WFM + off) / 1e6).toFixed(4)})`);
      await stereoCheck(L, `${tag}, centred`);
      L.close(); S.stop(); await sleep(500);
      // 2. a free VFO onto the station from a centre that leaves it near the capture's LOW edge
      const edge = rate / 2 - Math.min(50000, rate * 0.15) - 150000;   // inside the window drawn round the logical centre: a dongle's
      //   15 kHz leaves the whole channel captured; 250 kHz would put the station 50 kHz past the capture's low edge
      const c0 = WFM + edge;
      S = await server(`edge-${off}-${rate}`, { off, rate, centre: c0, mode: 'wfm' });
      L = await listen(S);
      L.spec.send({ type: 'tune', frequency: WFM, mode: 'wfm' });
      await sleep(1500);
      const t = S.tuner(), fromPhys = WFM - t;
      ok(Math.abs(fromPhys) + 100000 <= rate / 2 - 10000, `${tag}: a free VFO at the low edge is inside the capture (station ${(fromPhys / 1e3).toFixed(0)} kHz from the tuner, ±${(rate / 2e3).toFixed(0)} captured)`);
      await stereoCheck(L, `${tag}, low edge`);
      L.close(); S.stop(); await sleep(500);
    }
    // 3. DAB: the block on the physical centre, whatever the offset
    console.log(`── offset ${off / 1000} kHz, DAB 12D`);
    const S = await server(`dab-${off}`, { off, rate: 2048000, centre: WFM, mode: 'wfm', dab: true });
    const L = await listen(S);
    L.spec.send({ type: 'dab', on: 1, channel: BLOCKS.indexOf('12D') });
    const dabMsg = () => L.spec.msgs.filter((m) => m.type === 'dab' && m.channel).at(-1);
    ok(await until(() => Math.abs(S.tuner() - D12) <= 100, 10000), `DAB, offset ${off / 1000} kHz: the tuner is EXACTLY on 12D (${(S.tuner() / 1e6).toFixed(4)} MHz)`);
    ok(await until(() => (dabMsg()?.services?.length ?? 0) > 0, 40000), `DAB, offset ${off / 1000} kHz: the ensemble decodes (${dabMsg()?.services?.length ?? 0} services, ${dabMsg()?.channel ?? '-'})`);
    L.close(); S.stop(); await sleep(500);
  }
} finally {
  for (const c of children) { try { c.kill('SIGKILL'); } catch {} }
}
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
