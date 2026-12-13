// test-web-explain-amateur.mjs — beta98 EXPLAIN / RAW FOR EVERY AMATEUR MESSAGING MODE in the web client (Stuart 2026-11-28 on
// his XCover's band skimmer: "explain/raw should apply to all amateur messaging modes including ft8 etc"), through a real
// vibeserver on 127.0.0.1 (a fake rtl_tcp — never a live server) and the REAL built web page, in headless Edge:
//   1. the band skimmer's box opens; digital_spot frames are INJECTED on the page's own /ws/dxcluster socket (FT8 CQ DX, a
//      reply, R-07, RR73, 73, FT4 POTA, WSPR, FST4W, JS8, a PSK spot with only its `how`);
//   2. the EXPLAIN key is in the box's header; RAW (the start) draws every message exactly as decoded, no explanation;
//   3. EXPLAIN on a COLLAPSED list expands it, and every row reads in plain English (Stuart's examples word for word), the
//      message as decoded kept under it ("as sent:"); the key says RAW; the choice is stored (vibe.cwPlain);
//   4. RAW puts every message back exactly as decoded;
//   5. the choice is REMEMBERED: a reload opens straight into EXPLAIN;
//   6. phone width (390 px): nothing scrolls sideways; no exception on the page.
// Screenshots: $VIBE_SHOT_DIR (default ~/Desktop) as explain-amateur-*.png.
// ★ SILENT: headless Edge with --mute-audio and --disable-audio-output.
//   VIBESERVER_BIN=…/vibeserver node scripts/test-web-explain-amateur.mjs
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
const SHOTS = process.env.VIBE_SHOT_DIR || path.join(os.homedir(), 'Desktop');
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN)'); process.exit(3); }
if (!fs.existsSync(EDGE)) { console.log('   (not run — no Edge for the headless page)'); process.exit(3); }
const RATE = 2400000, CENTRE = 7074000;

// ── the messages, and what EXPLAIN must say (src/utils/amateurExplain.ts; scripts/test_amateur_explain.ts has every form) ──
const SPOTS = [
  { mode: 'FT8', callsign: 'LA1AAA', grid: 'JO49', msg: 'CQ DX LA1AAA JO49', want: 'LA1AAA in Norway (JO49) is calling for long-distance (DX) contacts.' },
  { mode: 'FT8', callsign: 'PE1NPS', grid: 'JO22', msg: 'SP9HPI PE1NPS JO22', want: 'PE1NPS in the Netherlands (JO22) answers SP9HPI.' },
  { mode: 'FT8', callsign: '9A3EYA', grid: '', msg: 'S57CNT 9A3EYA R-07', want: '9A3EYA in Croatia tells S57CNT: roger, report received — and S57CNT\'s signal here is −7 dB.' },
  { mode: 'FT8', callsign: 'TA1MB', grid: '', msg: '9A3NM TA1MB RR73', want: 'TA1MB in Turkey tells 9A3NM: roger, everything received, best regards (73) — the contact is complete.' },
  { mode: 'FT8', callsign: 'IV3IHV', grid: '', msg: 'HA7NB IV3IHV 73', want: 'IV3IHV in Italy sends HA7NB best regards (73) — the contact is over.' },
  { mode: 'FT4', callsign: 'K1ABC', grid: 'FN42', msg: 'CQ POTA K1ABC FN42', want: 'K1ABC in the United States (FN42) is calling from a park (Parks on the Air).' },
  { mode: 'WSPR', callsign: 'G4ABC', grid: 'IO92', msg: 'G4ABC IO92 37', want: 'G4ABC in England (IO92) is a WSPR beacon (an automatic signal for testing propagation), transmitting 37 dBm (5 W).' },
  { mode: 'FST4W', callsign: 'DL1XYZ', grid: 'JO62', msg: 'DL1XYZ JO62 30', want: 'DL1XYZ in Germany (JO62) is an FST4W beacon (an automatic signal for testing propagation), transmitting 30 dBm (1 W).' },
  { mode: 'JS8', callsign: 'M0XYZ', grid: '', msg: 'M0XYZ: G4TPJ SNR -12 (Normal)', want: 'M0XYZ tells G4TPJ: your signal here is −12 dB (JS8 Normal speed).' },
  { mode: 'PSK31', callsign: 'EA3QP', grid: '', how: 'CQ', want: 'EA3QP was calling anyone for a contact (CQ).' },
];

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webexpl-'));
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Explain web test', locator: 'IO92nh', adminPass: 'wex-admin',
  radios: [{ serial: 'wex', label: 'Test radio', enabled: true, configured: true }] }));
