// test-web-gallery-snr.mjs — beta98 WAS IT THE SIGNAL OR US? the gallery's SNR chip, ⚠, verdict, strip and filters as the
// web client DRAWS them, on a REAL vibeserver whose gallery is seeded with records in the server's own format
// (vibe_capture_quality.h Quality::json), in headless Edge (--mute-audio). At 1280 and 390 px:
//   · LIST: each item's chip — THE SNR chip (.snrChip), its band on the item's own scale — and ⚠ where we lost capture; an
//     older item (no record) none; the quality keys drawn (the server answers "qf":true).
//   · OPEN a picture: the verdict in words, the strip down its LEFT exactly as tall as the picture (top and bottom within a
//     pixel, at both widths), the striped run where we lost capture at its line, a tap on the strip names the lines,
//     DETAILS (lines n of m, what we lost, the graph), DOWNLOAD WITH STRIP = the server's ?strip=1 PNG (wider by the strip).
//   · FILTERS (words): NO LOSS ON OUR SIDE hides the ⚠ item, GOOD / MODERATE / POOR = the item's own band, COMPLETE ONLY.
//   · 390 px: no sideways scroll anywhere.
//   VIBESERVER_BIN=… node scripts/test-web-gallery-snr.mjs     [VIBE_SHOT_DIR=… for the screenshots]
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
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-galsnr-'));
process.on('exit', () => { try { fs.rmSync(path.join(dir, 'edge'), { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} });
for (const d of ['data', 'run', 'edge', 'data/gallery']) fs.mkdirSync(path.join(dir, d), { recursive: true });
const gal = path.join(dir, 'data/gallery');
const now = Math.floor(Date.now() / 1000);
const lines = [];
const add = (f, body, meta) => {
  fs.writeFileSync(path.join(gal, f), body);
  lines.push(JSON.stringify({ f, k: meta.k, o: meta.o || 'background', t: meta.t, hz: meta.hz, m: 'usb', d: meta.k, p: '', r: '', title: meta.title,
                              ...(meta.partial ? { partial: true } : {}), ...(meta.cq ? { cq: meta.cq } : {}) }));
};
// 1 · an old SSTV picture (no record)
add('sstv-old.png', png(320, 256, (x, y) => (x ^ y) & 255), { k: 'sstv', t: now - 5000, hz: 14230000, title: 'SSTV · Martin M1 · 320×256 (older)' });
// 2 · a WEFAX chart: 4 dB (amber), clean
{ const st = Array.from({ length: 200 }, (_, i) => pack(i >= 60 && i < 80 ? 1 : 5));
  add('wefax-amber.png', png(900, 200, (x, y) => ((x >> 4) + (y >> 3)) % 2 ? 240 : 30), { k: 'wefax', o: 'live', t: now - 4000, hz: 4610000, title: 'WEFAX · Northwood GYA · 900×200',
      cq: { v: 1, sm: 'wefax', a: 4.2, lo: 1, hi: 6, n: 100, t0: now - 4100, t1: now - 4000, ls: 0, st: b64(st), rows: 200, lg: 200 } }); }
// 3 · an SSTV picture: 17 dB (green) but 22 s lost on OUR side at line 160 — Stuart's case
{ const st = Array.from({ length: 256 }, (_, i) => pack(i >= 40 && i < 60 ? 2 : 18, i === 160));
  const tg = Array.from({ length: 58 }, (_, i) => pack(i >= 9 && i < 13 ? 2 : 18, i === 36));
  add('sstv-ours.png', png(320, 256, (x, y) => (x * 2 + y) & 255), { k: 'sstv', t: now - 3000, hz: 14230000, title: 'SSTV · Martin M2 · 320×256',
      cq: { v: 1, sm: 'sstv', a: 17.2, lo: 2, hi: 18.4, n: 116, t0: now - 3116, t1: now - 3000, ls: 22, lc: 22, gp: 3, st: b64(st), rows: 256, lg: 256, le: 256,
            tg: b64(tg), tgn: b64(tg.map((b) => b & 0x7f)), tgx: b64(tg.map((b) => b & 0x7f)), tgs: 2 } }); }
// 4 · a partial METEOR picture, green
add('lrpt-part.png', png(400, 240, (x, y) => (x + y) & 255), { k: 'lrpt', t: now - 2000, hz: 137900000, partial: true, title: 'METEOR LRPT · channel 1 visible · 400×240',
    cq: { v: 1, sm: 'lrpt', a: 13, lo: 5, hi: 16, n: 600, ls: 0, st: b64(Array.from({ length: 30 }, () => pack(13))), rows: 240 } });
// 5 · a NAVTEX message, green, text
add('navtex-ok.txt', 'NAVTEX · Station G · Met warning · #41\n\nZCZC GA41\nGALE WARNING\nNNNN\n', { k: 'navtex', o: 'both', t: now - 1000, hz: 518000, title: 'Station G · Met warning · #41',
    cq: { v: 1, sm: 'navtex', a: 21, lo: 15, hi: 25, n: 40, ls: 0 } });
fs.writeFileSync(path.join(gal, 'index.jsonl'), lines.join('\n') + '\n');
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Gallery SNR web test', locator: 'IO92nh', adminPass: 'gal-snr-admin',
  galleryMb: 100, radios: [{ serial: 'gal-snr', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));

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
  console.log('── the server: the records and the filters ──');
  const g = await fetch(`${H}/vibeserver/gallery.json?offset=0&limit=25`).then((r) => r.json());
  ok(g.qf === true && g.total === 5, `gallery.json says it knows the quality filters, and lists all 5 (${g.total})`);
  const sstv = g.items.find((it) => it.f === 'sstv-ours.png');
  ok(sstv?.cq?.ls === 22 && sstv?.cq?.sm === 'sstv', 'the record is served as written');
  const tot = async (q) => (await fetch(`${H}/vibeserver/gallery.json?offset=0&limit=25${q}`).then((r) => r.json())).total;
  ok(await tot('&clean=1') === 4, 'clean=1 (no loss on our side): 4 — the ⚠ one goes');
  ok(await tot('&q=good') === 3, 'q=good (green on its own scale): SSTV 17 · METEOR 13 · NAVTEX 21 = 3');
  ok(await tot('&q=moderate') === 1 && await tot('&q=poor') === 0, 'q=moderate: the amber chart (1); q=poor: none (the older item has no SNR — never poor)');
  ok(await tot('&complete=1') === 4, 'complete=1: the partial METEOR picture goes');
  const strip = Buffer.from(await (await fetch(`${H}/vibeserver/gallery/file/sstv-ours.png?strip=1&download=1`)).arrayBuffer());
  ok(strip.readUInt32BE(16) === 320 + 12 + 3 && strip.readUInt32BE(20) === 256, `?strip=1: the picture widened by the strip (${strip.readUInt32BE(16)}×${strip.readUInt32BE(20)})`);
  const plain = Buffer.from(await (await fetch(`${H}/vibeserver/gallery/file/sstv-ours.png`)).arrayBuffer());
  ok(plain.readUInt32BE(16) === 320, 'without it: the plain picture');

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
    await ev('window.__vibeOpenGalleryViewer()');
    ok(await until(`document.querySelectorAll('#galList .sres[role=button]').length === 5`, 10000), 'the gallery lists the 5 items');
    const rows = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#galList .sres[role=button]')].map(r => ({
      t: r.querySelector('.n')?.firstChild?.textContent || '', chip: r.querySelector('.capChip .snrChip')?.textContent || '',
      band: (r.querySelector('.capChip .snrChip')?.className || '').replace('snrChip', '').trim(), ours: !!r.querySelector('.capChip .capOurs'),
      fill: r.querySelector('.capChip .snrChip') ? getComputedStyle(r.querySelector('.capChip .snrChip')).backgroundColor : '',
      origin: r.querySelector('.n .tag')?.textContent || '', beside: (() => { const c = r.querySelector('.capChip'); let p = c && c.previousElementSibling;
        // ★ 12-04 (7560b4e68, Stuart) the item's distance sits once between them — a plain "82 km" chip or the DX badge
        if (p && (p.classList.contains('dxTag') || /^[0-9][0-9,.]* (km|mi)$/.test(p.textContent || ''))) p = p.previousElementSibling;
        return p && p.classList.contains('tag') ? p.textContent : ''; })() })))`));
    const by = (s) => rows.find((r) => r.t.includes(s)) || {};
    ok(by('Martin M2').chip === '17 dB' && by('Martin M2').band === 'green' && by('Martin M2').ours, `SSTV: 17 dB green chip + ⚠ (${JSON.stringify(by('Martin M2'))})`);
    ok(by('Martin M2').fill === 'rgb(61, 187, 95)', 'the chip is filled with THE SNR chip\'s green');
    ok(by('Northwood').chip === '4 dB' && by('Northwood').band === 'amber' && !by('Northwood').ours, 'WEFAX: 4 dB amber, no ⚠');
    ok(by('METEOR').chip === '13 dB' && by('METEOR').band === 'green', 'METEOR: 13 dB green (on its 4 dB scale)');
    ok(by('Station G').chip === '21 dB' && by('Station G').band === 'green', 'NAVTEX: 21 dB green');
    ok(by('Martin M2').beside === 'BACKGROUND' && by('Northwood').beside === 'LISTENER' && by('Station G').beside === 'BACKGROUND + LISTENER' && by('METEOR').beside === 'BACKGROUND',
       `the ORIGIN badge sits right beside each chip — BACKGROUND, LISTENER, and the "both" case (${rows.map(r => r.beside || '-').join(' · ')})`);
    ok(by('older').origin === 'BACKGROUND', 'an item with no record still shows its origin badge');
    ok(!by('older').chip && !by('older').ours, 'the older picture (no record): nothing — no fake value');
    ok(await ev(`!document.getElementById('galQf').hidden && document.querySelectorAll('#galQf .btn').length === 6`), 'the quality keys: COMPLETE ONLY, NO LOSS ON OUR SIDE + ALL · GOOD · MODERATE · POOR');
    ok(await ev(`!document.getElementById('galQHelp').hidden && /⚠/.test(document.getElementById('galQHelpText').textContent)`), 'WHAT THE COLOURS MEAN is there and explains the ⚠');
    const fitList = JSON.parse(await ev(`JSON.stringify({ doc: document.documentElement.scrollWidth, panelW: document.getElementById('galleryPanel').clientWidth, panelS: document.getElementById('galleryPanel').scrollWidth })`));
    ok(fitList.doc <= W && fitList.panelS <= fitList.panelW + 1, `no sideways scroll on the list (${JSON.stringify(fitList)})`);
    await sleep(600); await shot(`gallery-snr-list-${W}.png`);   // ★ after the panel's fade-in

    // ── open Stuart's case ──
    await ev(`[...document.querySelectorAll('#galList .sres[role=button]')].find(r => /Martin M2/.test(r.textContent)).click()`);
    ok(await until(`!document.getElementById('galCap').hidden && document.getElementById('galImg').complete && document.getElementById('galImg').naturalWidth > 0`, 8000), 'the picture opened with its verdict');
    ok(await ev(`document.getElementById('galCapWords').textContent`) === 'Signal 17 dB · 22 s of IQ lost on our side', 'the verdict: "Signal 17 dB · 22 s of IQ lost on our side"');
    ok(await ev(`!!document.querySelector('#galCapChip .capOurs')`), '…with the ⚠ beside the chip');
    ok(await ev(`document.querySelector('#galCapChip .galCapOrigin')?.textContent === 'BACKGROUND' && document.querySelector('#galCapChip .galCapOrigin').nextElementSibling?.classList.contains('capChip')`), 'the open item: its ORIGIN badge right beside the chip');
    await sleep(300);
    const geo = JSON.parse(await ev(`(() => { const s = document.getElementById('galCapStrip').getBoundingClientRect(), i = document.getElementById('galImg').getBoundingClientRect();
      const o = document.querySelector('#galCapStrip i.ours')?.getBoundingClientRect();
      return JSON.stringify({ st: s.top, sb: s.bottom, sl: s.left, sr: s.right, it: i.top, ib: i.bottom, il: i.left, ot: o ? o.top : null, oh: o ? o.height : null }); })()`));
    ok(Math.abs(geo.st - geo.it) <= 1 && Math.abs(geo.sb - geo.ib) <= 1, `the strip is exactly as tall as the picture (strip ${geo.st.toFixed(1)}–${geo.sb.toFixed(1)}, picture ${geo.it.toFixed(1)}–${geo.ib.toFixed(1)})`);
    ok(geo.sr <= geo.il, 'the strip is down the LEFT of the picture, never over it');
    const ih = geo.ib - geo.it;
    ok(geo.ot !== null && Math.abs((geo.ot - geo.it) - ih * 160 / 256) <= 1.5, `the striped run sits at line 160 of 256 (${(geo.ot - geo.it).toFixed(1)} px of ${ih.toFixed(1)})`);
    {   // a tap on the strip at line 50's height names it (the fade)
      // ★ whole pixels: chrome-headless-shell (43a0c3fe7) delivers the press at an integer clientY, so 50.5 lines down from a
      //   top at y.14 landed on line 50's last pixel — the line's middle, rounded, is the pixel the browser will use
      const x = Math.round((geo.sl + geo.sr) / 2), y = Math.round(geo.it + ih * 50.5 / 256);
      await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
      await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
      ok(await until(`/^Line 51 · 2 dB \\(red\\)/.test(document.getElementById('galCapAt').textContent)`, 2000),
         `a tap on the strip names the line: "${await ev(`document.getElementById('galCapAt').textContent`)}"`);
    }
    ok(await ev(`!document.getElementById('galDlStrip').hidden && /strip=1/.test(document.getElementById('galDlStrip').href)`), 'DOWNLOAD WITH STRIP is there (?strip=1)');
    await ev(`document.querySelector('#galCapMore summary').click()`);
    ok(await until(`document.getElementById('galCapMore').open && !document.getElementById('galCapGraph').hasAttribute('hidden')`, 2000), 'DETAILS opens, with the SNR-over-time graph');
    const det = await ev(`document.getElementById('galCapDetail').textContent`);
    ok(/Lines 256 of 256 \(100 %\)/.test(det) && /22\.0 s our capture queue overflowed/.test(det) && /3 holes in the IQ/.test(det), `the detail: lines, what we lost and where (${det.slice(0, 160)}…)`);
    ok(await ev(`document.querySelectorAll('#galCapGraph rect.lost').length === 1`), 'the graph shades the second we lost');
    ok(await ev(`document.querySelector('#galCapMore summary').tabIndex >= 0`), 'DETAILS is a keyboard / controller stop');
    const fitOpen = JSON.parse(await ev(`JSON.stringify({ doc: document.documentElement.scrollWidth, panelW: document.getElementById('galleryPanel').clientWidth, panelS: document.getElementById('galleryPanel').scrollWidth })`));
    ok(fitOpen.doc <= W && fitOpen.panelS <= fitOpen.panelW + 1, `no sideways scroll on the open picture (${JSON.stringify(fitOpen)})`);
    await shot(`gallery-snr-open-${W}.png`);

    // ── a text item: the line, no strip ──
    await ev(`document.getElementById('galBack').click()`);
    await until(`!document.getElementById('galList').hidden`, 3000);
    await ev(`[...document.querySelectorAll('#galList .sres[role=button]')].find(r => /Station G/.test(r.textContent)).click()`);
    ok(await until(`document.getElementById('galCapWords').textContent === 'Signal 21 dB · clean capture'`, 4000), 'NAVTEX: "Signal 21 dB · clean capture", no strip');
    ok(await ev(`document.querySelector('#galCapChip .galCapOrigin')?.textContent === 'BACKGROUND + LISTENER' && document.querySelector('#galCapChip .galCapOrigin').nextElementSibling?.classList.contains('capChip')`), 'the open NAVTEX item: BACKGROUND + LISTENER beside its chip (the "both" case)');
    ok(await ev(`document.getElementById('galCapStrip').hidden && document.getElementById('galDlStrip').hidden`), '…and no strip or strip download on text');
    // ── the older picture: nothing ──
    await ev(`document.getElementById('galBack').click()`);
    await until(`!document.getElementById('galList').hidden`, 3000);
    await ev(`[...document.querySelectorAll('#galList .sres[role=button]')].find(r => /older/.test(r.textContent)).click()`);
    ok(await until(`document.getElementById('galImg').naturalWidth > 0`, 4000) && await ev(`!document.getElementById('galCap').hidden && document.querySelector('#galCapChip .galCapOrigin')?.textContent === 'BACKGROUND' && !document.querySelector('#galCapChip .capChip') && document.getElementById('galCapWords').textContent === '' && document.getElementById('galCapMore').hidden && document.getElementById('galCapStrip').hidden && !document.getElementById('galImgWrap').classList.contains('strip')`),
       'an older picture: its BACKGROUND badge only — no chip, verdict, DETAILS, strip or gutter');
    await ev(`document.getElementById('galBack').click()`);
    await until(`!document.getElementById('galList').hidden`, 3000);
    // ── the filters drive the list (Stuart 11-28: words, each item's own per-mode band) ──
    const click = (id) => ev(`[...document.querySelectorAll('#galQf .btn')].find(b => b.dataset.qf === '${id}').click()`);
    const count = (n) => until(`document.querySelectorAll('#galList .sres[role=button]').length === ${n}`, 5000);
    await click('noloss');
    ok(await count(4) && !(await ev(`[...document.querySelectorAll('#galList .sres')].some(r => /Martin M2/.test(r.textContent))`)),
       'NO LOSS ON OUR SIDE: the ⚠ picture leaves the list (4)');
    await click('good');
    ok(await count(2), 'GOOD as well: METEOR 13 and NAVTEX 21 (green on their own scales) — 2');
    await click('complete');
    ok(await count(1) && !(await ev(`[...document.querySelectorAll('#galList .sres')].some(r => /METEOR/.test(r.textContent))`)),
       'COMPLETE ONLY as well: the partial METEOR picture goes (1)');
    ok(await ev(`[...document.querySelectorAll('#galQf .btn.on')].map(b => b.dataset.qf).sort().join(',')`) === 'complete,good,noloss', 'the three keys show ON');
    await shot(`gallery-snr-filters-${W}.png`);
    await click('moderate');
    ok(await count(1) && await ev(`[...document.querySelectorAll('#galList .sres')].some(r => /Northwood/.test(r.textContent))`), 'MODERATE: the amber WEFAX chart');
    await click('poor');
    ok(await count(0), 'POOR: none here (nothing red; an item with no SNR is never "poor")');
    await click(''); await click('complete'); await click('noloss');
    ok(await count(5), 'ALL, both switches off: all 5 again');
  }
  ok(errs.length === 0, `no page errors (${errs.slice(0, 2).join(' | ')})`);
} catch (e) { ok(false, `threw: ${e && e.stack || e}`); }
finally {
  try { ws?.close(); } catch {}
  edge.kill('SIGKILL'); srv.kill('SIGTERM'); rtl.kill('SIGKILL');
  clearTimeout(watchdog);
}
console.log(`   ${pass} passed, ${fail} failed · screenshots: ${SHOTS}`);
process.exit(fail ? 1 : 0);
