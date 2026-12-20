// test-server-voice-skim.mjs — ★★★ b101 THE HF VOICE SKIMMER and the scanner's channel check through the REAL server
// (vibe_voice_skim.h, local_sdr_shim.cpp voiceSkimControl / scanWatchControl). The fake rtl_tcp replays Stuart's RX888
// capture of 40 m (~/VibeSDR-test-audio/voice-skim-2026-12-20/40m_7175000_250000.cu8, 250 kS/s — README there), a
// four-listener radio (each listener their own VFO: the shared FFT the skimmer reads).
//   1. {"type":"voiceskim","on":1} → `voices` on change: on, tier A (61 Hz bins), voices with their carriers in 40 m's
//      phone segment, LSB mostly, CONFIRMED ones with a confidence
//   2. {"type":"scanwatch"} on a 2.5 kHz raster → `scanact`: every channel of the capture checked, some active
//   3. the owner's switch "voiceskim" off → on:false with the reason
//   4. a socket that did not ask gets nothing
// Silent: no audio socket.   VIBESERVER_BIN=… [VIBE_VOICE_CLIP=…] node scripts/test-server-voice-skim.mjs
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
const CLIP = process.env.VIBE_VOICE_CLIP || path.join(os.homedir(), 'VibeSDR-test-audio/voice-skim-2026-12-20/40m_7175000_250000.cu8');
if (!BIN || !fs.existsSync(BIN)) { console.log('   not run — set VIBESERVER_BIN'); process.exit(3); }
if (!fs.existsSync(CLIP)) { console.log(`   not run — no clip (${CLIP})`); process.exit(3); }
const RATE = 250000, CENTRE = 7175000, PASS = 'voice-test-admin';
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const until = async (f, ms) => { for (let i = 0; i < ms / 100; i++) { if (await f()) return true; await sleep(100); } return !!(await f()); };

function ws(port, pathq) {
  const key = crypto.randomBytes(16).toString('base64');
  const s = net.connect(port, '127.0.0.1');
  const st = { txt: [], open: false };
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
const lastOf = (st, type) => { const a = jsons(st, type); return a[a.length - 1] || null; };

async function server(blocked = '') {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-voice-'));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d), { recursive: true });
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({
    configured: true, name: 'Voice skimmer test', locator: 'IO92nh', adminPass: PASS,
    radios: [{ serial: 'voice-test', label: 'Test radio', enabled: true, configured: true, users: 4, ...(blocked ? { blockedModes: blocked } : {}) }],
  }));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE),
                                       '--hf', CLIP, '--hf-centre', String(CENTRE)], { stdio: 'ignore' });
  await sleep(300);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const log = fs.openSync(path.join(dir, 'server.log'), 'w');
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE), '--freq', String(CENTRE), '--lock-freq', String(CENTRE), '--mode', 'lsb',
                          '--users', '4', '--admin-pass', PASS], { env, stdio: ['ignore', log, log] });
  const status = async () => { try { const r = await fetch(`http://127.0.0.1:${port}/vibeserver.json`, { signal: AbortSignal.timeout(3000) }); return await r.json(); } catch { return null; } };
  await until(async () => !!(await status()), 15000);
  const L = () => { try { return fs.readFileSync(path.join(dir, 'server.log'), 'utf8'); } catch { return ''; } };
  return { port, L, stop: () => { try { srv.kill('SIGTERM'); } catch {} try { rtl.kill('SIGTERM'); } catch {} try { fs.rmSync(dir, { recursive: true, force: true }); } catch {} } };
}
const sock = async (S, id) => { const sp = ws(S.port, `/ws/user-spectrum?user_session_id=${id}&bins=256&proto=1`); await until(() => sp.open, 3000); await sleep(800); return sp; };

const S = await server();
try {
  console.log('── 1. the voice skimmer\'s list ──');
  const a = await sock(S, 'voice-a'), b = await sock(S, 'voice-b');
  a.send({ type: 'voiceskim', on: 1 });
  let best = null;
  await until(() => { const m = lastOf(a, 'voices'); if (m && m.data && m.data.v.length > (best?.data?.v.length ?? -1)) best = m; return (best?.data?.v.filter((v) => v.st === 2).length ?? 0) >= 3; }, 45000);
  const d = best?.data;
  ok(!!d && d.on === true && d.tier === 'A' && d.binHz > 50 && d.binHz < 80, `voices: on, tier A, ${d ? d.binHz : '?'} Hz bins (${d ? d.why : 'none'})`);
  const conf = (d?.v ?? []).filter((v) => v.st === 2);
  ok(conf.length >= 3, `≥ 3 CONFIRMED voices within 45 s (${conf.length}: ${conf.slice(0, 8).map((v) => `${(v.hz / 1e3).toFixed(2)} ${v.sb}${v.sure ? '' : '?'} ${v.conf}%`).join(', ')})`);
  ok((d?.v ?? []).every((v) => v.hz >= 7045000 && v.hz <= 7305000 && v.band === '40m'), 'every voice in 40 m\'s phone segment');
  ok(conf.filter((v) => v.sb === 'L').length >= Math.ceil(conf.length / 2), 'mostly LSB on 40 m');
  ok(jsons(b, 'voices').length === 0, 'a socket that did not ask gets nothing');
  console.log('── 2. the scanner\'s channel check ──');
  a.send({ type: 'scanwatch', on: 1, lo: 7060000, hi: 7200000, step: 2500, pbLo: -2700, pbHi: -300 });
  await until(() => !!lastOf(a, 'scanact'), 5000);
  const sa = lastOf(a, 'scanact')?.data;
  ok(!!sa && sa.n >= 40 && sa.ch.length >= 1, `scanact: ${sa?.n} channels checked, ${sa?.ch.length} active`);
  const t0 = Date.now(); const n0 = jsons(a, 'scanact').length; await sleep(4000);
  console.log(`   (${((jsons(a, 'scanact').length - n0) / ((Date.now() - t0) / 1000)).toFixed(1)} scanact a second, ≤ 5; ${sa?.n} channels each)`);
  a.close(); b.close();
  const m = S.L().match(/voice skimmer: tier .*/);
  if (m) console.log(`   server: ${m[0]}`);
} finally { S.stop(); }

console.log('── 3. the owner\'s switch ──');
const S2 = await server('voiceskim');
try {
  const a = await sock(S2, 'voice-c');
  a.send({ type: 'voiceskim', on: 1 });
  await until(() => !!lastOf(a, 'voices'), 6000);
  const d = lastOf(a, 'voices')?.data;
  ok(!!d && d.on === false && /switched the voice skimmer off/.test(d.why), `off with the reason (${d?.why})`);
  a.close();
} finally { S2.stop(); }

console.log(`\ntest-server-voice-skim: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
