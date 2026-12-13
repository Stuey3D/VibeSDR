#!/usr/bin/env node
// test-web-acoverlay.mjs — ★★★ b100 THE AIRCRAFT OVERLAY CANVAS (web/mapkit/adsblayer.js GpuMarkers; Stuart 11-29: worth it "as
// long as they dont get desynchronised from the map when panning/zooming"). The AIR & SEA map of a real VibeServer (fake
// rtl_tcp, the radio on ADS-B), headless Edge (Metal), --mute-audio. Synthetic aircraft through acLayer.update.
//   1. SYNC, PIXELS: 6 still aircraft, labels off. In EVERY map frame of an easeTo pan, a mouse drag, a wheel zoom, a flyTo, a
//      fitBounds (the auto-fit's glide), a two-finger pinch, a resize and a DPR change, the overlay's pixels are read (the
//      'render' event — the map's frame and the overlay's, same task) and each icon's centroid compared with map.project of
//      its position at that frame, less a still-frame calibration: ≤ 0.5 CSS px, no icon missing, and no map frame without
//      an overlay frame (out of step).
//   2. SYNC, MATRICES: 460 moving aircraft. At every overlay draw — the map's frames AND the timer's between them — 49 on-screen
//      reference points through the overlay's matrix vs map.project at the map's last frame (what its canvas shows): ≤ 0.5 px.
//   3. THE SAVING (a guard, not a benchmark): camera still, 460 moving → the basemap ≤ 3 frames/s, the overlay ≥ 5.
//   4. BEHAVIOUR: the overlay straight after the map's canvas, under every DOM marker and the card, pointer-events none;
//      hover → pointer cursor, a click opens the card; the last aircraft gone → the overlay is empty; destroy removes it.
//   5. FALLBACKS: the overlay's context lost → in-map drawing, restored → overlay; a visible style layer above → in-map,
//      removed → overlay; a browser refusing a second context → in-map from the start; no WebGL2 → a WebGL1 overlay, in sync;
//      ?acov=0 → in-map.
//   VIBESERVER_BIN=…/vibeserver node scripts/test-web-acoverlay.mjs      (ADSB=<file> injects another adsblayer.js — dev only)
import fs from 'node:fs'; import os from 'node:os'; import path from 'node:path'; import net from 'node:net'; import crypto from 'node:crypto';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const BIN = process.env.VIBESERVER_BIN || path.join(root, 'vibeserver/build/vibeserver');
if (!fs.existsSync(BIN) || !fs.existsSync(EDGE)) { console.log('   not run — a built vibeserver (VIBESERVER_BIN) and Edge needed'); process.exit(3); }
const DETAIL = process.env.DETAIL ?? '/Users/stuey3d/VibeSDR-v12/build/maptiles/vibemap-detail.pmtiles';
const W = 1000, H = 700, DPR = 1, NSYN = 460;
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-acov-test-'));
const procs = [];
const cleanup = () => { for (const p of procs) try { p.kill('SIGKILL'); } catch {} try { fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 }); } catch {} };
process.on('exit', cleanup); for (const sg of ['SIGTERM', 'SIGINT']) process.on(sg, () => process.exit(1));
setTimeout(() => { console.log('   FAIL deadline (12 min)'); process.exit(1); }, 720000).unref();

// ── the server: the repo's map pack, the radio on ADS-B (a side listener asks, as test-web-avmap's radio A) ──
for (const d of ['data/mapgl', 'run', 'edge']) fs.mkdirSync(path.join(dir, d), { recursive: true });
const MAPGL = path.join(dir, 'mapgl'); fs.mkdirSync(MAPGL);
for (const n of fs.readdirSync(path.join(root, 'directory/public/mapgl'))) if (n !== 'vendor') fs.symlinkSync(path.join(root, 'directory/public/mapgl', n), path.join(MAPGL, n));
fs.mkdirSync(path.join(MAPGL, 'vendor'));
for (const n of fs.readdirSync(path.join(root, 'directory/public/mapgl/vendor'))) fs.symlinkSync(path.join(root, 'directory/public/mapgl/vendor', n), path.join(MAPGL, 'vendor', n));
fs.copyFileSync(path.join(root, 'web/mapkit/vibemap-style.json'), path.join(MAPGL, 'vibemap-style.json'));
if (DETAIL && fs.existsSync(DETAIL)) fs.symlinkSync(DETAIL, path.join(dir, 'data/mapgl/vibemap-detail.pmtiles'));
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Overlay test', locator: 'IO91wm', adminPass: 'acov-test-admin',
  radios: [{ serial: 'acov', label: 'Test radio', enabled: true, configured: true, users: 3 }] }));
