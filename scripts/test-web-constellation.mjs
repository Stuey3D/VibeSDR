// test-web-constellation.mjs — ★★ V12 beta98 THE CONSTELLATION CARD IN THE SATELLITES PANEL, through a real vibeserver and the
// REAL built web page (docs/v12/CONSTELLATION.md). The server holds a satellite list (the 2026-11-19 sats.json fixture, its
// epochs an hour ago — no network) and a fake rtl_tcp replays a synthetic METEOR LRPT clip (vibeserver/test-constellation
// --write-clip: 72k OQPSK + differential at 137.9 MHz) — a GOOD one (Es/N0 12 dB) and a POOR one (Es/N0 −3 dB). Headless Edge:
//   • ★★★ SATELLITES IS THE ONE-STOP SHOP (Stuart 11-28): an old METEOR decoder key (injected into the DECODERS menu here,
//     as a cached page would have it) opens the SATELLITES panel — never a decoder box; the menu itself lists no satellite
//     decoder;
//   • AUTO DOPPLER off (the clip has none), METEOR-M2-4 picked from the timetable: the server attaches its decoder, the
//     SIGNAL card appears in the panel under the decoder's lines; the page asks {"type":"constellation","on":true}; ~4 a second;
//   • GOOD: FOUR TIGHT CLUSTERS (the card's own figures), every light green; folded (SIGNAL) / minimised / the page hidden:
//     {"on":false} and the server's frames STOP; back: they resume; a pass preview playing hides the card (and stops it);
//   • POOR: a smear, the Viterbi and RS lights off;
//   • the GALLERY: the pass record above a METEOR picture and above a no-picture report; the records are not rows;
//   • 390 px: no sideways scroll; no exception. Screenshots to $VIBE_SHOT_DIR (satpanel-constellation-*.png).
// ★ SILENT: headless Edge with --mute-audio and --disable-audio-output.
//   VIBESERVER_BIN=…/vibeserver VIBE_CONST_GOOD=good.u8 VIBE_CONST_POOR=poor.u8 node scripts/test-web-constellation.mjs
//   (the clips: test-constellation --write-clip good.u8 960000 137900000 137900000 12 14, …poor.u8 … -3 14)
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
const BIN = process.env.VIBESERVER_BIN || '', GOOD = process.env.VIBE_CONST_GOOD || '', POOR = process.env.VIBE_CONST_POOR || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const SHOTS = process.env.VIBE_SHOT_DIR || os.tmpdir();
if (!BIN || !fs.existsSync(BIN) || !GOOD || !fs.existsSync(GOOD) || !POOR || !fs.existsSync(POOR)) { console.log('   (not run — set VIBESERVER_BIN, VIBE_CONST_GOOD and VIBE_CONST_POOR)'); process.exit(3); }
if (!fs.existsSync(EDGE)) { console.log('   (not run — no Edge for the headless page)'); process.exit(3); }
const RATE = 960000, DIAL = 137900000;
const FIX = path.join(root, 'test', 'fixtures', 'constellation');

// ── a PNG for the gallery's picture ──
const crcT = new Int32Array(256).map((_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c; });
const crc = (b) => { let c = -1; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };
const chunk = (t, d) => { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); };
function png(w, h) {
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) raw.fill(((x >> 4) + (y >> 4)) & 1 ? 150 : 40, y * (w * 3 + 1) + 1 + x * 3, y * (w * 3 + 1) + 1 + x * 3 + 3);
  const ih = Buffer.alloc(13); ih.writeUInt32BE(w, 0); ih.writeUInt32BE(h, 4); ih[8] = 8; ih[9] = 2;
  return Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), chunk('IHDR', ih), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

