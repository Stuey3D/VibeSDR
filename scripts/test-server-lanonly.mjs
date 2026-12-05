// test-server-lanonly.mjs — ★★★ beta96 VIBESERVER SIMPLE: HOME NETWORK ONLY, ENFORCED BY THE ENGINE (Stuart 11-26).
//
// The Android app's VibeServer Simple runs with `lanOnly` (src/utils/serverChoice.ts LAN_ONLY_OFF → VibeServerBoot →
// LocalSdrShim::setVibeServerLanOnly). The engine then refuses every client that is not on the home network with the
// RTL-TCP door's own rule (isPrivateIp: private IPv4, 169.254 link-local, IPv6 link-local / ULA, the box's own prefixes).
// The same shape as test-server-rtltcp.mjs §3/§4: a real vibeserver (here with --lan-only, the daemon's twin of the app's
// switch) and VIBE_TEST_LANONLY_PEER pretending where the client is:
//   · 8.8.8.8 (public) → 403 on the page AND on /vibeserver.json, with the plain reason; the log says it once;
//   · 169.254.10.20 (link-local) and 192.168.1.20 → served;
//   · fd00::5 (IPv6 ULA) → served;
//   · without --lan-only the public peer is served (Full / the daemon exactly as before);
//   · a request that came THROUGH the tunnel (a trusted proxy naming a visitor) is refused even from loopback.
//   · ★★★ b101 SIMPLE'S LISTENER IS THE OWNER (Stuart 12-01): with --lan-only and a STORED admin password, a home-network
//     listener is told it is unlocked on connect, bias-T and PPM are accepted with no password, and the admin panel's
//     /vibeserver/admin/status answers; /vibeserver/config does NOT. Without --lan-only the same requests are refused.
//     With a PIN, the admin panel answers only the address of the connected listener.
// ★ SILENT: no audio. Loopback only.
// usage: VIBESERVER_BIN=… node scripts/test-server-lanonly.mjs   (~20 s)
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN to a vibeserver built from this tree)'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

async function server({ env = {}, args = [], label, extraCfg = {} }) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-lanonly-'));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'LAN only test', adminPass: 'lan-only-admin',
    radios: [{ serial: 'lanonly', label: 'Test radio', enabled: true, configured: true, users: 1 }], ...extraCfg }));
  const fakePort = await freePort(), port = await freePort();
  const fake = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(fakePort), '--rate', '2400000',
                                        '--tones', '0'], { stdio: 'ignore' });
  await sleep(300);
  const logPath = path.join(dir, 'server.log');
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${fakePort}`, '--port', String(port), '--rate', '2400000', '--freq', '100000000',
                          '--mode', 'wfm', '--users', '1', ...args],
                    { env: { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
                             VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), ...env },
                      stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
  const get = async (p, headers = {}) => {
    try { const r = await fetch(`http://127.0.0.1:${port}${p}`, { headers, signal: AbortSignal.timeout(3000) }); return { status: r.status, text: await r.text() }; }
    catch { return null; }
  };
  for (let i = 0; i < 100; i++) { const r = await get('/vibeserver.json'); if (r) break; await sleep(100); }
  await sleep(300);
  console.log(`\n── ${label}`);
  return { port, get, L: () => { try { return fs.readFileSync(logPath, 'utf8'); } catch { return ''; } },
           stop: () => { try { srv.kill('SIGTERM'); } catch {} try { fake.kill(); } catch {} try { fs.rmSync(dir, { recursive: true, force: true }); } catch {} } };
}