const rtlPort = await freePort(), port = await freePort(), dbg = await freePort();
procs.push(spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' }));
await sleep(400);
procs.push(spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '3', '--idle-grace', '0'],
  { env: { ...process.env, VIBESERVER_MAPGL_DIR: MAPGL, VIBESERVER_MAPDATA_DIR: path.join(root, 'assets/mapdata'), VIBESERVER_CONFIG: path.join(dir, 'config.json'),
           VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') },
    stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] }));
{ let up = false; for (let i = 0; i < 400 && !up; i++) { try { up = (await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).ok; } catch {} if (!up) await sleep(250); }
  if (!up) { console.log('   FAIL the server did not start'); process.exit(1); } }
{
  const key = crypto.randomBytes(16).toString('base64'); const s = net.connect(port, '127.0.0.1'); s.on('error', () => {});
  await new Promise((r) => s.on('connect', r));
  s.write(`GET /ws/user-spectrum?user_session_id=acovA&bins=256&proto=1 HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`);
  s.on('data', () => {});
  const send = (o) => { const b = Buffer.from(JSON.stringify(o)); const h = Buffer.alloc(6); h[0] = 0x81; h[1] = 0x80 | b.length; h.writeUInt32BE(0, 2); s.write(Buffer.concat([h, b])); };
  await sleep(1500); send({ type: 'adsb', on: 1 }); setInterval(() => { try { send({ type: 'ping' }); } catch {} }, 10000).unref();
}

// ── Edge ──
const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', '--no-first-run', '--no-default-browser-check', '--disable-extensions', '--disable-sync',
  '--enable-gpu', '--use-angle=metal', '--ignore-gpu-blocklist', `--remote-debugging-port=${dbg}`, `--user-data-dir=${path.join(dir, 'edge')}`, 'about:blank'], { stdio: 'ignore' });
