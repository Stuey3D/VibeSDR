// test-web-gallery-live.mjs — ★★ b101 LIVE NOW in the REAL built web page (web/dist), headless Edge with --mute-audio, against a
// small stand-in server that speaks the gallery's live protocol (vibe_gallery_live.h) — the C++ half is test-gallery-live.
//   A. the landing's GALLERY caption says "· 1 live now" (from the one gallery.json read it already makes);
//   B. the gallery's first page has LIVE NOW above the items, one row, WATCH; the list is read ONCE (no poll inside 45 s);
//   C. WATCH: a late joiner's snapshot is drawn at once (row 40), then the chart draws on (row 150), the status strip names
//      the SNR, the clean-up strip says "Auto Interference Removal Active"; no radio socket, only the one live socket;
//   D. "done": the live view becomes the saved picture (galImg at the chart's size), the live socket closed;
//   E. BACK from a live view closes its socket; a full server says "Live view full — try again shortly";
//   F. an OLDER server (gallery.json without "live"): no LIVE NOW, live.json never asked.
// usage: node scripts/test-web-gallery-live.mjs   (needs web/dist from build-web and Edge; exit 3 = not run)
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import http from 'node:http';
import zlib from 'node:zlib';
import net from 'node:net';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { createRequire } from 'node:module';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const require = createRequire(import.meta.url);
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const DIST = path.join(root, 'web/dist');
let WSS;
try { const m = require('ws'); WSS = m.WebSocketServer || m.Server; } catch { WSS = null; }
if (!fs.existsSync(EDGE) || !fs.existsSync(path.join(DIST, 'vibesdr.html')) || !WSS) { console.log('   not run — Edge, web/dist and the ws package needed'); process.exit(3); }
const SHOTS = process.env.SHOTS || os.tmpdir();
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const kids = [];
process.on('exit', () => { for (const k of kids) { try { k.kill('SIGTERM'); } catch {} } });

// ── a PNG (grey or RGB) the way the server makes them ──
const crcT = (() => { const t = new Uint32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; t[n] = c >>> 0; } return t; })();
const crc = (b) => { let c = 0xffffffff; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; };
function png(w, h, px) {
  const chunk = (type, data) => { const len = Buffer.alloc(4); len.writeUInt32BE(data.length); const td = Buffer.concat([Buffer.from(type), data]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([len, td, c]); };
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = 0;
  const raw = Buffer.alloc((w + 1) * h); for (let y = 0; y < h; y++) { raw[y * (w + 1)] = 0; px.copy(raw, y * (w + 1) + 1, y * w, y * w + w); }
  return Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}
const W = 400, H = 240;
const chart = Buffer.alloc(W * H, 255);
for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) if ((x / 20 + y / 20 | 0) % 2) chart[y * W + x] = 20;   // ★ dark squares: row y px 0 is dark when (y/20|0) odd
const stripMsg = (row0, rows) => { const p = png(W, rows, chart.subarray(row0 * W, (row0 + rows) * W)); const h = Buffer.alloc(9); h[0] = 1; h.writeUInt32BE(row0, 1); h.writeUInt32BE(rows, 5); return Buffer.concat([h, p]); };
const SAVED = '20261204-120000-wefax-4610k0-ab12.png';

