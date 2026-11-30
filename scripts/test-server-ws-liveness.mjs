// test-server-ws-liveness.mjs — ★★★ A BUSY PAGE IS NOT A DEAD ONE (docs/v12/WS-LIVENESS.md, Stuart's RX888 box, 2026-11-30).
//   The REAL server (fake rtl_tcp) and raw WebSocket clients that decide, frame by frame, whether to answer the server's
//   pings and whether to send application messages — so every side of the liveness rule is driven on purpose:
//     A  lv=1, answers pings, sends NOTHING        → kept past 30 s ("busy page kept"), released at ~120 s as app-stale
//     B  lv=1, does NOT answer pings, sends nothing → released at 30–42 s as pong-timeout (a link gone, no FIN)
//     C  proto=1 WITHOUT lv, answers pings          → released at 30–42 s (the rule Jr and older clients keep)
//     D  lv=1, app ping every 10 s                  → alive throughout
//     E  one session: spectrum lv=1 deaf + audio lv=1 answering pings → the spectrum socket is kept (the session is heard)
//     F  proto 0 answering pings → alive; proto 0 deaf → released at 20–30 s (legacy rule unchanged)
//     G  lv=1 sends a close frame → the server is gone within 2 s
//   and the tally: every release logs "[releases: …]" and /vibeserver.json carries wsLive counts that match.
//     VIBESERVER_BIN=…/vibeserver node scripts/test-server-ws-liveness.mjs        (~2.5 min, silent: no audio device)
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   not run — VIBESERVER_BIN needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const sid = () => crypto.randomBytes(8).toString('hex');

/** A raw RFC 6455 client: masks what it sends, answers pings only when `pong`, sends {"type":"ping","ka":1} every
 *  `appEvery` ms when set. Records when the server closed it. */
function rawWs(port, pathQ, { pong = true, appEvery = 0 } = {}) {
  const t0 = Date.now();
  const st = { closedAfter: null, pingsSeen: 0, sock: null, close: () => {}, sendClose: () => {} };
  const s = net.connect(port, '127.0.0.1');
  st.sock = s;
  const frame = (op, payload = Buffer.alloc(0)) => {
    const mask = crypto.randomBytes(4);
    const len = payload.length;
    const hdr = len < 126 ? Buffer.from([0x80 | op, 0x80 | len]) : Buffer.from([0x80 | op, 0x80 | 126, len >> 8, len & 255]);
    const body = Buffer.from(payload); for (let i = 0; i < body.length; i++) body[i] ^= mask[i & 3];
    return Buffer.concat([hdr, mask, body]);
  };
  let buf = Buffer.alloc(0), upgraded = false, timer = null;
  s.on('connect', () => {
    s.write(`GET ${pathQ} HTTP/1.1\r\nHost: 127.0.0.1:${port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n`
          + `Sec-WebSocket-Key: ${crypto.randomBytes(16).toString('base64')}\r\nSec-WebSocket-Version: 13\r\n\r\n`);
  });
  s.on('data', (d) => {
    buf = Buffer.concat([buf, d]);
    if (!upgraded) {
      const i = buf.indexOf('\r\n\r\n'); if (i < 0) return;
      if (!/^HTTP\/1\.1 101/.test(buf.slice(0, i).toString())) { st.closedAfter = 0; s.destroy(); return; }
      upgraded = true; buf = buf.slice(i + 4);
      if (appEvery) timer = setInterval(() => { try { s.write(frame(1, Buffer.from('{"type":"ping","ka":1}'))); } catch {} }, appEvery);
    }
    for (;;) {
      if (buf.length < 2) return;
      let len = buf[1] & 0x7f, off = 2;
      if (len === 126) { if (buf.length < 4) return; len = buf.readUInt16BE(2); off = 4; }
      else if (len === 127) { if (buf.length < 10) return; len = Number(buf.readBigUInt64BE(2)); off = 10; }
      if (buf.length < off + len) return;
      const op = buf[0] & 0x0f, payload = buf.slice(off, off + len);
      buf = buf.slice(off + len);
      if (op === 0x9) { st.pingsSeen++; if (pong) s.write(frame(0xA, payload)); }
      if (op === 0x8) { if (st.closedAfter === null) st.closedAfter = (Date.now() - t0) / 1000; }
    }
  });
  const done = () => { clearInterval(timer); if (st.closedAfter === null) st.closedAfter = (Date.now() - t0) / 1000; };
  s.on('close', done); s.on('error', () => {});
  st.close = () => { clearInterval(timer); s.destroy(); };
  st.sendClose = () => { try { s.write(frame(0x8, Buffer.from([0x03, 0xe9]))); } catch {} };
  return st;
}

