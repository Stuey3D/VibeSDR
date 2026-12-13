// test-web-busy-page-liveness.mjs — ★★★ A BUSY PAGE KEEPS ITS SESSION; A CLOSED ONE DOES NOT (docs/v12/WS-LIVENESS.md, 2026-11-30).
//   Stuart's RX888 box: his Safari page, in use, was released three times in four minutes for "no application message …
//   for 30 s" while an idle headless Edge beside it never dropped. The REAL server (fake rtl_tcp) and the BUILT page in
//   headless Edge (--mute-audio: silent).
//   1. RECONNECT: the page's spectrum socket is closed under it; when it comes back its 5 s ping must come back too (the
//      keep-alive clock used to stop for good on the first reconnect — keepAlive.ts `ticking`).
//   2. BUSY: no JavaScript frame leaves the page for BLOCK_S (default 40) s — the main thread is held in a busy loop and
//      every Worker's WebSocket.send is muted (in Safari a Worker's socket is bridged through the main thread, so a stall
//      silences both; Chromium's Worker sockets are independent, so the mute models Safari). The browser's network stack
//      still answers the server's pings. The session must NOT be released, no socket reopens, the page is drawing after.
//   3. CONTROL: the same block with lv=1 stripped from the page's socket URLs (the pre-fix contract) — the server MUST
//      release it, or this test proves nothing.
//   4. CLOSED: the tab is closed — the server must see both sockets go within a few seconds.
//     VIBESERVER_BIN=…/vibeserver [BLOCK_S=40] node scripts/test-web-busy-page-liveness.mjs
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!BIN || !fs.existsSync(BIN) || !fs.existsSync(EDGE)) { console.log('   not run — VIBESERVER_BIN and Edge needed'); process.exit(3); }
const BLOCK_S = Number(process.env.BLOCK_S || 40);
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

// ★ before the page's own scripts: a record of every socket (kind, url, pings sent), every Worker, and a prelude in every
//   JS Blob (the page's Workers are Blob workers) that mutes that Worker's WebSocket.send on {__mute:true}.
const HARNESS = (stripLv) => `(() => {
  const S = window.__lv = { socks: [], workers: [], pings: 0 };
  const WS0 = window.WebSocket;
  window.WebSocket = new Proxy(WS0, { construct(t, args) {
    let u = String(args[0]); ${stripLv ? "u = u.replace(/&lv=1/g, '');" : ''}
    args = [u].concat(args.slice(1));
    const w = Reflect.construct(t, args);
    S.socks.push({ kind: u.replace(/\\?.*$/, '').replace(/^.*\\/ws\\//, ''), url: u, ws: w, pings: 0 });
    return w;
  } });
  const send0 = WS0.prototype.send;
  WS0.prototype.send = function (d) {
    if (typeof d === 'string' && d.indexOf('"type":"ping"') >= 0) { const r = S.socks.find((x) => x.ws === this); if (r) r.pings++; }
    return send0.call(this, d);
  };
  // ★ guarded: the same Blob route builds the AudioWorklet module, which has no self and no WebSocket
  const PRE = 'if(typeof self!=="undefined"&&typeof WebSocket!=="undefined"&&typeof self.addEventListener==="function"){self.__mute=false;(function(){var s=WebSocket.prototype.send;WebSocket.prototype.send=function(d){if(self.__mute)return;return s.call(this,d);};'
            + 'self.addEventListener("message",function(e){if(e.data&&e.data.__mute!==undefined){self.__mute=!!e.data.__mute;e.stopImmediatePropagation();}});})();}\\n';
  window.Blob = new Proxy(window.Blob, { construct(t, args) {
    const opt = args[1];
    if (opt && /javascript/.test(String(opt.type || ''))) args = [[PRE].concat(args[0] || []), opt];
    return Reflect.construct(t, args);
  } });
  // ★ the audio socket lives IN its Worker — its URL is read off the init message the page posts to it
  window.Worker = new Proxy(window.Worker, { construct(t, args) {
    const w = Reflect.construct(t, args); S.workers.push(w);
    const pm = w.postMessage.bind(w);
    w.postMessage = function (d, tr) {
      if (d && (d.type === 'init' || d.type === 'url') && d.url) {
        let u = String(d.url); ${stripLv ? "u = u.replace(/&lv=1/g, '');" : ''}
        d = Object.assign({}, d, { url: u });
        S.socks.push({ kind: u.replace(/\\?.*$/, '').replace(/^.*\\/ws\\//, ''), url: u, ws: { readyState: 1 }, pings: 0, worker: true });
      }
      return tr ? pm(d, tr) : pm(d);
    };
    return w;
  } });
  window.__block = (ms) => {
    for (const w of S.workers) { try { w.postMessage({ __mute: true }); } catch (e) {} }
    setTimeout(() => {
      const end = performance.now() + ms;
      while (performance.now() < end) { /* the main thread is busy */ }
      for (const w of S.workers) { try { w.postMessage({ __mute: false }); } catch (e) {} }
      S.unblockedAt = performance.now();
    }, 50);
    return true;
  };
})();`;

