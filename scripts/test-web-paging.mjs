// test-web-paging.mjs — ★★★ b104 PAGE in the WEB CLIENT, through a real vibeserver and THIS tree's built page (web/dist, served
// through CDP interception in place of the binary's own — test-web-freedv.mjs's way, so a client change needs no server
// rebuild). A fake rtl_tcp replays test-paging's synthetic POCSAG 1200 clip ("VIBE PAGE TEST ALPHA" to 1234567, "0123456789"
// to 654321); the server's owner chose "Paging decoder: Everybody". The listener starts in USB. Pinned (Stuart 12-13):
//   • PAGE SETS THE VFO: the key sends NFM and the paging passband (paging.ts PAGING_PASSBAND) BEFORE the attach; the mode
//     readout says NFM; the pages decode (they cannot in USB — test-server-paging.mjs §5);
//   • ONE PAGE, ONE ROW: two pages are two .pgrRow rows, each its own header (time UTC · POCSAG 1200 · address · function)
//     over its body; the numeric page sits on its header's line (pgrNum); the rows are stacked, not run together; the box's
//     TEXT is the lines as sent, one page per line (copy / CLR read it); CLR empties it;
//   • closing PAGE puts USB and its width back.
// ★ Playwright's Chromium shell, never headless Edge (it blocks Stuart's own Edge). SILENT (--mute-audio).
//   VIBESERVER_BIN=…/vibeserver VIBE_PAGING_CLIP=…/clip.cu8 node scripts/test-web-paging.mjs   (exit 3 = not run)
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const BIN = process.env.VIBESERVER_BIN || '', CLIP = process.env.VIBE_PAGING_CLIP || '';
const PW_SHELL = path.join(os.homedir(), 'Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const BROWSER = process.env.CHROME || PW_SHELL;
const SHOTS = process.env.VIBE_SHOT_DIR || os.tmpdir();
const DIST = path.join(root, 'web/dist');
if (!BIN || !fs.existsSync(BIN) || !CLIP || !fs.existsSync(CLIP)) { console.log('   (not run — set VIBESERVER_BIN and VIBE_PAGING_CLIP)'); process.exit(3); }
if (!fs.existsSync(BROWSER)) { console.log('   (not run — no Chromium shell at ' + BROWSER + ')'); process.exit(3); }
if (!fs.existsSync(path.join(DIST, 'vibesdr.html'))) { console.log('   (not run — build the page first: node scripts/build-web.mjs)'); process.exit(3); }
const pagingSrc = fs.readFileSync(path.join(root, 'src/services/paging.ts'), 'utf8');
const PB = /export const PAGING_PASSBAND[^=]*=\s*\[\s*(-?\d+)\s*,\s*(-?\d+)\s*\]/.exec(pagingSrc);
const LO = Number(PB[1]), HI = Number(PB[2]);
const RATE = 288000, DIAL = 153350000, CENTRE = DIAL - 25000;

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webpg-'));
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Paging web test', locator: 'IO92nh', adminPass: 'wpg-admin',
  radios: [{ serial: 'wpg', label: 'Test radio', enabled: true, configured: true, blockedModes: 'paging+owner,paging+public' }] }));
const rtlPort = await freePort(), port = await freePort(), cdp = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE),
                                     '--hf', CLIP, '--hf-centre', String(CENTRE)], { stdio: 'ignore' });