const rtlPort = await freePort(), port = await freePort(), cdp = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE)], { stdio: 'ignore' });
await sleep(400);
const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const logPath = path.join(dir, 'server.log');
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE), '--freq', String(CENTRE), '--mode', 'usb', '--users', '1'],
                  { env, stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webexpl-edge-'));
process.on('exit', () => { try { fs.rmSync(prof, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} });
let edge = null;
const watchdog = setTimeout(() => { console.log('   FAIL driver: no answer within 240 s');
  for (const c of [edge, srv, rtl]) { try { c?.kill('SIGKILL'); } catch { /* gone */ } }
  process.exit(1); }, 240000);
const shots = [];
// ★ Every socket the page opens, recorded before its own scripts run — the injection goes in on the page's OWN decoder socket.
const HOOK = `(() => { const W = window.WebSocket; window.__socks = [];
  window.WebSocket = function (u, p) { const s = p === undefined ? new W(u) : new W(u, p); window.__socks.push(s); return s; };
  window.WebSocket.prototype = W.prototype; Object.assign(window.WebSocket, { CONNECTING: 0, OPEN: 1, CLOSING: 2, CLOSED: 3 }); })();`;
try {
  for (let i = 0; i < 150; i++) {
    if (await new Promise((r) => { const c = net.connect(port, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); })) break;
    await sleep(100);
  }
  const H = `http://127.0.0.1:${port}`;
  edge = spawn(EDGE, ['--headless=new', `--remote-debugging-port=${cdp}`, '--no-first-run', '--no-default-browser-check', '--mute-audio',
    '--disable-audio-output', `--user-data-dir=${prof}`, '--window-size=1280,860', 'about:blank'], { stdio: 'ignore' });
  let page = null;
  for (let i = 0; i < 50 && !page; i++) { await sleep(200); page = await fetch(`http://127.0.0.1:${cdp}/json/list`).then((r) => r.json()).then((l) => l.find((t) => t.type === 'page')).catch(() => null); }
  const ws = new WebSocket(page.webSocketDebuggerUrl);
  let id = 0; const pend = new Map(); const errs = [];
  ws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
                          if (m.method === 'Runtime.exceptionThrown') errs.push(m.params.exceptionDetails?.exception?.description || m.params.exceptionDetails?.text || 'exception'); };
  await new Promise((r) => { ws.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); ws.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => (await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const until = async (x, ms) => { for (let t = 0; t < ms; t += 250) { if (await ev(x)) return true; await sleep(250); } return !!(await ev(x)); };
  const shot = async (name) => {
    const r = await send('Page.captureScreenshot', { format: 'png' });
    const p = path.join(SHOTS, name);
    fs.writeFileSync(p, Buffer.from(r.result.data, 'base64'));
    shots.push(p);
  };
  const trustedClick = async (sel) => {
    const r = JSON.parse(await ev(`JSON.stringify(document.querySelector(${JSON.stringify(sel)})?.getBoundingClientRect() || {x:0,y:0,width:0,height:0})`));
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Page.addScriptToEvaluateOnNewDocument', { source: HOOK });
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 860, deviceScaleFactor: 1, mobile: false });

  /** Load the page, START, open the band skimmer's box, inject the spots. */
  const openAndInject = async (first) => {
    await send('Page.navigate', { url: `${H}/index.html?join` });
    await sleep(3500);
    if (first) await ev(`(() => { try { localStorage.removeItem('vibe.cwPlain'); } catch {} return 1; })()`);
    await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()) && x.offsetParent); if (b) b.click(); return !!b; })()`);
    await until(`!!document.querySelector('#audioGate button')`, 15000);
    await trustedClick('#audioGate button');   // ★ a trusted click starts audio (silent: --mute-audio)
    await until(`!document.getElementById('audioGate') || document.getElementById('audioGate').style.display === 'none' || !document.getElementById('audioGate').isConnected`, 8000);
    await sleep(2000);
    await until(`!document.getElementById('spotsBandBtn').hidden`, 8000);
    await ev(`document.getElementById('spotsBandBtn').click()`);
    const opened = await until(`document.getElementById('decBox').classList.contains('open') && document.getElementById('spotList').classList.contains('on')`, 6000);
    const sock = await until(`window.__socks.some(s => /\\/ws\\/dxcluster/.test(s.url) && s.readyState === 1)`, 8000);
    await sleep(1500);   // the band skimmer settles on its band (the injected spots then carry it)
    const band = await ev(`(() => { const m = /\\u00b7 (\\d+) M/.exec(document.getElementById('decTitle').textContent); return m ? m[1] + 'm' : '40m'; })()`);
    const frames = SPOTS.map((s, i) => ({ type: 'digital_spot', data: { mode: s.mode, callsign: s.callsign, snr: -10 + i, frequency: 7074000 + 100 * i, band,
      grid: s.grid, how: s.how || '', country: '', timestamp: Date.now() - 1000 * i, dt: 0.1, ...(s.msg ? { msg: s.msg } : {}) } }));
    await ev(`(() => { const s = window.__socks.filter(s => /\\/ws\\/dxcluster/.test(s.url) && s.readyState === 1).pop();
      for (const f of ${JSON.stringify(frames)}) s.onmessage(new MessageEvent('message', { data: JSON.stringify(f) })); return 1; })()`);
    const rows = await until(`document.querySelectorAll('#spotList .sres.spot:not(.skimwait)').length >= ${SPOTS.length}`, 4000);
    return { opened, sock, rows, band };
  };

  console.log('── 1. the box, and the injected spots ──');
  const o1 = await openAndInject(true);
  ok(o1.opened, 'the band skimmer\'s box is open on its spots list');
  ok(o1.sock, 'the page\'s own decoder socket (/ws/dxcluster) is open — the spots go in on it');
  ok(o1.rows, `the ${SPOTS.length} injected spots are rows (${await ev(`document.querySelectorAll('#spotList .sres.spot:not(.skimwait)').length`)}, band ${o1.band})`);

  console.log('── 2. RAW: exactly as decoded ──');
  ok(await ev(`getComputedStyle(document.getElementById('cwPlain')).display !== 'none'`), 'EXPLAIN is in the box\'s header');
  ok(await ev(`document.getElementById('cwPlain').textContent`) === 'EXPLAIN', 'the key starts as EXPLAIN (RAW showing)');
  if (await ev(`document.getElementById('sfExpand').textContent.trim()`) === 'COLLAPSE') await ev(`document.getElementById('sfExpand').click()`);
  ok(await ev(`document.getElementById('sfExpand').textContent.trim()`) === 'EXPAND', 'the list is collapsed');
  await ev(`document.getElementById('sfExpand').click()`);
  await sleep(300);
  const rawMsgs = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#spotList .smsg')].map(e => e.textContent))`));
  ok(SPOTS.filter((s) => s.msg).every((s) => rawMsgs.includes(s.msg)), `RAW: every message exactly as decoded (${rawMsgs.length} lines)`);
  ok(await ev(`document.querySelectorAll('#spotList .sexpl, #spotList .sraw').length`) === 0, 'RAW: no explanation drawn');
  await shot('explain-amateur-raw.png');
  await ev(`document.getElementById('sfExpand').click()`);   // collapse again: EXPLAIN must open it
  ok(await ev(`document.getElementById('sfExpand').textContent.trim()`) === 'EXPAND', 'collapsed again before EXPLAIN');

  console.log('── 3. EXPLAIN ──');
  await ev(`document.getElementById('cwPlain').click()`);
  ok(await until(`document.getElementById('sfExpand').textContent.trim() === 'COLLAPSE'`, 2000), 'EXPLAIN on a collapsed list expanded it (the explanations are on the expanded rows)');
  ok(await until(`document.querySelectorAll('#spotList .sexpl').length >= ${SPOTS.length}`, 3000), 'every row has its explanation');
  const expl = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#spotList .sexpl')].map(e => e.textContent))`));
  for (const s of SPOTS) ok(expl.includes(s.want), `${s.mode} ${s.msg ?? '(' + s.how + ')'} → "${s.want}"`);
  const raws = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#spotList .sraw')].map(e => e.textContent))`));
  ok(SPOTS.filter((s) => s.msg).every((s) => raws.includes(s.msg)), 'the message as decoded stays visible under each explanation');
  ok(await ev(`getComputedStyle(document.querySelector('#spotList .sraw'), '::before').content`) === '"as sent: "', '…labelled "as sent:"');
  ok(await ev(`document.getElementById('cwPlain').textContent`) === 'RAW', 'the key now says RAW');
  ok(await ev(`localStorage.getItem('vibe.cwPlain')`) === '1', 'the choice is stored for this viewer (vibe.cwPlain, the CW box\'s own setting)');
  // the row being read sits on screen for the picture
  await ev(`(() => { const r = [...document.querySelectorAll('#spotList .sres.spot')].find(r => /LA1AAA/.test(r.textContent)); r?.scrollIntoView({ block: 'nearest' }); return 1; })()`);
  await shot('explain-amateur-explain.png');

  console.log('── 4. RAW again ──');
  await ev(`document.getElementById('cwPlain').click()`);
  await sleep(300);
  const back = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#spotList .smsg')].map(e => e.textContent))`));
  ok(await ev(`document.querySelectorAll('#spotList .sexpl, #spotList .sraw').length`) === 0 && SPOTS.filter((s) => s.msg).every((s) => back.includes(s.msg)),
     'RAW: every message exactly as decoded again, no explanation');
  ok(await ev(`document.getElementById('cwPlain').textContent`) === 'EXPLAIN', '…and the key says EXPLAIN');
  await ev(`document.getElementById('cwPlain').click()`);   // leave EXPLAIN on for the reload
  await sleep(200);

  console.log('── 5. remembered ──');
  const o2 = await openAndInject(false);
  ok(o2.rows, 'reloaded, the box and spots are back');
  ok(await ev(`document.getElementById('cwPlain').textContent`) === 'RAW', 'the key opens as RAW (EXPLAIN remembered)');
  const again = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#spotList .sexpl')].map(e => e.textContent))`));
  ok(again.includes(SPOTS[0].want), 'the rows open explained');

  console.log('── 6. phone width ──');
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await sleep(1500);
  const sw = JSON.parse(await ev(`JSON.stringify({ doc: document.documentElement.scrollWidth, w: window.innerWidth,
    rowMax: Math.max(0, ...[...document.querySelectorAll('#spotList .sres.spot, #spotList .sexpl')].map(r => r.getBoundingClientRect().right)) })`));
  ok(sw.doc <= sw.w + 1 && sw.rowMax <= sw.w + 1, `nothing scrolls sideways at 390 px (page ${sw.doc}, rows to ${Math.round(sw.rowMax)})`);
  await shot('explain-amateur-390.png');
  ok(errs.length === 0, `no exception on the page${errs.length ? ': ' + errs.slice(0, 2).join(' | ') : ''}`);
  console.log(`   screenshots: ${shots.join('  ')}`);
} finally {
  clearTimeout(watchdog);
  try { edge?.kill('SIGTERM'); } catch {}
  srv.kill('SIGTERM'); rtl.kill('SIGTERM');
}
console.log(`\n${fail ? '✗' : '✓'} test-web-explain-amateur: ${pass} passed, ${fail} failed`);
if (!fail) try { fs.rmSync(dir, { recursive: true, force: true }); } catch {}
process.exit(fail ? 1 : 0);
