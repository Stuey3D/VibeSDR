// ★★★ A SAVE THAT DOES NOT TOUCH THE RADIO DOES NOT RESTART IT (b101, Stuart 2026-12-03) — the real vibeserver on a fake
// rtl_tcp, listed in a stand-in directory on loopback. Unit rules: vibeserver/test-live-settings.cpp (live_settings.h).
//
// The RX888 Docker box, 02:17: Stuart edited only his ANTENNA description in Setup and saved — "Configuration saved —
// restarting to apply it", every listener dropped, the quick tunnel came back on a new address and the directory listed
// it as unreachable for half a minute. Here, the paths a save now takes:
//   1. the question first (dryRun): an antenna edit "needs no restart"; nothing is written;
//   2. the save itself ("Apply", restart:true): answered restart:false, the SAME process carries on, the listener's
//      socket stays open, /vibeserver.json and /vibeserver/radios carry the new aerial and message at once, and the
//      directory is told within seconds — the new name and aerial, on the SAME address;
//   3. a sample-rate edit: the question says "restart", names "rate", counts the listener — and writes nothing;
//   4. the same edit through a per-tab save: written, not restarted, and owed (the .restart-pending marker);
//   5. the next "Apply", though itself live, restarts for what was owed — and the marker goes;
//   6. the question ("dryRun") never lands in config.json.
//   7. a front door + the radio's own process (Docker's vsd-unit / systemd's vibeserver@): a save through the DOOR reaches
//      the radio live through its config watch — the aerial, the message, an owner's gain rule — and neither restarts;
//   8. the tunnel blip: a listed server restarted on a new quick tunnel holds its listing on the last address until the
//      new one has had its chance to answer (pings its existing row, never re-registers).
// ★ SILENT: no audio, no browser. Loopback only; the real directory is never contacted (VIBESERVER_DIRECTORY_URL takes
//   loopback only). usage: VIBESERVER_BIN=… node scripts/test-live-settings.mjs   (~60 s)
import crypto from 'node:crypto';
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
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const until = async (f, ms = 5000) => { for (let i = 0; i < ms / 100; i++) { if (await f()) return true; await sleep(100); } return !!(await f()); };
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN to a vibeserver built from this tree)'); process.exit(3); }

const ADMIN = 'live-settings-admin';
const PUBLIC = 'https://rx888.example.org';   // ★ the owner's own address: no tunnel is started
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-live-'));
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
const cfgPath = path.join(dir, 'config.json');
fs.writeFileSync(cfgPath, JSON.stringify({
  configured: true, name: 'Live Settings Test', locator: 'IO83qm', adminPass: ADMIN, dirList: true, dirPublicUrl: PUBLIC,
  mdnsAdvertise: false,
  radios: [{ serial: 'LIVE0001', label: 'Test radio', driver: 'rtlsdr', enabled: true, configured: true, users: 3, rate: 2048000, antenna: 'Mini-Whip' }],
}));

// The stand-in directory: every ping it is sent, as the real one would read it.
const pings = [];
const dirSrv = http.createServer((req, res) => {
  let body = '';
  req.on('data', (c) => { body += c; if (body.length > 1 << 20) req.destroy(); });
  req.on('end', () => {
    let j = {}; try { j = JSON.parse(body); } catch {}
    res.setHeader('Content-Type', 'application/json');
    if (req.url === '/api/directory/register')
      res.end(JSON.stringify({ id: 'live-id', key: 'k'.repeat(64), slug: 'live', address: 'live.example', pingSec: 900 }));
    else if (req.url === '/api/directory/ping') {
      let status = {}; try { status = typeof j.status === 'string' ? JSON.parse(j.status) : (j.status || {}); } catch {}
      pings.push({ t: Date.now(), url: j.url, name: j.name, status });
      res.end(JSON.stringify({ listed: true, verified: true, address: 'live.example', pingSec: 900 }));
    } else { res.statusCode = 404; res.end('{}'); }
  });
});
const dirPort = await freePort();
await new Promise((r) => dirSrv.listen(dirPort, '127.0.0.1', r));

