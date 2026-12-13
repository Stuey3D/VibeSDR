// test-web-sat-scroll.mjs — ★★★ beta98 A LIVE LIST NEVER MOVES THE SATELLITES PANEL (Stuart 11-28, ORBCOMM on the XCover: scrolling
// down to the pass list, RECENT PACKETS grew a few rows a second above it and the panel "bounced about" under his finger).
// The real SatPanel (web/client/src/satellites.ts) on a bare page, a FAKE ORBCOMM pick and packets at 5 a second (no server):
//   1. scrolled down to the pass list: as packets pour in the pass list does not move on screen (±1 px) and the panel's
//      height does not change;
//   2. inside the RECENT PACKETS box scrolled down: the rows being read do not shift as packets arrive above them;
//   3. at the top of the box: the newest packet shows first (the list is live);
//   4. the same for APRS packet lines (an ISS APRS pick) and for the birds list as birds come and go;
//   5. the constellation card's readouts (lines that come and go, long and short) never change the panel's height.
// Silent: headless Edge --mute-audio --disable-audio-output.   node scripts/test-web-sat-scroll.mjs
import * as esbuild from 'esbuild';
import http from 'node:http';
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!fs.existsSync(EDGE)) { console.log('   not run — Edge needed'); process.exit(3); }
const SHOTS = process.env.VIBE_SHOT_DIR || os.tmpdir();
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

const bundle = (await esbuild.build({ stdin: { contents: "export { SatPanel } from './web/client/src/satellites.ts'; export { parseSatList, parseSatPicked } from './src/services/satellites.ts';", resolveDir: root, loader: 'ts' },
  bundle: true, write: false, format: 'iife', globalName: '__Sat', platform: 'browser', target: 'es2020', logLevel: 'silent' })).outputFiles[0].text;
const PAGE = '<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width"></head>'
  + '<body style="background:#111;color:#ddd;margin:0"><div><div id="decImgWrap"><canvas id="decImage"></canvas></div></div></body></html>';
const port = await freePort();
const srv = http.createServer((q, r) => { r.writeHead(200, { 'content-type': 'text/html' }); r.end(PAGE); }).listen(port, '127.0.0.1');

const now = Math.floor(Date.now() / 1000);
const orbTx = [{ label: 'ORBCOMM', hz: 137200000, hiHz: 137800000, mode: 'orbcomm', loop: 'none', reach: true, use: 'packet', decoder: 'orbcomm' }];
const P = (aos, los, maxEl = 30) => ({ aos, tca: (aos + los) / 2, los, maxEl, aosAz: 10, losAz: 190 });
const sats = [];
for (let i = 0; i < 14; i++) sats.push({ id: `ORBCOMM-FM1${i}`, name: `ORBCOMM FM1${i < 10 ? '0' + i : i}`, norad: 41180 + i, note: '', age: 1, ageState: 'fresh',
  el: i === 0 ? 25 : -10, az: 140, rangeKm: 2000, lat: 45, lon: 8, inRangeFor: i === 0 ? 420 : undefined, tx: orbTx, passes: [i === 0 ? P(now - 180, now + 420, 41) : P(now + 600 * i, now + 600 * i + 600)] });
sats.push({ id: 'ISS', name: 'ISS', norad: 25544, note: '', age: 0.2, ageState: 'fresh', el: 20, az: 200, lat: 40, lon: -10, inRangeFor: 400,
  tx: [{ label: 'APRS', hz: 145825000, mode: 'nfm', loop: 'fll', reach: true, use: 'packet', decoder: 'aprs' }], passes: [P(now - 100, now + 400)] });
