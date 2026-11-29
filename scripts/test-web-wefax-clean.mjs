// test-web-wefax-clean.mjs — ★★ b100 WEFAX CLEAN in the gallery (Stuart 11-29: "in the gallery/live view for wefax a clean
// button" · "we could treat it like we do the map outline"). Against the REAL server (vibe_wefax_clean.h) and headless Edge
// (--mute-audio): ?clean=1 on a WEFAX chart = a different grey PNG of the same size, the saved chart untouched, its download
// name says "clean"; any other picture is served plain; the CLEAN key only on a WEFAX chart, OFF by default; ON swaps the
// picture and DOWNLOAD for the clean copy; remembered after a reload; OFF goes back.
//   VIBESERVER_BIN=…/vibeserver node scripts/test-web-wefax-clean.mjs   (exit 3 = not run)
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const BIN = process.env.VIBESERVER_BIN || '';
const EDGE = '/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge';
const SHOTS = process.env.WEFAX_SHOTS || os.tmpdir();
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN to a vibeserver built from this tree)'); process.exit(3); }
if (!fs.existsSync(EDGE)) { console.log('   (not run — no Edge for the headless page)'); process.exit(3); }

// ── a PNG (RGB, filter None) and a synthetic outline ──
const crcT = new Int32Array(256).map((_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c; });
const crc = (b) => { let c = -1; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };
const chunk = (t, d) => { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); };
function png(w, h, px) {
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) { raw[y * (w * 3 + 1)] = 0; px.copy(raw, y * (w * 3 + 1) + 1, y * w * 3, (y + 1) * w * 3); }
  const ih = Buffer.alloc(13); ih.writeUInt32BE(w, 0); ih.writeUInt32BE(h, 4); ih[8] = 8; ih[9] = 2;
  return Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), chunk('IHDR', ih), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}
// a synthetic chart: grey haze, a line, a lettering-sized block, lone specks (grey PNG written as RGB, like the other test)
const W = 600, Hs = 300;
const px = Buffer.alloc(W * Hs * 3);
let seed = 3; const rnd = (lo, hi) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return lo + (seed % (hi - lo + 1)); };
for (let y = 0; y < Hs; y++) for (let x = 0; x < W; x++) {
  let v = rnd(205, 250);
  if (y === 100 && x > 20 && x < 580) v = 20;
  if (y >= 150 && y < 162 && x >= 40 && x < 48) v = 10;
  if ((y === 200 && x === 300) || (y === 220 && x === 400)) v = 30;
  px.fill(v, (y * W + x) * 3, (y * W + x) * 3 + 3);
}
const fax = png(W, Hs, px), other = png(W, Hs, px);
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-wefaxclean-'));
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'WEFAX clean test', adminPass: 'wc-admin',
  radios: [{ serial: 'wct', label: 'Test radio', enabled: true, configured: true, users: 4, rate: 2048000 }] }));
const gdir = path.join(dir, 'data', 'gallery');
fs.mkdirSync(gdir);
const t0 = Math.floor(Date.now() / 1000) - 3600;
const A = { f: '20261129-160313-wefax-4608k1-aa01.png', k: 'wefax', t: t0, o: 'live', hz: 4608100, m: 'usb', d: 'wefax', p: '', r: 'Test radio', title: 'WEFAX · Northwood GYA 4610.0 kHz · 600×300' };
const B = { f: '20261129-150000-sstv-14230k0-aa02.png', k: 'sstv', t: t0 - 60, o: 'live', hz: 14230000, m: 'usb', d: 'sstv', p: '', r: 'Test radio', title: 'SSTV · Martin 1 · 600×300' };
fs.writeFileSync(path.join(gdir, A.f), fax);
fs.writeFileSync(path.join(gdir, B.f), other);
fs.writeFileSync(path.join(gdir, 'index.jsonl'), [B, A].map((x) => JSON.stringify(x)).join('\n') + '\n');