procs.push(edge);
let target; for (let i = 0; i < 60 && !target; i++) { try { target = (await (await fetch(`http://127.0.0.1:${dbg}/json`)).json()).find((t) => t.type === 'page'); } catch {} if (!target) await sleep(250); }
const ws = new WebSocket(target.webSocketDebuggerUrl); await new Promise((r) => (ws.onopen = r));
let id = 0; const pend = new Map();
ws.onmessage = (m) => { const j = JSON.parse(m.data); if (j.id && pend.has(j.id)) { pend.get(j.id)(j); pend.delete(j.id); } };
const send = (method, params = {}) => new Promise((r) => { const i = ++id; pend.set(i, r); ws.send(JSON.stringify({ id: i, method, params })); });
const ev = async (x) => { const r = await Promise.race([send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }), sleep(90000).then(() => ({}))]); return r.result?.result?.value ?? ('ERR ' + (r.result?.exceptionDetails?.exception?.description || 'timeout')); };
// ★ the page's draw calls on the map's context, and a browser that refuses the overlay a context (localStorage acovRefuse: all | webgl2)
const HOOK = `(() => {
  const D = window.__dc = { on: false, map: 0 };
  for (const P of [window.WebGLRenderingContext?.prototype, window.WebGL2RenderingContext?.prototype]) if (P) for (const fn of ['drawElements', 'drawArrays']) { const o = P[fn]; P[fn] = function (...a) { if (D.on && this === window.__acMapGL) D.map++; return o.apply(this, a); }; }
  let refuse = null; try { refuse = localStorage.getItem('acovRefuse'); } catch (e) {}
  const oGC = HTMLCanvasElement.prototype.getContext;
  HTMLCanvasElement.prototype.getContext = function (type, at) { if (refuse && this.className === 'vs-gpu-overlay' && /webgl/.test(type) && (refuse === 'all' || type === refuse)) return null; return oGC.call(this, type, at); };
})();`;
await send('Runtime.enable'); await send('Page.enable');
await send('Page.addScriptToEvaluateOnNewDocument', { source: HOOK });
if (process.env.ADSB) await send('Page.addScriptToEvaluateOnNewDocument', { source: fs.readFileSync(process.env.ADSB, 'utf8') });
const metrics = (dpr = DPR, w = W, h = H) => send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: dpr, mobile: false });
await metrics();
const stats = async () => (JSON.parse(await ev(`JSON.stringify((window.__vsGpu || []).map((g) => g.stats()))`)) || []).slice(-1)[0] || {};
const settle = async () => { for (let i = 0; i < 60; i++) { if ((await ev(`__m.loaded() && __m.areTilesLoaded()`)) === true) break; await sleep(250); } await sleep(1000); };
const home = async () => { await ev(`__m.jumpTo({ center: [-0.2, 51.5], zoom: 7.3 }); 1`); await settle(); };
/** still: N aircraft on a ring round London, standing; else N flying circles (mapdraw.mjs's sky) */
const syn = (n, still) => ev(`(() => { const L = __vibeTrkView.acLayer; if (!window.__oUpd) window.__oUpd = L.update.bind(L); const o = window.__oUpd; window.__synN = ${n}; const t0 = Date.now();
  window.__syn = () => { const t = (Date.now() - t0) / 1000, out = []; for (let i = 0; i < window.__synN; i++) { const a = i * 2.39996, r = 0.3 + (i % 50) * 0.08, w = 0.002 * (1 + i % 7);
    out.push(${still} ? { hex: (0xa00000 + i).toString(16), lat: 51.5 + 0.55 * Math.sin(i * Math.PI * 2 / window.__synN), lon: -0.2 + 0.9 * Math.cos(i * Math.PI * 2 / window.__synN), gs: 0, track: 0, alt_baro: 30000, flight: 'SYN' + i, seen_pos: 0, seen: 0, category: 'A3' }
      : { hex: (0xa00000 + i).toString(16), lat: 51.5 + r * Math.sin(a + w * t) * 0.6, lon: -0.2 + r * Math.cos(a + w * t), gs: 300 + i % 200, track: ((a + w * t) * 180 / Math.PI + 90) % 360, alt_baro: 2000 + (i * 97) % 38000, flight: 'SYN' + i, seen_pos: 0, seen: 0, category: 'A3' }); } return out; };
  L.update = (l) => o((Array.isArray(l) ? l : []).concat(window.__syn())); clearInterval(window.__synOn); window.__synOn = setInterval(() => L.update([]), 1000); L.update([]); return 1; })()`);
