// test-setup-landing-links.mjs — ★★ V12 beta98 MAPS AND GALLERY ON THE LANDING SCREEN AND THE DIRECTORY (Stuart 11-28). The REAL
// Setup page in headless MUTED Edge against a vibeserver built from this tree (no radio process):
//   • SHARING & MAPS opens with "Maps and gallery" (b100: one card — gallery storage, the air & sea map viewers, then this
//     part, #landingLinksCard, at its foot): "Show maps and gallery on the landing screen and
//     directory?" (Off · Maps only · Maps and gallery) and, only when it is not Off, "Where?" (Landing screen only · Landing
//     screen and VibeSDR.net directory);
//   • "Maps and gallery" with "Everyone may see the gallery" off says beside it that only the maps are shown;
//   • its header line follows; EVERY combination of the two saves to config.json and is drawn again after a reload.
// ★ SILENT: --mute-audio, VIBESERVER_NO_RADIO_SPAWN. Exit 3 = not run.
//   usage: VIBESERVER_BIN=… node --max-old-space-size=512 scripts/test-setup-landing-links.mjs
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

const ADMIN = 'llinks-admin';
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-setup-llinks-'));
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
const P = await freePort();
const cfgPath = path.join(dir, 'config.json');
fs.writeFileSync(cfgPath, JSON.stringify({ configured: true, fullMode: true, name: 'Landing links setup test', adminPass: ADMIN, port: P, lat: 51.5, lon: -0.12,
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
  const card = await js(`(() => { const grp = document.getElementById("grp-server-sharing"); const part = document.getElementById("landingLinksCard"), c = part && part.closest(".card");
    if (!grp || !c) return null; const first = grp.querySelectorAll(".card.sec")[1];   // ★★ b100 regroup: after "Where this receiver is"
    return { inGroup: grp.contains(c), first: first === c && c.id === "galleryCard", title: c.querySelector(".secTitle").textContent, sum: c.querySelector(".secSum").textContent,
             after: c.querySelector("#galleryMb").compareDocumentPosition(part) === Node.DOCUMENT_POSITION_FOLLOWING,
             q: c.textContent.includes("Show maps and gallery on the landing screen and directory?"),
             opts: [...document.getElementById("landingLinks").options].map(o => o.value + "=" + o.textContent).join("|"),
             where: [...document.getElementById("landingLinksWhere").options].map(o => o.value + "=" + o.textContent).join("|") }; })()`);
  ok(!!card && card.inGroup && card.first, 'its card, MAPS AND GALLERY (#galleryCard), is SHARING & MAPS\' second, after Where this receiver is (b100 regroup)');
  ok(!!card && card.title === 'Maps and gallery' && card.q && card.after, `its title, Stuart's question, below the gallery's size (${card && card.title})`);
  ok(!!card && card.opts === 'off=Off|maps=Maps only|maps+gallery=Maps and gallery', `the choices: ${card && card.opts}`);
  ok(!!card && card.where === 'landing=Landing screen only|landing+directory=Landing screen and VibeSDR.net directory', `Where?: ${card && card.where}`);
  ok(!!card && / · maps and gallery on the landing screen$/.test(card.sum), `an older config reads as today's behaviour ("${card && card.sum}")`);
  await js(`(() => { const c = document.getElementById("galleryCard"); if (!c.classList.contains("secOpen")) c.querySelector(".secHead").click(); return 1; })()`);
  const pick = (id, v) => js(`(() => { const e = document.getElementById(${JSON.stringify(id)}); e.value = ${JSON.stringify(v)}; e.dispatchEvent(new Event("input", {bubbles:true})); e.dispatchEvent(new Event("change", {bubbles:true})); return 1; })()`);
  const tick = (id, on) => js(`(() => { const e = document.getElementById(${JSON.stringify(id)}); e.checked = ${on}; e.dispatchEvent(new Event("change", {bubbles:true})); return 1; })()`);
  const state = () => js(`({ whereHidden: document.getElementById("landingLinksWhereRow").hidden, note: document.getElementById("landingLinksNote").hidden ? "" : document.getElementById("landingLinksNote").textContent,
                           sum: document.querySelector("#galleryCard .secSum").textContent })`);
  await pick('landingLinks', 'off'); await sleep(150);
  let st = await state();
  ok(st.whereHidden && / · not on the landing screen$/.test(st.sum), `Off: no "Where?", the header says Off (${JSON.stringify(st)})`);
  await pick('landingLinks', 'maps'); await sleep(150);
  st = await state();
  ok(!st.whereHidden && !st.note, 'Maps only: "Where?" appears, no note');
  await pick('landingLinks', 'maps+gallery'); await tick('galleryPublic', false); await sleep(150);
  st = await state();
  ok(/only the maps are shown/.test(st.note) && /Everyone may see the gallery/.test(st.note), `Maps and gallery with a private gallery: the note says so ("${st.note}")`);
  ok(/ · maps on the landing screen$/.test(st.sum), `…and the header says maps ("${st.sum}")`);
  await tick('galleryPublic', true); await sleep(150);
  st = await state();
  ok(!st.note && / · maps and gallery on the landing screen$/.test(st.sum), 'the gallery public again: the note goes');
  // ── every combination round-trips through config.json and a reload ──
  for (const w of ['off', 'maps', 'maps+gallery']) for (const wh of ['landing', 'landing+directory']) {
    await js(`(() => { const c = document.getElementById("galleryCard"); if (!c.classList.contains("secOpen")) c.querySelector(".secHead").click(); return 1; })()`);
    await pick('landingLinks', w); await pick('landingLinksWhere', wh); await sleep(150);
    await js(`[...document.querySelectorAll("#radioTabs button")].find(b => b.dataset.i === "0").click(); 1`);
    await sleep(500);
    await js(`document.getElementById("saveRadioBtn").click(); 1`);
    ok(await until(() => { const c = saved(); return c.landingLinks === w && c.landingLinksWhere === wh; }, 8000),
       `${w} / ${wh}: saved to config.json (${JSON.stringify((({ landingLinks, landingLinksWhere }) => ({ landingLinks, landingLinksWhere }))(saved()))})`);
    await signIn();
    const back = await js(`({ w: document.getElementById("landingLinks").value, wh: document.getElementById("landingLinksWhere").value, hidden: document.getElementById("landingLinksWhereRow").hidden })`);
    ok(back && back.w === w && back.wh === wh && back.hidden === (w === 'off'), `${w} / ${wh}: drawn again from the file after a reload (${JSON.stringify(back)})`);
  }
  await js(`(() => { const c = document.getElementById("galleryCard"); if (!c.classList.contains("secOpen")) c.querySelector(".secHead").click(); c.scrollIntoView(); return 1; })()`);
  await pick('landingLinks', 'maps+gallery'); await tick('galleryPublic', false); await sleep(200);
  const shot = await call('Page.captureScreenshot', { format: 'png' });
  if (shot.result?.data && process.env.SHOTS) fs.writeFileSync(path.join(process.env.SHOTS, 'setup-landing-links.png'), Buffer.from(shot.result.data, 'base64'));
} catch (e) { ok(false, 'threw: ' + (e && e.stack || e)); }
clearTimeout(deadline);
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