async function run(clip, label, body) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webconst-'));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Constellation test', locator: 'IO92nh', adminPass: 'wcs-admin',
    radios: [{ serial: 'wcs', label: 'Test radio', enabled: true, configured: true }] }));
  // the gallery: a METEOR picture naming its pass record, and a pass with no picture (its report names the other record)
  const gdir = path.join(dir, 'data', 'gallery'); fs.mkdirSync(gdir);
  const t0 = Math.floor(Date.now() / 1000) - 3600, base = { o: 'background', hz: 137900000, m: 'iq', d: 'lrpt', p: 'Satellite pass', r: 'Test radio' };
  const recA = { f: '20261128-120000-sathealth-137900k0-0b01.json', k: 'sathealth', t: t0, ...base, title: 'METEOR LRPT · pass record' };
  const picA = { f: '20261128-120000-lrpt-137900k0-0b02.png', k: 'lrpt', t: t0, ...base, title: 'METEOR LRPT · RGB 221 false colour · 784×200', hl: recA.f };
  const recB = { f: '20261128-130000-sathealth-137900k0-0b03.json', k: 'sathealth', t: t0 + 600, ...base, title: 'METEOR LRPT · pass record' };
  const txtB = { f: '20261128-130000-lrpt-137900k0-0b04.txt', k: 'lrpt', t: t0 + 600, ...base, title: 'METEOR LRPT · no picture — nothing heard', hl: recB.f };
  fs.copyFileSync(path.join(FIX, 'pass-record.json'), path.join(gdir, recA.f));
  fs.copyFileSync(path.join(FIX, 'pass-record-nopicture.json'), path.join(gdir, recB.f));
  fs.writeFileSync(path.join(gdir, picA.f), png(784, 200));
  fs.writeFileSync(path.join(gdir, txtB.f), 'METEOR LRPT — a pass with no picture\n\nlrpt pass summary (LOS — the satellite has set): 1 min 09 s · nothing heard\n');
  fs.writeFileSync(path.join(gdir, 'index.jsonl'), [recA, picA, recB, txtB].map((x) => JSON.stringify(x)).join('\n') + '\n');
  // the satellite list: the fixture with its epochs an hour ago, the sync "just checked" (the server asks the network nothing)
  fs.mkdirSync(path.join(dir, 'data', 'sat'), { recursive: true });
  { const iso = new Date(Date.now() - 3600e3).toISOString().replace('Z', '');
    const d = JSON.parse(fs.readFileSync(path.join(root, 'vibeserver/testdata-sat/sats-6digit-2026-11-19.json'), 'utf8'));
    for (const x of d.satellites) if (x.omm) x.omm.EPOCH = iso;
    for (const g of Object.keys(d.orbits)) d.orbits[g].fetched = new Date(Date.now() - 2 * 3600e3).toISOString();
    fs.writeFileSync(path.join(dir, 'data', 'sat', 'sats.json'), JSON.stringify(d));
    const t = Math.floor(Date.now() / 1000);
    fs.writeFileSync(path.join(dir, 'data', 'sat', 'sync-state'), `checked ${t}\nattempt ${t}\nseed 0\n`); }

  const rtlPort = await freePort(), port = await freePort(), cdp = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE),
                                       '--hf', clip, '--hf-centre', String(DIAL)], { stdio: 'ignore' });
  await sleep(400);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const logPath = path.join(dir, 'server.log');
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE), '--freq', String(DIAL), '--mode', 'nfm', '--users', '1'],
                    { env, stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
  const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webconst-edge-'));
  let edge = null, keep = false;
  const deadline = setTimeout(() => { console.log('   FAIL deadline (240 s)'); try { edge?.kill('SIGKILL'); } catch {} srv.kill('SIGKILL'); rtl.kill('SIGKILL'); process.exit(1); }, 240000);
  try {
    for (let i = 0; i < 150; i++) {
      if (await new Promise((r) => { const c = net.connect(port, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); })) break;
      await sleep(100);
    }
    const H = `http://127.0.0.1:${port}`;
    edge = spawn(EDGE, ['--headless=new', `--remote-debugging-port=${cdp}`, '--no-first-run', '--no-default-browser-check', '--mute-audio',
      '--disable-audio-output', `--user-data-dir=${prof}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
    let page = null;
    for (let i = 0; i < 50 && !page; i++) { await sleep(200); page = await fetch(`http://127.0.0.1:${cdp}/json/list`).then((r) => r.json()).then((l) => l.find((t) => t.type === 'page')).catch(() => null); }
    const ws = new WebSocket(page.webSocketDebuggerUrl);
    let id = 0; const pend = new Map(); const errs = [];
    const wire = { c5: 0, c5Bytes: 0, sentOn: 0, sentOff: 0, lastC5: 0, status: 0 };
    ws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
      if (m.method === 'Network.webSocketFrameReceived' && m.params.response.opcode === 2) {
        const b = Buffer.from(m.params.response.payloadData, 'base64');
        if (b[0] === 0xC5) { wire.c5++; wire.c5Bytes += b.length; wire.lastC5 = Date.now(); } }
      if (m.method === 'Network.webSocketFrameReceived' && m.params.response.opcode === 1 && /"lrpt_status"/.test(m.params.response.payloadData || '')) wire.status++;
      if (m.method === 'Network.webSocketFrameSent') {
        const t = m.params.response.payloadData || '';
        if (/"type":"constellation","on":true/.test(t)) wire.sentOn++;
        if (/"type":"constellation","on":false/.test(t)) wire.sentOff++; }
      if (m.method === 'Runtime.exceptionThrown') errs.push(m.params.exceptionDetails?.exception?.description || 'exception'); };
    await new Promise((r) => { ws.onopen = r; });
    const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); ws.send(JSON.stringify({ id: i, method, params })); });
    const ev = async (x) => (await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true })).result?.result?.value;
    const until = async (x, ms) => { for (let t = 0; t < ms; t += 250) { if (await ev(x)) return true; await sleep(250); } return !!(await ev(x)); };
    const shot = async (name) => { const r = await send('Page.captureScreenshot', { format: 'png' }); const p = path.join(SHOTS, name); fs.writeFileSync(p, Buffer.from(r.result.data, 'base64')); return p; };
    const trustedClick = async (sel) => {
      await ev(`document.querySelector(${JSON.stringify(sel)})?.scrollIntoView({ block: 'center' })`);
      const r = JSON.parse(await ev(`JSON.stringify(document.querySelector(${JSON.stringify(sel)})?.getBoundingClientRect() || {x:0,y:0,width:0,height:0})`));
      const x = r.x + r.width / 2, y = r.y + r.height / 2;
      await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
      await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
    };
    await send('Page.enable'); await send('Runtime.enable'); await send('Network.enable');
    await send('Page.addScriptToEvaluateOnNewDocument', { source: `new MutationObserver((_, o) => { const p = document.getElementById('decodersPanel');
      if (p && !p.querySelector('[data-dec="lrpt"]')) { const b = document.createElement('button'); b.className = 'btn'; b.dataset.dec = 'lrpt'; b.dataset.injected = '1'; b.textContent = 'METEOR LRPT'; p.appendChild(b); o.disconnect(); } })
      .observe(document, { childList: true, subtree: true });` });
    /* ★ headless Edge reports the page HIDDEN a few seconds in — and a hidden page's card rightly stops its frames. The test
     *  page's visibility is its own switch (window.__hidden), so the card is tested both ways. Nothing in the product changes. */
    await send('Page.addScriptToEvaluateOnNewDocument', { source: `window.__hidden = false;
      Object.defineProperty(Document.prototype, 'hidden', { configurable: true, get() { return window.__hidden; } });
      Object.defineProperty(Document.prototype, 'visibilityState', { configurable: true, get() { return window.__hidden ? 'hidden' : 'visible'; } });
      document.addEventListener('visibilitychange', (e) => { if (!e.__test) e.stopImmediatePropagation(); }, true);` });
    await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
    const T = { ev, until, shot, trustedClick, send, wire, errs, H };
    const start = async () => {
      await send('Page.navigate', { url: `${H}/index.html?join` });
      await sleep(4000);
      await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()) && x.offsetParent); if (b) b.click(); return !!b; })()`);
      await until(`!!document.querySelector('#audioGate button')`, 15000);
      await trustedClick('#audioGate button');
      await until(`!document.getElementById('audioGate') || document.getElementById('audioGate').style.display === 'none' || !document.getElementById('audioGate').isConnected`, 8000);
      await sleep(2500);
      // ★★★ the old way in: a METEOR decoder key (a cached page's) opens SATELLITES, never a decoder box
      ok(await ev(`[...document.querySelectorAll('#decodersPanel [data-dec]')].filter(b => !b.dataset.injected).every(b => !['lrpt','fctlm','orbcomm','xpdr'].includes(b.dataset.dec))`),
         `${label}: the DECODERS menu lists no satellite decoder`);
      await ev(`document.querySelector('#decodersPanel [data-dec="lrpt"]').click()`);
      ok(await until(`!!document.getElementById('satPanel') && !document.getElementById('satPanel').hidden`, 6000), `${label}: an old METEOR key opens the SATELLITES panel`);
      ok(await ev(`!document.getElementById('decBox').classList.contains('open')`), `${label}: …and no decoder box`);
      await ev(`document.getElementById('decodersPanel').classList.remove('open')`);
      // AUTO DOPPLER off (the clip has no Doppler), then METEOR-M2-4 from the timetable
      await ev(`(() => { const b = document.querySelector('#satPanel button[data-act="doppler"]'); if (b && b.classList.contains('on')) b.click(); return true; })()`);
      ok(await until(`!!document.querySelector('#satPanel button.sat-row[data-norad="59051"]')`, 10000), `${label}: METEOR-M2-4 in the timetable`);
      await ev(`document.querySelector('#satPanel button.sat-row[data-norad="59051"]').click()`);
      ok(await until(`/Meteor-M2-4/.test(document.querySelector('#satPanel [data-s="name"]')?.textContent || '')`, 8000), `${label}: METEOR-M2-4 picked`);
    };
    T.start = start;
    await body(T);
    ok(errs.length === 0, `${label}: no exception${errs.length ? ': ' + errs.slice(0, 3).join(' | ') : ''}`);
  } catch (e) {
    fail++; console.log('   FAIL', e?.stack || e); keep = true;
  } finally {
    clearTimeout(deadline);
    try { edge?.kill('SIGKILL'); } catch {}
    srv.kill('SIGKILL'); rtl.kill('SIGKILL');
    await sleep(300);
    if (fail) { keep = true; console.log(`   server log: ${logPath}`); }
    if (!keep) fs.rmSync(dir, { recursive: true, force: true });
    fs.rmSync(prof, { recursive: true, force: true });
  }
}

const card = `document.querySelector('#satPanel .sat-cst')`;
const stats = `(() => { const c = document.querySelector('#satPanel .sat-cst canvas.cst-sc'); const k = document.querySelector('#satPanel .sat-cst');
  if (!c || !k) return null; return JSON.stringify({ shown: !k.hidden && !!k.offsetParent, evm: Number(c.dataset.evm), bal: Number(c.dataset.balance), cl: Number(c.dataset.clusters),
  fr: Number(c.dataset.frames) || 0, label: c.getAttribute('aria-label'), lights: [...k.querySelectorAll('.cst-l span')].map(s => s.className + ':' + s.textContent).join(' '),
  verdict: k.querySelector('[data-c="verdict"]').textContent, snr: k.querySelector('[data-c="snr"]').textContent }); })()`;

console.log('── GOOD: a clean METEOR signal ──');
await run(GOOD, 'good', async ({ ev, until, shot, trustedClick, send, wire, start, H }) => {
  await start();
  ok(await until(`${card} && !${card}.hidden`, 15000), 'the SIGNAL card is in the SATELLITES panel');
  ok(await ev(`(() => { const st = document.querySelector('#satPanel [data-s="state"]'), c = ${card}; return !!st && !!c && (st.compareDocumentPosition(c) & Node.DOCUMENT_POSITION_FOLLOWING) !== 0; })()`), 'under the decoder\'s lines');
  ok(await until(`Number(document.querySelector('#satPanel .sat-cst canvas.cst-sc')?.dataset.frames || 0) >= 12`, 40000), 'frames draw on the card');
  ok(wire.sentOn >= 1, `the page asked for them ({"type":"constellation","on":true} × ${wire.sentOn})`);
  // ★ the best moment of the clip: wait for every light green, then read the scatter
  const green = await until(`(() => { const k = document.querySelector('#satPanel .sat-cst'); const s = k ? [...k.querySelectorAll('.cst-l span')] : []; return s.length === 4 && s.every(x => x.className === 's2'); })()`, 40000);
  const st = JSON.parse((await ev(stats)) || '{}');
  console.log(`   card: ${JSON.stringify(st)}`);
  ok(green, `every light green: ${st.lights}`);
  ok(st.cl === 4 && st.evm >= 8.5 && st.bal > 0.6, `FOUR TIGHT CLUSTERS (EVM ${st.evm} dB, balance ${st.bal}) — "${st.label}"`);
  ok(/four tight clusters/.test(st.label || ''), 'the scatter\'s spoken label says so');
  const t0 = Date.now(), n0 = wire.c5, s0 = wire.status; await sleep(4000);
  const rate = (wire.c5 - n0) / ((Date.now() - t0) / 1000);
  console.log(`   (lrpt_status in the same 4 s: ${wire.status - s0}; asked on ${wire.sentOn}, off ${wire.sentOff})`);
  ok(rate >= 2.5 && rate <= 6, `~4 frames a second (${rate.toFixed(1)}/s, ${Math.round(wire.c5Bytes / Math.max(1, wire.c5))} bytes each)`);
  const s1 = await shot('satpanel-constellation-desktop-good.png');
  console.log('── the card closed: the server stops ──');
  await trustedClick('#satPanel .sat-cst [data-cst="tog"]');
  await sleep(1500);
  const n1 = wire.c5; await sleep(3000);
  ok(wire.sentOff >= 1, `{"type":"constellation","on":false} sent (× ${wire.sentOff})`);
  ok(wire.c5 === n1, `no frame for 3 s after (${n1} → ${wire.c5})`);
  ok(await ev(`localStorage.getItem('vibe.constOpen') === '0'`), 'the choice is kept in this browser');
  const s2 = await shot('constellation-folded.png');
  await trustedClick('#satPanel .sat-cst [data-cst="tog"]');
  const n2 = wire.c5;
  for (let i = 0; i < 24 && wire.c5 <= n2 + 3; i++) await sleep(250);
  ok(wire.c5 > n2 + 3, `opened again: frames resume (${wire.c5 - n2} in ${'≤'}6 s)`);
  console.log('── the page hidden (another tab): the server stops ──');
  const off0 = wire.sentOff;
  await ev(`(() => { window.__hidden = true; const e = new Event('visibilitychange'); e.__test = true; document.dispatchEvent(e); return true; })()`);
  await sleep(1200);
  const h1 = wire.c5; await sleep(2500);
  ok(wire.sentOff > off0 && wire.c5 === h1, `hidden: {"on":false} and no frame (${h1} → ${wire.c5})`);
  await ev(`(() => { window.__hidden = false; const e = new Event('visibilitychange'); e.__test = true; document.dispatchEvent(e); return true; })()`);
  const h2 = wire.c5;
  for (let i = 0; i < 24 && wire.c5 <= h2 + 3; i++) await sleep(250);
  ok(wire.c5 > h2 + 3, `visible again: frames resume (${wire.c5 - h2})`);
  console.log('── minimised: the server stops ──');
  { const off0 = wire.sentOff;
    await ev(`document.querySelector('#satPanel button[data-act="min"]').click()`); await sleep(1200);
    const m1 = wire.c5; await sleep(2500);
    ok(wire.sentOff > off0 && wire.c5 === m1, `minimised: {"on":false} and no frame (${m1} → ${wire.c5})`);
    await ev(`document.querySelector('#satPanel button[data-act="min"]').click()`);
    const m2 = wire.c5; for (let i = 0; i < 24 && wire.c5 <= m2 + 3; i++) await sleep(250);
    ok(wire.c5 > m2 + 3, `restored: frames resume (${wire.c5 - m2})`); }
  console.log('── a pass preview playing: the card stands aside ──');
  { const off0 = wire.sentOff;
    const started = await ev(`(() => { document.querySelector('#satPanel details.sat-list').open = true; const b = [...document.querySelectorAll('#satPanel button[data-act="pv"]')].find(x => x.offsetParent); if (b) b.click(); return !!b; })()`);
    ok(started, 'a pass row\'s ▶ (pass preview) pressed');
    ok(await until(`${card}.hidden`, 6000), 'the card hides while the preview plays');
    await sleep(1500);
    const p1 = wire.c5; await sleep(2000);
    ok(wire.sentOff > off0 && wire.c5 === p1, `…and its frames stop (${p1} → ${wire.c5})`);
    await shot('satpanel-constellation-desktop-preview.png');
    await ev(`(() => { const b = document.querySelector('#satPanel button[data-act="pvx"]'); if (b) b.click(); return !!b; })()`);
    ok(await until(`!${card}.hidden`, 8000), 'preview stopped: the card is back'); }
  console.log('── phone width ──');
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await sleep(2500);
  ok(await ev(`document.documentElement.scrollWidth <= window.innerWidth + 1`), `390 px: no sideways scroll (${await ev('document.documentElement.scrollWidth')})`);
  await ev(`${card}.scrollIntoView({ block: 'center' })`); await sleep(600);
  const s3 = await shot('satpanel-constellation-phone-good.png');
  console.log('── the gallery: the pass record ──');
  await send('Emulation.setDeviceMetricsOverride', { width: 1100, height: 900, deviceScaleFactor: 1, mobile: false });
  await ev(`document.getElementById('galleryBtn').click(); true`);
  ok(await until(`document.querySelectorAll('#galList .sres[role=button]').length >= 2`, 8000), 'the gallery lists');
  ok(await ev(`!/pass record/.test(document.getElementById('galList').textContent)`), 'the records are not rows');
  await ev(`[...document.querySelectorAll('#galList .sres[role=button]')].find(r => /RGB 221/.test(r.textContent)).click(); true`);
  ok(await until(`(() => { const g = document.getElementById('galPass'); return !!g && !g.hidden && g.querySelectorAll('.gp-snap canvas').length >= 1; })()`, 8000), 'a picture with a record: the record above it');
  ok(await ev(`document.getElementById('galPass').getBoundingClientRect().bottom <= document.getElementById('galImg').getBoundingClientRect().top + 1`), '…above the picture');
  const gp = await ev(`document.getElementById('galPass').textContent`);
  ok(/best 12\.\d dB/.test(gp) && /at the best signal/.test(gp) && /decoded/.test(gp), `its words: ${gp.slice(0, 160)}`);
  const s4 = await shot('constellation-gallery-picture.png');
  await ev(`document.getElementById('galBack').click(); true`);
  ok(await until(`document.getElementById('galPass') && document.getElementById('galPass').hidden`, 3000), 'BACK: the record goes');
  await ev(`[...document.querySelectorAll('#galList .sres[role=button]')].find(r => /no picture/.test(r.textContent)).click(); true`);
  ok(await until(`(() => { const g = document.getElementById('galPass'); return !!g && !g.hidden && /nothing heard/.test(g.textContent); })()`, 8000), 'a pass with no picture: its record says why');
  ok(await until(`/a pass with no picture/.test(document.getElementById('galText').textContent)
     && document.getElementById('galPass').getBoundingClientRect().bottom <= document.getElementById('galText').getBoundingClientRect().top + 1`, 4000), '…above its report');
  const s5 = await shot('constellation-gallery-nopicture.png');
  console.log(`   screenshots: ${[s1, s2, s3, s4, s5].join(' ')}`);
});

console.log('── POOR: too weak to decode ──');
await run(POOR, 'poor', async ({ ev, until, shot, wire, start, send }) => {
  await start();
  ok(await until(`Number(document.querySelector('#satPanel .sat-cst canvas.cst-sc')?.dataset.frames || 0) >= 8`, 40000), "frames draw on the card in SATELLITES");
  await new Promise((r) => setTimeout(r, 3000));
  const st = JSON.parse((await ev(stats)) || '{}');
  console.log(`   card: ${JSON.stringify(st)} (asked on ${wire.sentOn}, off ${wire.sentOff}, ${wire.c5} on the wire)`);
  ok(st.evm < 4.5, `A SMEAR, not four clusters (EVM ${st.evm} dB) — "${st.label}"`);
  ok(!/s2:VITERBI|s2:RS/.test(st.lights), `the Viterbi and RS lights are not green: ${st.lights}`);
  ok(wire.c5 > 10, `frames on the wire (${wire.c5})`);
  console.log(`   screenshot: ${await shot('satpanel-constellation-desktop-poor.png')}`);
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await sleep(2500);
  await ev(`${card}.scrollIntoView({ block: 'center' })`); await sleep(600);
  console.log(`   screenshot: ${await shot('satpanel-constellation-phone-poor.png')}`);
});

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
