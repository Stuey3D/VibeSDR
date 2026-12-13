// test-web-gallery-wefax-tools.mjs — ★★ b101 the gallery viewer's WEFAX tools and the ACTIVITY BAR as the web client DRAWS them,
// on a REAL vibeserver whose gallery is seeded with a real weak chart (Guangzhou XSQ, 1809×634, saved split round its bar) and
// an SSTV picture, in headless Edge (--mute-audio). At 1280 and 390 px:
//   · SHIFT / SLANT: the row on the WEFAX chart (gallery.json "al":true), none on the SSTV picture; ◀◀ + ‹ → after the settle the
//     picture is the server's ?shift=100&slant=1 (same size), DOWNLOAD saves it so ("… aligned.png"), the readout, remembered
//     on reopening, RESET.
//   · THE ACTIVITY BAR beside the strip (cq "ca"), exactly as tall as the picture, right of the strip, left of the picture;
//     none on the SSTV item (no "ca"); a tap names the lines.
//   · no sideways scroll.
//   VIBESERVER_BIN=… node scripts/test-web-gallery-wefax-tools.mjs     [VIBE_SHOT_DIR=… for the screenshots]
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import net from 'node:net';
import zlib from 'node:zlib';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN) || !fs.existsSync(EDGE)) { console.log('   not run — VIBESERVER_BIN and Edge needed'); process.exit(3); }
const SHOTS = process.env.VIBE_SHOT_DIR || os.tmpdir();
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const watchdog = setTimeout(() => { console.log('   FAIL watchdog: 180 s'); process.exit(1); }, 180_000);

// ── a PNG (8-bit grey), as vibe_png.h writes them ──
const crcT = new Int32Array(256).map((_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c; });
const crc = (b) => { let c = -1; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };
const chunk = (t, d) => { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); };
function png(w, h, f) {
  const raw = Buffer.alloc((w + 1) * h);
  for (let y = 0; y < h; y++) { raw[y * (w + 1)] = 0; for (let x = 0; x < w; x++) raw[y * (w + 1) + 1 + x] = f(x, y); }
  const ih = Buffer.alloc(13); ih.writeUInt32BE(w, 0); ih.writeUInt32BE(h, 4); ih[8] = 8; ih[9] = 0;
  return Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 13, 10, 26, 10]), chunk('IHDR', ih), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}
const pack = (db, lost = false, have = true) => (have ? Math.max(1, Math.min(127, Math.round(db) + 40)) : 0) | (lost ? 0x80 : 0);
const b64 = (a) => Buffer.from(a).toString('base64url');

// ── the gallery ──
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-galwft-'));
process.on('exit', () => { try { fs.rmSync(path.join(dir, 'edge'), { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} });
for (const d of ['data', 'run', 'edge', 'data/gallery']) fs.mkdirSync(path.join(dir, d), { recursive: true });
const gal = path.join(dir, 'data/gallery');
const now = Math.floor(Date.now() / 1000);
const lines = [];
const add = (f, body, meta) => {
  fs.writeFileSync(path.join(gal, f), body);
  lines.push(JSON.stringify({ f, k: meta.k, o: 'background', t: meta.t, hz: meta.hz, m: 'usb', d: meta.k, p: '', r: '', title: meta.title, cq: meta.cq }));
};
const real = path.join(os.homedir(), 'VibeSDR-test-audio/wefax-gallery-weak/20261203-122752-wefax-12627k4-1361.png');
const chart = fs.existsSync(real) ? fs.readFileSync(real) : png(1809, 634, (x, y) => (x > 990 && x < 1063) || ((x + y) % 97 < 2) ? 20 : 235);
const W0 = chart.readUInt32BE(16), H0 = chart.readUInt32BE(20);
const st = Array.from({ length: 254 }, () => pack(-4));
const ca = Array.from({ length: 254 }, (_, i) => (i >= 60 && i < 120 ? 1 : 0) | (i >= 150 && i < 200 ? 2 : 0));
add('20261203-122752-wefax-12627k4-1361.png', chart, { k: 'wefax', t: now - 2000, hz: 12627350, title: `WEFAX · Guangzhou XSQ 12629.25 kHz · ${W0}×${H0}`,
    cq: { v: 1, sm: 'wefax', a: -4.7, lo: -13, hi: 2.4, n: 314, ls: 0, st: b64(st), rows: H0, lg: H0, ca: b64(ca) } });
add('20261203-1-sstv-14230k0-aaaa.png', png(320, 256, (x, y) => (x * 2 + y) & 255), { k: 'sstv', t: now - 1000, hz: 14230000, title: 'SSTV · Martin M2 · 320×256',
    cq: { v: 1, sm: 'sstv', a: 12, lo: 8, hi: 16, n: 116, ls: 0, st: b64(Array.from({ length: 256 }, () => pack(12))), rows: 256 } });
fs.writeFileSync(path.join(gal, 'index.jsonl'), lines.join('\n') + '\n');
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Gallery WEFAX tools test', locator: 'IO92nh', adminPass: 'gal-wft-admin',
  galleryMb: 100, radios: [{ serial: 'gal-wft', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));

const rtlPort = await freePort(), port = await freePort(), dbg = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' });
await sleep(400);
const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '14230000', '--mode', 'usb', '--users', '1'],
                  { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] });
