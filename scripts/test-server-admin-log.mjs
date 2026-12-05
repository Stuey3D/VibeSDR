// test-server-admin-log.mjs — b101 SETUP'S "DOWNLOAD LOG" on a REAL vibeserver (vibe_log_ring.h; Stuart 12-01: a tester away
// from home could not send his log). Pinned:
//   1. GET /vibeserver/admin/log refuses without the admin proof (401);
//   2. with it: this process's role, version, source "ring", and its log — the same start-up lines the real stderr got;
//   3. the real stderr (here a file; journald / docker logs on a box) still receives EVERY line — the ring is a tee;
//   4. the download itself is logged ("log downloaded");
//   5. VIBE_LOG_RING=0 leaves stderr alone: source "none", empty text, and the server's own log is still complete;
//   6. maskIps (compiled here): public IPv4 → a.b.x.x; private, loopback, CGNAT kept; versions and times untouched.
// ★ SILENT: no audio socket is opened.
//   usage: VIBESERVER_BIN=…/vibeserver node scripts/test-server-admin-log.mjs
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   not run — set VIBESERVER_BIN to a vibeserver built from this tree'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-adminlog-'));
const kids = [];
const cleanup = () => { for (const k of kids) { try { k.kill('SIGKILL'); } catch {} } try { fs.rmSync(dir, { recursive: true, force: true }); } catch {} };
process.on('exit', cleanup);
setTimeout(() => { console.log('   FAIL timed out'); process.exit(1); }, 120000).unref();

// ── 6. the masking, compiled here ──
{
  const src = path.join(dir, 'mask.cpp'), bin = path.join(dir, 'mask');
  fs.writeFileSync(src, `#include "vibe_log_ring.h"
#include <iostream>
int main(int c, char** v) { std::string s; std::string l; while (std::getline(std::cin, l)) s += l + "\\n"; std::cout << vibelogring::maskIps(s); }`);
  execFileSync('c++', ['-std=c++17', '-O1', '-I', path.join(root, 'android/app/src/main/cpp'), '-o', bin, src]);
  const inp = 'from 81.2.69.160 ok\nlan 192.168.86.11:48000 and 10.42.0.1 lo 127.0.0.1 cgnat 100.72.1.2\n' +
              'ver 12.0.0~beta100-2+rx17 at 09:24:14 rate 2.4 build 1.2.3\nedge 8.8.8.8, 255.255.255.255 x1.2.3.4\n';
  const out = execFileSync(bin, { input: inp }).toString();
  ok(out.includes('from 81.2.x.x ok'), 'a public address is masked to a.b.x.x');
  ok(out.includes('192.168.86.11:48000') && out.includes('10.42.0.1') && out.includes('127.0.0.1') && out.includes('100.72.1.2'),
     'private, hotspot, loopback and CGNAT addresses are kept');
  ok(out.includes('ver 12.0.0~beta100-2+rx17 at 09:24:14 rate 2.4 build 1.2.3'), 'versions, times and decimals are untouched');
  ok(out.includes('edge 8.8.x.x,') && out.includes('255.255.255.255'), 'an address before punctuation is masked; broadcast kept');
}

const ADMIN = 'admin-log-test';
fs.mkdirSync(path.join(dir, 'data'));
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Log test', locator: 'IO92nh', adminPass: ADMIN,
  radios: [{ serial: 'logtest', label: 'Log test radio', enabled: true, configured: true, users: 2 }] }));
const rtlPort = await freePort();
kids.push(spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' }));
await sleep(400);

async function run(ring) {
  const port = await freePort();
  const logf = path.join(dir, `server-${ring}.log`);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
                VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), VIBE_LOG_RING: ring ? '1' : '0' };
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '2', '--idle-grace', '0'],
                    { env, stdio: ['ignore', fs.openSync(logf, 'a'), fs.openSync(logf, 'a')] });
  kids.push(srv);
  let up = false;
  for (let i = 0; i < 80 && !up; i++) { try { up = (await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).ok; } catch {} if (!up) await sleep(250); }
  if (!up) throw new Error('the server did not come up');
  await sleep(1500);
  const adminQ = async () => { const n = (await fetch(`http://127.0.0.1:${port}/vibeserver/auth`).then((r) => r.json())).nonce;
    return `vs_admin_nonce=${n}&vs_admin_auth=${crypto.createHmac('sha256', ADMIN).update(n).digest('hex')}`; };
  const no = await fetch(`http://127.0.0.1:${port}/vibeserver/admin/log`);
  const r = await fetch(`http://127.0.0.1:${port}/vibeserver/admin/log?${await adminQ()}`);
  const j = r.ok ? await r.json() : {};
  await sleep(500);
  const gone = new Promise((res) => srv.once('exit', res));
  srv.kill('SIGTERM');
  await Promise.race([gone, sleep(8000)]);
  return { no: no.status, status: r.status, j, file: fs.readFileSync(logf, 'utf8') };
}

const a = await run(true);
ok(a.no === 401, `without the admin proof: 401 (got ${a.no})`);
ok(a.status === 200 && a.j.source === 'ring' && typeof a.j.pid === 'number' && !!a.j.role, `with it: 200, source "ring", role "${a.j.role}", pid ${a.j.pid}`);
const lines = String(a.j.text || '').split('\n').filter((l) => l.trim().length > 20);
ok(lines.length >= 5, `the log came back (${lines.length} lines)`);
ok(lines.length && lines.every((l) => a.file.includes(l)), 'every line in the download also reached the real stderr (a tee, not a diversion)');
ok(/admin page: log downloaded/.test(a.file), 'the download itself is logged');
ok(/admin API refused/.test(a.file), 'the refused try is logged too (still reaching stderr)');

const b = await run(false);
ok(b.status === 200 && b.j.source === 'none' && !b.j.text, `VIBE_LOG_RING=0: source "none", nothing kept (got "${b.j.source}")`);
ok(/admin page: log downloaded/.test(b.file) && b.file.split('\n').length >= lines.length / 2, 'VIBE_LOG_RING=0: the server\'s own log is complete as before');

console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
