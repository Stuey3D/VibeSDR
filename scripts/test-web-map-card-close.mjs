// test-web-map-card-close.mjs — ★★★ b98 AN ITEM'S CARD SHUTS BY ITS × (Stuart 11-28, Mac Safari, the Pi 500's mesh map: a MeshCore
// node's ROUTE card, nine hops long and scrolled to its end — its × did not close it). Against the REAL server (fake rtl_tcp
// replaying `test-lora --write-clip`, fake mesh nodes added to the ISM reports as test-web-ism-map does) in headless Edge with
// --mute-audio --disable-audio-output (tests are silent), at 1280×900 and 390×844:
//   · the ROUTE card scrolls; its × is NOT inside the part that scrolls (the old card made it sticky inside the scrolling box —
//     drawn at the top, but Safari did not take presses there), stays put while the body scrolls, is what is under its centre
//   · a REAL mouse press on it, and a TAP: the card closes, its route goes with it, nothing stays chosen, and it stays shut
//     through the next data ticks; a card opened again starts at its top
//   · Escape with the focus OFF the map (the page's one back — gamepad.ts → main.ts hooks.back): the same (it did nothing)
//   · a plain node's card opened from its MARKER, shut by its × (mouse)
// The aircraft card (the ADS-B layer's own) is checked the same way in test-web-avmap.mjs; ships / APRS / NAVTEX / sondes are
// this same track-layer card (tracklayer.js).
//   VIBESERVER_BIN=… VIBE_LORA_CLIP=… VIBE_LORA_NODES_BIN=…/test-lora-nodes [VIBE_SHOT_DIR=…] [VIBE_WEB_DIST=…/web/dist]
//     node scripts/test-web-map-card-close.mjs      (VIBE_WEB_DIST: scripts/lib/web-dist-override.mjs)
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { distEdgeFlags, distOverride } from './lib/web-dist-override.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '', CLIP = process.env.VIBE_LORA_CLIP || '', SEED = process.env.VIBE_LORA_NODES_BIN || '';
const SHOTS = process.env.VIBE_SHOT_DIR || os.tmpdir();
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (![BIN, CLIP, SEED, EDGE].every((f) => f && fs.existsSync(f))) { console.log('   not run — VIBESERVER_BIN, VIBE_LORA_CLIP, VIBE_LORA_NODES_BIN and Edge needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const watchdog = setTimeout(() => { console.log('   FAIL watchdog: 300 s'); process.exit(1); }, 300_000);

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webcardclose-'));
process.on('exit', () => { try { fs.rmSync(path.join(dir, 'edge'), { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} });
for (const d of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, d));
execFileSync(SEED, ['--seed-gallery', path.join(dir, 'data', 'gallery')]);
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Card close web test', locator: 'IO92nh', adminPass: 'ism-map-admin',
  radios: [{ serial: 'ism-map', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));
const rtlPort = await freePort(), port = await freePort(), dbg = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000', '--ism868', CLIP], { stdio: 'ignore' });
await sleep(400);
// ★ the real basemap, as an installed server has it: the GPU map's packs and style (test-web-spots' way) and the bundled
//   vector map — without them the page draws an empty grid and the screenshots show no land
const MAPGL = path.join(dir, 'mapgl'); fs.mkdirSync(MAPGL);
for (const n of fs.readdirSync(path.join(root, 'directory/public/mapgl'))) fs.symlinkSync(path.join(root, 'directory/public/mapgl', n), path.join(MAPGL, n));
fs.copyFileSync(path.join(root, 'web/mapkit/vibemap-style.json'), path.join(MAPGL, 'vibemap-style.json'));
const env = { ...process.env, VIBESERVER_MAPGL_DIR: MAPGL, VIBESERVER_MAPDATA_DIR: path.join(root, 'assets/mapdata'), VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '1'],
                  { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] });
const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
  `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900',
  ...distEdgeFlags(), 'about:blank'], { stdio: 'ignore' });

/* ★ The fake nodes, as the SERVER would send them (vibe_lora_track.h rowJson): a companion's position already rounded and
 *  approx, its line "approx.". One carries a public message — it must never reach the map. */
const node = (key, kind, name, ntype, role, lat, lon, hops, seen, extra = {}) => ({
  key, kind, make: kind === 'meshcore' ? 'MeshCore' : 'Meshtastic', model: role, name, long: name, role, ntype, lat, lon, hops,
  line: `${kind === 'meshcore' ? 'MeshCore' : 'Meshtastic'} · ${name} · ${role} · ${extra.approx ? `${lat.toFixed(2)}, ${lon.toFixed(2)} approx.` : `${lat.toFixed(4)}, ${lon.toFixed(4)}`} · ${hops} hops`,
  freq: kind === 'meshcore' ? 869.618e6 : 869.525e6, level: -80, snr: 5.5, seen, age: seen + 3600, count: 6, sf: kind === 'meshcore' ? 8 : 11, bw: kind === 'meshcore' ? 62500 : 250000, ...extra,
});
const FAKE = [
  node('f1', 'meshcore', 'Benson', 'repeater', 'repeater', 51.6223, -1.1028, 7, 40, { node: 'c1c2c3c4' }),
  // ★ Stuart's card (11-28): a route of nine hops, most of them "one of" two or three repeaters sharing the byte — the card
  //   is taller than its max height and scrolls
  node('r1', 'meshcore', 'GQA_SenseCap_Solar', 'repeater', 'repeater', 52.90, -1.30, 3, 60, { node: 'e7000001' }),
  node('r2', 'meshcore', 'M5TRA Repeater', 'repeater', 'repeater', 52.80, -1.10, 3, 60, { node: 'e7000002' }),
  node('r3', 'meshcore', 'DMC Xiao_nrf52 Repeater', 'repeater', 'repeater', 52.70, -1.50, 3, 60, { node: 'e7000003' }),
  node('r4', 'meshcore', 'Solstice 1', 'repeater', 'repeater', 52.60, -0.90, 3, 60, { node: 'b1000001' }),
  node('r5', 'meshcore', 'moulton', 'repeater', 'repeater', 52.29, -0.85, 3, 60, { node: 'b1000002' }),
  node('r6', 'meshcore', 'Pendoggett - Duel Core', 'repeater', 'repeater', 50.58, -4.80, 3, 60, { node: 'b1000003' }),
  node('r7', 'meshcore', 'M3HXW RPT2 v4', 'repeater', 'repeater', 52.40, -1.20, 3, 60, { node: 'dc000001' }),
  node('r8', 'meshcore', 'GB7TR Repeater', 'repeater', 'repeater', 52.10, -1.00, 3, 60, { node: '3f000001' }),
  node('r9', 'meshcore', 'SHERBOURNE CENTRAL 2', 'repeater', 'repeater', 52.20, -1.60, 3, 60, { node: '3f000002' }),
  node('r10', 'meshcore', 'CFD Cranfield', 'repeater', 'repeater', 52.07, -0.62, 3, 60, { node: '7b000001' }),
  node('r11', 'meshcore', 'Copsewood Repeater', 'repeater', 'repeater', 52.41, -1.46, 3, 60, { node: 'f0000001' }),
  node('r12', 'meshcore', 'Grimston', 'repeater', 'repeater', 52.79, -0.98, 3, 60, { node: 'f0000002' }),
  node('r13', 'meshcore', 'Loft Repeater', 'repeater', 'repeater', 52.95, -1.05, 3, 60, { node: 'f0000003' }),
  node('r14', 'meshcore', 'Newton Leys Repeater', 'repeater', 'repeater', 51.98, -0.73, 3, 60, { node: 'ab000001' }),
  node('r15', 'meshcore', 'Old Skem Rpt', 'repeater', 'repeater', 53.55, -2.78, 3, 60, { node: 'ab000002' }),
  node('r16', 'meshcore', 'RPR-BurnhamOnSea-SMRST', 'repeater', 'repeater', 51.23, -2.99, 3, 60, { node: 'ab000003' }),
  node('r17', 'meshcore', 'MagpiesNest', 'repeater', 'repeater', 52.00, -0.40, 3, 60, { node: '82000001' }),
  node('r18', 'meshcore', 'New Model Repeater NN6', 'repeater', 'repeater', 52.32, -0.95, 3, 60, { node: '82000002' }),
  node('r19', 'meshcore', 'G0MBA_StOsyth_RPT', 'repeater', 'repeater', 51.79, 1.07, 3, 60, { node: '82000003' }),
  node('lr', 'meshcore', 'Long Route', 'repeater', 'repeater', 53.10, -1.25, 9, 30, { node: 'ee445566', relays: 'e7 b1 dc 3f 7b f0 ab 82 c1' }),
  node('pl', 'meshcore', 'Plain Node', 'repeater', 'repeater', 52.62, 0.45, 1, 30, { node: '99887766' }),
];
const INJECT = `(() => {
  const FAKE = ${JSON.stringify(FAKE)};
  window.__fakeAdd = (n) => FAKE.push(n);   // ★ the live-push case: a node heard while the map is open
  window.__fakeClear = () => { FAKE.length = 0; };   // ★ beta92: nothing heard live — only what the gallery remembers
  const tweak = (e) => {
    if (typeof e.data !== 'string' || e.data.indexOf('"type":"ism"') < 0) return e;
    try { const j = JSON.parse(e.data); if (j.type !== 'ism') return e;
      j.devices = [...FAKE, ...(j.devices || [])];
      return new MessageEvent('message', { data: JSON.stringify(j), origin: e.origin });
    } catch { return e; }
  };
  const P = WebSocket.prototype, d = Object.getOwnPropertyDescriptor(P, 'onmessage');
  Object.defineProperty(P, 'onmessage', { configurable: true, get() { return d.get.call(this); },
    set(h) { d.set.call(this, typeof h === 'function' ? (e) => h.call(this, tweak(e)) : h); } });
})();`;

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
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(SHOTS, name); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if (await ev(x)) return true; await sleep(250); } return false; };
  const view = `[...document.querySelectorAll('.trkView')].find(v => !v.hidden)`;
  const key = async (k, code) => { await send('Input.dispatchKeyEvent', { type: 'keyDown', key: k, code, windowsVirtualKeyCode: k === 'Enter' ? 13 : 0, text: k === 'Enter' ? '\r' : undefined }); await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code }); };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Page.addScriptToEvaluateOnNewDocument', { source: INJECT });
  // ★ VIBE_WEB_DIST: the page from a fresh `node scripts/build-web.mjs` (web/dist) instead of the binary's own copy — the
  //   client fix checked before a server build carries it. Everything else (the socket, the data) is the real server.
  if (process.env.CARD_DIAG) wsC.addEventListener('message', (e) => { const m = JSON.parse(e.data);
    if (/^Network\.webSocket/.test(m.method || '')) console.log('   [ws]', m.method, JSON.stringify(m.params).slice(0, 200));
    if (m.method === 'Runtime.consoleAPICalled') console.log('   [console]', m.params.type, (m.params.args || []).map((a) => a.value ?? a.description).join(' ').slice(0, 200));
    if (m.method === 'Runtime.exceptionThrown') console.log('   [page exception]', (m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text).slice(0, 300));
    if (m.method === 'Network.loadingFailed' || (m.method === 'Network.responseReceived' && m.params.response.status >= 400)) console.log('   [net]', m.params.response?.url || m.params.errorText, m.params.response?.status || ''); });
  if (process.env.CARD_DIAG) await send('Network.enable');
  await distOverride(send, wsC, port);
  await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
  if (process.env.CARD_DIAG) console.log('   [diag]', await ev(`JSON.stringify({ t: document.title, b: document.body ? document.body.innerText.slice(0, 200) : null, n: document.querySelectorAll('button').length })`));
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
  const gated = await until(`!!document.querySelector('#audioGate button')`, 15000);
  if (process.env.CARD_DIAG) console.log('   [diag2]', gated, await ev(`JSON.stringify({ b: document.body.innerText.slice(0, 300) })`));
  {
    const r = JSON.parse(await ev(`JSON.stringify(document.querySelector('#audioGate button').getBoundingClientRect())`));
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  }
  await sleep(2500);
  await ev(`document.getElementById('mMode')?.click()`);
  await sleep(700);
  await ev(`(() => { const b = [...document.querySelectorAll('.mModeOpt')].find(x => x.textContent.trim() === 'ISM'); b && b.click(); return !!b; })()`);
  ok(await until(`!!document.getElementById('ismBox') && !document.getElementById('ismBox').hidden`, 8000), 'the ISM box opens');
  await until(`/433/.test(document.getElementById('ismBandName')?.textContent || '')`, 6000);
  await ev(`(() => { document.getElementById('ismBands')?.click(); const r = document.querySelector('#ismBandList .ismBandRow[data-id="868"]'); r?.click(); return !!r; })()`);   // ★ beta72: BANDS → 868 by its row (the box's ◀ ▶ are gone; 479–867 now sit between 433 and 868)
  ok(await until(`/868/.test(document.getElementById('ismBandName')?.textContent || '')`, 8000), 'stepped to the 868 band');
  ok(await until(`/Benson/.test(document.getElementById('ismList')?.textContent || '')`, 15000), 'the nodes are listed');


  const mouse = async (x, y) => {
    await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y });
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  };
  const touch = async (x, y) => {
    await send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x, y }] }); await sleep(60);
    await send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
  };
  const card = `document.querySelector('.trkView:not([hidden]) .vtl-card')`;
  const cardOpen = `(() => { const c = ${card}; return !!c && !c.hidden && c.getClientRects().length > 0; })()`;
  /* the × as the browser finds it: its centre, what is under that centre, whether it sits INSIDE the part that scrolls */
  const xInfo = async () => JSON.parse(await ev(`JSON.stringify((() => { const c = ${card}, x = c && c.querySelector('.vtl-x'); if (!x || c.hidden) return null; const b = x.getBoundingClientRect(), cx = (b.left + b.right) / 2, cy = (b.top + b.bottom) / 2;
    const h = document.elementFromPoint(cx, cy), sc = [...c.querySelectorAll('*')].concat([c]).find((e) => e.scrollHeight > e.clientHeight + 1 && /auto|scroll/.test(getComputedStyle(e).overflowY));
    return { x: Math.round(cx), y: Math.round(cy), w: Math.round(b.width), h: Math.round(b.height), hit: h ? (h === x || x.contains(h) ? 'x' : h.tagName + '.' + h.className) : null,
      scrolls: !!sc, xInScroller: !!sc && sc.contains(x), name: (c.textContent || '').slice(0, 40) }; })())`));
  const scrollCard = (to) => ev(`(() => { const c = ${card}; const sc = [...c.querySelectorAll('*')].concat([c]).find((e) => e.scrollHeight > e.clientHeight + 1 && /auto|scroll/.test(getComputedStyle(e).overflowY)); if (!sc) return -1; sc.scrollTop = ${to === 'end' ? 'sc.scrollHeight' : 0}; return sc.scrollTop; })()`);
  const routeOn = `document.querySelectorAll('.vmr-bd').length > 0`;
  const selNone = `!document.querySelector('.trkView:not([hidden]) .trkRow.sel')`;
  const pick = async (name) => { await ev(`(() => { const r = [...${view}.querySelectorAll('.trkRow')].find(x => x.textContent.includes(${JSON.stringify(name)})); r && r.click(); return !!r; })()`); return until(cardOpen, 4000); };
  // ★★★ b98-2 the route is drawn as the card opens (mapChrome.ts markSel); its key is pressed only if it is not already on
  const routeShow = async () => { await ev(`(() => { const b = document.querySelector('.vtl-card:not([hidden]) .vmrBtn'); if (b && !/^HIDE /.test(b.textContent)) b.click(); })()`); const on = await until(routeOn, 4000); await sleep(2500); return on; };
  /** the card is shut, the route gone, nothing chosen — and it stays shut through the next data ticks */
  const shut = async (what) => {
    await sleep(600);
    ok(!(await ev(cardOpen)), `${what}: the card closed`);
    ok(!(await ev(routeOn)), `${what}: …its route went with it`);
    ok(await ev(selNone), `${what}: …nothing chosen in the list`);
    await sleep(3000);
    ok(!(await ev(cardOpen)) && !(await ev(routeOn)), `${what}: …and it stays shut through the data ticks`);
  };

  await ev(`document.getElementById('ismMap').click()`);
  ok(await until(`!!${view} && ${view}.querySelectorAll('.trkRow').length >= ${FAKE.length}`, 10000), 'MAP opens with the nodes in its list');
  await sleep(3000);

  for (const [w, h] of [[1280, 480], [390, 560]]) {   // ★ beta98 short windows: since b98-mesh-route-guess the route card is ONE likely chain (shorter), and this test needs a card taller than its room
    await send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: w < 500 ? 2 : 1, mobile: false }); await sleep(1500);
    console.log(`── ${w}×${h}: a ROUTE card, scrolled to its end, shut by its × with the MOUSE ──`);
    ok(await pick('Long Route'), 'Long Route picked: its card is open');
    ok(await routeShow(), 'ROUTE: drawn (with the card)');
    const x0 = await xInfo();
    await scrollCard('end'); await sleep(300);
    const xi = await xInfo();
    console.log('   ×', JSON.stringify(x0), '→ scrolled', JSON.stringify(xi));
    ok(xi.scrolls, '…the card is taller than its room: it scrolls');
    ok(!xi.xInScroller, '…the × is NOT inside the part that scrolls (a sticky × in a scrolled box missed presses in Safari)');
    ok(xi.x === x0.x && xi.y === x0.y, `…the × stays put while the body scrolls (${x0.x},${x0.y} → ${xi.x},${xi.y})`);
    ok(xi.hit === 'x' && xi.w >= 24 && xi.h >= 24, `…the × is what is under its centre, ${xi.w}×${xi.h} px (${xi.hit})`);
    if (SHOTS) await shot(`cardclose-route-${w}.png`);
    await mouse(xi.x, xi.y);
    await shut('mouse on the ×');

    console.log(`── ${w}×${h}: the same with a TOUCH ──`);
    await send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 1 });
    ok(await pick('Long Route'), 'Long Route picked again');
    ok(await routeShow(), 'ROUTE: drawn (with the card)');
    ok(await ev(`(() => { const c = ${card}; return c.querySelector('.vtl-sc') ? c.querySelector('.vtl-sc').scrollTop === 0 : true; })()`), '…a card opened again starts at its top');
    await scrollCard('end'); await sleep(300);
    const xt = await xInfo();
    await touch(xt.x, xt.y);
    await shut('a tap on the ×');
    await send('Emulation.setTouchEmulationEnabled', { enabled: false });

    console.log(`── ${w}×${h}: Escape (the keyboard / the pad's B) ──`);
    ok(await pick('Long Route'), 'Long Route picked again');
    ok(await routeShow(), 'ROUTE: drawn (with the card)');
    await key('Escape', 'Escape');
    await shut('Escape');

    console.log(`── ${w}×${h}: a card with no route, opened from its MARKER, shut by the × (mouse) ──`);
    // the node a little above the middle (on a phone the LIST covers the lower part); the LIST shut so nothing covers it
    await ev(`(() => { const v = ${view}, c = v.querySelector('.trkCard2[data-card="list"]'); if (c && !c.hidden) v.querySelector('[data-cbtn="list"]')?.click(); window.__vibeTrkMap.setView([52.52, 0.45], 9); return 1; })()`); await sleep(1800);
    const mk = JSON.parse(await ev(`JSON.stringify((() => { const m = [...document.querySelectorAll('.trkView:not([hidden]) .vtl-mk:not(.vtl-gone)')].find((x) => /Plain Node/.test(x.getAttribute('aria-label') || x.textContent)); if (!m) return null; const b = (m.querySelector('.vtl-ic') || m).getBoundingClientRect(); return { x: Math.round((b.left + b.right) / 2), y: Math.round((b.top + b.bottom) / 2) }; })())`));
    if (mk) { const under = await ev(`(() => { const e = document.elementFromPoint(${mk.x}, ${mk.y}); return e && e.closest('.vtl-mk') ? 'marker' : e ? e.tagName + '.' + e.className : 'none'; })()`); if (under !== 'marker') console.log('   (under the marker:', under, ')'); await mouse(mk.x, mk.y); }
    const opened = !!mk && await until(cardOpen, 4000) && /Plain Node/.test(await ev(`${card}.textContent`));
    if (!opened) { console.log('   [why]', await ev(`JSON.stringify({ hidden: ${card}?.hidden, text: (${card}?.textContent || '').slice(0, 60), under: (() => { const e = document.elementFromPoint(${mk ? mk.x : 0}, ${mk ? mk.y : 0}); return e ? e.tagName + '.' + e.className + ' / ' + (e.closest('.vtl-mk')?.getAttribute('aria-label') || '').slice(0, 40) : null; })() })`)); if (SHOTS) await shot(`cardclose-marker-${w}.png`); }
    ok(opened, `a press on Plain Node's marker opens its card (${JSON.stringify(mk)})`);
    const xp = await xInfo();
    ok(xp && xp.hit === 'x', `…its × is under its centre (${xp && xp.hit})`);
    if (xp) await mouse(xp.x, xp.y);
    await shut('mouse on a plain card\'s ×');
  }
  /* ★★★ b98-2 (Stuart 11-29, Mac Safari, the Pi 500 — the × STILL did not close it): the right column as a LISTENER over the
   *  internet has it — SERVER HEALTH and, under it, the TIME tab of a session limit. Each dock's BOX is its card's size even
   *  while tucked (only its 30 px tab showing), and with pointer-events on the dock itself a tucked TIME (155 px wide) lay
   *  over the item card's ×. This test's own server has no session limit, so the right column had only SERVER HEALTH, above
   *  the × — the reason the b98 run passed. Here the countdown is started as the server's would (main.ts __vibeSessionLeft). */
  await send('Emulation.setDeviceMetricsOverride', { width: 1790, height: 1000, deviceScaleFactor: 1, mobile: false }); await sleep(1500);
  console.log('── 1790×1000 with a SESSION LIMIT: SERVER HEALTH and TIME tucked in the right column, beside the card ──');
  await ev(`window.__vibeSessionLeft(413)`); await sleep(1500);
  ok(await ev(`(() => { const d = document.querySelector('.trkView:not([hidden]) .mChipsR [data-dock="time"]'); return !!d && !d.hidden && d.classList.contains('tucked') && d.getClientRects().length > 0; })()`), 'the TIME tab shows, tucked, in the right column');
  ok(await pick('Long Route'), 'Long Route picked: its card is open');
  const xs = await xInfo();
  ok(xs && xs.hit === 'x', `…its × is what is under its centre, not a tucked chip's box (${xs && xs.hit})`);
  const tabs = await ev(`(() => { const r = []; for (const d of document.querySelectorAll('.trkView:not([hidden]) .mChipsR > .edgeDock.tucked')) { if (!d.getClientRects().length) continue; const t = d.querySelector('.hTab'); const b = t.getBoundingClientRect(); const h = document.elementFromPoint(b.left + b.width / 2, b.top + b.height / 2); r.push((d.id || d.dataset.dock) + ':' + (h && (h === t || t.contains(h)) ? 'tab' : 'covered')); } return r.join(' '); })()`);
  ok(/srvHealth:tab/.test(tabs) && /time:tab/.test(tabs) && !/covered/.test(tabs), `…and each tucked tab still takes its own press (${tabs})`);
  if (SHOTS) await shot('cardclose-sessionlimit.png');
  if (xs) await mouse(xs.x, xs.y);
  await shut('mouse on the × beside a tucked TIME tab');
  await send('Emulation.clearDeviceMetricsOverride', {}); await sleep(800);
} catch (e) { fail++; console.log('   FAIL', e?.message || e); }
finally {
  clearTimeout(watchdog);
  try { wsC?.close(); } catch { /* gone */ }
  edge.kill(); srv.kill('SIGTERM'); rtl.kill('SIGTERM');
  await sleep(600);
  if (!fail) fs.rmSync(dir, { recursive: true, force: true }); else console.log(`   (kept ${dir})`);
}
console.log(`${fail ? 'FAILED' : 'ok'}: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