function ws(port, pathq) {
  const key = crypto.randomBytes(16).toString('base64');
  const s = net.connect(port, '127.0.0.1');
  const st = { frames: 0, closed: false };
  let hs = false;
  s.on('connect', () => s.write(`GET ${pathq} HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
  s.on('error', () => {});
  s.on('close', () => { st.closed = true; });
  s.on('data', (d) => { if (!hs) { if (d.indexOf('\r\n\r\n') < 0) return; hs = true; } st.frames++; });
  st.close = () => { try { s.write(Buffer.from([0x88, 0x80, 0, 0, 0, 0])); } catch {} s.destroy(); };
  return st;
}

const rtlPort = await freePort();
let port = await freePort();
while (port === rtlPort) port = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' });
await sleep(300);
const env = { ...process.env, VIBESERVER_CONFIG: cfgPath, VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'),
              VIBESERVER_DIRECTORY_URL: `http://127.0.0.1:${dirPort}`, HOME: dir };
const logPath = path.join(dir, 'server.log');
const logFd = fs.openSync(logPath, 'w');
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2048000', '--freq', '96100000', '--mode', 'wfm'],
                  { env, stdio: ['ignore', logFd, logFd] });
const stopAll = () => { for (const p of [srv, rtl]) { try { p.kill('SIGKILL'); } catch {} } try { dirSrv.close(); } catch {} };
process.on('exit', stopAll);
const deadline = setTimeout(() => { console.log('   FAIL the 120 s deadline passed'); stopAll(); process.exit(1); }, 120000);
const L = () => { try { return fs.readFileSync(logPath, 'utf8').slice(-262144); } catch { return ''; } };
const admin = async () => {
  const nonce = (await fetch(`http://127.0.0.1:${port}/vibeserver/auth`).then((r) => r.json())).nonce;
  return `vs_admin_nonce=${nonce}&vs_admin_auth=${crypto.createHmac('sha256', ADMIN).update(nonce).digest('hex')}`;
};
const getCfg = async () => JSON.parse(await fetch(`http://127.0.0.1:${port}/vibeserver/config?${await admin()}`).then((r) => r.text()));
const post = async (body) => {
  const r = await fetch(`http://127.0.0.1:${port}/vibeserver/config?${await admin()}`, { method: 'POST', body: JSON.stringify(body),
                        headers: { 'Content-Type': 'application/json' } });
  const t = await r.text(); let j = {}; try { j = JSON.parse(t); } catch {}
  return { status: r.status, j, t };
};
const getJson = async (p) => { try { return await fetch(`http://127.0.0.1:${port}${p}`).then((r) => r.json()); } catch { return {}; } };
const disk = () => JSON.parse(fs.readFileSync(cfgPath, 'utf8'));
const marker = cfgPath + '.restart-pending';
const restarts = () => (L().match(/restarting to apply it/g) || []).length;

try {
  ok(await until(async () => (await getJson('/vibeserver.json')).antenna === 'Mini-Whip', 15000), 'the server is up with its aerial');
  ok(await until(() => pings.length > 0, 15000), `it is listed (the stand-in directory has a ping, url ${pings[0]?.url})`);
  const firstUrl = pings[0]?.url;
  const a = ws(port, '/ws/user-spectrum?user_session_id=aaaaaaaa&bins=256');
  ok(await until(() => a.frames > 2, 5000), 'a listener is connected and receiving');

  // 1. the question
  let c = await getCfg();
  c.radios[0].antenna = 'Wellbrook loop, 10 m up';
  c.dirName = 'Stuart RX888 (loop)';
  c.landingMessage = 'On the loop tonight';
  let r = await post({ ...c, restart: true, dryRun: true });
  ok(r.status === 200 && r.j.dryRun === true && r.j.restart === false, `the question: an antenna / listing / message edit needs no restart: ${r.t}`);
  ok(disk().radios[0].antenna === 'Mini-Whip', '…and nothing was written');

  // 2. the save
  const pingsBefore = pings.length, tSave = Date.now();
  r = await post({ ...c, restart: true });
  ok(r.status === 200 && r.j.restart === false && r.j.live === true, `"Apply": answered restart:false, live:true: ${r.t}`);
  await sleep(2500);
  ok(srv.exitCode === null && srv.signalCode === null && restarts() === 0, '…the same process carries on (no "restarting to apply it")');
  const framesThen = a.frames; await sleep(800);
  ok(!a.closed && a.frames > framesThen, '…and the listener was never disconnected');
  const vj = await getJson('/vibeserver.json');
  ok(vj.antenna === 'Wellbrook loop, 10 m up' && vj.landingMessage === 'On the loop tonight',
     `/vibeserver.json has the new aerial and message at once: ${JSON.stringify({ antenna: vj.antenna, landingMessage: vj.landingMessage })}`);
  const rj = await getJson('/vibeserver/radios');
  ok(rj.radios?.[0]?.antenna === 'Wellbrook loop, 10 m up', '/vibeserver/radios (what the directory publishes) has it too');
  ok(await until(() => pings.length > pingsBefore && pings[pings.length - 1].name === 'Stuart RX888 (loop)', 8000),
     `the directory was told within seconds, not at the next 15-minute ping (${pings.length > pingsBefore ? ((pings[pings.length - 1].t - tSave) / 1000).toFixed(1) + ' s' : 'no ping'})`);
  const last = pings[pings.length - 1] || {};
  ok(last.url === firstUrl, `…on the SAME address (${last.url})`);
  ok(JSON.stringify(last.status || {}).includes('Wellbrook loop'), '…carrying the new aerial');
  ok(!('dryRun' in disk()), 'config.json holds no "dryRun" (the question is not a setting)');

  // 3. a sample rate: the question says restart
  c = await getCfg();
  c.radios[0].rate = 2400000;
  r = await post({ ...c, restart: true, dryRun: true });
  ok(r.status === 200 && r.j.restart === true, `the question: a sample-rate edit needs a restart: ${r.t}`);
  ok(Array.isArray(r.j.why) && r.j.why.some((w) => /^rate \(/.test(w)), `…and names it: ${JSON.stringify(r.j.why)}`);
  ok(r.j.listeners >= 1, `…and counts who it would disconnect (${r.j.listeners})`);
  ok(disk().radios[0].rate === 2048000 && restarts() === 0, '…and writes nothing, restarts nothing');

  // 4. the same edit through a per-tab save
  // ★ The page's per-tab save posts collect() — a fresh object with no "restart". (The config GET's answer carries the
  //   stray "restart": true that every Apply has left in config.json — kept on purpose, see main.cpp — so it goes here.)
  const perTab = { ...c }; delete perTab.restart;
  r = await post(perTab);
  ok(r.status === 200 && r.j.restart === false && r.j.pending === true, `a per-tab save of it: written, not restarted, owed: ${r.t}`);
  ok(disk().radios[0].rate === 2400000 && fs.existsSync(marker), '…the file has it and the restart is owed (marker)');
  await sleep(1500);
  ok(restarts() === 0 && !a.closed, '…and the listener is still on');

  // 5. the next Apply restarts for what was owed
  c = await getCfg();
  c.radios[0].antenna = 'Wellbrook loop';
  r = await post({ ...c, restart: true, dryRun: true });
  ok(r.j.restart === true && r.j.why?.some((w) => /^rate/.test(w)), `the question before the next Apply remembers the owed restart: ${JSON.stringify(r.j.why)}`);
  r = await post({ ...c, restart: true });
  ok(r.status === 200 && r.j.restart === true, `"Apply" restarts for it: ${r.t}`);
  ok(await until(() => restarts() >= 1, 6000), '…"Configuration saved — restarting to apply it."');
  ok(/this save needs a restart \(.*rate/.test(L()), '…and the log says why');
  ok(!fs.existsSync(marker), '…and nothing is owed any more');
  a.close();
} finally {
  clearTimeout(deadline);
  stopAll();
}

// ── 7. THE MULTI-PROCESS LAYOUT (Docker's vsd-unit, systemd's vibeserver@<serial>): a front door plus the radio's own
//      process. A save answered by the DOOR must reach the RADIO live through its config watch — the door owns no radio.
console.log('── a front door and a radio process: a save through the door ──');
{
  const dir2 = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-live2-'));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir2, d));
  let P = 0;
  for (let i = 0; i < 20 && !P; i++) {
    const p = await freePort();
    if (await new Promise((r) => { const t = net.createServer(); t.once('error', () => r(false)); t.listen(p + 1, '127.0.0.1', () => t.close(() => r(true))); })) P = p;
  }
  const cfg2 = path.join(dir2, 'config.json');
  const SER = 'LIVE0002';
  fs.writeFileSync(cfg2, JSON.stringify({
    configured: true, fullMode: true, name: 'Live Door Test', locator: 'IO83qm', adminPass: ADMIN, port: P, mdnsAdvertise: false,
    radios: [{ serial: SER, driver: 'rtlsdr', label: 'Door radio', enabled: true, configured: true, users: 3, rate: 2048000,
               freq: 96100000, demodMode: 'wfm', antenna: 'Discone', restGain: -1 }],
  }));
  let rtl2Port = await freePort();
  while (rtl2Port === P || rtl2Port === P + 1) rtl2Port = await freePort();
  const rtl2 = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtl2Port), '--rate', '2048000'], { stdio: 'ignore' });
  await sleep(300);
  const env2 = { ...process.env, VIBESERVER_NO_RADIO_SPAWN: '1', VIBESERVER_CONFIG: cfg2, VIBESERVER_DATA_DIR: path.join(dir2, 'data'),
                 VIBESERVER_RUNTIME_DIR: path.join(dir2, 'run'), HOME: dir2 };
  const doorLog = path.join(dir2, 'door.log'), radioLog = path.join(dir2, 'radio.log');
  const door = spawn(BIN, [], { env: env2, stdio: ['ignore', fs.openSync(doorLog, 'w'), fs.openSync(doorLog, 'a')] });
  const radio = spawn(BIN, ['--radio-serial', SER, '--tcp', `127.0.0.1:${rtl2Port}`], { env: env2, stdio: ['ignore', fs.openSync(radioLog, 'w'), fs.openSync(radioLog, 'a')] });
  const kill2 = () => { for (const x of [door, radio, rtl2]) { try { x.kill('SIGKILL'); } catch {} } };
  process.on('exit', kill2);
  const RL = () => { try { return fs.readFileSync(radioLog, 'utf8').slice(-262144); } catch { return ''; } };
  const j2 = async (port, p) => { try { return await fetch(`http://127.0.0.1:${port}${p}`).then((r) => r.json()); } catch { return {}; } };
  const admin2 = async () => {
    const nonce = (await fetch(`http://127.0.0.1:${P}/vibeserver/auth`).then((r) => r.json())).nonce;
    return `vs_admin_nonce=${nonce}&vs_admin_auth=${crypto.createHmac('sha256', ADMIN).update(nonce).digest('hex')}`;
  };
  try {
    ok(await until(async () => (await j2(P + 1, '/vibeserver.json')).antenna === 'Discone', 20000), 'the radio process is up with its aerial');
    ok(await until(async () => (await j2(P, '/vibeserver/radios')).radios?.length === 1, 10000), 'the front door lists it');
    const doorPid = door.pid, radioPid = radio.pid;
    const c2 = JSON.parse(await fetch(`http://127.0.0.1:${P}/vibeserver/config?${await admin2()}`).then((r) => r.text()));
    c2.radios[0].antenna = 'Wellbrook loop';
    c2.radios[0].restGain = 87;                 // an owner's gain rule (applyRadioLive)
    c2.landingMessage = 'Hello from the door';
    const r2 = await fetch(`http://127.0.0.1:${P}/vibeserver/config?${await admin2()}`, { method: 'POST', body: JSON.stringify({ ...c2, restart: true }) })
      .then(async (x) => ({ status: x.status, j: await x.json().catch(() => ({})) }));
    ok(r2.status === 200 && r2.j.restart === false, `the door answers restart:false: ${JSON.stringify(r2.j)}`);
    ok(await until(async () => (await j2(P + 1, '/vibeserver.json')).antenna === 'Wellbrook loop', 6000),
       'the RADIO process took the new aerial live from the file (its config watch)');
    ok(await until(async () => (await j2(P + 1, '/vibeserver.json')).landingMessage === 'Hello from the door', 3000), '…and the machine\'s landing message');
    ok(/this radio's live settings re-read/.test(RL()), '…and says so in its log (no restart)');
    ok(/rest=87/.test(RL()), '…including the owner\'s resting gain (applyRadioLive)');
    ok((await j2(P, '/vibeserver.json')).landingMessage === 'Hello from the door', 'the door serves the new message too');
    ok(door.exitCode === null && radio.exitCode === null && door.pid === doorPid && radio.pid === radioPid
       && !/restarting to apply it/.test(RL()) && !/restarting to apply it/.test(fs.readFileSync(doorLog, 'utf8')),
       'neither process restarted');

    // ★★★ b101 A RESTART FIELD ON THE RADIO, SAVED THROUGH THE DOOR (restart_target.h — the RX888 Docker gap: the door
    //     restarted ALONE and the radio kept its old settings). Now only the radio restarts; the door stays up.
    console.log('── a restart field on the radio, saved through the door: only the radio restarts ──');
    const inst0 = (await j2(P + 1, '/vibeserver.json')).instance;
    const c3 = JSON.parse(await fetch(`http://127.0.0.1:${P}/vibeserver/config?${await admin2()}`).then((r) => r.text()));
    c3.radios[0].users = 4;                     // not a live field: the radio's process must restart for it
    const post2 = async (port, body, adm) => fetch(`http://127.0.0.1:${port}/vibeserver/config?${adm}`, { method: 'POST', body: JSON.stringify(body) })
      .then(async (x) => ({ status: x.status, j: await x.json().catch(() => ({})) }));
    const q3 = await post2(P, { ...c3, restart: true, dryRun: true }, await admin2());
    ok(q3.status === 200 && q3.j.restart === true && q3.j.scope === 'radios', `the question: restart, scope "radios": ${JSON.stringify(q3.j)}`);
    const r3 = await post2(P, { ...c3, restart: true }, await admin2());
    ok(r3.status === 200 && r3.j.restart === true && r3.j.scope === 'radios' && r3.j.self === false && r3.j.radios?.length === 1
       && r3.j.radios[0].instance === inst0, `the door answers restart:true, scope radios, the radio's old instance: ${JSON.stringify(r3.j)}`);
    ok(await until(() => /the front door asked this radio to restart/.test(RL()), 6000), 'the radio took the door\'s request');
    ok(await until(async () => { const i = (await j2(P + 1, '/vibeserver.json')).instance; return i && i !== inst0; }, 30000),
       '…and came back as a NEW instance (restarted)');
    ok(await until(async () => { const i = (await j2(P, `/r/${r3.j.radios[0].id}/vibeserver.json`)).instance; return i && i !== inst0; }, 10000),
       '…which the page sees through the door\'s /r/<id>/ route');
    ok(door.exitCode === null && door.pid === doorPid && !/restarting to apply it/.test(fs.readFileSync(doorLog, 'utf8')),
       'the DOOR did not restart');
    ok(!fs.existsSync(path.join(dir2, 'run', `${SER}.restart-request`)), 'the request was consumed');

    // ★★ A MACHINE FIELD saved through the RADIO's page: the radio asks the door, which restarts the server.
    console.log('── a machine field saved through the radio\'s own page: the door restarts the server ──');
    const adminR = async () => {
      const nonce = (await fetch(`http://127.0.0.1:${P + 1}/vibeserver/auth`).then((r) => r.json())).nonce;
      return `vs_admin_nonce=${nonce}&vs_admin_auth=${crypto.createHmac('sha256', ADMIN).update(nonce).digest('hex')}`;
    };
    ok(await until(async () => !!(await j2(P + 1, '/vibeserver.json')).instance, 20000), 'the radio is answering again');
    const c4 = JSON.parse(await fetch(`http://127.0.0.1:${P + 1}/vibeserver/config?${await adminR()}`).then((r) => r.text()));
    c4.decoderMax = (c4.decoderMax | 0) + 2;    // a machine-level field every process reads at start
    const r4 = await post2(P + 1, { ...c4, restart: true }, await adminR());
    ok(r4.status === 200 && r4.j.restart === true && r4.j.scope === 'server' && r4.j.self === false,
       `the radio answers restart:true, scope server, not itself: ${JSON.stringify(r4.j)}`);
    ok(await until(() => /asked the front door to restart the server/.test(RL()), 3000), 'the radio asked the door');
    ok(await until(() => /a radio's setup page asked the front door to restart/.test(fs.readFileSync(doorLog, 'utf8')), 6000),
       '…and the door took the request');
    ok(await until(() => /restarting to apply it/.test(fs.readFileSync(doorLog, 'utf8')), 6000), '…and restarted the server');
  } finally { kill2(); }
  if (!fail) fs.rmSync(dir2, { recursive: true, force: true });
}

// ── 8. THE TUNNEL BLIP: a listed server whose radio restarted comes back on a NEW quick-tunnel address. The directory
//      re-proves an address on every ping and, failing, unlists — so the server must not tell it the new address until it
//      answers. Its listing keeps the LAST address meanwhile (bounded: VIBESERVER_TUNNEL_HOLD_SEC, 90 s for real). A
//      stand-in cloudflared prints a hostname that never answers, so here the bound runs out and it is published anyway.
console.log('── a listed server restarted on a new tunnel: the listing is held, not dropped ──');
{
  const dir3 = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-live3-'));
  for (const d of ['data', 'run', 'bin']) fs.mkdirSync(path.join(dir3, d));
  const bin3 = path.join(dir3, 'bin', 'vibeserver');
  fs.copyFileSync(BIN, bin3); fs.chmodSync(bin3, 0o755);
  const startedAt = path.join(dir3, 'cloudflared-started.txt');
  fs.writeFileSync(path.join(dir3, 'bin', 'cloudflared'), `#!/bin/sh
node -e 'console.log(Date.now())' >> '${startedAt}'
echo "INF |  https://live-hold-$(date +%s)$$.trycloudflare.com  |"
trap 'exit 0' TERM INT
while :; do sleep 1; done
`);
  fs.chmodSync(path.join(dir3, 'bin', 'cloudflared'), 0o755);
  // ★ An EXISTING listing: the id and key a previous run of this server was given (what a restart finds on disk).
  fs.writeFileSync(path.join(dir3, 'data', 'directory.json'), JSON.stringify({ id: 'live-id', key: 'k'.repeat(64), slug: 'live', until: 0 }));
  const cfg3 = path.join(dir3, 'config.json');
  fs.writeFileSync(cfg3, JSON.stringify({ configured: true, name: 'Live Hold Test', locator: 'IO83qm', adminPass: ADMIN, dirList: true,
    mdnsAdvertise: false, radios: [{ serial: 'LIVE0003', label: 'Hold radio', driver: 'rtlsdr', enabled: true, configured: true, users: 3, rate: 2048000 }] }));
  const calls = [];
  const dir3Srv = http.createServer((req, res) => {
    let body = ''; req.on('data', (c) => { body += c; });
    req.on('end', () => {
      let j = {}; try { j = JSON.parse(body); } catch {}
      calls.push({ t: Date.now(), path: req.url, url: j.url });
      res.setHeader('Content-Type', 'application/json');
      if (req.url === '/api/directory/ping') res.end(JSON.stringify({ listed: true, verified: true, address: 'live.example', pingSec: 900 }));
      else if (req.url === '/api/directory/register') res.end(JSON.stringify({ id: 'live-id', key: 'k'.repeat(64), slug: 'live', pingSec: 900 }));
      else { res.statusCode = 404; res.end('{}'); }
    });
  });
  const d3Port = await freePort();
  await new Promise((r) => dir3Srv.listen(d3Port, '127.0.0.1', r));
  let rtl3Port = await freePort(), p3 = await freePort();
  while (p3 === rtl3Port) p3 = await freePort();
  const rtl3 = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtl3Port), '--rate', '2048000'], { stdio: 'ignore' });
  await sleep(300);
  const log3 = path.join(dir3, 'server.log');
  const HOLD = 4;
  const srv3 = spawn(bin3, ['--tcp', `127.0.0.1:${rtl3Port}`, '--port', String(p3), '--rate', '2048000', '--freq', '96100000', '--mode', 'wfm'],
    { env: { ...process.env, VIBESERVER_CONFIG: cfg3, VIBESERVER_DATA_DIR: path.join(dir3, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir3, 'run'),
             VIBESERVER_DIRECTORY_URL: `http://127.0.0.1:${d3Port}`, VIBESERVER_TUNNEL_HOLD_SEC: String(HOLD), HOME: dir3 },
      stdio: ['ignore', fs.openSync(log3, 'w'), fs.openSync(log3, 'a')] });
  const kill3 = () => { for (const x of [srv3, rtl3]) { try { x.kill('SIGTERM'); } catch {} } try { dir3Srv.close(); } catch {} };
  process.on('exit', kill3);
  try {
    ok(await until(() => calls.some((c) => c.path === '/api/directory/ping'), 40000), 'the restarted server pings its existing listing');
    const t0 = Number((fs.existsSync(startedAt) ? fs.readFileSync(startedAt, 'utf8') : '').trim().split('\n')[0]) || 0;
    const first = calls.find((c) => c.path === '/api/directory/ping');
    const waited = t0 && first ? (first.t - t0) / 1000 : -1;
    ok(waited >= HOLD - 0.5, `…only after the new tunnel had been given its chance to answer (${waited.toFixed(1)} s after it started, hold ${HOLD} s)`);
    ok(!calls.some((c) => c.path === '/api/directory/register'), '…by PING on its id and key — no new registration, the listing is the same row');
    ok(/the listing kept its last address meanwhile/.test(fs.readFileSync(log3, 'utf8')), '…and says so in its log');
  } finally { kill3(); await sleep(500); }
  if (!fail) fs.rmSync(dir3, { recursive: true, force: true });
}
console.log(`\n${pass} passed, ${fail} failed`);
if (fail) { console.log(`server log: ${logPath}`); process.exit(1); }
fs.rmSync(dir, { recursive: true, force: true });
