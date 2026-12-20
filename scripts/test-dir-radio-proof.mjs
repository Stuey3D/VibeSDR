// ★★★ A RADIO'S OWN PORT ANSWERS THE DIRECTORY'S CHALLENGE (Stuart 12-20: "the M1 Air has dropped off the directory").
// On the Mac the front door starts each radio as its own process with its own port, and the Air's named tunnel
// (demo3) points at the radio's port (48001). The directory key was loaded only by the front door (the process that
// publishes), so the directory's verify — vibeserver.json?dirNonce=… through the tunnel — got no dirProof from the
// radio, and the listing expired. Every process now reads the saved key (directory.cpp setStateDir).
//
// A real engine from this tree as a front door plus its radio as a separate process (on a fake rtl_tcp), listed against a stand-in directory on
// loopback. Passes when BOTH ports answer the challenge with the same proof.
// Usage: VIBESERVER_BIN=…/vibeserver-engine node scripts/test-dir-radio-proof.mjs
import http from 'node:http';
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { spawn } from 'node:child_process';

const BIN = process.env.VIBESERVER_BIN;
if (!BIN || !fs.existsSync(BIN)) { console.log('SKIP: set VIBESERVER_BIN'); process.exit(0); }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((r) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => r(p)); }); });
let pass = 0, fail = 0;
const ok = (c, m) => { if (c) { pass++; console.log('   ok  ', m); } else { fail++; console.log('   FAIL', m); } };

const KEY = 'k'.repeat(64), NONCE = '00112233445566778899aabbccddeeff';
const want = crypto.createHmac('sha256', KEY).update(NONCE).digest('hex');
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-dirproof-'));
fs.mkdirSync(path.join(dir, 'data'));
const posted = [];
const dirSrv = http.createServer((req, res) => {
  req.on('data', () => {});
  req.on('end', () => {
    posted.push(req.url);
    res.setHeader('Content-Type', 'application/json');
    if (req.url === '/api/directory/register')
      res.end(JSON.stringify({ id: 'proof-id', key: KEY, slug: 'proof', address: 'proof.example', verified: true, pingSec: 900 }));
    else if (req.url === '/api/directory/ping')
      res.end(JSON.stringify({ listed: true, verified: true, address: 'proof.example', pingSec: 900 }));
    else { res.statusCode = 404; res.end('{}'); }
  });
});
const dirPort = await freePort();
await new Promise((r) => dirSrv.listen(dirPort, '127.0.0.1', r));
const port = await freePort();
const serial = `dirproof${port}`;
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({
  configured: true, port, name: 'Radio proof test', locator: 'IO92nh', adminPass: 'dirproof-admin-pass',
  dirList: true, dirPublicUrl: `http://127.0.0.1:${port + 1}`,
  radios: [{ serial, driver: 'rtlsdr', label: 'A', enabled: true, configured: true, users: 1, rate: 2048000 }],
}));
// ★ The radio's process exactly as the door would start it — by serial — on a fake rtl_tcp in place of the hardware
//   (as test-bg-decode-frontdoor); VIBESERVER_NO_RADIO_SPAWN keeps the door from starting a second one.
let rtlPort = 0;
while (!rtlPort || (rtlPort >= port && rtlPort <= port + 2)) rtlPort = await freePort();
const rtl = spawn(process.execPath, [path.join(path.dirname(new URL(import.meta.url).pathname), '..', 'vibeserver/fake-rtl-tcp.mjs'),
                                     '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' });
await sleep(300);
const env = { ...process.env, VIBESERVER_NO_RADIO_SPAWN: '1', VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
              VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), VIBESERVER_DIRECTORY_URL: `http://127.0.0.1:${dirPort}` };
const logPath = path.join(dir, 'door.log');
const door = spawn(BIN, ['--port', String(port)], { env, stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
const radioLog = path.join(dir, 'radio.log');
const radio = spawn(BIN, ['--radio-serial', serial, '--tcp', `127.0.0.1:${rtlPort}`, '--freq', '7074000', '--mode', 'usb'],
                    { env, stdio: ['ignore', fs.openSync(radioLog, 'w'), fs.openSync(radioLog, 'a')] });

const proofAt = async (p) => {
  try { const j = await (await fetch(`http://127.0.0.1:${p}/vibeserver.json?dirNonce=${NONCE}`, { signal: AbortSignal.timeout(3000) })).json();
        return typeof j.dirProof === 'string' ? j.dirProof : ''; } catch { return null; }
};
let doorProof = '', radioProof = '', radioUp = false;
const t0 = Date.now();
while (Date.now() - t0 < 40000) {
  doorProof = (await proofAt(port)) || '';
  const r = await proofAt(port + 1);
  if (r !== null) radioUp = true;
  radioProof = r || '';
  if (doorProof && radioProof) break;
  await sleep(500);
}
const log = fs.readFileSync(logPath, 'utf8');
for (const p of [door, radio, rtl]) { try { p.kill('SIGTERM'); } catch {} }
await sleep(800);
for (const p of [door, radio, rtl]) { try { if (p.exitCode === null && p.signalCode === null) p.kill('SIGKILL'); } catch {} }
dirSrv.close();

ok(posted.includes('/api/directory/register'), `the front door registered with the directory (${posted.join(', ') || 'nothing'})`);
ok(doorProof === want, 'the front door answers the challenge with the right proof');
ok(radioUp, `the radio's own port (${port + 1}) answers vibeserver.json`);
ok(radioProof === want, '★★★ the RADIO\'s port answers the challenge with the same proof — the port a tunnel may point at');
console.log(`${pass} passed, ${fail} failed${fail ? `   (logs: ${logPath} ${radioLog})` : ''}`);
if (!fail) fs.rmSync(dir, { recursive: true, force: true });
process.exit(fail ? 1 : 0);