await sleep(400);
const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const logPath = path.join(dir, 'server.log');
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE), '--freq', String(DIAL), '--mode', 'usb', '--users', '1'],
                  { env, stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webpg-br-'));
let br = null;
try {
  for (let i = 0; i < 150; i++) {
    if (await new Promise((r) => { const c = net.connect(port, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); })) break;
    await sleep(100);
  }
  const H = `http://127.0.0.1:${port}`;
  br = spawn(BROWSER, ['--headless=new', `--remote-debugging-port=${cdp}`, '--no-first-run', '--no-default-browser-check', '--mute-audio',
    '--disable-features=LocalNetworkAccessChecks,PrivateNetworkAccessRespectPreflightResults,BlockInsecurePrivateNetworkRequests',
    '--disable-audio-output', '--autoplay-policy=no-user-gesture-required', `--user-data-dir=${prof}`, '--window-size=1280,800', 'about:blank'], { stdio: 'ignore' });
  let page = null;
  for (let i = 0; i < 50 && !page; i++) { await sleep(200); page = await fetch(`http://127.0.0.1:${cdp}/json/list`).then((r) => r.json()).then((l) => l.find((t) => t.type === 'page')).catch(() => null); }
  const ws = new WebSocket(page.webSocketDebuggerUrl);
  let id = 0; const pend = new Map(); const errs = [];
  await new Promise((r) => { ws.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); ws.send(JSON.stringify({ id: i, method, params })); });
  ws.onmessage = (e) => {
    const m = JSON.parse(e.data);
    if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
    if (m.method === 'Runtime.exceptionThrown') errs.push(m.params.exceptionDetails?.exception?.description || 'exception');
    if (m.method === 'Fetch.requestPaused') {
      const u = new URL(m.params.request.url);
      const isPage = u.pathname === '/' || u.pathname === '/index.html';
      const file = isPage ? path.join(DIST, 'vibesdr.html') : path.join(DIST, u.pathname);
      if (u.origin !== H || !(isPage || u.pathname.startsWith('/vs/')) || !file.startsWith(DIST) || !fs.existsSync(file) || fs.statSync(file).isDirectory()) {
        send('Fetch.continueRequest', { requestId: m.params.requestId }); return;
      }
      const type = file.endsWith('.js') ? 'text/javascript' : file.endsWith('.css') ? 'text/css' : 'text/html; charset=utf-8';
      const headers = (m.params.responseHeaders || [])
        .filter((h) => !/^(content-encoding|content-length|content-type|etag|last-modified|cache-control|content-security-policy)$/i.test(h.name))
        .concat([{ name: 'Content-Type', value: type }, { name: 'Cache-Control', value: 'no-store' }]);
      send('Fetch.fulfillRequest', { requestId: m.params.requestId, responseCode: 200, responseHeaders: headers, body: fs.readFileSync(file).toString('base64') });
    }
  };
  const ev = async (x) => (await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const until = async (x, ms) => { for (let t = 0; t < ms; t += 250) { if (await ev(x)) return true; await sleep(250); } return !!(await ev(x)); };
  const shot = async (name) => { const r = await send('Page.captureScreenshot', { format: 'png' }); const p = path.join(SHOTS, name); fs.writeFileSync(p, Buffer.from(r.result.data, 'base64')); return p; };
  const trustedClick = async (sel) => {
    const r = JSON.parse(await ev(`JSON.stringify(document.querySelector(${JSON.stringify(sel)})?.getBoundingClientRect() || {x:0,y:0,width:0,height:0})`));
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  };
  await send('Page.enable'); await send('Runtime.enable');
  // ★ what the page SENDS, in order (tune / bandwidth / the decoder attach)
  await send('Page.addScriptToEvaluateOnNewDocument', { source: `(() => {
    window.__pg = [];
    const S = WebSocket.prototype.send;
    WebSocket.prototype.send = function (d) { try { if (typeof d === 'string' && /"(tune|bandwidth|audio_extension_attach|audio_extension_detach)"/.test(d)) window.__pg.push(JSON.parse(d)); } catch {} return S.call(this, d); };
  })();` });
  await send('Fetch.enable', { patterns: ['Document', 'Script', 'Stylesheet'].map((resourceType) => ({ urlPattern: '*', resourceType, requestStage: 'Response' })) });
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 800, deviceScaleFactor: 1, mobile: false });
  await send('Page.navigate', { url: `${H}/index.html?join` });
  await sleep(4000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()) && x.offsetParent); if (b) b.click(); return !!b; })()`);
  await until(`!!document.querySelector('#audioGate button')`, 15000);
  await trustedClick('#audioGate button');
  await sleep(2500);

  console.log('── PAGE from USB: the key sets NFM at the paging width ──');
  ok(await until(`!!document.querySelector('#decodersPanel [data-dec="paging"]')`, 8000), 'Everybody: the PAGE key is made');
  ok(/USB/.test(await ev(`document.getElementById('mMode')?.textContent || ''`)), `the listener starts in USB ("${await ev(`document.getElementById('mMode')?.textContent`)}")`);
  await ev(`window.__pg.length = 0; document.querySelector('#decodersPanel [data-dec="paging"]').click(); 1`);
  ok(await until(`window.__pg.some(m => m.type === 'audio_extension_attach' && m.extension_name === 'paging')`, 4000), 'PAGE attaches');
  const sent = JSON.parse(await ev(`JSON.stringify(window.__pg)`));
  const iAtt = sent.findIndex((m) => m.type === 'audio_extension_attach');
  const iMode = sent.findIndex((m) => m.type === 'tune' && m.mode === 'nfm');
  const iBw = sent.findIndex((m) => m.type === 'bandwidth' && m.bandwidthLow === LO && m.bandwidthHigh === HI);
  ok(iMode >= 0 && iMode < iAtt, `NFM sent BEFORE the attach (${sent.map((m) => m.type + (m.mode ? ':' + m.mode : '')).join(' ')})`);
  ok(iBw >= 0 && iBw < iAtt, `the paging passband ${LO}…${HI} Hz sent before the attach`);
  ok(await until(`/NFM/.test(document.getElementById('mMode')?.textContent || '')`, 3000), 'the mode readout says NFM');

  console.log('── one page, one row ──');
  const rows = `[...document.querySelectorAll('#decText .pgrRow')]`;
  ok(await until(`${rows}.some(r => /VIBE PAGE TEST ALPHA/.test(r.textContent)) && ${rows}.some(r => /0123456789/.test(r.textContent))`, 40000),
     `both pages arrived (${await ev(`${rows}.length`)} rows)`);
  const r = JSON.parse(await ev(`JSON.stringify((() => {
    const rs = ${rows};
    const a = rs.find(r => /VIBE PAGE TEST ALPHA/.test(r.textContent)), n = rs.find(r => /0123456789/.test(r.textContent));
    const box = (e) => { const b = e.getBoundingClientRect(); return { top: b.top, bottom: b.bottom, left: b.left }; };
    const vis = (e) => [...e.childNodes].filter(x => !(x.nodeType === 1 && x.hidden)).map(x => x.textContent).join('');
    return {
      n: rs.length, sameParent: a.parentElement === n.parentElement,
      aHead: vis(a.querySelector('.pgrHd')), aT: a.querySelector('.pgrHd').dataset.t, aBody: a.querySelector('.pgrBd').textContent,
      aHd: box(a.querySelector('.pgrHd')), aBd: box(a.querySelector('.pgrBd')), aRow: box(a), nRow: box(n),
      nHead: vis(n.querySelector('.pgrHd')), nNum: n.classList.contains('pgrNum'), aNum: a.classList.contains('pgrNum'),
      nHd: box(n.querySelector('.pgrHd')), nBd: box(n.querySelector('.pgrBd')),
      aIndent: parseFloat(getComputedStyle(a.querySelector('.pgrBd')).paddingLeft), aText: a.textContent, before: getComputedStyle(a.querySelector('.pgrHd'), '::before').content,
      border: getComputedStyle(a).borderBottomStyle,
      text: document.getElementById('decText').textContent,
    };
  })())`));
  if (process.env.PG_DEBUG) console.log(JSON.stringify(r));
  ok(r.aHead === 'POCSAG 1200 · 1234567 · F3' && /^\d\d:\d\d:\d\dZ$/.test(r.aT) && r.before.includes(r.aT),
     `page 1's own header: "${r.aT} · ${r.aHead}" (time UTC · protocol · address · function)`);
  ok(r.nHead === 'POCSAG 1200 · 0654321 · F0', `page 2's own header: "${r.nHead}"`);
  ok(r.aBody === 'VIBE PAGE TEST ALPHA' && r.aBd.top >= r.aHd.bottom - 1 && r.aIndent > 0, 'page 1: its body on its own line under the header, indented');
  ok(r.nNum && !r.aNum && Math.abs(r.nBd.top - r.nHd.top) < 4 && r.nHd.bottom - r.nHd.top < 30, 'page 2 (numeric): compact, on the header\u2019s line');
  ok(r.aRow.bottom <= r.nRow.top + 1 || r.nRow.bottom <= r.aRow.top + 1, 'two distinct rows, one above the other (not run together)');
  ok(r.border === 'solid', 'rows divided');
  ok(r.aText === '[POCSAG 1200 · 1234567 · F3] VIBE PAGE TEST ALPHA\n', `the row's text is the line as sent (${JSON.stringify(r.aText)})`);
  ok(r.text.split('\n').filter(Boolean).every((l) => /^\[POCSAG 1200 · \d{7} · F\d\] /.test(l)), 'the box\u2019s text: one page per line, nothing mixed');
  const s1 = await shot('paging-rows-desktop.png');
  await ev(`document.getElementById('decClr').click()`);
  ok(await until(`${rows}.length === 0 && document.getElementById('decText').textContent === ''`, 1500), 'CLR empties the rows');
  ok(await until(`${rows}.length >= 1`, 20000), '…and the next page is a row again');

  console.log('── closing PAGE puts USB back ──');
  await ev(`window.__pg.length = 0; document.querySelector('#decodersPanel [data-dec="paging"]').click(); 1`);
  ok(await until(`window.__pg.some(m => m.type === 'tune' && m.mode === 'usb')`, 3000), 'USB sent on close');
  ok(await until(`window.__pg.some(m => m.type === 'bandwidth' && m.bandwidthLow === 50 && m.bandwidthHigh === 2700)`, 3000), '…with its 50–2700 Hz width');
  ok(await until(`/USB/.test(document.getElementById('mMode')?.textContent || '')`, 3000), 'the readout says USB');

  console.log('── phone width, 390 px ──');
  await ev(`document.querySelector('#decodersPanel [data-dec="paging"]').click(); 1`);
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await until(`${rows}.length >= 2`, 25000);
  const fit = JSON.parse(await ev(`JSON.stringify({ doc: document.documentElement.scrollWidth })`));
  ok(fit.doc <= 391, `nothing scrolls sideways (page ${fit.doc})`);
  const s2 = await shot('paging-rows-phone.png');
  ok(errs.length === 0, `no exception on the page${errs.length ? ': ' + errs.slice(0, 2).join(' | ') : ''}`);
  console.log(`   screenshots: ${s1}  ${s2}`);
} finally {
  try { br?.kill('SIGTERM'); } catch {}
  srv.kill('SIGTERM'); rtl.kill('SIGTERM');
  await sleep(500);
  for (const d of [dir, prof]) { try { fs.rmSync(d, { recursive: true, force: true }); } catch {} }
}
console.log(`\n${fail ? '✗' : '✓'} test-web-paging: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
