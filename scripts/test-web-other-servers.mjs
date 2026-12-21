// test-web-other-servers.mjs — ★★★ "OTHER SERVERS I HOST" (Stuart 12-20), end to end in headless MUTED Chromium against a
// vibeserver built from this tree (no radio process): the REAL Setup page's + rows → Save → config.json → /vibeserver/radios and
// /vibeserver.json → the REAL landing screen.
//   • + adds a row each time; type, link and description; a link that is not http(s) is said so and is not saved; Remove works;
//   • the landing draws message, then this server's radios, then the links: the description and the logo, never the raw link,
//     opening a new tab with noopener; a server with none draws no heading and fetches no logos.
// ★ SILENT: --mute-audio, VIBESERVER_NO_RADIO_SPAWN. Exit 3 = not run. SHOTS=<dir> keeps pictures.
//   usage: VIBESERVER_BIN=… node --max-old-space-size=512 scripts/test-web-other-servers.mjs
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';

const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN to a vibeserver built from this tree)'); process.exit(3); }
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!fs.existsSync(EDGE)) { console.log('   (not run — no test browser)'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const until = async (f, ms = 8000) => { for (let t = 0; t < ms; t += 100) { if (await f()) return true; await sleep(100); } return !!(await f()); };

const ADMIN = 'others-admin';
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-others-'));
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
const P = await freePort();
const cfgPath = path.join(dir, 'config.json');
const radio = (serial, label, order) => ({ enabled: true, users: 5, rate: 2400000, freq: 100000000, demodMode: 'wfm', blockedModes: '', serial, driver: 'rtlsdr', label, configured: true, order });
fs.writeFileSync(cfgPath, JSON.stringify({ configured: true, fullMode: true, name: 'Other servers test', adminPass: ADMIN, port: P, lat: 51.5, lon: -0.12,
  landingMessage: 'Welcome to my receivers.', radios: [radio('RTL00001', 'VHF dongle', 0), radio('RTL00002', 'UHF dongle', 1)] }));
const saved = () => { try { return JSON.parse(fs.readFileSync(cfgPath, 'utf8')); } catch { return {}; } };
const env = { ...process.env, VIBESERVER_NO_RADIO_SPAWN: '1', VIBESERVER_CONFIG: cfgPath, VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), HOME: dir };
const door = spawn(BIN, [], { env, stdio: 'ignore' });
let CDP = await freePort(); while (CDP === P || CDP === P + 1) CDP = await freePort();
const br = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', '--no-first-run', `--remote-debugging-port=${CDP}`,
                        `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1100,1000', 'about:blank'], { stdio: 'ignore' });
process.on('exit', () => { for (const p of [door, br]) { try { p.kill('SIGKILL'); } catch {} } try { fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5 }); } catch {} });
const deadline = setTimeout(() => { console.log('   FAIL aborted — the 90 s deadline passed'); process.exit(1); }, 90000);

try {
  ok(await until(() => new Promise((r) => { const c = net.connect(P, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); }), 15000), 'the server answers');
  let t; await until(async () => { try { t = (await (await fetch(`http://127.0.0.1:${CDP}/json`)).json()).find((x) => x.type === 'page'); } catch {} return !!t; }, 15000);
  const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r) => { ws.onopen = r; });
  let id = 0; const pend = new Map(), errs = [], urls = [];
  ws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
    if (m.method === 'Runtime.exceptionThrown') errs.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text);
    if (m.method === 'Network.requestWillBeSent') urls.push(m.params.request.url); };
  const call = (method, params = {}) => new Promise((r) => { const n = ++id; pend.set(n, r); ws.send(JSON.stringify({ id: n, method, params })); setTimeout(() => { if (pend.delete(n)) r({}); }, 10000); });
  const js = async (e) => (await call('Runtime.evaluate', { expression: e, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const shot = async (name) => { if (!process.env.SHOTS) return; const r = await call('Page.captureScreenshot', { format: 'png' }); fs.writeFileSync(path.join(process.env.SHOTS, name), Buffer.from(r.result.data, 'base64')); };
  await call('Runtime.enable'); await call('Page.enable'); await call('Network.enable');
  const H = `http://127.0.0.1:${P}`;
  const landing = async () => { await call('Page.navigate', { url: `${H}/` }); return until(() => js(`document.querySelectorAll("#splashRadios .radioCard").length === 2`), 20000); };
  const get = async (p) => (await fetch(H + p, { cache: 'no-store' })).json();

  console.log('a server with none');
  ok(await landing(), 'the landing draws its two radios');
  await sleep(700);
  ok(await js(`getComputedStyle(document.getElementById("splashOthers")).display === "none" && !document.body.textContent.includes("Other servers I host")`), 'no heading, no box');
  ok(!('otherServers' in await get('/vibeserver/radios')), '…and the server says nothing about it');

  console.log('the Setup page');
  await call('Page.navigate', { url: `${H}/setup` });
  ok(await until(() => js(`(() => { const c = document.getElementById("pass"); return !!c && c.offsetParent !== null; })()`), 10000), 'it asks to sign in');
  await js(`document.getElementById("pass").value = ${JSON.stringify(ADMIN)}; document.getElementById("signinBtn").click(); 1`);
  ok(await until(() => js(`(() => { const s = document.getElementById("setup"); return !!s && !s.classList.contains("hide") && !!document.querySelector("#galleryCard .secHead"); })()`), 20000), 'signed in');
  const add = () => js(`document.getElementById("otherServersAdd").click(); 1`);
  const set = (i, k, v) => js(`(() => { const e = document.querySelectorAll("#otherServersRows .osRow")[${i}].querySelector('[data-k="${k}"]'); e.value = ${JSON.stringify(v)}; e.dispatchEvent(new Event("input", { bubbles: true })); e.dispatchEvent(new Event("change", { bubbles: true })); return e.value; })()`);
  const row = async (i, type, url, desc) => { ok(await set(i, 'type', type) === type, `the dropdown offers ${type}`); await set(i, 'url', url); await set(i, 'desc', desc); };
  for (const n of [1, 2, 3, 4]) { await add(); if (await js(`document.querySelectorAll("#otherServersRows .osRow").length`) !== n) ok(false, `+ adds row ${n}`); }
  ok(true, '+ stays and adds a row each time');
  await row(0, 'ubersdr', 'https://uber.example.org/', '0-30MHz RX888');
  await row(1, 'owrx', 'http://phantom.example.org:9002', '<b>6 m</b> & "more"');
  await row(2, 'fmdx', 'fm.example.org', 'no scheme');
  await add(); await row(4, 'fmdx', 'http://fm.example.org:8080', '');
  await row(3, 'kiwi', 'http://gone.example.org:8073', 'to be removed');
  ok(await js(`document.querySelectorAll("#otherServersRows .osRow")[2].querySelector("[data-why]").offsetParent !== null || !document.querySelectorAll("#otherServersRows .osRow")[2].querySelector("[data-why]").hidden`), 'the link without https:// is said not to be saved');
  await js(`document.querySelectorAll("#otherServersRows .osRow")[3].querySelector("[data-rm]").click(); 1`);
  ok(await js(`document.querySelectorAll("#otherServersRows .osRow").length`) === 4, 'Remove takes that row away');
  await js(`(() => { const b = document.getElementById("otherServersAdd"); for (let e = b; e; e = e.parentElement) { if (e.tagName === "DETAILS") e.open = true; } const c = b.closest(".card"); const h = c && c.querySelector(".secHead"); if (b.offsetParent === null && h) h.click(); b.scrollIntoView({ block: "end" }); return 1; })()`);
  await sleep(400); await shot('setup.png');
  ok(await js(`(() => { const b = [...document.querySelectorAll("button")].find((x) => x.offsetParent !== null && /^save/i.test(x.textContent.trim())); if (!b) return false; b.click(); return true; })()`), 'Save pressed');
  const want = [{ type: 'ubersdr', url: 'https://uber.example.org/', desc: '0-30MHz RX888' }, { type: 'owrx', url: 'http://phantom.example.org:9002', desc: '<b>6 m</b> & "more"' }, { type: 'fmdx', url: 'http://fm.example.org:8080', desc: '' }];
  ok(await until(() => saved().otherServers === JSON.stringify(want), 15000), `config.json has the three good rows${saved().otherServers === JSON.stringify(want) ? '' : ` — ${saved().otherServers}`}`);

  console.log('what the server publishes');
  ok(await until(async () => { try { return JSON.stringify((await get('/vibeserver/radios')).otherServers) === JSON.stringify(want); } catch { return false; } }, 15000), '/vibeserver/radios (the landing, the app)');
  ok(await until(async () => { try { return JSON.stringify((await get('/vibeserver.json')).otherServers) === JSON.stringify(want); } catch { return false; } }, 8000), '/vibeserver.json (the directory)');
  ok((await get('/vibeserver/radios')).radios.length === 2, 'they are not counted as radios');

  console.log('the landing screen');
  ok(await landing(), 'the landing draws its two radios');
  ok(await until(() => js(`document.querySelectorAll("#splashOthers a.osLink img").length === 3 && [...document.querySelectorAll("#splashOthers img")].every((i) => i.complete && i.naturalWidth > 0)`), 8000), 'three links, their logos drawn');
  const v = JSON.parse(await js(`JSON.stringify({ text: document.getElementById("splashOthers").innerText, links: [...document.querySelectorAll("#splashOthers a")].map((a) => [a.getAttribute("href"), a.target, a.rel, ...[...a.children].map((c) => c.textContent)]),
    y: ["splashOwnerMsg", "splashRadios", "splashOthers"].map((i) => Math.round(document.getElementById(i).getBoundingClientRect().top)), wide: document.documentElement.scrollWidth <= innerWidth })`));
  ok(v.text.startsWith('Other servers I host, clicking these will take you to the servers own page'), 'the heading');
  ok(JSON.stringify(v.links) === JSON.stringify([['https://uber.example.org/', '_blank', 'noopener noreferrer', '', 'UberSDR', '0-30MHz RX888'], ['http://phantom.example.org:9002', '_blank', 'noopener noreferrer', '', 'OpenWebRX+', '<b>6 m</b> & "more"'], ['http://fm.example.org:8080', '_blank', 'noopener noreferrer', '', 'FM-DX']]), 'logo, the software’s name, then the description if there is one; the owner’s text is text; new tab, noopener');
  ok(await js(`new Set([...document.querySelectorAll("#splashOthers img")].map((i) => Math.round(i.getBoundingClientRect().left))).size === 1`), 'the logos line up');
  ok(!/https?:/.test(v.text), 'the raw link is not shown');
  ok(v.y[0] < v.y[1] && v.y[1] < v.y[2], `in order: message, radios, other servers (${v.y.join(' < ')})`);
  await js(`document.getElementById("splashOthers").scrollIntoView({ block: "center" }); 1`); await shot('landing.png');
  await call('Emulation.setDeviceMetricsOverride', { width: 360, height: 740, deviceScaleFactor: 2, mobile: true }); await sleep(400);
  ok(await js(`[...document.querySelectorAll("#splashOthers a")].every((a) => { const r = a.getBoundingClientRect(); return r.left >= 0 && r.right <= innerWidth; })`), 'it fits a 360 px phone');
  await js(`document.getElementById("splashOthers").scrollIntoView({ block: "center" }); 1`); await shot('landing-phone.png');
  ok(!urls.some((u) => /uber\.example|phantom\.example|fm\.example/.test(u)), 'nothing was fetched from the linked servers');
  ok(errs.length === 0, `no page errors${errs.length ? ` — ${errs.join(' | ').slice(0, 300)}` : ''}`);
} catch (e) { ok(false, `threw: ${e.stack}`); }
clearTimeout(deadline);
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
