// test-web-ism-labels.mjs — ★★ b98 THE ISM DECODER'S CHANNELS LABELLED ON THE RADIO'S SPECTRUM, and the map drawer's labels
// never overlapping (Stuart 11-28, Pi 500 V4L on ISM 868: "the ism band could do with the frequency labels that the mini
// waterfall gets"; the drawer's own read "FAI LoRaWAN", "MeshCor|Meshtastic"). src/utils/ismChannels.ts, knownSignals.ts
// labelLayout, mapWfModel.ts mapWfLabelLayout, web main.ts ismChSync, waterfall.ts _drawKnown, mapWf.ts.
// The REAL server (fake rtl_tcp, noise only — never one of Stuart's servers) in headless Edge with --mute-audio. The ISM
// reports get a known 868 channel list (19 channels) and one heard MeshCore frame added in the page (a WebSocket wrapper,
// test-web-ism-map's trick — everything else is the real client):
//   · in ISM on 868: one label per channel in view, each at its channel's exact x (the waterfall's own hzToX), no two
//     boxes overlapping (bounding boxes, every label on the spectrum), none past the edge — at 1280 px and at a 390 px
//     phone (two scales of Hz per px); the heard one always shown; the phone uses the short forms
//   · the drawer's waterfall (ISM MAP → its waterfall): the same channels, its labels' DOM boxes never overlapping, inside
//   · leaving ISM: every channel label gone
//   screenshots to ISM_LABELS_SHOTS (default the OS temp dir): ism-labels-{desktop,phone}-{default,black}.png, -drawer.png
//   VIBESERVER_BIN=… node scripts/test-web-ism-labels.mjs    (exit 3 = not run)
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { pageIds, newTab, attachTab, VIEWER_UP } from './lib/view-tab.mjs';   // ★★★ 11-30 the viewer's own tab

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
const SHOTS = process.env.ISM_LABELS_SHOTS || os.tmpdir();
const EDGE = process.env.EDGE || process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell';
const PREFIX = process.env.ISM_LABELS_PREFIX || 'ism-labels';
if (![BIN, EDGE].every((f) => f && fs.existsSync(f))) { console.log('   not run — VIBESERVER_BIN and Edge needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const procs = [];
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-ismlabels-'));
const cleanup = () => { for (const p of procs) { try { p.kill('SIGTERM'); } catch {} } try { fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} };
process.on('exit', cleanup);
const watchdog = setTimeout(() => { console.log('   FAIL watchdog: 240 s'); cleanup(); process.exit(1); }, 240_000);

for (const d of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, d));
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'ISM labels web test', locator: 'IO92nh', adminPass: 'ism-labels-admin',
  radios: [{ serial: 'ism-labels', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));
const rtlPort = await freePort(), port = await freePort(), dbg = await freePort();
procs.push(spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' }));
await sleep(400);
const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
procs.push(spawn('nice', ['-n', '10', BIN, '--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '1'],
                 { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] }));
procs.push(spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
  '--disable-popup-blocking', `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' }));

// ★ the Pi 500's 868 plan as the server lists it (lora.chs), and one MeshCore frame on 868.163 three seconds ago
const CHS = [
  [867_900_000, 125e3, 'lorawan'], [868_100_000, 125e3, 'lorawan'], [868_163_000, 62.5e3, 'meshcore'], [868_200_000, 125e3, 'fanet'],
  [868_300_000, 125e3, 'lorawan'], [868_500_000, 125e3, 'lorawan'], [868_731_000, 62.5e3, 'meshcore'], [868_863_000, 62.5e3, 'meshcore'],
  [869_024_000, 62.5e3, 'meshcore'], [869_071_000, 62.5e3, 'meshcore'], [869_432_000, 62.5e3, 'meshcore'], [869_462_500, 250e3, 'meshtastic'],
  [869_495_000, 62.5e3, 'meshcore'], [869_525_000, 250e3, 'meshtastic'], [869_588_000, 62.5e3, 'meshcore'], [869_618_000, 62.5e3, 'meshcore'],
  [869_650_000, 125e3, 'loraaprs'], [869_850_000, 62.5e3, ''], [869_881_750, 62.5e3, 'meshcom'],
].map(([hz, bw, net]) => ({ hz, bw, net }));
const HEARD = { key: 'h1', kind: 'meshcore', make: 'MeshCore', model: 'repeater', name: 'Haystack Daventry', line: 'MeshCore · Haystack Daventry · repeater',
  freq: 868_163_900, level: -80, snr: 5, seen: 3, age: 600, count: 4 };
const INJECT = `(() => {
  const CHS = ${JSON.stringify(CHS)}, HEARD = ${JSON.stringify(HEARD)};
  const tweak = (e) => {
    if (typeof e.data !== 'string' || e.data.indexOf('"type":"ism"') < 0) return e;
    try { const j = JSON.parse(e.data); if (j.type !== 'ism') return e;
      j.lora = Object.assign({ chans: 19, plan: 19, dets: 4, frames: 1, badCrc: 0, texts: 0, mapped: 0, dropped: 0 }, j.lora || {}, { chs: CHS });
      j.devices = [HEARD, ...(j.devices || [])];
      return new MessageEvent('message', { data: JSON.stringify(j), origin: e.origin });
    } catch { return e; }
  };
  const P = WebSocket.prototype, d = Object.getOwnPropertyDescriptor(P, 'onmessage');
  Object.defineProperty(P, 'onmessage', { configurable: true, get() { return d.get.call(this); },
    set(h) { d.set.call(this, typeof h === 'function' ? (e) => h.call(this, tweak(e)) : h); } });
})();`;

/** Every box the spectrum draws now: the placed labels in CSS px, the in-view channels and where each one's x should be. */
const STATE = `JSON.stringify((() => {
  const v = window.__vibeWf(); if (!v) return null;
  const wf = v.wf, c = wf.canvas, W = c.width, k = c.clientWidth / Math.max(1, W);
  const span = wf.spanHz, lo = wf.displayCenterHz() - span / 2;
  const placed = (wf.knownPlaced || []).map(p => ({ src: p.sig.src, hz: p.sig.hz, label: p.sig.label, text: p.lines ? p.lines[0] : p.sig.label,
    heard: !!(p.sig.ism && p.sig.ism.heard), row: p.row, span: p.span || 1, x: p.x * k, lx: p.lx * k, w: p.w * k, want: wf.hzToX(p.sig.hz, W) * k }));
  const inView = (window.__vibeIsmChannels() || []).filter(ch => ch.hz >= lo && ch.hz <= lo + span);
  return { cw: c.clientWidth, lo, span, placed, inView, all: window.__vibeIsmChannels() };
})())`;

let wsC;
try {
  await sleep(3000);
  const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
  wsC = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.exception?.description ?? r.result?.exceptionDetails?.text; };
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(SHOTS, name); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if (await ev(x)) return true; await sleep(250); } return false; };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Page.addScriptToEvaluateOnNewDocument', { source: INJECT });
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
  await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
  await until(`!!document.querySelector('#audioGate button')`, 15000);
  {
    const r = JSON.parse(await ev(`JSON.stringify(document.querySelector('#audioGate button').getBoundingClientRect())`));
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  }
  ok(await until(`!!(window.__vibeWf && window.__vibeWf()) && !!window.__vibeIsmChannels`, 15000), 'the page is up');
  ok(await ev(`window.__vibeIsmChannels().length === 0 && !(window.__vibeWf().wf.knownPlaced || []).some(p => p.sig.src === 'ism')`), 'before ISM: no channel labels (WFM 96.1)');
  if (process.env.ISM_LABELS_BEFORE) console.log('   screenshot', await shot(`${PREFIX}-before-wfm.png`));

  await ev(`document.getElementById('mMode')?.click()`); await sleep(700);
  await ev(`(() => { const b = [...document.querySelectorAll('.mModeOpt')].find(x => x.textContent.trim() === 'ISM'); b && b.click(); return !!b; })()`);
  ok(await until(`!!document.getElementById('ismBox') && !document.getElementById('ismBox').hidden`, 8000), 'the ISM box opens');
  await until(`/433|868|915/.test(document.getElementById('ismBandName')?.textContent || '')`, 8000);
  await ev(`(() => { document.getElementById('ismBands')?.click(); const r = document.querySelector('#ismBandList .ismBandRow[data-id="868"]'); r?.click(); return !!r; })()`);
  ok(await until(`/868/.test(document.getElementById('ismBandName')?.textContent || '')`, 10000), 'on the 868 band');
  ok(await until(`window.__vibeIsmChannels().length === 19`, 10000), `the report's 19 channels reach the label layer (${await ev(`window.__vibeIsmChannels().length`)})`);
  ok(await ev(`window.__vibeIsmChannels().filter(c => c.heard).map(c => c.label).join() === 'MeshCore 868.163'`), 'the one heard: MeshCore 868.163');
  // the capture's view settles on the band (the hold is ISM's: zoom is the whole band)
  await until(`(() => { const s = ${STATE}; return s && JSON.parse(s).inView.length >= 10; })()`, 10000);
  await sleep(1500);

  const check = (tag, s, { phone = false } = {}) => {
    const ism = s.placed.filter((p) => p.src === 'ism');
    ok(ism.length >= Math.min(s.inView.length, phone ? 6 : 12), `${tag}: ${ism.length} of the ${s.inView.length} channels in view labelled (${ism.map((p) => p.text).join(' | ')})`);
    const badX = ism.filter((p) => Math.abs(p.x - p.want) > 1);
    ok(!badX.length, `${tag}: each channel's line at its exact frequency (|x − hzToX| ≤ 1 px)${badX.length ? ' — ' + badX.map((p) => `${p.label} ${p.x.toFixed(1)}≠${p.want.toFixed(1)}`).join(', ') : ''}`);
    ok(ism.every((p) => p.x >= p.lx - 1.5 && p.x <= p.lx + p.w + 1.5), `${tag}: each box over its own channel`);
    let over = 0; const pairs = [];
    for (let i = 0; i < s.placed.length; i++) for (let j = i + 1; j < s.placed.length; j++) {
      const a = s.placed[i], b = s.placed[j];
      const rowsHit = a.row < b.row + b.span && b.row < a.row + a.span;
      if (rowsHit && a.lx < b.lx + b.w - 0.5 && b.lx < a.lx + a.w - 0.5) { over++; pairs.push(`${a.text}/${b.text}`); }
    }
    ok(over === 0, `${tag}: no two label boxes overlap (bounding boxes, all ${s.placed.length} labels)${pairs.length ? ' — ' + pairs.join(', ') : ''}`);
    ok(s.placed.every((p) => p.lx >= -0.5 && p.lx + p.w <= s.cw + 0.5), `${tag}: no box past the edge (0..${s.cw} px)`);
    ok(ism.some((p) => p.heard && p.hz === 868_163_000) || !s.inView.some((c) => c.heard), `${tag}: the heard channel is labelled`);
    ok(ism.every((p) => [p.label, p.label.replace(/^\S+(?: APRS)?/, (w) => ({ MeshCore: 'MC', Meshtastic: 'MT', LoRaWAN: 'LW', FANET: 'FN', 'LoRa APRS': 'APRS', MeshCom: 'MCM', LoRa: 'LoRa' }[w] || w)), p.label.replace(/^.* /, '')].includes(p.text)),
       `${tag}: every text the full label, its short form or the frequency alone — never cut`);
    return ism;
  };

  console.log('── desktop 1280 px ──');
  const d1 = JSON.parse(await ev(STATE));
  const ismD = check('1280 px', d1);
  ok(ismD.filter((p) => p.text === p.label).length >= ismD.length * 0.5, `1280 px: mostly full names (${ismD.filter((p) => p.text === p.label).length} of ${ismD.length})`);
  console.log('   screenshot', await shot(`${PREFIX}-desktop-default.png`));
  // ★ "black": a near-black palette and solid controls (the web has no chassis; this is its darkest look)
  await ev(`(() => { const p = document.getElementById('palette'); if (p) { p.value = 'Black Hot'; p.dispatchEvent(new Event('change')); } return 1; })()`);
  await sleep(1500);
  console.log('   screenshot', await shot(`${PREFIX}-desktop-black.png`));
  await ev(`(() => { const p = document.getElementById('palette'); if (p) { p.value = 'gqrx'; p.dispatchEvent(new Event('change')); } return 1; })()`);

  console.log('── phone 390 px ──');
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 3, mobile: false });
  await sleep(2500);
  const p1 = JSON.parse(await ev(STATE));
  const ismP = check('390 px', p1, { phone: true });
  ok(p1.span === d1.span, `the same span (ISM holds the whole band) at a third of the width: ${(d1.span / d1.cw).toFixed(0)} → ${(p1.span / p1.cw).toFixed(0)} Hz a px`);
  ok(ismP.some((p) => p.text !== p.label), `390 px: crowded channels take their short forms (${ismP.filter((p) => p.text !== p.label).map((p) => p.text).join(' | ')})`);
  console.log('   screenshot', await shot(`${PREFIX}-phone-default.png`));
  await ev(`(() => { const p = document.getElementById('palette'); if (p) { p.value = 'Black Hot'; p.dispatchEvent(new Event('change')); } return 1; })()`);
  await sleep(1500);
  console.log('   screenshot', await shot(`${PREFIX}-phone-black.png`));
  await ev(`(() => { const p = document.getElementById('palette'); if (p) { p.value = 'gqrx'; p.dispatchEvent(new Event('change')); } return 1; })()`);
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  await sleep(2000);

  console.log('── the map drawer\'s waterfall ──');
  await ev(`document.getElementById('ismMap')?.click()`);
  const view = `[...document.querySelectorAll('.trkView')].find(v => !v.hidden)`;
  const hasWf = await until(`!!${view} && !!${view}.querySelector('.lSwapC') && !${view}.querySelector('.lSwapC').hidden`, 10000);
  if (hasWf) {
    await ev(`${view}.querySelector('.lSwapC').click(); 1`);
    ok(await until(`(window.__vibeMapWf?.()?.marks || 0) >= 10 && document.querySelectorAll('.mapWf .mwLbl').length > 0`, 10000), `the drawer's waterfall shows the channels (${await ev(`window.__vibeMapWf?.()?.marks`)} markers)`);
    await sleep(1500);
    const mw = JSON.parse(await ev(`JSON.stringify((() => { const box = document.querySelector('.mapWf').getBoundingClientRect();
      const ls = [...document.querySelectorAll('.mapWf .mwLbl')].map(l => { const r = l.getBoundingClientRect(); return { t: l.textContent, x0: r.left, x1: r.right, y0: r.top, y1: r.bottom, sw: l.scrollWidth, cw: l.clientWidth }; });
      return { box: { x0: box.left, x1: box.right }, ls }; })())`));
    let over = 0; const pairs = [];
    for (let i = 0; i < mw.ls.length; i++) for (let j = i + 1; j < mw.ls.length; j++) {
      const a = mw.ls[i], b = mw.ls[j];
      if (a.x0 < b.x1 - 0.5 && b.x0 < a.x1 - 0.5 && a.y0 < b.y1 - 0.5 && b.y0 < a.y1 - 0.5) { over++; pairs.push(`${a.t}/${b.t}`); }
    }
    ok(over === 0, `drawer: no two labels overlap (${mw.ls.length} labels: ${mw.ls.map((l) => l.t).join(' | ')})${pairs.length ? ' — ' + pairs.join(', ') : ''}`);
    ok(mw.ls.every((l) => l.x0 >= mw.box.x0 - 0.5 && l.x1 <= mw.box.x1 + 0.5), 'drawer: every label inside the panel');
    ok(mw.ls.every((l) => l.sw <= l.cw + 1), 'drawer: no label\'s text clipped inside its box (measured in its own font)');
    ok(mw.ls.some((l) => /^(MeshCore|MC) Ch\d+$/.test(l.t)) && !mw.ls.some((l) => /\d{3}\.\d{3}/.test(l.t)), 'drawer (b100): channels named "MeshCore Ch1" / "MC Ch1", no frequencies (the span line says them)');
    console.log('   screenshot', await shot(`${PREFIX}-drawer-desktop.png`));
    await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 3, mobile: false });
    await sleep(2500);
    const mp = JSON.parse(await ev(`JSON.stringify((() => { const box = document.querySelector('.mapWf')?.getBoundingClientRect();
      const ls = [...document.querySelectorAll('.mapWf .mwLbl')].map(l => { const r = l.getBoundingClientRect(); return { t: l.textContent, x0: r.left, x1: r.right, y0: r.top, y1: r.bottom, sw: l.scrollWidth, cw: l.clientWidth }; });
      return { box: box ? { x0: box.left, x1: box.right } : null, ls }; })())`));
    if (mp.box) {
      let o2 = 0;
      for (let i = 0; i < mp.ls.length; i++) for (let j = i + 1; j < mp.ls.length; j++) { const a = mp.ls[i], b = mp.ls[j]; if (a.x0 < b.x1 - 0.5 && b.x0 < a.x1 - 0.5 && a.y0 < b.y1 - 0.5 && b.y0 < a.y1 - 0.5) o2++; }
      ok(o2 === 0 && mp.ls.every((l) => l.x0 >= mp.box.x0 - 0.5 && l.x1 <= mp.box.x1 + 0.5 && l.sw <= l.cw + 1), `drawer at 390 px: ${mp.ls.length} labels, none overlapping, none outside or clipped (${mp.ls.map((l) => l.t).join(' | ')})`);
      console.log('   screenshot', await shot(`${PREFIX}-drawer-phone.png`));
    } else console.log('   (the drawer is not shown at 390 px on this layout)');
    await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
    await sleep(1000);
    await ev(`(() => { const v = ${view}; v?.querySelector('.trkClose, [data-act="close"], .vtl-close')?.click(); return 1; })()`);
  } else console.log('   (no drawer waterfall on this stack)');
  await ev(`(() => { for (const v of document.querySelectorAll('.trkView:not([hidden])')) v.querySelector('.trkClose, [aria-label="Close map"], [aria-label="CLOSE MAP"]')?.click(); return 1; })()`);
  await sleep(800);

  // ★★★ b100 ONE MAP AT A TIME (Stuart 11-29: in ISM the mesh map stayed in front of the AIR & SEA map a DSC card asked for)
  console.log('── one map at a time ──');
  {
    const up = `[...document.querySelectorAll('.trkView')].filter(v => !v.hidden).map(v => v.querySelector('.ttl')?.textContent || '?')`;
    await ev(`document.getElementById('ismMap')?.click(); 1`);
    ok(await until(`(${up}).length === 1 && /mesh nodes/.test((${up})[0])`, 10000), `the mesh map open (${await ev(`JSON.stringify(${up})`)})`);
    // ★★★ 11-30 VIEWS' AIR & SEA (the viewer) opens in ITS OWN TAB now (viewTab.ts): the mesh map here stays the one map up
    const before = await pageIds(dbg);
    await send('Runtime.evaluate', { expression: `document.getElementById('avMapBtn')?.click(); 1`, userGesture: true });
    const vt = await newTab(dbg, before, 8000);
    ok(!!vt && /\?view=airsea$/.test(vt.url), `VIEWS' AIR & SEA opens the viewer in its own tab (${vt?.url})`);
    await sleep(1000);
    ok(await ev(`(${up}).length === 1 && /mesh nodes/.test((${up})[0])`), `…the mesh map stays the one map up here (${await ev(`JSON.stringify(${up})`)})`);
    ok(await ev(`!!document.getElementById('ismBox') && !document.getElementById('ismBox').hidden`), '…and the radio is still in ISM');
    if (vt) {
      const V = await attachTab(dbg, vt);
      ok(await V.until(`${VIEWER_UP} && /AVIATION & MARITIME/.test(document.querySelector('.trkView:not([hidden]) .ttl')?.textContent || '')`, 15000), 'the tab shows the AIR & SEA viewer');
      await V.close();
    }
    await ev(`(() => { for (const v of document.querySelectorAll('.trkView:not([hidden])')) v.querySelector('.exit')?.click(); return 1; })()`);
    await sleep(800);
  }

  console.log('── leaving ISM ──');
  await ev(`document.getElementById('ismExit')?.click(); 1`);
  ok(await until(`document.getElementById('ismBox')?.hidden !== false`, 8000), 'ISM left');
  ok(await until(`window.__vibeIsmChannels().length === 0 && !(window.__vibeWf().wf.knownPlaced || []).some(p => p.sig.src === 'ism') && !(window.__vibeWf().wf.knownSignals || []).some(s => s.src === 'ism')`, 6000),
     'outside ISM: every channel label gone');
  if (process.env.ISM_LABELS_AFTER) console.log('   screenshot', await shot(`${PREFIX}-after-exit.png`));
} catch (e) {
  ok(false, `threw: ${e?.stack || e}`);
} finally {
  clearTimeout(watchdog);
  try { wsC?.close(); } catch {}
  console.log(`\ntest-web-ism-labels: ${pass} passed, ${fail} failed`);
  cleanup();
  process.exit(fail ? 1 : 0);
}
