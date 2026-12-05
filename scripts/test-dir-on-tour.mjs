// ★★ b101 ON TOUR (Stuart 12-02) — what a Pi / Linux / Mac server SENDS the directory (vibeserver/directory.cpp tourJson),
// and that the home location never reaches anything a listener can read.
//
// A real vibeserver from this tree, listed (dirList) against a stand-in directory on loopback, with a stand-in cloudflared
// beside the binary (test-dir-app-only.mjs's way: the real one is never started, the real directory never contacted —
// VIBESERVER_DIRECTORY_URL accepts loopback only). Three configs:
//   1. a home of its own + the switch on: the register AND the ping carry "homeGrid" and "onTour":true;
//   2. no home box, the switch off: "homeGrid" is the location above (home = the place it was set up at), "onTour":false;
//   3. a junk home: no "homeGrid" at all, "onTour" still said.
//   4. an older config (neither key): home = the location above, not switched on.
// And the home grid is in neither vibeserver.json, the landing page nor /vibeserver/radios. SILENT: no audio.
// usage: VIBESERVER_BIN=… node scripts/test-dir-on-tour.mjs   (~60 s; exit 3 = not run)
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
const deadline = setTimeout(() => { console.log('   FAIL aborted — the 300 s deadline passed'); process.exit(1); }, 300000);
const ADMIN = 'ontour-admin-pass';

async function run(tag, cfgExtra) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `vs-ontour-${tag}-`));
  for (const d of ['data', 'run', 'bin']) fs.mkdirSync(path.join(dir, d));
  const bin = path.join(dir, 'bin', 'vibeserver');
  fs.copyFileSync(BIN, bin); fs.chmodSync(bin, 0o755);
  fs.writeFileSync(path.join(dir, 'bin', 'cloudflared'), `#!/bin/sh
echo "INF |  https://ontour-${tag}-$$.trycloudflare.com  |"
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
        res.end(JSON.stringify({ id: 'ontour-id', key: 'k'.repeat(64), slug: 'ontour', address: 'ontour.example', verified: true, pingSec: 900 }));
      else if (req.url === '/api/directory/ping')   // ★ the directory's verdict, as the real one gives it (directory/src/tour.js)
        res.end(JSON.stringify({ listed: true, verified: true, address: 'ontour.example', pingSec: 900, onTour: j.onTour === true || tag === 'away' }));
      else { res.statusCode = 404; res.end('{}'); }
    });
  });
  const dirPort = await freePort();
  await new Promise((r) => dirSrv.listen(dirPort, '127.0.0.1', r));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' });
  await sleep(300);
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({
    configured: true, name: `On tour ${tag}`, locator: 'EN70vn', adminPass: ADMIN, dirList: true, ...cfgExtra,
    radios: [{ label: 'On tour', enabled: true, configured: true }],
  }));
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
                VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), VIBESERVER_DIRECTORY_URL: `http://127.0.0.1:${dirPort}` };
  const logPath = path.join(dir, 'server.log');
  const srv = spawn(bin, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2048000', '--freq', '96100000', '--mode', 'wfm'],
                    { env, stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
  const t0 = Date.now();
  while (Date.now() - t0 < 60000 && !posted.some((p) => p.path === '/api/directory/ping' && p.body && p.body.status)) await sleep(300);
  await sleep(500);
  const text = async (u) => { try { return await (await fetch(`http://127.0.0.1:${port}${u}`)).text(); } catch { return ''; } };
  const ident = await text('/vibeserver.json');
  const landing = await text('/');
  const radios = await text('/vibeserver/radios');
  try { srv.kill('SIGTERM'); } catch {} try { rtl.kill('SIGTERM'); } catch {} dirSrv.close();
  await sleep(300);
  return { dir, logPath, ident, landing, radios, posted,
           reg: (posted.find((p) => p.path === '/api/directory/register') || {}).body || null,
           ping: (posted.find((p) => p.path === '/api/directory/ping' && p.body && p.body.status) || {}).body || null };
}

console.log('== 1. a home of its own (IO92pj) and the switch on, listed from Ohio (EN70vn)');
const a = await run('away', { homeLocator: 'IO92pj', onTour: true });
ok(!!a.reg && !!a.ping, `registered and pinged (${a.posted.map((p) => p.path).join(', ') || 'nothing posted — log: ' + a.logPath})`);
ok(a.reg && a.reg.homeGrid === 'IO92pj' && a.reg.onTour === true, '★ the REGISTER carries homeGrid IO92pj and onTour:true');
ok(a.ping && a.ping.homeGrid === 'IO92pj' && a.ping.onTour === true && a.ping.grid === 'EN70vn', '★ the PING carries them beside the current grid (EN70vn)');
ok(a.ping && !JSON.stringify(a.ping.status || {}).includes('IO92'), '★★★ …and never inside the status (which the directory keeps)');
// ★ the home SQUARE as given (any case) — the landing page's own JavaScript carries example locators of its own (IO92nh)
const leak = (t) => /io92pj/i.test(t || '');
ok(a.ident && !leak(a.ident) && !leak(a.landing) && !leak(a.radios),
   `★★★ the home grid is in neither vibeserver.json, the landing page nor /vibeserver/radios (${[['vibeserver.json', a.ident], ['landing', a.landing], ['radios', a.radios]].filter(([, t]) => leak(t)).map(([n]) => n).join(', ') || 'none'}; ${a.landing.length} B landing)`);

console.log('== 2. no home box, the switch off — home is the location above');
const b = await run('athome', { onTour: false });
ok(b.ping && b.ping.homeGrid === 'EN70vn' && b.ping.onTour === false, `the ping says homeGrid = the location (EN70vn), onTour:false (${b.ping ? JSON.stringify({ homeGrid: b.ping.homeGrid, onTour: b.ping.onTour }) : 'no ping'})`);

console.log('== 3. a junk home');
const c = await run('junk', { homeLocator: 'not a grid' });
ok(c.ping && !('homeGrid' in c.ping) && c.ping.onTour === false, `no homeGrid at all for a junk home; onTour still said (false) — ${c.ping ? JSON.stringify({ homeGrid: c.ping.homeGrid, onTour: c.ping.onTour }) : 'no ping: ' + c.posted.map((p) => p.path).join(', ')}`);

console.log('== an older config (neither key) — at home, as before');
const d = await run('older', {});
ok(d.ping && d.ping.homeGrid === 'EN70vn' && d.ping.onTour === false, 'an older config: home = the location, not switched on');

clearTimeout(deadline);
if (fails) { console.log(`\n${fails} FAILED — logs: ${[a, b, c, d].map((r) => r.logPath).join(' ')}`); process.exit(1); }
for (const r of [a, b, c, d]) fs.rmSync(r.dir, { recursive: true, force: true });
console.log('\nall good');
