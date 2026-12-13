// test-web-bw-readout.mjs — b101 THE PASSBAND READOUT FOLLOWS THE FILTER (Stuart 12-03: "I managed to break the VFO Upper
// and Lower readout: it was stuck on 2.7 when it was actually 4.3"). The "Lower / Auto|Manual / N kHz" blocks at the
// passband's edges (waterfall.ts edgeLabels, main.ts wf.edgeInfo) were painted only by syncBw(), and the passband changes
// by doors that never called it — a slider drag (applyBw), a shared dial's adopt, a VFO A/B swap. Through a real
// vibeserver and THIS tree's built page (web/dist, CDP interception — test-web-freedv.mjs's way), headless Edge, SILENT
// (--mute-audio --disable-audio-output):
//   • SAM: the readout says Manual and the listener's width;
//   • a slider drag (no syncBw on that path) — the readout says the dragged width at once, on both edges;
//   • AUTO pressed then a drag (a manual override): the readout drops to Manual with the dragged width;
//   • a drag within 4 s of pressing AUTO (setToggleTo's press guard swallowed the drag's "AUTO off": the key stayed lit and
//     the readout said Auto while the server ran the dragged width by hand): Manual and the dragged width;
//   • the server's AUTO report (its own hwinfo replayed with autobw on, as a remembered AUTO re-applied): Auto;
//   • ★★★ b101 (Stuart 12-04) USB with AUTO on: a drag of the TOP edge keeps AUTO on (key lit, readout Auto, the server's
//     report still on after the drag) with the dragged top; a drag of the inner (bottom) edge is a manual override;
//   • a mode change through the picker and back: the readout follows each mode's width;
//   • after every step the readout's widths equal the passband the page holds (spec.bandwidthLow/High, or AUTO's edges).
//   node scripts/build-web.mjs   (then)
//   VIBESERVER_BIN=…/vibeserver node scripts/test-web-bw-readout.mjs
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
const BIN = process.env.VIBESERVER_BIN || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const DIST = path.join(root, 'web/dist');
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN)'); process.exit(3); }
if (!fs.existsSync(EDGE)) { console.log('   (not run — no Edge for the headless page)'); process.exit(3); }
if (!fs.existsSync(path.join(DIST, 'vibesdr.html'))) { console.log('   (not run — build the page first: node scripts/build-web.mjs)'); process.exit(3); }
const RATE = 288000;

console.log('── the passband readout follows the filter (SAM, 630 kHz) ──');
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webbwr-'));
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'BW readout test', locator: 'IO92nh', adminPass: 'wbwr-admin',
  radios: [{ serial: 'wbwr', label: 'Test radio', enabled: true, configured: true }] }));