const list = { type: 'sat_list', time: 'ok', located: true, now,
  source: { orbits: 'Orbits: CelesTrak (celestrak.org) GP data', via: 'vibesdr.net', fetched: now - 7200, synced: now - 7200, fetching: false }, sats };

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-satscroll-'));
const dbg = await freePort();
const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
  `--user-data-dir=${dir}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
const deadline = setTimeout(() => { console.log('   FAIL deadline (120 s)'); try { edge.kill('SIGKILL'); } catch {} process.exit(1); }, 120000);
let wsC;
try {
  let tabs = [];
  for (let i = 0; i < 40 && !tabs.some((t) => t.type === 'page'); i++) { await sleep(250); try { tabs = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json(); } catch {} }
  wsC = new WebSocket(tabs.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.exception?.description ?? r.result?.exceptionDetails?.text; };
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(SHOTS, `sat-scroll-${name}.png`); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
  for (let i = 0; i < 50 && (await ev(`document.readyState`)) !== 'complete'; i++) await sleep(100);
  await ev(`(() => { ${bundle}; window.__Sat = __Sat; return true; })()`);
  await ev(`(() => {
    window.__p = new __Sat.SatPanel({ list: () => {}, pick: () => true, doppler: () => {}, drop: () => {}, rxPos: () => ({ lat: 52.24, lon: -0.9 }),
      follow: () => {}, left: () => {}, image: () => {}, track: () => {}, rxName: () => 'Northampton', serverKey: () => 'scroll-test',
      connected: () => true, enter: () => {}, skyGet: () => Promise.resolve(null), orbMax: () => {}, constellation: () => {} });
    window.__p.setCap({ ok: true, why: '' }); window.__p.show(); window.__p.onList(__Sat.parseSatList(${JSON.stringify(list)}));
    window.__p.onPicked(__Sat.parseSatPicked({ type: 'sat', state: 'picked', norad: 41180, tx: 0, decoder: 'orbcomm', view: 700000, viewCentre: 137500000, params: { width: 640000, centre: 137500000 } }));
    window.__n = 0;
    window.__pkt = () => { const k = ++window.__n; window.__p.orbcomm('orbcomm_pkt', { t: ${now} + k, norad: 41180, type: k % 3 ? 'downlink' : 'message', snr: 8 + (k % 7), rf: 137287500 + (k % 4) * 2500,
      sat: 'ORBCOMM FM100', text: 'packet ' + k + (k % 2 ? ' downlink channel list 137.2600 137.4100 MHz' : ''), hex: (k % 3 ? '' : '1A 30 01 82 BD 60 C4 88 6B 0' + (k % 10)), raw: !(k % 3), fixed: 0 }); };
    window.__status = (nb) => window.__p.orbcomm('orbcomm_status', { t: ${now}, good: 100 + window.__n, bad: 3, messages: 5, dropped: 0, maxChans: 4, located: true, birds: 8,
      counts: { downlink: window.__n, message: Math.floor(window.__n / 3), ephemeris: 4 }, sats: Array.from({ length: nb }, (_, i) => ({ norad: 41180 + i, how: 'position', carrier: i, rf: 137287500 + i * 25000, snr: 11, dop: -1200, pred: -1180, az: 140, el: 25, dcn: 5, nominal: 137287500 + i * 25000, scId: 26 + i, ok: 120, messages: 2, age: 1, name: 'ORBCOMM FM1' + (i < 10 ? '0' + i : i) })), carriers: [], pick: 41180, up: 1, dots: [] });
    for (let i = 0; i < 3; i++) window.__pkt(); window.__status(1);
    return true; })()`);
  await sleep(500);
  // the panel's own scroller
  const panel = `document.querySelector('#satPanel .sat-body')`;
  const passRow = `(document.querySelector('#satPanel .sat-row[data-watch]') || [...document.querySelectorAll('#satPanel .sat-row')].find(r => /FM107/.test(r.textContent)))`;
  ok(await ev(`!!${panel} && !!${passRow}`), 'the panel and its pass list are drawn');
  const feed = async (ms, every = 200, birds = null) => { for (let t = 0; t < ms; t += every) { await ev(`(() => { window.__pkt(); window.__status(${birds ? `${birds}[Math.floor(Math.random() * ${birds}.length)]` : 1}); return true; })()`); await sleep(every); } };

  console.log('── 1. scrolled to the pass list: packets pour in, nothing moves ──');
  // ★ scrolled right down to the pass list (it is at the panel's foot); the row watched is one IN VIEW in the panel's body
  await ev(`(() => { document.querySelector('#satPanel details.sat-list').open = true; return true; })()`);   // ★ a pick folds the list; the listener opens it
  await sleep(200);
  await ev(`(() => { ${panel}.scrollTop = ${panel}.scrollHeight; return true; })()`);
  await sleep(300);
  await ev(`(() => { const b = ${panel}.getBoundingClientRect(); const r = [...document.querySelectorAll('#satPanel .sat-row')].find(x => { const q = x.getBoundingClientRect(); return q.top >= b.top && q.bottom <= b.bottom; }); if (r) r.dataset.watch = '1'; return !!r; })()`);
  const before = JSON.parse(await ev(`JSON.stringify({ y: ${passRow}.getBoundingClientRect().top, h: ${panel}.scrollHeight, top: ${panel}.scrollTop })`));
  await feed(5000, 200, '[1,2,3,4]');
  const after = JSON.parse(await ev(`JSON.stringify({ y: ${passRow}.getBoundingClientRect().top, h: ${panel}.scrollHeight, top: ${panel}.scrollTop, n: window.__n })`));
  ok(after.n >= 25, `packets injected at 5 a second (${after.n})`);
  ok(await ev(`(() => { const b = ${panel}.getBoundingClientRect(), q = ${passRow}.getBoundingClientRect(); return !!document.querySelector('#satPanel .sat-row[data-watch]') && q.top >= b.top && q.bottom <= b.bottom; })()`) === true, 'the watched pass row is on screen in the panel');
  ok(Math.abs(after.y - before.y) <= 1, `the pass list stays put on screen (y ${before.y.toFixed(1)} → ${after.y.toFixed(1)})`);
  ok(Math.abs(after.h - before.h) <= 1, `the panel's height never changes (${before.h} → ${after.h}), birds coming and going included`);
  await shot('pass-list');

  console.log('── 2. inside RECENT PACKETS, scrolled down: the rows being read stay put ──');
  const box = `document.querySelector('#satPanel .sat-pks')`;
  await ev(`(() => { ${box}.scrollIntoView({ block: 'center' }); ${box}.scrollTop = 60; return true; })()`);
  await sleep(200);
  const firstVis = `(() => { const b = ${box}; const top = b.getBoundingClientRect().top; const r = [...b.children].find(c => c.getBoundingClientRect().bottom > top + 1); return r ? JSON.stringify({ k: r.dataset.k, y: r.getBoundingClientRect().top }) : 'null'; })()`;
  const v0 = JSON.parse(await ev(firstVis));
  await feed(3000, 200);
  const v1 = JSON.parse(await ev(firstVis));
  const same = JSON.parse(await ev(`(() => { const r = [...${box}.children].find(c => c.dataset.k === ${JSON.stringify(v0?.k)}); return r ? JSON.stringify({ y: r.getBoundingClientRect().top }) : 'null'; })()`));
  ok(!!v0 && !!same && Math.abs(same.y - v0.y) <= 1, `the row being read has not moved (${v0?.k}: y ${v0?.y?.toFixed(1)} → ${same?.y?.toFixed(1)})`);
  ok(!!v1 && v1.k === v0.k, `…and it is still the first row in view (${v1?.k})`);
  ok(await ev(`(() => { const b = ${box}; return getComputedStyle(b).overflowY === 'auto' && b.scrollHeight > b.clientHeight + 20 && b.clientHeight > 80 && b.clientHeight < 200; })()`) === true,
     `the box is a fixed height with its own scroll (${await ev(`${box}.clientHeight + ' of ' + ${box}.scrollHeight`)} px)`);

  console.log('── 3. at the top of the box: the newest packet shows first ──');
  await ev(`(() => { ${box}.scrollTop = 0; return true; })()`);
  await feed(800, 200);
  ok(await ev(`(() => { const b = ${box}; return b.scrollTop === 0 && new RegExp('packet ' + window.__n + '\\\\b').test(b.children[0].textContent); })()`) === true, 'at the top: the newest packet is the first row');

  console.log('── 4. APRS packet lines (an ISS APRS pick) ──');
  await ev(`(() => { window.__p.onPicked(__Sat.parseSatPicked({ type: 'sat', state: 'picked', norad: 25544, tx: 0, decoder: 'aprs' })); return true; })()`);
  await sleep(400);
  const issRow = `document.querySelector('#satPanel .sat-row[data-watch]')`;
  await ev(`(() => { document.querySelector('#satPanel details.sat-list').open = true; ${panel}.scrollTop = ${panel}.scrollHeight; document.querySelectorAll('#satPanel .sat-row[data-watch]').forEach(x => delete x.dataset.watch); return true; })()`);
  await sleep(300);
  await ev(`(() => { const b = ${panel}.getBoundingClientRect(); const r = [...document.querySelectorAll('#satPanel .sat-row')].find(x => { const q = x.getBoundingClientRect(); return q.top >= b.top && q.bottom <= b.bottom; }); if (r) r.dataset.watch = '1'; return !!r; })()`);
  const a0 = JSON.parse(await ev(`JSON.stringify({ y: ${issRow}.getBoundingClientRect().top, h: ${panel}.scrollHeight })`));
  for (let k = 0; k < 25; k++) { await ev(`(() => { window.__p.packet('M0ABC>APRS,ARISS:=5216.00N/00052.00W- packet ${k} ' + '·'.repeat(${k} % 40)); return true; })()`); await sleep(200); }
  const a1 = JSON.parse(await ev(`JSON.stringify({ y: ${issRow}.getBoundingClientRect().top, h: ${panel}.scrollHeight, pk: !!document.querySelector('#satPanel .sat-pk:not([hidden])') })`));
  ok(a1.pk && Math.abs(a1.y - a0.y) <= 1 && Math.abs(a1.h - a0.h) <= 1, `APRS lines pour in: the pass list stays put (y ${a0.y.toFixed(1)} → ${a1.y.toFixed(1)}, height ${a0.h} → ${a1.h})`);

  console.log('── 5. the constellation card\'s readouts ──');
  await ev(`(() => { window.__p.onPicked(__Sat.parseSatPicked({ type: 'sat', state: 'picked', norad: 41180, tx: 0, decoder: 'orbcomm', view: 700000, viewCentre: 137500000, params: { width: 640000, centre: 137500000 } })); return true; })()`);
  await sleep(400);
  const fr = (j, n) => { const js = Buffer.from(JSON.stringify(j)); const b = Buffer.alloc(8 + n * 2 + js.length); b[0] = 0xC5; b[1] = 1; b[2] = 2; b[3] = 48; b.writeUInt16BE(n, 4); b.writeUInt16BE(js.length, 6);
    for (let i = 0; i < n; i++) { b.writeInt8(Math.round((i % 2 ? 1 : -1) * 48 + (Math.random() - 0.5) * 20), 8 + 2 * i); b.writeInt8(Math.round((Math.random() - 0.5) * 20), 9 + 2 * i); } js.copy(b, 8 + n * 2); return [...b]; };
  const frames = [
    fr({ dec: 'orbcomm', mod: 'SDPSK', sym: 4800, lk: [0, -1, 0, 0], lkn: 'DEMOD,,SYNC,CHECK', fr: 0, bad: 0 }, 64),
    fr({ dec: 'orbcomm', mod: 'SDPSK', sym: 4800, snr: 16.2, snrPk: 16.2, snrAvg: 15.9, lk: [2, -1, 2, 2], lkn: 'DEMOD,,SYNC,CHECK', fr: 919, bad: 3, carriers: 3, cn: '137.2512 MHz', hist: Array.from({ length: 60 }, (_, i) => 10 + (i % 7)) }, 256),
    fr({ dec: 'lrpt', mod: 'OQPSK', sym: 72000, snr: 4.1, snrPk: 12.2, snrAvg: 8, need: 4, off: -905, lock: 0.94, ber: 0.0312, lk: [2, 2, 1, 2], lkn: 'DEMOD,VITERBI,SYNC,RS', vm: 17512, rsb: [[1550, 12], [1550, 12], [1550, 12], [1550, 12]], fr: 1550, bad: 12 }, 256),
  ];
  await ev(`(() => { ${panel}.scrollTop = 0; return true; })()`);
  ok(await ev(`!!document.querySelector('#satPanel .sat-cst') && !document.querySelector('#satPanel .sat-cst').hidden`) === true, 'the card is shown for the ORBCOMM pick');
  const hs = [];
  for (let k = 0; k < 9; k++) {
    await ev(`(() => { window.__p.cst.frame(new Uint8Array(${JSON.stringify(frames[k % 3])}).buffer); return true; })()`);
    await sleep(120);
    hs.push(await ev(`document.querySelector('#satPanel .sat-cst').getBoundingClientRect().height`));
  }
  ok(hs.every((h) => Math.abs(h - hs[0]) <= 1), `the card's height is the same whatever it says (${[...new Set(hs.map((h) => Math.round(h)))].join(', ')} px)`);
  await shot('card');
} catch (e) {
  fail++; console.log('   FAIL', e?.stack || e);
} finally {
  clearTimeout(deadline);
  try { wsC?.close(); } catch {}
  try { edge.kill('SIGKILL'); } catch {}
  srv.close();
  await sleep(300);
  fs.rmSync(dir, { recursive: true, force: true });
}
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