async function standIn({ live = true, full = false } = {}) {
  const port = await freePort();
  const now = Math.floor(Date.now() / 1000);
  const S = { port, liveReads: 0, galleryReads: 0, sockets: 0, openSockets: 0, radioSockets: 0, done: false };
  const items = [{ f: '20261204-090000-navtex-518k0-1001.txt', k: 'navtex', o: 'background', hz: 518000, m: 'usb', d: 'navtex', p: 'Profile 1', r: 'Test radio', bytes: 40, t: now - 3600, title: 'NAVTEX GA01' }];
  const gal = (q) => JSON.stringify({ enabled: true, qf: true, rot: true, since: q.includes('since=') ? 86400 : undefined, total: items.length, count: items.length,
    ...(live ? { live: true, liveNow: S.done ? 0 : 1 } : {}), items, kinds: { navtex: 1 } });
  const srv = http.createServer((req, res) => {
    const u = new URL(req.url, 'http://x');
    const j = (o, code = 200) => { res.writeHead(code, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' }); res.end(typeof o === 'string' ? o : JSON.stringify(o)); };
    if (u.pathname === '/' || u.pathname === '/index.html') { res.writeHead(200, { 'Content-Type': 'text/html' }); res.end(fs.readFileSync(path.join(DIST, 'vibesdr.html'))); return; }
    if (u.pathname.startsWith('/vs/')) {
      const f = path.join(DIST, u.pathname); if (!f.startsWith(DIST) || !fs.existsSync(f)) { res.writeHead(404); res.end(); return; }
      res.writeHead(200, { 'Content-Type': f.endsWith('.css') ? 'text/css' : 'text/javascript' }); res.end(fs.readFileSync(f)); return;
    }
    if (u.pathname === '/vibeserver.json') return j({ server: 'vibeserver', name: 'Live gallery test', listeners: 0, maxUsers: 4, landingMaps: false, landingGallery: true, dirMaps: false, dirGallery: false, landingPin: false, frontDoor: true });
    if (u.pathname === '/vibeserver/radios') return j({ radios: [] });
    if (u.pathname === '/vibeserver/auth') return j({ required: false, nonce: 'n' });
    if (u.pathname === '/vibeserver/gallery.json') { S.galleryReads++; return j(gal(u.search)); }
    if (u.pathname === '/vibeserver/gallery/live.json') {
      S.liveReads++;
      if (!live) return j({}, 404);
      return j({ live: true, max: 10, items: S.done ? [] : [{ id: '0123456789ab', kind: 'wefax', title: 'WEFAX · Northwood GYA 4610.0 kHz', progress: 'drawing, line 40', o: 'background', p: 'Profile 1', hz: 4610000, started: now - 60, idle: 1, via: '' }] });
    }
    if (u.pathname.startsWith('/vibeserver/gallery/file/')) {
      const f = decodeURIComponent(u.pathname.slice('/vibeserver/gallery/file/'.length));
      if (f === SAVED) { res.writeHead(200, { 'Content-Type': 'image/png' }); res.end(png(W, H, chart)); return; }
      if (f === items[0].f) { res.writeHead(200, { 'Content-Type': 'text/plain' }); res.end('ZCZC GA01\nTEST\nNNNN\n'); return; }
      res.writeHead(404); res.end(); return;
    }
    if (u.pathname.startsWith('/vibeserver/gallery/')) return j({ on: false, stations: [], warnings: [], total: 0 });
    j({}, 404);
  });
  const wss = new WSS({ noServer: true });
  srv.on('upgrade', (req, sock, head) => {
    const u = new URL(req.url, 'http://x');
    if (u.pathname !== '/vibeserver/gallery/live/ws') { S.radioSockets++; sock.destroy(); return; }
    wss.handleUpgrade(req, sock, head, (ws) => {
      S.sockets++; S.openSockets++;
      ws.on('close', () => { S.openSockets--; });
      if (full) { ws.send(JSON.stringify({ t: 'full', n: 10, max: 10 })); ws.close(); return; }
      if (u.searchParams.get('id') !== '0123456789ab') { ws.send(JSON.stringify({ t: 'gone' })); ws.close(); return; }
      // ★ a late joiner: hello, the snapshot (rows 0–63, two strips), the status; then 4-row deltas every 150 ms to row 240; then done
      ws.send(JSON.stringify({ t: 'hello', id: '0123456789ab', kind: 'wefax', title: 'WEFAX · Northwood GYA 4610.0 kHz', o: 'background', image: true, w: W, ch: 1, rows: 64, h: 0, strip: 32, hz: 4610000, started: now - 60 }));
      ws.send(stripMsg(0, 32)); ws.send(stripMsg(32, 32));
      ws.send(JSON.stringify({ t: 'status', phase: 'receiving chart', mode: '', lines: 64, snr: 14.2, cleanup: { on: true, active: true, note: 'radar 40 Hz −16 dB' } }));
      let row = 64;
      const tick = setInterval(() => {
        if (ws.readyState !== 1) { clearInterval(tick); return; }
        if (S.hold) return;
        if (row >= H) { clearInterval(tick); S.done = true; ws.send(JSON.stringify({ t: 'done', name: SAVED, title: 'WEFAX · Northwood GYA 4610.0 kHz · 400×240' })); return; }
        ws.send(stripMsg(row, 4)); row += 4;
        if (row % 32 === 0) ws.send(JSON.stringify({ t: 'status', phase: 'receiving chart', mode: '', lines: row, snr: 13.6, cleanup: { on: true, active: true, note: 'radar 40 Hz −16 dB' } }));
      }, 150);
    });
  });
  await new Promise((r) => srv.listen(port, '127.0.0.1', r));
  S.close = () => { wss.close(); srv.close(); };
  return S;
}

async function browser() {
  const dbg = await freePort();
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-galive-edge-'));
  const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
    `--user-data-dir=${dir}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
  kids.push(edge);
  let list = null;
  for (let i = 0; i < 40 && !list; i++) { await sleep(250); try { list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json(); } catch {} }
  const wsC = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 200; i++) { if (await ev(x)) return true; await sleep(200); } return false; };
  const shot = async (name) => { const r = await send('Page.captureScreenshot', { format: 'png' }); if (r.result?.data) fs.writeFileSync(path.join(SHOTS, name), Buffer.from(r.result.data, 'base64')); };
  await send('Page.enable'); await send('Runtime.enable');
  // ★ a headless tab can read as "hidden" between screenshots — and a hidden tab rightly closes its live socket
  await send('Emulation.setFocusEmulationEnabled', { enabled: true });
  await send('Page.setWebLifecycleState', { state: 'active' });
  return { ev, until, send, shot, close: () => { try { wsC.close(); } catch {} edge.kill(); try { fs.rmSync(dir, { recursive: true, force: true }); } catch {} } };
}
const G = `document.getElementById('splashGallery')`;
const px = (row) => `(() => { const c = document.getElementById('galLiveCanvas'); if (!c || c.height <= ${row}) return -1; return c.getContext('2d').getImageData(1, ${row}, 1, 1).data[0]; })()`;

console.log('── A–E: a live chart on a server that streams them ──');
{
  const S = await standIn();
  const B = await browser();
  try {
    await B.send('Page.navigate', { url: `http://127.0.0.1:${S.port}/` });
    ok(await B.until(`!!${G} && !${G}.hidden`, 15000), 'the landing shows GALLERY');
    const cap = await B.ev(`${G}.textContent`);
    ok(/· 1 live now$/.test(cap), `A. its caption: "${cap}"`);
    ok(S.liveReads === 0, 'A. the landing asked nothing new (live.json not read)');
    await B.ev(`${G}.click()`);
    ok(await B.until(`!!document.querySelector('#galLiveList .galLiveRow')`, 8000), 'B. the gallery opens with a LIVE NOW row');
    ok(await B.ev(`(() => { const l = document.getElementById('galLiveList'), g = document.getElementById('galList'); return !!l && !l.hidden && (l.compareDocumentPosition(g) & Node.DOCUMENT_POSITION_FOLLOWING) > 0; })()`) === true, 'B. above the saved items');
    ok(/LIVE NOW · 1/.test(await B.ev(`document.querySelector('#galLiveList .galLiveHead').textContent`)) && /Northwood/.test(await B.ev(`document.querySelector('#galLiveList .galLiveRow').textContent`)), 'B. "LIVE NOW · 1", the chart\'s title');
    await sleep(2500);
    ok(S.liveReads === 1, `B. the list read once, not polled (${S.liveReads} in 2.5 s)`);
    await B.shot('galive-01-list.png');
    S.hold = true;   // ★ the stand-in pauses after the snapshot, so the late joiner's rows are checked before more arrive
    await B.ev(`document.querySelector('#galLiveList .galLiveRow .galMap').click()`);
    ok(await B.until(`${px(30)} >= 0 && ${px(30)} < 128`, 6000), 'C. the late joiner\'s snapshot is drawn at once (row 30, a dark square)');
    ok(await B.ev(px(10)) > 200 && await B.ev(px(50)) > 200, 'C. …and rows 10 and 50 light, as sent');
    ok(/SNR 14 dB/.test(await B.ev(`document.getElementById('galLiveStatus').textContent`)), `C. the status strip: "${await B.ev(`document.getElementById('galLiveStatus').textContent`)}"`);
    ok(/^Auto Interference Removal Active · radar 40 Hz/.test(await B.ev(`document.getElementById('galLiveClean').textContent`)), 'C. the clean-up strip');
    ok(S.radioSockets === 0 && S.openSockets === 1, `C. one live socket, no radio socket (${S.openSockets} / ${S.radioSockets})`);
    await B.shot('galive-02-snapshot.png');
    S.hold = false;
    ok(await B.until(`${px(150)} >= 0 && ${px(150)} < 128`, 8000) && await B.ev(px(170)) > 200, 'C. the chart draws on (row 150 dark, 170 light)');
    await B.shot('galive-03-drawing.png');
    ok(await B.until(`(() => { const i = document.getElementById('galImg'); return !i.hidden && i.complete && i.naturalWidth === ${W} && i.naturalHeight === ${H}; })()`, 10000), 'D. done: the saved picture is shown in place');
    ok(await B.ev(`document.getElementById('galLive').hidden`) === true, 'D. the live view is gone');
    await sleep(400);
    ok(S.openSockets === 0, 'D. its socket closed');
    await B.shot('galive-04-saved.png');
    // E. BACK from a live view closes its socket
    S.done = false;
    await B.ev(`document.getElementById('galBack').click()`);
    await sleep(300);
    // ★ BACK shows the list as it was (its next read is 45 s away) — the row is still there to press
    if (await B.until(`!!document.querySelector('#galLiveList .galLiveRow')`, 5000)) {
      S.hold = true;
      await B.ev(`document.querySelector('#galLiveList .galLiveRow').click()`);
      for (let i = 0; i < 25 && S.openSockets !== 1; i++) await sleep(200);
      if (S.openSockets !== 1) console.log('   (diag)', S.sockets, await B.ev(`JSON.stringify({rows: document.querySelectorAll('#galLiveList .galLiveRow').length, listHidden: document.getElementById('galLiveList').hidden, note: document.getElementById('galLiveNote')?.textContent, st: document.getElementById('galLiveStatus')?.textContent, live: document.getElementById('galLive')?.hidden, view: document.getElementById('galView').hidden, list: document.getElementById('galList').hidden, vis: document.visibilityState})`));
      ok(S.openSockets === 1 && await B.until(`${px(30)} >= 0 && ${px(30)} < 128`, 5000), `E. a second WATCH opens one socket and draws (${S.openSockets})`);
      await B.ev(`document.getElementById('galBack').click()`);
      await sleep(500);
      ok(S.openSockets === 0, 'E. BACK closes it');
      S.hold = false;
    } else ok(false, 'E. the list drew again');
  } finally { B.close(); S.close(); }
}

console.log('── E: a full server ──');
{
  const S = await standIn({ full: true });
  const B = await browser();
  try {
    await B.send('Page.navigate', { url: `http://127.0.0.1:${S.port}/` });
    await B.until(`!!${G} && !${G}.hidden`, 15000);
    await B.ev(`${G}.click()`);
    await B.until(`!!document.querySelector('#galLiveList .galLiveRow')`, 8000);
    await B.ev(`document.querySelector('#galLiveList .galLiveRow').click()`);
    ok(await B.until(`/Live view full — try again shortly/.test(document.getElementById('galLiveNote').textContent)`, 5000), 'E. "Live view full — try again shortly"');
    await sleep(300);
    ok(S.sockets === 1, `E. no reconnect loop after "full" (${S.sockets} socket)`);
    await B.ev(`document.getElementById('galBack').click()`);
    ok(await B.until(`!document.getElementById('galList').hidden && document.querySelectorAll('#galList .sres[role=button]').length >= 1`, 3000), 'E. the saved items are still there to browse');
    await B.shot('galive-05-full.png');
  } finally { B.close(); S.close(); }
}

console.log('── F: an older server (no "live" in gallery.json) ──');
{
  const S = await standIn({ live: false });
  const B = await browser();
  try {
    await B.send('Page.navigate', { url: `http://127.0.0.1:${S.port}/` });
    await B.until(`!!${G} && !${G}.hidden`, 15000);
    ok(!/live now/.test(await B.ev(`${G}.textContent`)), 'F. no "live now" in the caption');
    await B.ev(`${G}.click()`);
    await B.until(`document.querySelectorAll('#galList .sres[role=button]').length >= 1`, 8000);
    await sleep(800);
    ok(S.liveReads === 0 && !(await B.ev(`!!document.querySelector('#galLiveList .galLiveRow')`)), 'F. no LIVE NOW, live.json never asked');
  } finally { B.close(); S.close(); }
}

console.log(`\n${pass} passed, ${fail} failed  (screenshots: ${SHOTS}/galive-*.png)`);
process.exit(fail ? 1 : 0);