const rtlPort = await freePort(), port = await freePort(), cdp = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' });
await sleep(300);
const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const logPath = path.join(dir, 'server.log');
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2048000', '--users', '4'],
                  { env, stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-wefaxclean-edge-'));
let edge = null;
const deadline = setTimeout(() => { console.log('   FAIL deadline (120 s)'); try { edge?.kill('SIGKILL'); srv.kill('SIGKILL'); rtl.kill('SIGKILL'); } catch {} process.exit(1); }, 120000);
try {
  for (let i = 0; i < 100; i++) {
    if (await new Promise((r) => { const c = net.connect(port, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); })) break;
    await sleep(100);
  }
  const H = `http://127.0.0.1:${port}`;
  console.log('── the server: a clean copy on request, the chart untouched ──');
  const plain = Buffer.from(await (await fetch(`${H}/vibeserver/gallery/file/${A.f}`)).arrayBuffer());
  ok(plain.equals(fax), 'the chart itself is served as saved, byte for byte');
  const rc = await fetch(`${H}/vibeserver/gallery/file/${A.f}?download=1&clean=1`);
  const cl = Buffer.from(await rc.arrayBuffer());
  ok(rc.ok && cl.subarray(1, 4).toString() === 'PNG' && !cl.equals(fax) && cl.readUInt32BE(16) === W && cl.readUInt32BE(20) === Hs && cl[25] === 0,
     `?clean=1: a different grey PNG of the same size (${cl.length} bytes)`);
  ok(/clean\.png/.test(rc.headers.get('content-disposition') || ''), `its download name says clean (${rc.headers.get('content-disposition')})`);
  ok(fs.readFileSync(path.join(gdir, A.f)).equals(fax), 'the saved chart on disk is unchanged');
  const rb = Buffer.from(await (await fetch(`${H}/vibeserver/gallery/file/${B.f}?clean=1`)).arrayBuffer());
  ok(rb.equals(other), 'a picture that is not a WEFAX chart is served plain with ?clean=1');

  console.log('── the web page: the switch, OFF by default ──');
  edge = spawn(EDGE, ['--headless=new', `--remote-debugging-port=${cdp}`, '--no-first-run', '--no-default-browser-check', '--mute-audio',
    '--disable-audio-output', `--user-data-dir=${prof}`, '--window-size=1100,800', 'about:blank'], { stdio: 'ignore' });
  let page = null;
  for (let i = 0; i < 50 && !page; i++) { await sleep(200); page = await fetch(`http://127.0.0.1:${cdp}/json/list`).then((x) => x.json()).then((l) => l.find((t) => t.type === 'page')).catch(() => null); }
  const ws = new WebSocket(page.webSocketDebuggerUrl);
  let id = 0; const pend = new Map(); const errs = [];
  ws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
                          if (m.method === 'Runtime.exceptionThrown') errs.push(m.params.exceptionDetails?.exception?.description || 'exception'); };
  await new Promise((res) => { ws.onopen = res; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); ws.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => (await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(SHOTS, `wefax-clean-${name}.png`); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
  const until = async (x, ms = 6000) => { for (let t = 0; t < ms; t += 150) { if (await ev(x)) return true; await sleep(150); } return false; };
  const openGallery = async () => {
    await send('Page.navigate', { url: `${H}/index.html?join` });
    await sleep(4000);
    await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()) && x.offsetParent); if (b) b.click(); return !!b; })()`);
    for (let i = 0; i < 40 && !(await ev(`!!document.getElementById('galleryBtn').onclick`)); i++) await sleep(250);
    await ev(`(() => { for (const id of ['splash', 'audioGate']) { const s = document.getElementById(id); if (s) s.style.display = 'none'; } return true; })()`);
    await ev(`document.getElementById('galleryBtn').click(); true`);
    await until(`document.querySelectorAll('#galList .sres[role=button]').length >= 3`);
  };
  const openRow = async (re) => { await ev(`[...document.querySelectorAll('#galList .sres[role=button]')].find(r => ${re}.test(r.textContent)).click(); true`); };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 1100, height: 800, deviceScaleFactor: 1, mobile: false });
  await openGallery();
  await openRow('/SSTV/');
  ok(await until(`!document.getElementById('galImg').hidden`), 'B (SSTV) opens');
  ok(await ev(`document.getElementById('galClean').hidden`), 'no CLEAN key on a picture that is not a WEFAX chart');
  await ev(`document.getElementById('galBack').click(); true`);
  await until(`document.querySelectorAll('#galList .sres[role=button]').length >= 2`);
  await openRow('/Northwood/');
  ok(await until(`!document.getElementById('galClean').hidden`), 'A (WEFAX): the CLEAN key appears');
  const off = JSON.parse(await ev(`JSON.stringify({ t: document.getElementById('galClean').textContent, p: document.getElementById('galClean').getAttribute('aria-pressed'), src: document.getElementById('galImg').getAttribute('src'), dl: document.getElementById('galDl').getAttribute('href') })`));
  ok(off.t === 'CLEAN: OFF' && off.p === 'false' && !/clean=1/.test(off.src) && !/clean=1/.test(off.dl), `OFF by default: the chart as received, DOWNLOAD plain (${off.t})`);
  await ev(`document.getElementById('galClean').click(); true`);
  const on = JSON.parse(await ev(`JSON.stringify({ t: document.getElementById('galClean').textContent, src: document.getElementById('galImg').getAttribute('src'), dl: document.getElementById('galDl').getAttribute('href') })`));
  ok(on.t === 'CLEAN: ON' && /clean=1/.test(on.src) && /download=1&clean=1/.test(on.dl), `ON: the picture and DOWNLOAD are the clean copy (${on.src})`);
  ok(await until(`(() => { const i = document.getElementById('galImg'); return i.complete && i.naturalWidth === ${W}; })()`), 'the clean picture loads, full size');
  await shot('on');
  console.log('── remembered ──');
  await openGallery();
  await openRow('/Northwood/');
  ok(await until(`document.getElementById('galClean').textContent === 'CLEAN: ON' && /clean=1/.test(document.getElementById('galImg').getAttribute('src'))`), 'after a reload CLEAN is still ON (this browser)');
  await ev(`document.getElementById('galClean').click(); true`);
  ok(await ev(`document.getElementById('galClean').textContent === 'CLEAN: OFF' && !/clean=1/.test(document.getElementById('galImg').getAttribute('src'))`), 'OFF again: the chart as received');
  ok(await ev(`document.getElementById('decClean') && document.getElementById('decClean').style.display === 'none'`), 'the live CLEAN key is not offered with no WEFAX decoder open');
  ok(errs.length === 0, `no exception in the page${errs.length ? ': ' + errs[0] : ''}`);
} catch (e) {
  fail++; console.log(`   FAIL threw: ${e && e.stack || e}`);
} finally {
  clearTimeout(deadline);
  try { edge && edge.kill(); } catch {} try { srv.kill('SIGTERM'); } catch {} try { rtl.kill('SIGTERM'); } catch {}
  await sleep(600);
  try { fs.rmSync(prof, { recursive: true, force: true }); } catch {}
  try { fs.rmSync(dir, { recursive: true, force: true }); } catch {}
}
console.log(`\n${pass} passed, ${fail} failed · screenshots: ${SHOTS}/wefax-clean-*.png`);
process.exit(fail ? 1 : 0);
