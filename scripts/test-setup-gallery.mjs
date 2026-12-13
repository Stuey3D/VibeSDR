// test-setup-gallery.mjs — ★★★ beta98 THE GALLERY'S OWN GROUP (Stuart 11-28: he could not find the gallery's size on the Setup
// page — its rows sat at the foot of "Behind a reverse proxy"). The REAL page in headless MUTED Edge against a vibeserver built
// from this tree (no radio process):
//   • ★★★ b100 (Stuart 11-30) the gallery's rows are AT THE TOP of "Maps and gallery", the first card of SHARING & MAPS (no
//     DECODERS group any more): the size (with the space left on this disk beside it), "Everyone may see the gallery" and
//     "Keep listeners' decodes in the gallery too";
//   • its header line says the size, the space and who sees it;
//   • the settings ROUND-TRIP: changed here, saved, written to config.json, and drawn again from it after a reload.
// ★ SILENT: --mute-audio, VIBESERVER_NO_RADIO_SPAWN. Exit 3 = not run.
//   usage: VIBESERVER_BIN=… node --max-old-space-size=512 scripts/test-setup-gallery.mjs
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';

const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN to a vibeserver built from this tree)'); process.exit(3); }
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!fs.existsSync(EDGE)) { console.log('   (not run — no Microsoft Edge)'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const until = async (f, ms = 8000) => { for (let t = 0; t < ms; t += 100) { if (await f()) return true; await sleep(100); } return !!(await f()); };

const ADMIN = 'gallery-admin';
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-gallery-'));
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
const P = await freePort();
const cfgPath = path.join(dir, 'config.json');
fs.writeFileSync(cfgPath, JSON.stringify({ configured: true, fullMode: true, name: 'Gallery test', adminPass: ADMIN, port: P, lat: 51.5, lon: -0.12,
  galleryMb: 100, galleryPublic: true, gallerySaveLive: true,
  radios: [{ enabled: true, users: 1, rate: 2400000, freq: 100000000, demodMode: 'wfm', blockedModes: '', serial: 'RTL00001', driver: 'rtlsdr', label: 'Dongle', configured: true, order: 0 }] }));
const saved = () => JSON.parse(fs.readFileSync(cfgPath, 'utf8'));
const env = { ...process.env, VIBESERVER_NO_RADIO_SPAWN: '1', VIBESERVER_CONFIG: cfgPath, VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), HOME: dir };
const door = spawn(BIN, [], { env, stdio: 'ignore' });
let CDP = await freePort(); while (CDP === P || CDP === P + 1) CDP = await freePort();
const br = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', '--no-first-run', `--remote-debugging-port=${CDP}`,
                        `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
const stopAll = () => { for (const p of [door, br]) { try { p.kill('SIGKILL'); } catch {} } try { fs.rmSync(dir, { recursive: true, force: true }); } catch {} };
process.on('exit', stopAll);
const deadline = setTimeout(() => { console.log('   FAIL aborted — the 120 s deadline passed'); process.exit(1); }, 120000);

try {
  for (let i = 0; i < 100; i++) { if (await new Promise((r) => { const c = net.connect(P, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); })) break; await sleep(100); }
  let t; for (let i = 0; i < 60 && !t; i++) { try { t = (await (await fetch(`http://127.0.0.1:${CDP}/json`)).json()).find((x) => x.type === 'page'); } catch { await sleep(250); } }
  const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r) => { ws.onopen = r; });
  let id = 0; const pend = new Map(); ws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  const call = (method, params = {}) => new Promise((r) => { const n = ++id; pend.set(n, r); ws.send(JSON.stringify({ id: n, method, params })); setTimeout(() => { if (pend.delete(n)) r({}); }, 10000); });
  const js = async (e) => (await call('Runtime.evaluate', { expression: e, awaitPromise: true, returnByValue: true })).result?.result?.value;
  await call('Runtime.enable');
  const signIn = async () => {
    await call('Page.navigate', { url: `http://127.0.0.1:${P}/setup` });
    ok(await until(async () => await js(`(() => { const c = document.getElementById("pass"); return !!c && c.offsetParent !== null; })()`), 10000), 'the setup page asks to sign in');
    await js(`document.getElementById("pass").value = ${JSON.stringify(ADMIN)}; document.getElementById("signinBtn").click(); 1`);
    ok(await until(async () => await js(`(() => { const s = document.getElementById("setup"); return !!s && !s.classList.contains("hide") && !!document.querySelector("#galleryCard .secHead"); })()`), 10000), 'signed in, the sections drawn');
    await sleep(500);
  };
  await signIn();
  const g = await js(`(() => { const grp = document.getElementById("grp-server-sharing"); if (!grp) return null;
    const cards = [...grp.querySelectorAll(".card.sec")].map(c => c.querySelector(".secTitle").textContent);
    const prev = grp.previousElementSibling, next = grp.nextElementSibling;
    return { head: grp.querySelector(".grpHead").textContent, shown: !grp.classList.contains("grpEmpty") && grp.offsetParent !== null, cards,
             after: prev && prev.querySelector(".grpHead").textContent, before: next && next.querySelector(".grpHead").textContent,
             first: grp.querySelectorAll(".card.sec")[1] === document.getElementById("galleryCard"), noDec: !document.getElementById("grp-server-decoders"),
             top: document.getElementById("galleryMb").compareDocumentPosition(document.getElementById("mapViewers")) === Node.DOCUMENT_POSITION_FOLLOWING,
             ids: ["galleryMb", "galleryDisk", "galleryPublic", "gallerySaveLive"].every(i => document.getElementById(i) && document.getElementById(i).closest("#galleryCard")),
             sum: document.querySelector("#galleryCard .secSum").textContent }; })()`);
  // ★★ b100 regroup (fe539f998, Stuart 11-30): SHARING & MAPS opens with "Where this receiver is", then Maps and gallery
  ok(!!g && g.head === 'Sharing & maps' && g.shown && g.first && g.cards[0] === 'Where this receiver is' && g.cards[1] === 'Maps and gallery' && g.top && g.noDec,
     `"Maps and gallery" follows "Where this receiver is" in SHARING & MAPS, the gallery's size above the map viewers; no DECODERS group (${g && g.cards.join()})`);
  ok(!!g && g.after === 'Networking' && g.before === 'For listeners', `…SHARING & MAPS between NETWORKING and FOR LISTENERS (b100: no LOCATION group) (${g && g.after} → ${g && g.before})`);
  ok(!!g && g.ids, 'the size, the free space, "Everyone may see the gallery" and "Keep listeners\' decodes" are in it');
  ok(!!g && /^100 MB/.test(g.sum) && /everyone sees it/.test(g.sum), `its header says the size and who sees it ("${g && g.sum}")`);
  await js(`(() => { const c = document.getElementById("galleryCard"); if (!c.classList.contains("secOpen")) c.querySelector(".secHead").click(); return 1; })()`);
  ok(await until(async () => /free on this disk/.test(await js(`document.getElementById("galleryDisk").textContent`) || ''), 5000),
     `the space left on this disk beside the size ("${await js(`document.getElementById("galleryDisk").textContent`)}")`);
  // change all three, save (the radio's Save posts the whole machine without a restart)
  await js(`(() => { const m = document.getElementById("galleryMb"); m.value = "250"; m.dispatchEvent(new Event("input", {bubbles:true})); m.dispatchEvent(new Event("change", {bubbles:true}));
    for (const i of ["galleryPublic", "gallerySaveLive"]) { const e = document.getElementById(i); e.checked = false; e.dispatchEvent(new Event("change", {bubbles:true})); } return 1; })()`);
  await sleep(200);
  ok(/^250 MB/.test(await js(`document.querySelector("#galleryCard .secSum").textContent`)) && /only you/.test(await js(`document.querySelector("#galleryCard .secSum").textContent`)), 'the header follows the edits');
  await js(`[...document.querySelectorAll("#radioTabs button")].find(b => b.dataset.i === "0").click(); 1`);
  await sleep(600);
  await js(`document.getElementById("saveRadioBtn").click(); 1`);
  ok(await until(() => { const c = saved(); return c.galleryMb === 250 && c.galleryPublic === false && c.gallerySaveLive === false; }, 8000),
     `saved to config.json: ${JSON.stringify((({ galleryMb, galleryPublic, gallerySaveLive }) => ({ galleryMb, galleryPublic, gallerySaveLive }))(saved()))}`);
  await signIn();
  const back = await js(`({ mb: document.getElementById("galleryMb").value, pub: document.getElementById("galleryPublic").checked, live: document.getElementById("gallerySaveLive").checked })`);
  ok(back && back.mb === '250' && back.pub === false && back.live === false, `drawn again from the file after a reload (${JSON.stringify(back)})`);
} catch (e) { ok(false, 'threw: ' + (e && e.stack || e)); }
clearTimeout(deadline);
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
