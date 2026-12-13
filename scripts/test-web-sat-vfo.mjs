// test-web-sat-vfo.mjs — ★★★ b100 THE OFF-CENTRE VFO MUST NOT FIGHT THE CENTRED ONE IN SATELLITE MODE (Stuart 11-29, the
// XCover's page in Safari, JO-97 U/v with AUTO DOPPLER: "the off centre vfo is fighting the centred vfo setting in satellite
// mode" — each step press moved the view to centre the DIAL, then a second later the satellite anchor pulled it back beside
// the box, so the waterfall slid one way and back on every press). src/services/satTune.ts satViewMove / satFollowCentreHz.
// Against the REAL server (a fake rtl_tcp, CelesTrak's 2026-11-19 groups with the epochs an hour ago — test-web-sat.mjs's
// fixture), headless Edge with --mute-audio (tests are silent), 1440×900, SATELLITE → the ISS repeater (a Doppler lock):
//   • LOCKED (the default, "centred"): four steps down; sampled every 100 ms the channel's line never leaves its place
//     beside the box (beta98: it jumped to the view's middle and back on each press), the view centre never reverses.
//   • FREE ("off-centre"): four steps down; the view does not move, the line walks left by the steps.
// Needs the page BUILT INTO the server (node scripts/build-web.mjs, then the server rebuilt). Screenshots to
// $TMPDIR/vibesdr-satvfo-*.png.     VIBESERVER_BIN=…/vibeserver node scripts/test-web-sat-vfo.mjs
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!BIN || !fs.existsSync(BIN) || !fs.existsSync(EDGE)) { console.log('   not run — VIBESERVER_BIN and Edge needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

function locator(lat, lon) {
  const L = 'ABCDEFGHIJKLMNOPQRSTUVWX';
  let x = lon + 180, y = lat + 90;
  const a = L[Math.floor(x / 20)], b = L[Math.floor(y / 10)];
  x %= 20; y %= 10;
  const c = Math.floor(x / 2), d = Math.floor(y);
  x -= c * 2; y -= d;
  return `${a}${b}${c}${d}${L[Math.floor(x * 12)].toLowerCase()}${L[Math.floor(y * 24)].toLowerCase()}`;
}
function seedOrbits(dataDir) {
  // ★ vibesdr.net's sats.json fixture (the mirror's own output from CelesTrak's 2026-11-19 data) with the epochs an hour
  //   ago, and the sync's state "just checked" so the server asks vibesdr.net nothing (no network in tests)
  fs.mkdirSync(path.join(dataDir, 'sat'), { recursive: true });
  const iso = new Date(Date.now() - 3600e3).toISOString().replace('Z', '');
  const d = JSON.parse(fs.readFileSync(path.join(root, 'vibeserver/testdata-sat/sats-2026-11-19.json'), 'utf8'));
  for (const s of d.satellites) if (s.omm) s.omm.EPOCH = iso;
  for (const g of Object.keys(d.orbits)) d.orbits[g].fetched = new Date(Date.now() - 5 * 3600e3).toISOString();
  fs.writeFileSync(path.join(dataDir, 'sat', 'sats.json'), JSON.stringify(d));
  const t = Math.floor(Date.now() / 1000);
  fs.writeFileSync(path.join(dataDir, 'sat', 'sync-state'), `checked ${t}\nattempt ${t}\nseed 0\n`);
}
async function startServer(dir, loc) {
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d), { recursive: true });
  seedOrbits(path.join(dir, 'data'));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Satellite web test', locator: loc, adminPass: 'sat-web-admin',
    radios: [{ serial: 'satweb', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' });
  await sleep(300);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '145500000', '--mode', 'nfm', '--users', '1'],
                    { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] });
  for (let i = 0; i < 100; i++) { try { const r = await fetch(`http://127.0.0.1:${port}/vibeserver.json`, { signal: AbortSignal.timeout(1000) }); if (r.ok) break; } catch {} await sleep(150); }
  return { port, stop: () => { try { srv.kill('SIGTERM'); } catch {} try { rtl.kill('SIGTERM'); } catch {} } };
}
/** Where ISS is now — one sat_list over a bare socket. */
async function issNow(port) {
  return await new Promise((res) => {
    const key = crypto.randomBytes(16).toString('base64');
    const s = net.connect(port, '127.0.0.1'); let buf = Buffer.alloc(0), hs = false, done = false;
    const end = (v) => { if (done) return; done = true; try { s.destroy(); } catch {} res(v); };
    setTimeout(() => end(null), 6000);
    s.on('connect', () => s.write(`GET /ws/user-spectrum?user_session_id=satvfoq1&bins=256&proto=1 HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
    s.on('error', () => end(null));
    s.on('data', (d) => {
      buf = Buffer.concat([buf, d]);
      if (!hs) { const j = buf.indexOf('\r\n\r\n'); if (j < 0) return; hs = true; buf = buf.subarray(j + 4);
        const b = Buffer.from(JSON.stringify({ type: 'sat_list' })); const h = Buffer.from([0x81, 0x80 | b.length, 0, 0, 0, 0]); s.write(Buffer.concat([h, b])); }
      for (;;) {
        if (buf.length < 2) break;
        let len = buf[1] & 0x7f, off = 2;
        if (len === 126) { if (buf.length < 4) break; len = buf.readUInt16BE(2); off = 4; } else if (len === 127) { if (buf.length < 10) break; len = Number(buf.readBigUInt64BE(2)); off = 10; }
        if (buf.length < off + len) break;
        const p = buf.subarray(off, off + len).toString(); buf = buf.subarray(off + len);
        if (p.includes('"type":"sat_list"')) { try { const iss = JSON.parse(p).sats.find((x) => x.id === 'ISS'); end(iss); } catch { end(null); } }
      }
    });
  });
}

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-websatvfo-'));
process.on('exit', () => { try { fs.rmSync(path.join(dir, 'edge'), { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} });
let S = await startServer(path.join(dir, 'a'), 'IO92ng');
const iss = await issNow(S.port);
S.stop(); await sleep(500);
ok(!!iss && Number.isFinite(iss.lat), `ISS now over ${iss?.lat}, ${iss?.lon}`);
const loc = iss ? locator(iss.lat, iss.lon) : 'IO92ng';
S = await startServer(path.join(dir, 'b'), loc);
const dbg = await freePort();
fs.mkdirSync(path.join(dir, 'edge'));
const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
  `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
let wsC;
try {
  await sleep(3000);
  const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
  wsC = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(os.tmpdir(), `vibesdr-satvfo-${name}.png`); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if (await ev(x)) return true; await sleep(250); } return false; };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Page.navigate', { url: `http://127.0.0.1:${S.port}/` });
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
  await until(`!!document.querySelector('#audioGate button')`, 15000);
  {
    const r = JSON.parse(await ev(`JSON.stringify(document.querySelector('#audioGate button').getBoundingClientRect())`));
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  }
  await sleep(2500);
  const stepBefore = await ev(`document.getElementById('mStep')?.textContent.trim() || ''`);
  await ev(`document.getElementById('mMode')?.click()`);
  await sleep(700);
  await ev(`(() => { const b = [...document.querySelectorAll('.mModeOpt')].find(x => x.textContent.trim() === 'SATELLITE'); b && b.click(); return !!b; })()`);
  ok(await until(`!!document.getElementById('satPanel') && !document.getElementById('satPanel').hidden`, 4000), 'the SATELLITE window opens');
  await until(`!![...document.querySelectorAll('#satPanel button.sat-row')].find(x => /437\\.800/.test(x.textContent))`, 6000);
  await ev(`(() => { const b = [...document.querySelectorAll('#satPanel button.sat-row')].find(x => /437\\.800/.test(x.textContent)); b && b.click(); return !!b; })()`);
  ok(await until(`!document.querySelector('#satPanel .sat-box').hidden && /TRACK|COAST/.test(document.querySelector('#satPanel .sat-ro').textContent)`, 6000), 'the ISS repeater picked, the Doppler lock live');
  await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });
  const at = async () => JSON.parse(await ev(`JSON.stringify(window.__vibeSatAnchor && window.__vibeSatAnchor())`) || 'null');
  const want = (a) => (a.boxRight + a.viewW) / 2;
  ok(await until(`(() => { const a = window.__vibeSatAnchor && window.__vibeSatAnchor(); return !!a && Math.abs(a.lineX - (a.boxRight + a.viewW) / 2) <= 10; })()`, 8000),
     'LOCKED: the line settles beside the box');
  await sleep(1500);
  const stepDown = async () => {
    await send('Input.dispatchKeyEvent', { type: 'keyDown', key: ',', code: 'Comma', text: ',', windowsVirtualKeyCode: 188 });
    await send('Input.dispatchKeyEvent', { type: 'keyUp', key: ',', code: 'Comma', windowsVirtualKeyCode: 188 });
  };
  /** Four steps down, 1.5 s apart (long enough for the once-a-second tick to act on each), sampled every 100 ms. */
  const fourSteps = async () => {
    const s = [];
    const a0 = await at();
    for (let k = 0; k < 4; k++) {
      await stepDown();
      for (let i = 0; i < 15; i++) { await sleep(100); const a = await at(); if (a) s.push(a); }
    }
    return { a0, s, a1: await at() };
  };
  /** How often the view centre changed direction across the samples (needs the b100 fields; beta98 has none). */
  const reversals = (s) => { let last = 0, n = 0, prev = null; for (const a of s) { if (a.centre == null) return null; if (prev != null && Math.abs(a.centre - prev) >= 1) { const d = Math.sign(a.centre - prev); if (last && d !== last) n++; last = d; } prev = a.centre; } return n; };

  // ── LOCKED ("centred") ──
  {
    const { a0, s, a1 } = await fourSteps();
    ok(!!a0 && !!a1 && a1.dial < a0.dial - 1000, `LOCKED: four steps moved the dial down (${a0 && a0.dial} → ${a1 && a1.dial})`);
    const worst = s.reduce((m, a) => Math.max(m, Math.abs(a.lineX - want(a))), 0);
    ok(s.length > 40 && worst <= 30, `★ LOCKED: the line never leaves its place beside the box across the steps (worst ${worst.toFixed(1)} px from x ${a0 && want(a0).toFixed(0)}; beta98 jumped to the view's middle and back)`);
    const rv = reversals(s);
    ok(rv === 0, `★ LOCKED: the view moves one way only, never back (${rv} reversals)`);
    await shot('locked');
  }
  // ── FREE ("off-centre") ──
  {
    await ev(`document.getElementById('mPanelLock')?.click()`);
    ok(await ev(`document.getElementById('mPanelLock')?.textContent.trim()`) === 'FREE', 'the view switched to FREE');
    await sleep(1500);
    const { a0, s, a1 } = await fourSteps();
    const px = a0 && a0.span ? 500 * a0.viewW / a0.span : 0;
    ok(!!a0 && !!a1 && a1.lineX < a0.lineX - 2 * px, `★ FREE: the line walks left with the steps (x ${a0 && a0.lineX.toFixed(1)} → ${a1 && a1.lineX.toFixed(1)}; beta98 pulled it back beside the box)`);
    const moved = s.length && s[0].centre != null ? Math.max(...s.map((a) => Math.abs(a.centre - a0.centre))) : null;
    ok(moved === 0, `★ FREE: the view stays where it is (moved ${moved} Hz)`);
    await shot('free');
    await ev(`document.getElementById('mPanelLock')?.click()`);   // back to LOCKED for the next run's profile
  }
  await ev(`document.querySelector('#satPanel button[data-act="exit"]')?.click()`);
  ok(await until(`document.getElementById('satPanel').hidden`, 2000), 'EXIT leaves the mode');
} catch (e) { ok(false, `driver: ${e}`); }
finally {
  try { wsC?.close(); } catch {}
  edge.kill(); S.stop();
  await sleep(600);
  if (!fail) fs.rmSync(dir, { recursive: true, force: true }); else console.log(`   (kept ${dir})`);
}
console.log(`${fail ? 'FAILED' : 'ok'}: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
