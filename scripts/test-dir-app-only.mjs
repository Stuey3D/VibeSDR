// ★★ b100 AN APP-ONLY SERVER TELLS THE DIRECTORY SO (Stuart 11-30: "if they do the server doesnt get listed on the web
// directory page but it does appear in the app list") — vibeserver/directory.cpp buildStatus().
//
// A real vibeserver from this tree, listed (dirList) against a stand-in directory on loopback, with a stand-in cloudflared
// beside the binary (test-tunnel-selfcheck.mjs's way: the real one is never started, the real directory never contacted —
// VIBESERVER_DIRECTORY_URL accepts loopback only). Twice: config "web": false, then the default (web client on). The status
// it posts must carry "web":false / "web":true, and vibeserver.json must agree. SILENT: no audio.
// usage: VIBESERVER_BIN=… node scripts/test-dir-app-only.mjs   (~20 s; exit 3 = not run)
import fs from 'node:fs';
import http from 'node:http';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
let fails = 0;
const ok = (good, what) => { console.log(`   ${good ? 'ok' : 'FAIL'}   ${what}`); if (!good) fails++; };

const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN to a vibeserver built from this tree)'); process.exit(3); }
const deadline = setTimeout(() => { console.log('   FAIL aborted — the 120 s deadline passed'); process.exit(1); }, 120000);

async function run(tag, cfgExtra) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `vs-apponly-${tag}-`));
  for (const d of ['data', 'run', 'bin']) fs.mkdirSync(path.join(dir, d));
  const bin = path.join(dir, 'bin', 'vibeserver');
  fs.copyFileSync(BIN, bin); fs.chmodSync(bin, 0o755);
  fs.writeFileSync(path.join(dir, 'bin', 'cloudflared'), `#!/bin/sh
echo "INF |  https://apponly-${tag}-$$.trycloudflare.com  |"
trap 'exit 0' TERM INT
while :; do sleep 1; done
`);
  fs.chmodSync(path.join(dir, 'bin', 'cloudflared'), 0o755);

  const posted = [];
  const dirSrv = http.createServer((req, res) => {
    let body = '';
    req.on('data', (c) => { body += c; });
    req.on('end', () => {
      let j = {}; try { j = JSON.parse(body); } catch {}
      posted.push({ path: req.url, body: j });
      res.setHeader('Content-Type', 'application/json');
      if (req.url === '/api/directory/register')
        res.end(JSON.stringify({ id: 'apponly-id', key: 'k'.repeat(64), slug: 'apponly', address: 'apponly.example', verified: true, pingSec: 900 }));
      else if (req.url === '/api/directory/ping')
        res.end(JSON.stringify({ listed: true, verified: true, address: 'apponly.example', pingSec: 900 }));
      else { res.statusCode = 404; res.end('{}'); }
    });
  });
  const dirPort = await freePort();
  await new Promise((r) => dirSrv.listen(dirPort, '127.0.0.1', r));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' });
  await sleep(300);
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({
    configured: true, name: `App only ${tag}`, locator: 'IO92nh', adminPass: 'apponly-admin-pass', dirList: true, ...cfgExtra,
    radios: [{ label: 'App only', enabled: true, configured: true }],
  }));
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
                VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), VIBESERVER_DIRECTORY_URL: `http://127.0.0.1:${dirPort}` };
  const logPath = path.join(dir, 'server.log');
  const srv = spawn(bin, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2048000', '--freq', '96100000', '--mode', 'wfm'],
                    { env, stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
  const t0 = Date.now();
  while (Date.now() - t0 < 40000 && !posted.some((p) => p.body && p.body.status)) await sleep(300);
  let ident = null;
  try { ident = await (await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).json(); } catch {}
  let root403 = 0;
  try { root403 = (await fetch(`http://127.0.0.1:${port}/`)).status; } catch {}
  try { srv.kill('SIGTERM'); } catch {} try { rtl.kill('SIGTERM'); } catch {} dirSrv.close();
  await sleep(300);
  const first = posted.find((p) => p.body && p.body.status);
  return { dir, logPath, ident, status: first ? first.body.status : null, path: first ? first.path : '', root: root403 };
}

console.log('== web client OFF ("web": false), advertised');
const off = await run('off', { web: false });
ok(off.ident && off.ident.web === false, 'vibeserver.json says "web":false');
ok(off.root === 403, `GET / answers 403 (the "connect with the VibeSDR app" page) — got ${off.root}`);
ok(!!off.status, `the server posted its listing (${off.path || 'nothing posted — log: ' + off.logPath})`);
ok(off.status && off.status.web === false, '★★ the posted status carries "web":false — the directory page leaves it out, the app keeps it');

console.log('== web client ON (the default), advertised');
const on = await run('on', {});
ok(on.ident && on.ident.web === true, 'vibeserver.json says "web":true');
ok(!!on.status, `the server posted its listing (${on.path || 'nothing posted — log: ' + on.logPath})`);
ok(on.status && on.status.web === true, 'the posted status carries "web":true — listed on the page as before');

clearTimeout(deadline);
if (fails) { console.log(`\n${fails} FAILED — logs: ${off.logPath} ${on.logPath}`); process.exit(1); }
for (const d of [off.dir, on.dir]) fs.rmSync(d, { recursive: true, force: true });
console.log('\nall good');