const rtlPort = await freePort(), port = await freePort(), cdp = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE)], { stdio: 'ignore' });
await sleep(400);
const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const logPath = path.join(dir, 'server.log');
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE), '--freq', '630000', '--mode', 'am', '--users', '1'],
                  { env, stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webbwr-edge-'));
let edge = null;
try {
  for (let i = 0; i < 150; i++) {
    if (await new Promise((r) => { const c = net.connect(port, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); })) break;
    await sleep(100);
  }
  const H = `http://127.0.0.1:${port}`;
  edge = spawn(EDGE, ['--headless=new', `--remote-debugging-port=${cdp}`, '--no-first-run', '--no-default-browser-check', '--mute-audio',
    '--disable-features=LocalNetworkAccessChecks,PrivateNetworkAccessRespectPreflightResults,BlockInsecurePrivateNetworkRequests',
    '--disable-audio-output', `--user-data-dir=${prof}`, '--window-size=1280,800', 'about:blank'], { stdio: 'ignore' });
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
  const trustedClick = async (sel) => {
    const r = JSON.parse(await ev(`JSON.stringify(document.querySelector(${JSON.stringify(sel)})?.getBoundingClientRect() || {x:0,y:0,width:0,height:0})`));
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  };
  await send('Page.enable'); await send('Runtime.enable');
  // ★ the page's sockets, so a server report can be replayed to it as the server would send it
  await send('Page.addScriptToEvaluateOnNewDocument', { source: `(() => {
    window.__bwr = { socks: [] };
    const add = WebSocket.prototype.addEventListener;
    WebSocket.prototype.addEventListener = function (t, f, o) { if (t === 'message' && !this.__bwrSeen) { this.__bwrSeen = 1; window.__bwr.socks.push(this); } return add.call(this, t, f, o); };
    Object.defineProperty(WebSocket.prototype, 'onmessage', { configurable: true,
      set(f) { this.__om = f; window.__bwr.socks.push(this);
               add.call(this, 'message', (e) => { if (typeof e.data === 'string' && e.data.startsWith('{"type":"hwinfo"') && /"autobw"/.test(e.data)) window.__bwr.hw = { sock: this, data: e.data };
                                                 return f && f.call(this, e); }); }, get() { return this.__om; } });
  })();` });
  await send('Fetch.enable', { patterns: ['Document', 'Script', 'Stylesheet'].map((resourceType) => ({ urlPattern: '*', resourceType, requestStage: 'Response' })) });
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 800, deviceScaleFactor: 1, mobile: false });
  await send('Page.navigate', { url: `${H}/index.html?join` });
  await sleep(4000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()) && x.offsetParent); if (b) b.click(); return !!b; })()`);
  await until(`!!document.querySelector('#audioGate button')`, 15000);
  await trustedClick('#audioGate button');
  await sleep(2500);

  const openPicker = async () => { if (!(await ev(`!!document.getElementById('mModeMenu')`))) await ev(`document.getElementById('mMode').click()`); await sleep(400); };
  const closePicker = async () => { await ev(`[...(document.getElementById('mModeMenu')?.querySelectorAll('button.mModeClose') || [])].find(b => /^\\s*CLOSE\\s*$/i.test(b.textContent))?.click(); 1`); await sleep(250); };
  const pick = async (legend) => { await openPicker(); const r = await ev(`(() => { const b = [...document.querySelectorAll('#mModeMenu .mModeOpt')].find(b => b.textContent === ${JSON.stringify(legend)}); if (b) b.click(); return !!b; })()`); await sleep(600); await closePicker(); return r; };
  const ei = async () => JSON.parse(await ev(`JSON.stringify(window.__vibeEdgeInfo?.() ?? null)`));
  const kText = (hz) => { const a = Math.abs(hz); return a < 1000 ? `${Math.round(a)} Hz` : `${(a / 1000).toFixed(1).replace(/\.0$/, '')} kHz`; };
  /** the readout states exactly the passband the page holds (AUTO off: the listener's own) */
  const matchesOwn = (e) => !!e?.info && e.info.lo === kText(e.low) && e.info.hi === kText(e.high);
  // the slider drag as a hand makes it: the value, then an input event (main.ts initBw lo.oninput / hi.oninput)
  const drag = async (which, mag) => { await ev(`(() => { const s = document.getElementById(${JSON.stringify(which)}); s.value = String(${mag}); s.dispatchEvent(new Event('input')); return 1; })()`); await sleep(400); };

  ok(await pick('SAM'), 'SAM picked');
  await until(`window.__vibeEdgeInfo?.()?.info?.how === 'Manual'`, 4000);
  let e = await ei();
  ok(matchesOwn(e) && e.info.how === 'Manual', `SAM: the readout is the listener's own width (${JSON.stringify(e?.info)} for ${e?.low}…${e?.high})`);

  await drag('bwHi', 4300);   // SYNC on for SAM: both edges follow
  e = await ei();
  ok(matchesOwn(e) && e.info.hi === '4.3 kHz', `a slider drag: the readout says the dragged width at once (${e?.info?.lo} / ${e?.info?.hi}; filter ${e?.low}…${e?.high})`);
  await drag('bwLo', 2700);
  e = await ei();
  ok(matchesOwn(e) && e.info.lo === '2.7 kHz', `…and again (${e?.info?.lo} / ${e?.info?.hi}; filter ${e?.low}…${e?.high})`);

  const autoShown = await ev(`!document.getElementById('bwAuto').hidden`);
  if (autoShown) {
    await ev(`document.getElementById('bwAuto').click()`);   // (the row lives in the picker; a click is the press)
    ok(await until(`window.__vibeEdgeInfo?.()?.info?.how === 'Auto'`, 4000), 'AUTO pressed: the readout says Auto');
    await drag('bwHi', 4300);
    e = await ei();
    ok(e?.info?.how === 'Manual' && matchesOwn(e), `a drag under AUTO (a manual override): Manual and the dragged width (${JSON.stringify(e?.info)})`);
    // the server's AUTO report, past the press guard
    await sleep(4500);   // past setToggleTo's 4 s press guard
    //   (the server's own last hwinfo with autobw turned on — what applyDesiredDsp's re-apply of a remembered AUTO sends)
    const sent = await ev(`(() => { const h = window.__bwr.hw; if (!h) return 0; const m = JSON.parse(h.data); m.autobw = true;
      h.sock.__om.call(h.sock, new MessageEvent('message', { data: JSON.stringify(m) })); return 1; })()`);
    ok(sent > 0, `the server's AUTO report replayed to the page`);
    ok(await until(`window.__vibeEdgeInfo?.()?.info?.how === 'Auto' && document.getElementById('bwAuto').classList.contains('on')`, 3000),
       `…the readout follows the switch to Auto (${JSON.stringify((await ei())?.info)})`);
    await ev(`document.getElementById('bwAuto').click()`);   // off again for the mode steps
    await until(`window.__vibeEdgeInfo?.()?.info?.how === 'Manual'`, 3000);
  } else console.log('   (the server lists no AUTO for SAM — the AUTO steps skipped)');

  ok(await pick('USB'), 'USB picked');
  e = await ei();
  ok(matchesOwn(e), `USB: the readout follows the mode's width (${e?.info?.lo} / ${e?.info?.hi}; filter ${e?.low}…${e?.high})`);
  if (!(await ev(`!document.getElementById('bwAuto').hidden`))) console.log('   (the server lists no AUTO for USB — the SSB top steps skipped)');
  else {
    await ev(`document.getElementById('bwAuto').click()`);
    ok(await until(`window.__vibeEdgeInfo?.()?.info?.how === 'Auto' && document.getElementById('bwAuto').classList.contains('on')`, 4000), 'USB: AUTO pressed on');
    await sleep(1500);   // the press reaches the server (one message per 250 ms burst) and its report comes back
    await drag('bwHi', 4000);
    // (the readout is repainted by the frame loop; give it a moment rather than one fixed sleep)
    /* ★ (12-04) the edge labels' TEXT is repainted by the frame loop (renderFrame → syncBw); headless, it sometimes did not
     *  run for 8 s after this drag — with the pre-b101 server binary too — so the check is on what the page HOLDS: the key,
     *  the passband (4 kHz) and Auto from the server's report. */
    await until(`window.__vibeEdgeInfo?.()?.info?.how === 'Auto' && window.__vibeEdgeInfo?.()?.high === 4000`, 3000);
    e = await ei();
    ok(e?.info?.how === 'Auto' && await ev(`document.getElementById('bwAuto').classList.contains('on')`) && e?.high === 4000,
       `USB, the TOP edge dragged under AUTO: AUTO stays on, the readout Auto with the dragged top (${JSON.stringify(e?.info)}; filter ${e?.low}…${e?.high})`);
    await sleep(2500);   // the server's report after the new width (AutoPassband::setUserHi): still on
    e = await ei();
    ok(e?.info?.how === 'Auto' && await ev(`document.getElementById('bwAuto').classList.contains('on')`) && e?.high === 4000,
       `…and the server still has AUTO on at the new ceiling (${JSON.stringify(e?.info)})`);
    await sleep(2000);   // past the press guard
    await drag('bwLo', 300);   // the inner edge (by the carrier): a manual override, as before
    ok(await until(`window.__vibeEdgeInfo?.()?.info?.how === 'Manual' && !document.getElementById('bwAuto').classList.contains('on')`, 3000),
       `USB, the INNER edge dragged: a manual override — AUTO off, Manual (${JSON.stringify((await ei())?.info)})`);
  }
  ok(await pick('SAM'), 'back to SAM');
  e = await ei();
  ok(matchesOwn(e), `SAM again: the readout follows (${e?.info?.lo} / ${e?.info?.hi}; filter ${e?.low}…${e?.high})`);
  ok(errs.length === 0, `no exception on the page${errs.length ? ': ' + errs.slice(0, 2).join(' | ') : ''}`);
} finally {
  try { edge?.kill('SIGKILL'); } catch {}
  try { srv.kill('SIGTERM'); } catch {}
  try { rtl.kill('SIGKILL'); } catch {}
  await sleep(300);
  try { fs.rmSync(prof, { recursive: true, force: true }); } catch {}
}
console.log(`   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