const children = [];
let dir = '';
const all = [];
try {
  dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-wslive-'));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Liveness test', locator: 'IO90bs', adminPass: 'liveness-admin',
    radios: [{ serial: 'lv-test', label: 'Test radio', enabled: true, configured: true, users: 20 }] }));
  const rtlPort = await freePort(), port = await freePort();
  children.push(spawn('nice', ['-n', '10', process.execPath, path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' }));
  await sleep(400);
  const logFd = fs.openSync(path.join(dir, 'server.log'), 'w');
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  children.push(spawn('nice', ['-n', '10', BIN, '--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '144800000', '--mode', 'nfm', '--users', '20'],
    { env, stdio: ['ignore', logFd, logFd] }));
  const L = () => { try { return fs.readFileSync(path.join(dir, 'server.log'), 'utf8'); } catch { return ''; } };
  let up = false;
  for (let i = 0; i < 150 && !up; i++) { try { await fetch(`http://127.0.0.1:${port}/vibeserver.json`, { signal: AbortSignal.timeout(1000) }); up = true; } catch { await sleep(100); } }
  ok(up, 'server up');
  const spec = (q) => `/ws/user-spectrum?mode=binary8&bins=128&client=liveness-test&${q}`;
  const aud = (q) => `/ws/audio?codec=opus&client=liveness-test&${q}`;
  const sE = sid();
  const C = {
    A: rawWs(port, spec(`user_session_id=${sid()}&proto=1&lv=1`), { pong: true }),
    B: rawWs(port, spec(`user_session_id=${sid()}&proto=1&lv=1`), { pong: false }),
    C: rawWs(port, spec(`user_session_id=${sid()}&proto=1`), { pong: true }),
    D: rawWs(port, spec(`user_session_id=${sid()}&proto=1&lv=1`), { pong: true, appEvery: 10000 }),
    Es: rawWs(port, spec(`user_session_id=${sE}&proto=1&lv=1`), { pong: false }),
    Ea: rawWs(port, aud(`user_session_id=${sE}&proto=1&lv=1`), { pong: true }),
    F0: rawWs(port, spec(`user_session_id=${sid()}`), { pong: true }),
    F1: rawWs(port, spec(`user_session_id=${sid()}`), { pong: false }),
    G: rawWs(port, spec(`user_session_id=${sid()}&proto=1&lv=1`), { pong: true, appEvery: 5000 }),
  };
  all.push(...Object.values(C));
  await sleep(5000);
  C.G.sendClose(); const g0 = Date.now();
  for (let i = 0; i < 20 && C.G.closedAfter === null; i++) await sleep(100);
  ok(C.G.closedAfter !== null && Date.now() - g0 < 2500, `G: a close frame — the server closed within ${((Date.now() - g0) / 1000).toFixed(1)} s`);

  await sleep(70000 - 5000 - (Date.now() - g0));
  console.log(`   — at 70 s: A ${C.A.closedAfter}, B ${C.B.closedAfter}, C ${C.C.closedAfter}, D ${C.D.closedAfter}, E spec ${C.Es.closedAfter} audio ${C.Ea.closedAfter}, F0 ${C.F0.closedAfter}, F1 ${C.F1.closedAfter}`);
  ok(C.A.closedAfter === null, 'A: lv=1 answering pings, no application message for 70 s — KEPT (the busy page)');
  ok(C.B.closedAfter !== null && C.B.closedAfter >= 29 && C.B.closedAfter <= 42, `B: lv=1 deaf to pings — released at ${C.B.closedAfter} s (30–42)`);
  ok(C.C.closedAfter !== null && C.C.closedAfter >= 29 && C.C.closedAfter <= 42, `C: proto=1 without lv, answering pings — released at ${C.C.closedAfter} s (the old rule, Jr's)`);
  ok(C.D.closedAfter === null, 'D: lv=1 with app pings — alive');
  ok(C.Es.closedAfter === null && C.Ea.closedAfter === null, 'E: a deaf spectrum socket is kept while its session\'s audio socket answers pings');
  ok(C.Es.pingsSeen >= 5, `E: the server kept pinging the quiet spectrum socket (${C.Es.pingsSeen} pings)`);
  ok(C.F0.closedAfter === null, 'F: proto 0 answering pings — alive (legacy rule)');
  ok(C.F1.closedAfter !== null && C.F1.closedAfter >= 19 && C.F1.closedAfter <= 31, `F: proto 0 deaf — released at ${C.F1.closedAfter} s (20–30)`);
  ok(/busy page, kept \[releases:/.test(L()), 'log: the busy page kept is said, with the tally');

  for (let i = 0; i < 75 && C.A.closedAfter === null; i++) await sleep(1000);
  ok(C.A.closedAfter !== null && C.A.closedAfter >= 119 && C.A.closedAfter <= 132, `A: released for app silence at ${C.A.closedAfter} s (120–132) though it answered pings (the stale ceiling)`);
  ok(C.D.closedAfter === null, `D: still alive at ${((Date.now() - g0) / 1000 + 5).toFixed(0)} s`);
  const log = L();
  const n = (re) => (log.match(re) || []).length;
  console.log(`   — log: pong-timeout ${n(/not even a pong/g)}, app-stale ${n(/releasing the stale session/g)}, app-quiet ${n(/no application message from session \S+ for \d+ s \(proto \d+\) — releasing/g)}, legacy ${n(/idle >20s/g)}`);
  ok(n(/not even a pong/g) >= 1, 'log: B released as "not even a pong"');
  ok(n(/releasing the stale session/g) >= 1, 'log: A released as stale');
  ok(n(/\(proto 1\) — releasing the dead session/g) >= 1, 'log: C released by the application-message rule');
  const last = [...log.matchAll(/\[releases: ([^\]]+)\]/g)].pop()?.[1] || '';
  console.log(`   — last tally line: ${last}`);
  const j = await (await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).json();
  console.log(`   — /vibeserver.json wsLive ${JSON.stringify(j.wsLive)}`);
  ok(j.wsLive && j.wsLive.pong >= 1 && j.wsLive.stale >= 1 && j.wsLive.quiet >= 1 && j.wsLive.legacy >= 1 && j.wsLive.kept >= 1,
     '/vibeserver.json wsLive counts every kind of release and the kept busy page');
} catch (e) { ok(false, `driver: ${e?.stack || e}`); }
finally {
  for (const c of all) { try { c.close(); } catch {} }
  for (const c of children) { try { c.kill('SIGTERM'); } catch {} }
  await sleep(800);
  if (dir) { if (fail === 0) fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); else console.log(`   (kept ${dir})`); }
}
console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