async function boot(refuse, qs = '') {
  await ev(`(() => { try { ${refuse ? `localStorage.setItem('acovRefuse', ${JSON.stringify(refuse)})` : `localStorage.removeItem('acovRefuse')`}; } catch (e) {} return 1; })()`);
  await send('Page.navigate', { url: `http://127.0.0.1:${port}/${qs}` });
  await sleep(500);
  await ev(`(() => { try { ${refuse ? `localStorage.setItem('acovRefuse', ${JSON.stringify(refuse)})` : `localStorage.removeItem('acovRefuse')`}; } catch (e) {} return 1; })()`);
  await send('Page.reload'); await sleep(500);   // ★ the first navigation set the origin's storage; the hook reads it on this load
  for (let i = 0; i < 80 && (await ev(`!!document.getElementById('splashAirSea') && !document.getElementById('splashAirSea').hidden`)) !== true; i++) await sleep(300);
  await ev(`document.getElementById('splashAirSea').click(); 1`);
  for (let i = 0; i < 40 && (await ev(`!!(window.__vibeTrkView && window.__vibeTrkView.acMap)`)) !== true; i++) await sleep(500);
  await sleep(2500);
  const h = await ev(`(() => { const v = window.__vibeTrkView; if (!v.acLayer) v.makeAcLayer(); const m = v.vm && (v.vm.map || v.vm._gl || v.vm.gl); if (!m || !m.painter || !v.acLayer) return 'no map';
    window.__m = m; window.__acMapGL = m.painter.context.gl; window.__oUpd = null;
    const fit = document.querySelector('.trkView:not([hidden]) .trkCard2[data-card="map"] .fit'); if (fit && fit.getAttribute('aria-pressed') !== 'false') fit.click();
    try { v.acLayer.setPrefs({ autoZoom: false, fit: false }); } catch (e) {} return 'ok'; })()`);
  if (h !== 'ok') { console.log('   FAIL the AIR & SEA map did not come up: ' + h); process.exit(1); }
  await home();
}
const motions = (cx, cy, only) => [
  ['easeTo pan', () => ev(`__m.easeTo({ center: [0.3, 51.7], duration: 1500 }); 1`), 1800],
  ['drag pan (mouse)', async () => {
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: cx, y: cy, button: 'left', clickCount: 1 });
    for (let i = 1; i <= 40; i++) { await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: cx + i * 6, y: cy + i * 3, button: 'left', buttons: 1 }); await sleep(16); }
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: cx + 240, y: cy + 120, button: 'left', clickCount: 1 }); }, 1500],
  ['wheel zoom', async () => { for (let i = 0; i < 12; i++) { await send('Input.dispatchMouseEvent', { type: 'mouseWheel', x: cx + 50, y: cy - 30, deltaX: 0, deltaY: i < 6 ? -120 : 120 }); await sleep(60); } }, 1500],
  ['flyTo glide', () => ev(`__m.flyTo({ center: [-0.6, 51.3], zoom: 8.6, duration: 2200 }); 1`), 2600],
  ['fitBounds glide (auto-fit)', () => ev(`__m.fitBounds([[-1.4, 50.9], [1.0, 52.1]], { duration: 1500 }); 1`), 1900],
  ['pinch zoom (touch)', async () => {
    await send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 });
    for (let i = 0; i <= 30; i++) { const d = 40 + i * 5; await send('Input.dispatchTouchEvent', { type: i === 0 ? 'touchStart' : 'touchMove', touchPoints: [{ x: cx - d, y: cy, id: 0 }, { x: cx + d, y: cy, id: 1 }] }); await sleep(16); }
    await send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] }); await sleep(1500);
    await send('Emulation.setTouchEmulationEnabled', { enabled: false }); }, 0],
  ['resize', async () => { for (const [w, h] of [[W - 200, H - 100], [W - 340, H], [W, H - 160], [W, H]]) { await metrics(DPR, w, h); await sleep(300); } }, 800],
  ['DPR change', async () => { await metrics(2); await ev(`__m.triggerRepaint(); 1`); await sleep(700); await metrics(DPR); await ev(`__m.triggerRepaint(); 1`); }, 900],
].filter((m) => !only || only.includes(m[0]));

