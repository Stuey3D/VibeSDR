// ★★★ THE SETUP PAGE ASKS BEFORE IT RESTARTS, AND DOES NOT RESTART FOR AN ANTENNA (b101, Stuart 2026-12-03) — the real
// setup page in headless MUTED Edge against the real vibeserver on a fake rtl_tcp. The API half: test-live-settings.mjs.
//   1. the aerial edited, "Apply Changes" pressed once → "applied live", the same process, the file has it;
//   2. the sample rate edited, "Apply Changes" pressed → the page says "Saving this restarts the radio: …" with the
//      listener count and the reason, the button becomes "Save and restart now", and NOTHING is written;
//   3. pressed again → saved, and the server restarts ("restarting to apply it").
// ★ SILENT: no audio is played (--mute-audio, fake radio). Exit 3 = not run.
//   usage: VIBESERVER_BIN=… node scripts/test-live-settings-page.mjs
import crypto from 'node:crypto';
import fs from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN to a vibeserver built from this tree)'); process.exit(3); }
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!fs.existsSync(EDGE)) { console.log('   (not run — no Microsoft Edge)'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const until = async (f, ms = 8000) => { for (let t = 0; t < ms; t += 100) { if (await f()) return true; await sleep(100); } return !!(await f()); };

const ADMIN = 'live-page-admin', SERIAL = 'LIVEPAGE1';
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-livepage-'));
process.on('exit', () => { try { fs.rmSync(path.join(dir, 'edge'), { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} });
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
const cfgPath = path.join(dir, 'config.json');
fs.writeFileSync(cfgPath, JSON.stringify({
  configured: true, name: 'Live Page Test', locator: 'IO83qm', adminPass: ADMIN, mdnsAdvertise: false,
  radios: [{ serial: SERIAL, driver: 'rtlsdr', label: 'Page radio', enabled: true, configured: true, users: 3, rate: 2048000,
             freq: 96100000, demodMode: 'wfm', antenna: 'Mini-Whip' }],
}));
const taken = new Set();
const distinctPort = async () => { for (;;) { const q = await freePort(); if (!taken.has(q)) { taken.add(q); return q; } } };
const rtlPort = await distinctPort(), P = await distinctPort(), CDP = await distinctPort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' });
await sleep(300);
const logPath = path.join(dir, 'server.log');
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(P)],
  { env: { ...process.env, VIBESERVER_CONFIG: cfgPath, VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), HOME: dir },
    stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
const br = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', '--no-first-run', `--remote-debugging-port=${CDP}`,
                        `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
const stopAll = () => { for (const p of [srv, rtl, br]) { try { p.kill('SIGKILL'); } catch {} } };
process.on('exit', stopAll);
const deadline = setTimeout(() => { console.log('   FAIL the 150 s deadline passed'); stopAll(); process.exit(1); }, 150000);
const L = () => { try { return fs.readFileSync(logPath, 'utf8').slice(-262144); } catch { return ''; } };
const disk = () => JSON.parse(fs.readFileSync(cfgPath, 'utf8')).radios[0];

let call, js;
try {
  ok(await until(async () => { try { return (await fetch(`http://127.0.0.1:${P}/vibeserver.json`)).ok; } catch { return false; } }, 15000), 'the server is up');
  let t; for (let i = 0; i < 60 && !t; i++) { try { t = (await (await fetch(`http://127.0.0.1:${CDP}/json`)).json()).find((x) => x.type === 'page'); } catch { await sleep(250); } }
  const cws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r) => { cws.onopen = r; });
  let id = 0; const pend = new Map(); cws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  call = (method, params = {}) => new Promise((r) => { const n = ++id; pend.set(n, r); cws.send(JSON.stringify({ id: n, method, params })); setTimeout(() => { if (pend.delete(n)) r({}); }, 10000); });
  js = async (e) => (await call('Runtime.evaluate', { expression: e, awaitPromise: true, returnByValue: true })).result?.result?.value;
  await call('Runtime.enable');
  await call('Page.navigate', { url: `http://127.0.0.1:${P}/setup` });
  ok(await until(async () => await js(`(() => { const c = document.getElementById("signinCard"); return !!c && c.offsetParent !== null; })()`), 10000), 'the setup page asks to sign in');
  await js(`document.getElementById("pass").value = ${JSON.stringify(ADMIN)}; document.getElementById("signinBtn").click(); 1`);
  ok(await until(async () => await js(`document.getElementById("saveBtn").textContent`) === 'Apply Changes', 10000),
     `the master button reads "Apply Changes" (${await js(`document.getElementById("saveBtn").textContent`)})`);
  await until(async () => await js(`document.querySelectorAll("#radioTabs button").length > 0`), 10000);
  await js(`(() => { const b = [...document.querySelectorAll("#radioTabs button")].find(x => /Page radio/.test(x.textContent)); b && b.click(); return 1; })()`);
  ok(await until(async () => await js(`!!document.getElementById("antenna") && document.getElementById("rate").options.length > 1`), 15000),
     'the radio\'s tab is open (its aerial and its sample rates are drawn)');

  // 1. the aerial
  await js(`(() => { const a = document.getElementById("antenna"); a.value = "Wellbrook loop"; a.dispatchEvent(new Event("input", {bubbles: true})); return 1; })()`);
  await js(`document.getElementById("saveBtn").click(); 1`);
  ok(await until(async () => /applied live/i.test(await js(`document.getElementById("barMsg").textContent`) || ''), 10000),
     `one press: "${await js(`document.getElementById("barMsg").textContent`)}"`);
  ok(disk().antenna === 'Wellbrook loop', '…the file has the new aerial');
  await sleep(2000);
  ok(srv.exitCode === null && !/restarting to apply it/.test(L()), '…and the server did not restart');

  // 2. the sample rate: asked first
  const rateNow = disk().rate;
  const picked = await js(`(() => { const s = document.getElementById("rate"); const o = [...s.options].find(x => Number(x.value) && Number(x.value) !== ${rateNow}); if (!o) return 0; s.value = o.value; s.dispatchEvent(new Event("change", {bubbles: true})); s.dispatchEvent(new Event("input", {bubbles: true})); return Number(o.value); })()`);
  ok(picked > 0, `a different sample rate is chosen (${picked})`);
  await js(`document.getElementById("saveBtn").click(); 1`);
  ok(await until(async () => /Saving this restarts the radio/.test(await js(`document.getElementById("barMsg").textContent`) || ''), 10000),
     `first press: the page warns before saving — "${await js(`document.getElementById("barMsg").textContent`)}"`);
  ok(/sample rate/.test(await js(`document.getElementById("barMsg").textContent`) || ''), '…naming the sample rate in words');
  ok(await js(`document.getElementById("saveBtn").textContent`) === 'Save and restart now', '…and the button becomes "Save and restart now"');
  ok(disk().rate === rateNow && !/restarting to apply it/.test(L()), '…and nothing was written or restarted');

  // 3. pressed again: saved and restarted
  await js(`document.getElementById("saveBtn").click(); 1`);
  ok(await until(() => disk().rate === picked, 10000), 'second press: saved');
  ok(await until(() => /restarting to apply it/.test(L()), 8000), '…and the server restarts to apply it');
} finally {
  clearTimeout(deadline);
  stopAll();
}
console.log(`\n${pass} passed, ${fail} failed`);
if (fail) { console.log(`server log: ${logPath}`); process.exit(1); }
fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 });
