// test-dir-one-radio.mjs — ★★★ ONE RADIO BEHIND A FRONT DOOR IS LISTED ONCE, BY THE DOOR (12-20).
// A Full-mode machine with one radio is two processes: the door and the radio. Both listed the server, so the radio ran a second
// tunnel and gave the directory its own port, which answers this machine only ("open it directly" led nowhere every other ping).
// Real binaries laid out as systemd runs them, a stand-in directory on loopback and a stand-in cloudflared that counts its starts.
// (A server with NO door still lists itself: test-dir-on-tour.mjs.) SILENT.   usage: VIBESERVER_BIN=… node scripts/test-dir-one-radio.mjs   (exit 3 = not run)
import fs from 'node:fs';
import http from 'node:http';
import net from 'node:net';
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
const until = async (f, ms) => { for (let t = 0; t < ms; t += 200) { if (f()) return true; await sleep(200); } return !!f(); };
const portFree = (q) => new Promise((r) => { const s = net.createServer(); s.once('error', () => r(false)); s.listen(q, () => s.close(() => r(true))); });
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'v1r-'));   // ★ short: the hand-off socket must fit in sun_path
for (const d of ['data', 'run', 'bin']) fs.mkdirSync(path.join(dir, d));
const bin = path.join(dir, 'bin', 'vibeserver'), starts = path.join(dir, 'tunnels');
fs.copyFileSync(BIN, bin); fs.chmodSync(bin, 0o755); fs.writeFileSync(starts, '');
fs.writeFileSync(path.join(dir, 'bin', 'cloudflared'), `#!/bin/sh\necho "$*" >> '${starts}'\necho "INF |  https://oneradio-$$.trycloudflare.com  |"\ntrap 'exit 0' TERM INT\nwhile :; do sleep 1; done\n`);
fs.chmodSync(path.join(dir, 'bin', 'cloudflared'), 0o755);

let P = 0; while (!P) { const p = await freePort(); if (await portFree(p) && await portFree(p + 1)) P = p; }
const other = async () => { for (;;) { const p = await freePort(); if (p !== P && p !== P + 1) return p; } };
const pings = [];
const dirSrv = http.createServer((req, res) => {
  let body = ''; req.on('data', (c) => { body += c; });
  req.on('end', () => {
    let j = {}; try { j = JSON.parse(body); } catch {}
    if (req.url === '/api/directory/ping') pings.push(j);
    res.setHeader('Content-Type', 'application/json');
    res.end(JSON.stringify({ id: 'one-id', key: 'k'.repeat(64), slug: 'one', address: 'one.example', listed: true, verified: true, pingSec: 900 }));
  });
});
const dirPort = await other(); await new Promise((r) => dirSrv.listen(dirPort, '127.0.0.1', r));
const rtlPort = await other();
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, fullMode: true, name: 'One radio', locator: 'EN70vn', adminPass: 'one-radio-pass',
  port: P, dirList: true, radios: [{ serial: 'one-a', driver: 'rtlsdr', label: 'Only', enabled: true, configured: true, users: 3, rate: 2048000 }] }));
const env = { ...process.env, VIBESERVER_NO_RADIO_SPAWN: '1', VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
              VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), VIBESERVER_DIRECTORY_URL: `http://127.0.0.1:${dirPort}`, HOME: dir };
const procs = [spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' })];
await sleep(300);
const run = (name, args) => { const fd = fs.openSync(path.join(dir, name + '.log'), 'w'); procs.push(spawn(bin, args, { env, stdio: ['ignore', fd, fd] })); };
const log = (name) => fs.readFileSync(path.join(dir, name + '.log'), 'utf8');
const stop = () => { for (const p of procs) { try { p.kill('SIGTERM'); } catch {} } };
process.on('exit', stop);
run('door', []);
run('radio', ['--radio-serial', 'one-a', '--tcp', `127.0.0.1:${rtlPort}`, '--freq', '96100000', '--mode', 'wfm']);

ok(await until(() => /front door on port/.test(log('door')), 15000), 'the door is up');
ok(await until(() => /answers this machine only/.test(log('radio')) && /VibeServer listening on port/.test(log('radio')), 20000), "the radio is up, its own port this machine's only");
ok(await until(() => pings.some((p) => p.status), 40000), 'the server is listed (by the door)');
await sleep(12000);                                             // ★ the radio's own listing, where it makes one, comes ~10 s after it starts
const ports = [...new Set(pings.flatMap((p) => p.lan || []).map((h) => Number(h.split(':').pop())))];
ok(!/\[directory\] apply: starting worker/.test(log('radio')), '★★★ the radio does not list the server as well');
ok(!ports.includes(P + 1), `★★★ the directory is never given the radio's private port (given: ${ports.map((p) => (p === P ? 'the door' : p === P + 1 ? "the radio's" : p)).join(', ') || 'none'})`);
const tunnels = fs.readFileSync(starts, 'utf8').trim().split('\n').filter((l) => l.includes('--url'));
ok(tunnels.length === 1 && tunnels[0].includes(`:${P} `), `★ one tunnel, to the door (${tunnels.length})`);

stop(); dirSrv.close(); await sleep(400);
console.log(`\n${pass} passed, ${fail} failed`);
if (fail) console.log(`   (logs: ${dir})`); else fs.rmSync(dir, { recursive: true, force: true });
process.exit(fail ? 1 : 0);