/** ★ PHASE A — the pixels of every map frame through the given motions. Returns { byMotion, ... }. */
async function pixelSync(only) {
  await ev(`__vibeTrkView.acLayer.setPrefs({ labels: false }); 1`);
  await syn(6, true); await settle(); await sleep(5500);   // ★ the new-aircraft rings are over
  const okk = await ev(`(() => {
    const m = __m; const S = window.__sy = { frames: 0, max: 0, cal: null, on: false, by: {}, motion: '', lastOv: -1 };
    const oc = document.querySelector('canvas.vs-gpu-overlay'), og = oc && (oc.getContext('webgl2') || oc.getContext('webgl'));
    if (!og) return false;
    const gpu = window.__vsGpu[window.__vsGpu.length - 1];
    S.measure = () => {
      const w = og.drawingBufferWidth, h = og.drawingBufferHeight, pr = w / (oc.clientWidth || w), px = new Uint8Array(w * h * 4);
      og.readPixels(0, 0, w, h, og.RGBA, og.UNSIGNED_BYTE, px);
      return window.__syn().map((a) => {
        const p = m.project([a.lon, a.lat]), X = p.x * pr, Y = p.y * pr, R = Math.round(16 * pr);
        if (X < R + 2 || Y < R + 2 || X > w - R - 2 || Y > h - R - 2) return null;
        let sx = 0, sy = 0, sw = 0;
        for (let y = Math.round(Y) - R; y <= Math.round(Y) + R; y++) for (let x = Math.round(X) - R; x <= Math.round(X) + R; x++) { const al = px[((h - 1 - y) * w + x) * 4 + 3]; if (al > 30) { sx += x * al; sy += y * al; sw += al; } }
        return sw ? [(sx / sw - X) / pr, (sy / sw - Y) / pr] : 'miss';
      });
    };
    m.on('render', () => {
      if (!S.on) return;
      const st = gpu.stats(), mo = S.by[S.motion] = S.by[S.motion] || { frames: 0, max: 0, outOfStep: 0, miss: 0, n: 0 };
      mo.frames++;
      if (st.mode !== 'overlay' || st.overlayDraws === S.lastOv) mo.outOfStep++;   // ★ the map drew a frame the overlay did not
      S.lastOv = st.overlayDraws;
      S.measure().forEach((v, i) => { if (v == null) return; if (v === 'miss') { mo.miss++; return; } const c = S.cal[i]; if (!c) return;
        const e = Math.hypot(v[0] - c[0], v[1] - c[1]); mo.n++; if (e > mo.max) mo.max = e; });
    });
    return true; })()`);
  if (okk !== true) return null;
  await ev(`new Promise((res) => { const f = () => { __m.off('render', f); __sy.cal = __sy.measure().map((v) => Array.isArray(v) ? v : null); res(1); }; __m.on('render', f); __m.triggerRepaint(); })`);
  const r = JSON.parse(await ev(`JSON.stringify(__m.getCanvas().getBoundingClientRect())`));
  for (const [name, fn, ms] of motions(r.x + r.width / 2, r.y + r.height / 2, only)) {
    await ev(`__sy.motion = ${JSON.stringify(name)}; __sy.on = true; 1`); await fn(); await sleep(ms); await ev(`__sy.on = false; 1`); await settle(); await home();
  }
  return JSON.parse(await ev(`JSON.stringify(__sy.by)`));
}
const reportA = (by, names, tag) => {
  for (const name of names) {
    const mo = by && by[name];
    ok(mo && mo.frames > 0 && mo.n > 0 && mo.max <= 0.5 && mo.outOfStep === 0 && mo.miss === 0,
      `${tag}${name}: ${mo ? `${mo.frames} map frames, ${mo.n} icon samples, max error ${mo.max.toFixed(3)} CSS px, out of step ${mo.outOfStep}, missing ${mo.miss}` : 'no frames'}`);
  }
};

