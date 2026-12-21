#!/usr/bin/env node
// test-server-no-password.mjs — 12-20, the audit after OpenWebRX+'s CVE-2026-150242 / 150241: a server with NO admin password is
// its own machine's to change and nobody else's. `admin_unlock` used to grant admin to any listener who asked, and the admin
// HTTP routes answered anybody. Real server on a fake dongle, silent. The "somebody else" is this machine over its LAN address.
// Also: the setup page cannot be framed. Usage: VIBESERVER_BIN=… node scripts/test-server-no-password.mjs   (exit 3 = not run)
import { spawn } from 'node:child_process';
import crypto from 'node:crypto'; import fs from 'node:fs'; import net from 'node:net'; import os from 'node:os'; import path from 'node:path';
const BIN = process.env.VIBESERVER_BIN, ROOT = path.resolve(new URL('..', import.meta.url).pathname);
if (!BIN || !fs.existsSync(BIN)) { console.error('set VIBESERVER_BIN — not run'); process.exit(3); }
const lan = Object.values(os.networkInterfaces()).flat().find((i) => i.family === 'IPv4' && !i.internal)?.address;
if (!lan) { console.error('this machine has no LAN address — not run'); process.exit(3); }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
let pass = 0, fail = 0; const ok = (c, m) => { c ? pass++ : fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${m}`); };
const T = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-nopass-')), kids = []; let port;
const start = async (tag, adminPass) => {
  const rp = await freePort(); port = await freePort(); const D = path.join(T, tag);
  kids.push(spawn(process.execPath, [path.join(ROOT, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rp), '--rate', '2400000'], { stdio: 'ignore' })); await sleep(400);
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(D, d), { recursive: true });
  fs.writeFileSync(path.join(D, 'config.json'), JSON.stringify({ configured: true, name: 'No password', ...(adminPass ? { adminPass } : {}), radios: [{ serial: 'np', label: 'T', enabled: true, configured: true, users: 4 }] }));
  const log = fs.openSync(path.join(D, 'log'), 'a');
  const s = spawn(BIN, ['--tcp', `127.0.0.1:${rp}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '4', '--name', 'NP'], { stdio: ['ignore', log, log],
    env: { ...process.env, VIBESERVER_CONFIG: path.join(D, 'config.json'), VIBESERVER_DATA_DIR: path.join(D, 'data'), VIBESERVER_RUNTIME_DIR: path.join(D, 'run'), HOME: D } }); kids.push(s);
  for (let i = 0; i < 80; i++) { try { await fetch(`http://127.0.0.1:${port}/vibeserver.json`); return s; } catch { await sleep(250); } } throw new Error('server did not start');
};
const unlock = async (host, extra = {}) => { const w = new WebSocket(`ws://${host}:${port}/ws/user-spectrum?user_session_id=np${Math.random().toString(16).slice(2, 10)}&bins=256&proto=1`); let a = null;
  w.onmessage = (e) => { if (typeof e.data === 'string') { const m = JSON.parse(e.data); if (m.type === 'admin') a = m; } }; await new Promise((r, j) => { w.onopen = r; w.onerror = () => j(new Error('refused')); });
  await sleep(600); w.send(JSON.stringify({ type: 'admin_unlock', ...extra })); for (let i = 0; i < 40 && !a; i++) await sleep(100); w.close(); return a; };
const code = (host, p, o) => fetch(`http://${host}:${port}${p}`, o).then((r) => r.status);
try {
  let s = await start('none');
  ok((await unlock(lan))?.ok === false, 'no password: somebody on the network asking for admin is refused');
  ok((await unlock('127.0.0.1'))?.ok === true, '…the machine itself is the owner');
  ok(await code(lan, '/vibeserver/autoppm') === 401 && await code(lan, '/vibeserver/autoppm?on=0', { method: 'POST' }) === 401, '…and the admin routes answer 401 to the network');
  ok(await code('127.0.0.1', '/vibeserver/autoppm') === 200, '…and the machine itself as before');
  ok(await code(lan, '/vibeserver.json') === 200, '…and anybody may still listen');
  const p = await fetch(`http://127.0.0.1:${port}/setup`); const t = await p.text();
  ok(p.status !== 200 || !/VibeServer/.test(t) || /frame-ancestors 'none'/.test(p.headers.get('content-security-policy') || ''), `the setup page cannot be framed (${p.status}, ${p.headers.get('content-security-policy')?.slice(0, 40)})`);
  s.kill('SIGTERM'); await new Promise((r) => { s.once('exit', r); setTimeout(r, 8000); });
  await start('pass', 'right-password');
  const nonce = async () => (await fetch(`http://${lan}:${port}/vibeserver/auth`).then((r) => r.json())).nonce, sign = (pw, n) => crypto.createHmac('sha256', pw).update(n).digest('hex');
  let n = await nonce(); ok((await unlock(lan, { nonce: n, token: sign('right-password', n) }))?.ok === true, 'with a password: the right one signs in from the network');
  n = await nonce(); ok((await unlock(lan, { nonce: n, token: sign('wrong', n) }))?.ok === false, '…the wrong one does not');
  ok(await code(lan, '/vibeserver/autoppm') === 401, '…and the admin routes still want it');
} catch (e) { console.error(e); fail++; } finally { for (const k of kids) try { k.kill(); } catch {} await sleep(400); fs.rmSync(T, { recursive: true, force: true }); }
console.log(`test-server-no-password: ${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