const children = [];
let dir = '';
let wsC = null;
try {
  dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-busypage-'));
  for (const d of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, d));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Busy page test', locator: 'IO90bs', adminPass: 'busypage-admin',
    radios: [{ serial: 'bp-test', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));
  const rtlPort = await freePort(), port = await freePort(), dbg = await freePort();
  children.push(spawn('nice', ['-n', '10', process.execPath, path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' }));
  await sleep(400);
  const logFd = fs.openSync(path.join(dir, 'server.log'), 'w');
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  children.push(spawn('nice', ['-n', '10', BIN, '--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '144800000', '--mode', 'nfm', '--users', '1'],
    { env, stdio: ['ignore', logFd, logFd] }));
  const L = () => { try { return fs.readFileSync(path.join(dir, 'server.log'), 'utf8'); } catch { return ''; } };
  for (let i = 0; i < 150; i++) { try { await fetch(`http://127.0.0.1:${port}/vibeserver.json`, { signal: AbortSignal.timeout(1000) }); break; } catch { await sleep(100); } }
  children.push(spawn('nice', ['-n', '10', EDGE, '--headless=new', '--mute-audio', '--disable-audio-output', '--autoplay-policy=no-user-gesture-required', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
    `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' }));
  await sleep(3000);
  const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
  const pageTarget = list.find((t) => t.type === 'page');
  wsC = new WebSocket(pageTarget.webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  const consoleLines = [], dialogs = [];
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
    if (m.method === 'Runtime.consoleAPICalled' && /audio|worklet|error/i.test(JSON.stringify(m.params.args).slice(0, 300))) consoleLines.push(m.params.type + ' ' + m.params.args.map((a) => a.value ?? a.description).join(' ').slice(0, 200));
    // ★ a "leave site?" prompt on close is answered as a person leaving would answer it
    if (m.method === 'Page.javascriptDialogOpening') { dialogs.push(m.params.type); wsC.send(JSON.stringify({ id: 900000 + dialogs.length, method: 'Page.handleJavaScriptDialog', params: { accept: true } })); }
    if (m.method === 'Runtime.exceptionThrown') consoleLines.push('EXC ' + JSON.stringify(m.params.exceptionDetails).slice(0, 300)); };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}, ms = 20000) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params }));
    setTimeout(() => { if (pend.has(i)) { pend.delete(i); res({ timeout: true }); } }, ms); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if (await ev(x)) return true; await sleep(250); } return false; };
  const click = async (sel) => {
    const r = JSON.parse(await ev(`JSON.stringify((${sel})?.getBoundingClientRect() || null)`) || 'null');
    if (!r) return false;
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
    return true;
  };
  await send('Page.enable'); await send('Runtime.enable');
  let harnessId = (await send('Page.addScriptToEvaluateOnNewDocument', { source: HARNESS(false) })).result?.identifier;

  async function openPage(tag) {
    await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
    const startSel = `[...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`;
    await until(`!!${startSel}`, 15000);
    await click(startSel);
    // ★ a pointer click that lands on nothing (layout moved) — the button's own click, once
    if (!(await until(`window.__lv.socks.length > 0 || !!document.querySelector('#audioGate button')`, 4000))) await ev(`(${startSel})?.click()`);
    await until(`!!document.querySelector('#audioGate button')`, 15000);
    await click(`document.querySelector('#audioGate button')`);
    ok(await until(`!document.getElementById('audioGate') || document.getElementById('audioGate').style.display === 'none' || !document.getElementById('audioGate').isConnected`, 8000), `${tag}: START RADIO pressed`);
    await sleep(4000);
    const socks = JSON.parse(await ev(`JSON.stringify(window.__lv.socks.map(s => ({ kind: s.kind, lv: /[?&]lv=1/.test(s.url), open: s.ws.readyState })))`) || '[]');
    console.log(`      sockets: ${JSON.stringify(socks)}; workers ${await ev('window.__lv.workers.length')}`);
    if (!socks.some((x) => x.kind === "audio")) console.log('      console: ' + consoleLines.slice(-12).join(' || '));
    if (!socks.some((x) => x.kind === "audio")) console.log('      audio: ' + await ev(`(() => { const a = window.__vibeAudio; if (!a) return 'no __vibeAudio'; return JSON.stringify({ dbg: a.debugState && a.debugState(), node: !!a.node, worker: !!a.worker, ws: a.ws ? a.ws.readyState : null, ctx: a.ctx ? a.ctx.state : null, om: !!a.omEl, suspended: a.suspended }); })()`));
    if (!socks.some((x) => x.kind === "audio")) console.log(`      (no sockets — page: ${String(await ev('location.href + " | " + document.body.innerText.slice(0, 400).replace(/\\s+/g, " ")')).slice(0, 500)})`);
    return socks;
  }
  const opensOf = async () => JSON.parse(await ev(`JSON.stringify(window.__lv.socks.reduce((m, s) => (m[s.kind] = (m[s.kind] || 0) + 1, m), {}))`) || '{}');
  const releases = () => (L().match(/releasing the (dead|stale) session|dropping stale peer/g) || []).length;

  async function busyRun(tag, expectRelease) {
    console.log(`── ${tag}: no JavaScript frame leaves the page for ${BLOCK_S} s ──`);
    const r0 = releases(), k0 = (L().match(/a busy page, kept/g) || []).length, opens0 = JSON.stringify(await opensOf());
    await ev(`window.__block(${BLOCK_S * 1000})`);
    await sleep(BLOCK_S * 1000 + 1500);
    ok(await until(`!!window.__lv.unblockedAt`, 10000), `${tag}: the page's main thread came back`);
    await sleep(6000);
    const rel = releases() - r0, kept = (L().match(/a busy page, kept/g) || []).length - k0;
    const opens1 = JSON.stringify(await opensOf());
    console.log(`      server releases ${rel}, "busy page kept" lines ${kept}; opens ${opens0} → ${opens1}`);
    if (expectRelease) {
      ok(rel > 0, `${tag}: CONTROL — without lv=1 the server releases the busy page (${rel}×): the harness reproduces the fault`);
      return;
    }
    ok(rel === 0, `${tag}: the server never released the session (${rel}×)`);
    ok(kept > 0, `${tag}: the server said it kept a busy page (${kept} line(s))`);
    ok(opens0 === opens1, `${tag}: no socket reopened (${opens0} → ${opens1})`);
    const st = await ev(`(() => { const t = document.body.innerText; return /reconnecting|connection lost|not connected/i.test(t) ? 'says: ' + (t.match(/[^\\n]*(reconnecting|connection lost|not connected)[^\\n]*/i) || [''])[0] : 'ok'; })()`);
    ok(st === 'ok', `${tag}: afterwards the page says nothing about a lost connection (${st})`);
  }

  // ── 1 + 2: the fixed page ──
  const socks = await openPage('lv=1 page');
  ok(socks.some((s) => s.kind === 'user-spectrum' && s.lv) && socks.some((s) => s.kind === 'audio' && s.lv), 'both sockets declare lv=1');

  console.log('── RECONNECT: the spectrum socket is closed under the page ──');
  await ev(`(() => { const s = window.__lv.socks.filter(x => x.kind === 'user-spectrum').pop(); s.ws.close(); return true; })()`);
  ok(await until(`window.__lv.socks.filter(x => x.kind === 'user-spectrum').length >= 2 && window.__lv.socks.filter(x => x.kind === 'user-spectrum').pop().ws.readyState === 1`, 15000), 'the page reconnected its spectrum socket');
  await sleep(16000);
  const pingsAfter = await ev(`window.__lv.socks.filter(x => x.kind === 'user-spectrum').pop().pings`);
  ok(pingsAfter >= 2, `the new spectrum socket carries the 5 s ping again (${pingsAfter} in 16 s — the clock restarted)`);

  await busyRun('BUSY (lv=1)', false);

  // ── 3: the control ──
  await send('Page.removeScriptToEvaluateOnNewDocument', { identifier: harnessId });
  harnessId = (await send('Page.addScriptToEvaluateOnNewDocument', { source: HARNESS(true) })).result?.identifier;
  await sleep(3000);   // the held session from the old page settles
  const socksC = await openPage('control page');
  ok(socksC.length > 0 && socksC.every((s) => !s.lv), 'control: the sockets carry no lv=1');
  await busyRun('BUSY (control, no lv)', true);

  // ── 4: closed ──
  console.log('── CLOSED: the tab goes ──');
  await sleep(8000);   // reconnected after the control's release
  // ★ judged by the server's own words: both WebSockets "disconnected … closed by peer". Not lsof (the browser's idle
  //   HTTP keep-alive connections outlive the tab) and not /vibeserver.json `listeners` (it counts a HELD session too).
  // ★ open = connected − disconnected, per kind (the page may already have let its spectrum socket go while hidden)
  const openNow = () => { const l = L(), c = (re) => (l.match(re) || []).length;
    return { s: c(/spectrum WS connected/g) - c(/spectrum WS disconnected/g), a: c(/audio WS connected/g) - c(/audio WS disconnected/g) }; };
  console.log(`      open before the close: ${JSON.stringify(openNow())}`);
  const t0 = Date.now();
  // ★ the page is GONE: navigated away (its document, Workers and sockets are torn down). CDP's Page.close /
  //   Target.closeTarget did not tear this page down within 40 s in headless Edge while the driver was attached (the
  //   sockets closed only when Edge was killed) — a property of the driver, measured, not of the page.
  await send('Page.navigate', { url: 'about:blank' });
  let gone = false;
  for (let i = 0; i < 160 && !gone; i++) { await sleep(250); const d = openNow(); gone = d.s <= 0 && d.a <= 0; }
  ok(gone, `closed tab: the server has no listener socket open ${((Date.now() - t0) / 1000).toFixed(1)} s later${dialogs.length ? ' (after a ' + dialogs.join(',') + ' prompt, accepted)' : ''}`);
  const j = await (await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).json();
  console.log(`   — /vibeserver.json wsLive ${JSON.stringify(j.wsLive)}`);
} catch (e) { ok(false, `driver: ${e?.stack || e}`); }
finally {
  try { wsC?.close(); } catch {}
  for (const c of children) { try { c.kill('SIGTERM'); } catch {} }
  await sleep(800);
  if (dir) { if (fail === 0) fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); else { try { fs.rmSync(path.join(dir, 'edge'), { recursive: true, force: true }); } catch {} console.log(`   (kept ${dir})`); } }
}
console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