// ════ 1 + 2 + 3 + 4: a normal browser ════
console.log('── the overlay, a normal browser (Metal, WebGL2) ──');
await boot(null);
{
  const s = await stats();
  ok(s.ok && s.mode === 'overlay', `the aircraft draw on the overlay canvas (mode ${s.mode}${s.noOverlay ? ' — ' + s.noOverlay : ''})`);
  const by = await pixelSync();
  reportA(by, motions(0, 0).map((m) => m[0]), 'pixels in sync, ');
}
{
  // ★ PHASE B — moving aircraft: every overlay draw's matrix vs the map's last frame
  await ev(`__vibeTrkView.acLayer.setPrefs({ labels: true }); 1`);
  await syn(NSYN, false); await settle(); await sleep(5000);
  await ev(`(() => { const m = __m; const B = window.__sb = { by: {}, on: false, motion: '' };
    const refs = []; for (let i = -3; i <= 3; i++) for (let j = -3; j <= 3; j++) refs.push([-0.2 + i * 0.5, 51.5 + j * 0.3]);
    let last = null, inMap = false; const proj = () => refs.map((r) => { const p = m.project(r); return [p.x, p.y]; });
    window.__vsAcovTap = (F, who) => {
      if (who === 'map') { last = proj(); if (!B.on) return; const mo = B.by[B.motion] = B.by[B.motion] || { ov: 0, timer: 0, max: 0, map: 0, n: 0 }; mo.map++; inMap = true; queueMicrotask(() => { inMap = false; }); return; }
      if (!B.on || !last) return;
      const mo = B.by[B.motion] = B.by[B.motion] || { ov: 0, timer: 0, max: 0, map: 0, n: 0 }; mo.ov++; if (!inMap) mo.timer++;
      const cw = F.cw, ch = parseFloat(F.sh) || (cw * F.bh / F.bw), M = F.mvp;
      refs.forEach((r, i) => { const L0 = last[i]; if (L0[0] < 0 || L0[1] < 0 || L0[0] > cw || L0[1] > ch) return;
        const q = maplibregl.MercatorCoordinate.fromLngLat({ lng: r[0], lat: r[1] });
        const x = M[0] * q.x + M[4] * q.y + M[12], y = M[1] * q.x + M[5] * q.y + M[13], w = M[3] * q.x + M[7] * q.y + M[15];
        const e = Math.hypot((x / w + 1) / 2 * cw - L0[0], (1 - y / w) / 2 * ch - L0[1]); mo.n++; if (e > mo.max) mo.max = e; });
    }; return 1; })()`);
  const r = JSON.parse(await ev(`JSON.stringify(__m.getCanvas().getBoundingClientRect())`));
  const list = [['camera still', async () => {}, 3000], ...motions(r.x + r.width / 2, r.y + r.height / 2, ['easeTo pan', 'wheel zoom', 'flyTo glide', 'resize'])];
  for (const [name, fn, ms] of list) { await ev(`__sb.motion = ${JSON.stringify(name)}; __sb.on = true; 1`); await fn(); await sleep(ms); await ev(`__sb.on = false; 1`); await settle(); await home(); }
  const by = JSON.parse(await ev(`JSON.stringify(__sb.by)`));
  for (const [name] of list) { const mo = by[name];
    ok(mo && mo.ov > 0 && mo.n > 0 && mo.max <= 0.5, `matrices in sync, ${name} (${NSYN} moving): ${mo ? `${mo.ov} overlay draws (${mo.timer} by the timer, between map frames), ${mo.map} map frames, max ${mo.max.toFixed(4)} px` : 'none'}`); }
  ok(by['camera still'] && by['camera still'].timer > 10, 'camera still: the overlay is drawn by its own timer, not by map frames');
  await ev(`window.__vsAcovTap = null; 1`);
}
{
  // ★ 3: the saving — camera still, 460 moving
  await sleep(1500);
  const a = await stats(); await ev(`window.__dc.map = 0; window.__dc.on = true; 1`); const t0 = Date.now(); await sleep(6000);
  const b = await stats(); const dc = Number(await ev(`(() => { window.__dc.on = false; return window.__dc.map; })()`)), secs = (Date.now() - t0) / 1000;
  const mf = (b.mapFrames - a.mapFrames) / secs, of = (b.overlayDraws - a.overlayDraws) / secs;
  ok(mf <= 3 && of >= 5, `camera still, ${NSYN} moving: the basemap ${mf.toFixed(1)} frames/s (${(dc / secs).toFixed(0)} draw calls/s), the overlay ${of.toFixed(1)} frames/s`);
}
{
  // ★ 4: behaviour
  await syn(6, true); await settle(); await sleep(5500);
  const d = JSON.parse(await ev(`(() => { const c = document.querySelector('canvas.vs-gpu-overlay'), mc = __m.getCanvas(); if (!c) return '{}';
    const ms = [...mc.parentNode.querySelectorAll('.maplibregl-marker')], cs = getComputedStyle(c);
    return JSON.stringify({ prevIsMap: c.previousElementSibling === mc, markers: ms.length, after: ms.every((x) => c.compareDocumentPosition(x) & Node.DOCUMENT_POSITION_FOLLOWING),
      pe: cs.pointerEvents, size: c.width === mc.width && c.height === mc.height && c.style.width === mc.style.width && c.style.height === mc.style.height }); })()`));
  ok(d.prevIsMap && d.after && d.pe === 'none' && d.size, `the overlay sits straight after the map's canvas, its size, under all ${d.markers} DOM markers, pointer-events none`);
  const a0 = JSON.parse(await ev(`(() => { const a = window.__syn()[0], p = __m.project([a.lon, a.lat]), r = __m.getCanvas().getBoundingClientRect(); return JSON.stringify({ x: r.left + p.x, y: r.top + p.y }); })()`));
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: a0.x, y: a0.y }); await sleep(300);
  ok((await ev(`__m.getCanvas().style.cursor`)) === 'pointer', 'hover over an aircraft through the overlay: the pointer cursor');
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: a0.x, y: a0.y, button: 'left', clickCount: 1 }); await sleep(40);
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: a0.x, y: a0.y, button: 'left', clickCount: 1 }); await sleep(800);
  const pop = await ev(`(() => { const c = document.querySelector('canvas.vs-gpu-overlay'), p = document.querySelector('.maplibregl-popup'); return p ? !!(c.compareDocumentPosition(p) & Node.DOCUMENT_POSITION_FOLLOWING) : 'none'; })()`);
  ok(pop === true, `a click on an aircraft opens its card, drawn above the overlay (${pop})`);
  await ev(`__vibeTrkView.acLayer.deselect(); 1`); await sleep(400);
  // ★ 5a: the overlay's context lost → in-map; restored → overlay
  const window2 = async (ms) => { const x = await stats(); await ev(`__m.triggerRepaint(); 1`); await sleep(ms); const y = await stats(); return { mode: y.mode, draws: y.draws - x.draws, ov: y.overlayDraws - x.overlayDraws }; };
  await ev(`(() => { const c = document.querySelector('canvas.vs-gpu-overlay'); window.__lc = (c.getContext('webgl2') || c.getContext('webgl')).getExtension('WEBGL_lose_context'); window.__lc.loseContext(); return 1; })()`);
  await sleep(400); await syn(6, true);
  let w2 = await window2(1500);
  ok(w2.mode === 'map' && w2.draws > 0 && w2.ov === 0, `the overlay's context lost → the aircraft draw in the map (mode ${w2.mode}, ${w2.draws} in-map draws)`);
  await ev(`window.__lc.restoreContext(); 1`); await sleep(800); await syn(6, true);
  w2 = await window2(1500);
  ok(w2.mode === 'overlay' && w2.ov > 0, `restored → back on the overlay (mode ${w2.mode}, ${w2.ov} overlay frames)`);
  // ★ 5b: a visible style layer above the markers → in-map (under it, as before); removed → overlay
  await ev(`__m.addLayer({ id: 'acov-test-above', type: 'background', paint: { 'background-color': 'rgba(0,0,0,0.01)' } }); 1`); await sleep(400);
  w2 = await window2(1000);
  ok(w2.mode === 'map', `a visible style layer added above the aircraft → they draw in the map, under it (mode ${w2.mode})`);
  await ev(`__m.removeLayer('acov-test-above'); 1`); await sleep(400);
  w2 = await window2(1000);
  ok(w2.mode === 'overlay', `the layer removed → the overlay again (mode ${w2.mode})`);
  // ★ 4b: the last aircraft gone → the overlay empty
  await ev(`window.__synN = 0; clearInterval(window.__synOn); __vibeTrkView.acLayer.update([]); 1`); await sleep(9000);
  const alpha = await ev(`new Promise((res) => { const c = document.querySelector('canvas.vs-gpu-overlay'), g = c.getContext('webgl2') || c.getContext('webgl'); const f = () => { __m.off('render', f); const px = new Uint8Array(g.drawingBufferWidth * g.drawingBufferHeight * 4); g.readPixels(0, 0, g.drawingBufferWidth, g.drawingBufferHeight, g.RGBA, g.UNSIGNED_BYTE, px); let s = 0; for (let i = 3; i < px.length; i += 4) s += px[i]; res(s); }; __m.on('render', f); __m.triggerRepaint(); })`);
  ok(alpha === 0, `the last aircraft gone → nothing left on the overlay (alpha sum ${alpha})`);
  await ev(`__vibeTrkView.acLayer.destroy(); 1`); await sleep(300);
  ok(Number(await ev(`document.querySelectorAll('canvas.vs-gpu-overlay').length`)) === 0, 'the layer destroyed → the overlay canvas is gone');
}

