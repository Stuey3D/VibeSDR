// test-server-always-on.mjs — b101 ALWAYS ON on a REAL vibeserver (fake rtl_tcp, synthetic IQ).
// Stuart (2026-12-04): "if we havent got it we need an always on button for radios" — the RX888 stopped streaming after
// the 300 s idle grace with nobody listening and background decoding off.
//
// ★★ WHAT THIS PINS:
//   1. NORMAL GRACE STILL PARKS: a radio with "Let go after" 2 s, nobody connected, parks ("idle park in 2s", then
//      "dongle capture paused") — the control's other values mean what they always meant;
//   2. ALWAYS ON NEVER PARKS: alwaysOn + idleGrace 900, nobody connected for well past any grace — no park armed, no
//      pause; a listener arriving and leaving (the disconnect path, armIdlePark) arms nothing either: the capture STAYS
//      RUNNING, and the listener's spectrum keeps flowing while there;
//   3. ALWAYS ON NEVER RELEASES: the same with "Let another program use this radio" ALSO set (a hand-edited file — the
//      page never sends both) and the fake radio releasable — Always on wins, nothing is let go.
// ★ SILENT: no audio socket is opened.
//
//   usage: VIBESERVER_BIN=vibeserver/build/vibeserver node scripts/test-server-always-on.mjs   (~40 s)
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) {
  console.log('   not run — set VIBESERVER_BIN to a vibeserver built from this tree');
  process.exit(3);
}
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const waitFor = async (fn, ms) => { const t = Date.now(); while (Date.now() - t < ms) { if (fn()) return true; await sleep(100); } return fn(); };
const RATE = 2048000;

/** A minimal WebSocket client: counts binary frames (the spectrum), answers pings, closes cleanly. */
function ws(port, pathq) {
  const key = crypto.randomBytes(16).toString('base64');
  const s = net.connect(port, '127.0.0.1');
  const st = { bin: 0, open: false };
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
      if (op === 0x2) st.bin++;
    }
  });
  st.close = () => { try { s.write(Buffer.from([0x88, 0x80, 0, 0, 0, 0])); } catch {} s.end(); };
  return st;
}

async function server(radio, tag, extraEnv = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `vs-alwayson-${tag}-`));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
  const rtlPort = await freePort(), port = await freePort();
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({
    configured: true, name: 'Always on test', adminPass: 'x',
    radios: [{ serial: 'alwayson', label: 'Test radio', enabled: true, configured: true, users: 1, rate: RATE, ...radio }],
  }));
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE)], { stdio: 'ignore' });
  await sleep(500);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
                VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), ...extraEnv };
  const logPath = path.join(dir, 'server.log');
  const srv = spawn('nice', ['-n', '15', BIN, '--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE),
                             '--freq', '7074000', '--mode', 'usb', '--users', '1'],
                    { env, stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
  for (let i = 0; i < 100; i++) {
    const up = await new Promise((r) => { const c = net.connect(port, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); });
    if (up) break;
    await sleep(100);
  }
  return { port, dir, log: () => { try { return fs.readFileSync(logPath, 'utf8'); } catch { return ''; } },
           stop: () => { try { srv.kill('SIGTERM'); } catch {} try { rtl.kill('SIGTERM'); } catch {} } };
}
const spectrum = (port) => ws(port, `/ws/user-spectrum?user_session_id=${crypto.randomUUID()}&mode=binary8&bins=256&proto=1`);
const IDLE = /idle park in|capture paused|radio RELEASED/;

// ── 1. NORMAL GRACE STILL PARKS ─────────────────────────────────────────────────────────────────────────────────────
console.log('\nLet go after 2 s: the idle radio parks, as it always has');
{
  const S = await server({ idleGrace: 2 }, 'grace');
  try {
    ok(await waitFor(() => /no listeners — idle park in 2s/.test(S.log()), 10000), '★ "idle park in 2s" is armed with nobody connected');
    ok(await waitFor(() => /dongle capture paused \(idle\)/.test(S.log()), 8000), '★ ...and the capture is PAUSED when it falls due');
    ok(!/always on: ON/.test(S.log()), 'Always on was never switched on');
  } finally { S.stop(); }
}

// ── 2. ALWAYS ON NEVER PARKS ────────────────────────────────────────────────────────────────────────────────────────
console.log('\nAlways on: nobody connected, a listener comes and goes — the capture never parks');
{
  // ★ A 1 s grace underneath on purpose: if Always on leaked back to the grace, this would park within seconds.
  const S = await server({ alwaysOn: true, idleGrace: 1 }, 'on');
  try {
    ok(await waitFor(() => /always on: ON/.test(S.log()), 8000), '★ the server says Always on is ON');
    await sleep(8000);
    ok(!IDLE.test(S.log()), '★★★ 8 s with nobody connected (grace 1 s): nothing parked, paused or released');
    const A = spectrum(S.port);
    ok(await waitFor(() => A.bin >= 3, 6000), `a listener gets the spectrum at once (${A.bin} frames)`);
    A.close();
    ok(await waitFor(() => /capture STAYS RUNNING \(always on\)/.test(S.log()), 8000),
       '★★★ the listener leaving arms nothing: "capture STAYS RUNNING (always on)"');
    await sleep(6000);
    ok(!IDLE.test(S.log()), '★★★ ...and 6 s after the last listener left, still nothing parked, paused or released');
    const B = spectrum(S.port);
    ok(await waitFor(() => B.bin >= 3, 6000), `the next listener's waterfall is there at once (${B.bin} frames, no resume)`);
    ok(!/dongle capture resumed/.test(S.log()), '...with no resume from a park, because there was none');
    B.close();
  } finally { S.stop(); }
}

// ── 3. ALWAYS ON NEVER RELEASES ─────────────────────────────────────────────────────────────────────────────────────
console.log('\nAlways on wins over "Let another program use this radio" (a hand-edited file): nothing is let go');
{
  const S = await server({ alwaysOn: true, releaseWhenIdle: true, idleGrace: 0 }, 'rel', { VIBESERVER_TEST_TCP_RELEASE: '1' });
  try {
    ok(await waitFor(() => /always on: ON/.test(S.log()), 8000), 'Always on is ON');
    await sleep(15000);   // ★ past the 3 s release floor several times over
    ok(!IDLE.test(S.log()), '★★★ 15 s with nobody connected: the radio is NOT released (or parked)');
  } finally { S.stop(); }
}

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