// ── 1. A public client is refused (page and JSON), with the reason, logged ──
{
  const S = await server({ label: 'lan-only, a client from a public address (8.8.8.8)', args: ['--lan-only'], env: { VIBE_TEST_LANONLY_PEER: '8.8.8.8' } });
  try {
    const page = await S.get('/'), js = await S.get('/vibeserver.json');
    ok(page?.status === 403 && /local network only/.test(page.text), `the page: 403 with the reason (${page?.status})`);
    ok(js?.status === 403, `vibeserver.json: 403 too — nothing answers (${js?.status})`);
    ok(/local network only: refused 8\.8\.8\.8/.test(S.L()), 'the refusal is in the log');
  } finally { S.stop(); }
}
// ── 2. Home-network clients are served ──
for (const peer of ['192.168.1.20', '169.254.10.20', '10.1.2.3', 'fd00::5']) {
  const S = await server({ label: `lan-only, a client from ${peer}`, args: ['--lan-only'], env: { VIBE_TEST_LANONLY_PEER: peer } });
  try {
    const js = await S.get('/vibeserver.json');
    let j = null; try { j = JSON.parse(js?.text || ''); } catch {}
    ok(js?.status === 200 && !!j, `served (${js?.status})`);
    ok(j?.lanOnly && j.lanOnly.refused === 0, `vibeserver.json says local network only, 0 refused (${JSON.stringify(j?.lanOnly)})`);
  } finally { S.stop(); }
}
// ── 3. Without the switch: exactly as before ──
{
  const S = await server({ label: 'no --lan-only (Full / the daemon), a public client', env: { VIBE_TEST_LANONLY_PEER: '8.8.8.8' } });
  try {
    const js = await S.get('/vibeserver.json');
    let j = null; try { j = JSON.parse(js?.text || ''); } catch {}
    ok(js?.status === 200 && j && !('lanOnly' in j), `served, and no lanOnly in vibeserver.json (${js?.status})`);
  } finally { S.stop(); }
}
// ── 4. Through the tunnel (a trusted proxy on loopback naming a visitor) — refused even though the socket is loopback ──
{
  const S = await server({ label: 'lan-only, a request through the tunnel (X-Forwarded-For from a trusted loopback proxy)',
                           args: ['--lan-only', '--trusted-proxies', '127.0.0.1'] });
  try {
    const plain = await S.get('/vibeserver.json');
    ok(plain?.status === 200, `loopback itself is served (${plain?.status})`);
    const tun = await S.get('/vibeserver.json', { 'X-Forwarded-For': '81.2.69.160' });
    ok(tun?.status === 403, `through the tunnel: refused (${tun?.status})`);
  } finally { S.stop(); }
}

// ── 5. ★★★ b101 Simple: the home-network listener has every control and the admin panel, whatever password Full stored ──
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
  st.close = () => { try { s.write(Buffer.from([0x88, 0x80, 0, 0, 0, 0])); } catch {} s.end(); };
  return st;
}
const until = async (f, ms) => { for (let i = 0; i < ms / 100; i++) { if (await f()) return true; await sleep(100); } return !!(await f()); };
const portOf = (S) => S.port;
for (const simple of [true, false]) {
  const S = await server({ label: simple ? 'b101 Simple (--lan-only) with a STORED admin password, a home-network listener'
                                         : 'b101 not Simple, admin password set, the same listener',
                           args: simple ? ['--lan-only'] : [], env: simple ? { VIBE_TEST_LANONLY_PEER: '192.168.1.20' } : {} });
  try {
    const st0 = await S.get('/vibeserver/admin/status');
    const sp = ws(S.port, '/ws/user-spectrum?user_session_id=simple0001&bins=256&proto=1');
    await until(() => sp.open, 3000); await sleep(1200);
    const unlocked = sp.txt.some((t) => /"type":"admin","ok":true/.test(t));
    sp.send({ type: 'biasT', on: true });
    sp.send({ type: 'ppm', value: 3 });
    await sleep(800);
    const refused = /refused bias-T|refused ppm/.test(S.L());
    const st = await S.get('/vibeserver/admin/status');
    const cfg = await S.get('/vibeserver/config');
    if (simple) {
      ok(unlocked, 'the listener is told on connect: every control unlocked (no padlocks, no password box)');
      ok(!refused && /admin password required/.test(S.L()) === false, 'bias-T and PPM accepted with no password');
      ok(st?.status === 200 && /\{/.test(st.text), `the admin panel (/vibeserver/admin/status) answers without a password (${st?.status})`);
      ok(cfg?.status === 401, `…but the setup API (/vibeserver/config) does not (${cfg?.status}) — Simple's settings are on the phone`);
    } else {
      ok(!unlocked, 'not told it is unlocked');
      ok(refused, 'bias-T / PPM refused without the password');
      ok(st?.status === 401 && st0?.status === 401, `the admin panel refuses (${st?.status})`);
    }
    sp.close();
  } finally { S.stop(); }
}
{
  const S = await server({ label: 'b101 Simple with a PIN: the admin panel only for the connected listener', args: ['--lan-only', '--pin', '4321'],
                           env: { VIBE_TEST_LANONLY_PEER: '192.168.1.20' } });
  try {
    const before = await S.get('/vibeserver/admin/status');
    ok(before?.status === 401, `nobody connected: the admin panel refuses (${before?.status})`);
    const sp = ws(S.port, '/ws/user-spectrum?user_session_id=simplepin1&bins=256&proto=1');
    await until(() => sp.open, 3000); await sleep(1000);
    const after = await S.get('/vibeserver/admin/status');
    ok(after?.status === 200, `the connected listener's address: it answers (${after?.status})`);
    sp.close();
  } finally { S.stop(); }
}

console.log(`\n${fail ? 'FAILED' : 'PASS'}: ${pass} ok, ${fail} failed`);
process.exit(fail ? 1 : 0);