const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
  `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
const H = `http://127.0.0.1:${port}`;
let ws;
try {
  for (let i = 0; i < 150; i++) { if (await new Promise((r) => { const c = net.connect(port, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); })) break; await sleep(100); }
  await sleep(1500);
  const g = await fetch(`${H}/vibeserver/gallery.json?offset=0&limit=25`).then((r) => r.json());
  ok(g.al === true && g.rot === true, 'gallery.json says "al":true (shift + slant) beside "rot":true');
  const F = '20261203-122752-wefax-12627k4-1361.png';
  const sh = Buffer.from(await (await fetch(`${H}/vibeserver/gallery/file/${F}?shift=1026&slant=0&download=1`)).arrayBuffer());
  ok(sh.readUInt32BE(16) === W0 && sh.readUInt32BE(20) === H0, `?shift=1026: the same size (${sh.readUInt32BE(16)}×${sh.readUInt32BE(20)})`);
  const sst = Buffer.from(await (await fetch(`${H}/vibeserver/gallery/file/20261203-1-sstv-14230k0-aaaa.png?shift=10`)).arrayBuffer());
  const sst0 = Buffer.from(await (await fetch(`${H}/vibeserver/gallery/file/20261203-1-sstv-14230k0-aaaa.png`)).arrayBuffer());
  ok(sst.equals(sst0), 'an SSTV picture ignores ?shift= (WEFAX only)');
  if (fs.existsSync(real)) fs.writeFileSync(path.join(SHOTS, 'wefax-tools-server-shift1026.png'), sh);

  let list = null;
  for (let i = 0; i < 100 && !list; i++) { try { list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json(); } catch { await sleep(100); } }
  ws = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map(); const errs = [];
  ws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
                          if (m.method === 'Runtime.exceptionThrown') errs.push(m.params.exceptionDetails?.exception?.description || 'exception'); };
  await new Promise((r) => { ws.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); ws.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => (await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const until = async (x, ms = 8000) => { for (let t = 0; t < ms; t += 100) { if (await ev(x)) return true; await sleep(100); } return false; };
  const shot = async (name) => { const r = await send('Page.captureScreenshot', { format: 'png' }); const p = path.join(SHOTS, name); fs.writeFileSync(p, Buffer.from(r.result.data, 'base64')); return p; };
  await send('Page.enable'); await send('Runtime.enable');
  for (const W of [1280, 390]) {
    console.log(`── the page at ${W} px ──`);
    await send('Emulation.setDeviceMetricsOverride', { width: W, height: W > 500 ? 900 : 844, deviceScaleFactor: W > 500 ? 1 : 2, mobile: W <= 500 });
    await send('Page.navigate', { url: `${H}/index.html` });
    ok(await until('typeof window.__vibeOpenGalleryViewer === "function"', 15000), 'the page loaded');
    await ev('try { localStorage.removeItem("vibesdr.galleryAlign") } catch {}');
    await ev('window.__vibeOpenGalleryViewer()');
    ok(await until(`document.querySelectorAll('#galList .sres[role=button]').length === 2`, 10000), 'the gallery lists the 2 items');
    const open = async (re) => { await ev(`[...document.querySelectorAll('#galList .sres[role=button]')].find(r => ${re}.test(r.textContent)).click()`);
      return until(`document.getElementById('galImg').complete && document.getElementById('galImg').naturalWidth > 0`, 8000); };
    ok(await open('/Guangzhou/'), 'the chart opened');
    ok(await ev(`!document.getElementById('galAlign').hidden && document.querySelectorAll('#galAlign .btn').length === 9`), 'SHIFT / SLANT: 4 + 4 keys and RESET');
    ok(await ev(`document.querySelector('#galAlign .galAlRead').textContent`) === 'as saved', 'the readout: "as saved"');
    await sleep(300);
    const geo = JSON.parse(await ev(`(() => { const s = document.getElementById('galCapStrip').getBoundingClientRect(), a = document.getElementById('galCapAct').getBoundingClientRect(), i = document.getElementById('galImg').getBoundingClientRect();
      const r = [...document.querySelectorAll('#galCapAct i')].map(e => { const b = e.getBoundingClientRect(); return { t: b.top, h: b.height, c: getComputedStyle(e).backgroundColor }; });
      return JSON.stringify({ st: s.top, sb: s.bottom, sr: s.right, at: a.top, ab: a.bottom, al: a.left, ar: a.right, it: i.top, ib: i.bottom, il: i.left, hidden: document.getElementById('galCapAct').hidden, r }); })()`));
    ok(!geo.hidden && Math.abs(geo.at - geo.it) <= 1 && Math.abs(geo.ab - geo.ib) <= 1, `the activity bar is as tall as the picture (${geo.at.toFixed(1)}–${geo.ab.toFixed(1)} vs ${geo.it.toFixed(1)}–${geo.ib.toFixed(1)})`);
    ok(geo.al >= geo.sr && geo.ar <= geo.il, 'right of the strip, left of the picture (never over either)');
    const ih = geo.ib - geo.it;
    ok(geo.r.length === 2 && Math.abs(geo.r[0].t - geo.it - ih * 60 / 254) <= 1.5 && /176, 108, 255/.test(geo.r[0].c) && /46, 196, 214/.test(geo.r[1].c),
       `the canceller's run (violet) from group 60, the tracker's (teal) (${JSON.stringify(geo.r)})`);
    {
      const x = (geo.al + geo.ar) / 2, y = geo.it + ih * 90.5 / 254;
      await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
      await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
      ok(await until(`/the radar canceller was active/.test(document.getElementById('galCapAt').textContent)`, 2000), `a tap names the lines: "${await ev(`document.getElementById('galCapAt').textContent`)}"`);
    }
    await shot(`wefax-tools-open-${W}.png`);
    // ◀◀ (100 px left) and ‹ (1 px / 1000 lines)
    await ev(`[...document.querySelectorAll('#galAlign .btn')][0].click(); [...document.querySelectorAll('#galAlign .btn')][5].click()`);
    ok(await ev(`document.querySelector('#galAlign .galAlRead').textContent`) === 'SHIFT +100 px · SLANT +1', 'the readout follows the presses at once');
    ok(await until(`/shift=100&slant=1/.test(document.getElementById('galImg').src) && document.getElementById('galImg').complete && document.getElementById('galImg').naturalWidth === ${W0}`, 6000),
       'after the settle: the server\'s shifted picture, the same size');
    ok(await ev(`/shift=100&slant=1/.test(document.getElementById('galDl').href) && /aligned\\.png$/.test(document.getElementById('galDl').download)`), 'DOWNLOAD saves it as shown ("… aligned.png")');
    ok(await ev(`/shift=100&slant=1/.test(document.getElementById('galDlStrip').href)`), 'DOWNLOAD WITH STRIP too');
    await shot(`wefax-tools-shifted-${W}.png`);
    await ev(`document.getElementById('galBack').click()`); await until(`!document.getElementById('galList').hidden`, 3000);
    ok(await open('/Guangzhou/') && await until(`/shift=100&slant=1/.test(document.getElementById('galImg').src)`, 3000), 'remembered on reopening');
    await ev(`[...document.querySelectorAll('#galAlign .btn')].find(b => b.textContent === 'RESET').click()`);
    ok(await until(`!/shift=/.test(document.getElementById('galImg').src) && document.querySelector('#galAlign .galAlRead').textContent === 'as saved'`, 4000), 'RESET: the chart as saved');
    const fit = JSON.parse(await ev(`JSON.stringify({ doc: document.documentElement.scrollWidth, panelW: document.getElementById('galleryPanel').clientWidth, panelS: document.getElementById('galleryPanel').scrollWidth })`));
    ok(fit.doc <= W && fit.panelS <= fit.panelW + 1, `no sideways scroll (${JSON.stringify(fit)})`);
    await ev(`document.getElementById('galBack').click()`); await until(`!document.getElementById('galList').hidden`, 3000);
    ok(await open('/Martin M2/'), 'the SSTV picture opened');
    ok(await ev(`document.getElementById('galAlign').hidden && document.getElementById('galCapAct').hidden && !document.getElementById('galImgWrap').classList.contains('act')`),
       'SSTV: no SHIFT / SLANT row, no activity bar (no "ca"), no extra gutter');
  }
  ok(!errs.length, `no page errors (${errs.slice(0, 2).join(' | ')})`);
} catch (e) { ok(false, `threw: ${e && e.stack || e}`); }
finally {
  try { ws?.close(); } catch {}
  edge.kill('SIGKILL'); srv.kill('SIGTERM'); rtl.kill('SIGKILL');
  clearTimeout(watchdog);
}
console.log(`   ${pass} passed, ${fail} failed · screenshots: ${SHOTS}`);
process.exit(fail ? 1 : 0);