// ════ 5c: a browser that refuses a second context ════
console.log('── a browser that refuses the overlay a context ──');
await boot('all');
{
  await syn(6, true); await settle(); await sleep(2000);
  const a = await stats(); await syn(6, true); await ev(`__m.triggerRepaint(); 1`); await sleep(1500); const b = await stats();
  ok(a.mode === 'map' && /no second WebGL context/.test(a.noOverlay || '') && b.draws > a.draws, `no second context → the in-map layer from the start (${a.noOverlay}; ${b.draws - a.draws} in-map draws)`);
  ok(Number(await ev(`document.querySelectorAll('canvas.vs-gpu-overlay').length`)) === 0, 'no overlay canvas left in the page');
}
// ════ 5d: no WebGL2 → a WebGL1 overlay, in sync ════
console.log('── no WebGL2: a WebGL1 overlay ──');
await boot('webgl2');
{
  const s = await stats();
  const t = await ev(`(() => { const c = document.querySelector('canvas.vs-gpu-overlay'); if (!c) return 'none'; const g = c.getContext('webgl'); return g && !(window.WebGL2RenderingContext && g instanceof WebGL2RenderingContext) ? 'webgl1' : 'other'; })()`);
  ok(s.mode === 'overlay' && t === 'webgl1', `the overlay on WebGL1 (mode ${s.mode}, ${t})`);
  const only = ['easeTo pan', 'wheel zoom', 'flyTo glide'];
  reportA(await pixelSync(only), only, 'WebGL1 pixels in sync, ');
}
// ════ 5e: ?acov=0 ════
console.log('── ?acov=0 ──');
await boot(null, '?acov=0');
{ await syn(6, true); await settle(); await sleep(1500); const s = await stats(); ok(s.mode === 'map' && /acov=0/.test(s.noOverlay || ''), `?acov=0 → the in-map layer (${s.noOverlay})`); }

// ════ 6: ★★ b100 HALF DENSITY ON LOW-MEMORY DEVICES (Stuart 11-29: "yeah 2 sounds good") ════
console.log('── a low-memory device: the overlay at half density ──');
await metrics(2);
await boot(null, '?acovscale=0.5');
{
  const s = await stats();
  const sz = JSON.parse(await ev(`JSON.stringify((() => { const c = document.querySelector('canvas.vs-gpu-overlay'), mc = __m.getCanvas(); return c ? { bw: c.width, bh: c.height, cw: c.clientWidth, ch: c.clientHeight, mw: mc.width, mh: mc.height } : null; })())`));
  ok(s.mode === 'overlay' && s.ovScale === 0.5 && sz && Math.abs(sz.bw - sz.cw) <= 1 && Math.abs(sz.bh - sz.ch) <= 1 && Math.abs(sz.mw - 2 * sz.cw) <= 2,
    `2× screen, low memory → the overlay at 1 px per CSS px, the map at 2 (overlay ${sz && sz.bw}×${sz && sz.bh}, map ${sz && sz.mw}×${sz && sz.mh}: a quarter of the pixels)`);
  const only = ['easeTo pan', 'drag pan (mouse)', 'wheel zoom', 'flyTo glide', 'pinch zoom (touch)'];
  reportA(await pixelSync(only), only, 'half density, pixels in sync, ');
}
await metrics(2);
await boot(null, '?acovscale=1');
{ const s = await stats(); ok(s.mode === 'overlay' && s.ovScale === 1, `a device with memory → full density (scale ${s.ovScale})`); }
await metrics(DPR);

console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
