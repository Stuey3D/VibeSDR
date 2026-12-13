// test-setup-rx888-shots.mjs — ★★★ b101 RX888 ONBOARDING + DECODE BY FAMILY, in a real browser (Stuart 12-02).
// The Setup page (vibe_setup_page.h) in headless Edge, SILENT (--mute-audio --disable-audio-output), against a stub server:
// the page's own HTML, a config with an RX888 (and an unlocked RSP), fake benchmarks — and the family plan answered by the
// REAL planner (test-bg-everything with VIBE_EV_PLANQ). No radio, no live server. Asserts what it screenshots:
//   · the banner suggests the preset only where the wide benchmark kept up (and is tappable there), says why otherwise;
//   · the preset sets locked / 32.4 MS/s / 16 200 kHz / VibeAGC locked;
//   · 129.6 MS/s asks first, and a cancel puts 32.4 back;
//   · Decode everything / families show "Not recommended" from a weak box's benchmark, and the families' counts;
//   · an unlocked radio is asked for an RF centre, and what does not fit is "outside range".
//   ★★★ b101-bg-in-range: Decode everything in range — locked range read-only centre/span, the run-or-wait question, the
//   groups (stations, SOS, the band matrix, Enable all following its members), an RTL at 2.4 MS/s on 6 MHz, a locked rate.
// Screenshots (desktop 1280 and phone 390) → ~/Desktop/rx888-onboarding/ (VIBE_SHOTS_DIR to change).
//   VIBE_EV_BIN=<test-bg-everything binary> node scripts/test-setup-rx888-shots.mjs     (exit 3 = not run)
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const EVBIN = process.env.VIBE_EV_BIN || path.join(process.env.TMPDIR || '/tmp', 'vibeserver-tests/test-bg-everything');
if (![EDGE, EVBIN].every((f) => fs.existsSync(f))) { console.log('   not run — Edge and VIBE_EV_BIN (test-bg-everything, built by run-tests) needed'); process.exit(3); }
const OUT = process.env.VIBE_SHOTS_DIR || path.join(os.homedir(), 'Desktop/rx888-onboarding');
fs.mkdirSync(OUT, { recursive: true });
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let pass = 0, fail = 0;
const ok = (c, w) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${w}`); c ? pass++ : fail++; };

const src = fs.readFileSync(path.join(root, 'android/app/src/main/cpp/vibe_setup_page.h'), 'utf8');
const PAGE = src.match(/kVibeSetupPage = R"HTML\(([\s\S]*?)\)HTML"/)[1];

// ── the stub server ─────────────────────────────────────────────────────────────────────────────────────────────────
const RX = '0009070201012B2F', RSP = '2305027C3A', RTL = '00000001';
const radioBase = { enabled: true, configured: true, users: 4, landingFreq: 7074000, antenna: 'End-fed half wave', bgDecode: '' };
const CFG = { configured: true, name: 'stuey3d-rx888', port: 8073, decoderSlotsDefault: 128,
  radios: [
    { ...radioBase, serial: RX, driver: 'rx888', label: 'RX888 MkII', mode: 'single', lockFreq: 0, rate: 32400000, agcLock: 0 },
    { ...radioBase, serial: RSP, driver: 'sdrplay', label: 'SDRplay RSPdx', mode: 'single', lockFreq: 0, rate: 8000000, users: 1 },
    { ...radioBase, serial: RTL, driver: 'rtlsdr', label: 'RTL-SDR Blog V4', mode: 'single', lockFreq: 0, rate: 2400000, users: 1 },   // ★ b101-bg-in-range
  ] };
let SCEN = 'fast';   // ★ which benchmark the box answers with
const row = (id, pct) => ({ id, label: id, rate: 48000, pct, grade: pct > 70 ? 'red' : 'green', thread: 'decoder', threads: {} });
const BENCH = {
  fast: { v: 1, at: 1764700000, cores: 16, rows: [row('dec_dsc', 0.3), row('dec_navtex', 0.3), row('dec_ft8band', 1.6), row('dec_cwskim', 0.8),
            row('dec_rttyskim', 0.5), row('dec_pskskim', 0.4), row('dec_jtty', 0.6), row('dec_hfdl', 0.5), row('dec_wefax', 0.3),
            row('dec_rtty', 0.2), row('dec_ndb', 2.0), row('dec_sstv', 0.4)],
          wide: { [RX]: { at: 1764700000, rate: 32400000, driver: 'rx888', label: 'RX888 MkII', usb: { ok: true, deliveredPct: 100, usbDrops: 0, iqDrops: 0 },
                          capture: { lockedMaxHz: 32400000, fullMaxHz: 0, headroomPct: 70, rates: [{ hz: 32400000, lockedOk: true, lockedHottestPct: 38, lockedThread: 'vibe-dsp', fixedPct: 30, perListenerPct: 1.2, lockedUsers: 10, fullOk: false, fullHottestPct: -1 }] } } } },
  weak: { v: 1, at: 1764700000, cores: 4, rows: [row('dec_dsc', 1), row('dec_navtex', 1), row('dec_ft8band', 6), row('dec_cwskim', 3),
            row('dec_rttyskim', 2), row('dec_pskskim', 2), row('dec_jtty', 3), row('dec_hfdl', 2.5), row('dec_wefax', 1.5),
            row('dec_rtty', 1), row('dec_ndb', 8), row('dec_sstv', 1.5)],
          wide: { [RX]: { at: 1764700000, rate: 32400000, driver: 'rx888', label: 'RX888 MkII', usb: { ok: true, deliveredPct: 100 },
                          capture: { lockedMaxHz: 0, fullMaxHz: 0, headroomPct: 70, rates: [{ hz: 32400000, lockedOk: false, lockedHottestPct: 94, lockedThread: 'vibe-dsp', fixedPct: 90, perListenerPct: 4, lockedUsers: 1, fullOk: false, fullHottestPct: -1 }] } } } },
  none: { v: 0 },
};
const hardware = (serial) => {
  const rx = serial === RX, rtl = serial === RTL;
  return { driver: rx ? 'rx888' : rtl ? 'rtlsdr' : 'sdrplay', present: true, configured: true,
    rates: rx ? [32400000, 64800000] : rtl ? [1024000, 2048000, 2400000] : [2000000, 4000000, 6000000, 8000000],
    gains: [], radio: rx ? { driver: 'rx888', rx888: { fw: 'v0.1.0', fwSource: 'pinned', adcRate: 64800000, clockHz: 64800000, att: 0, vga: 21.8, agc: true, peakDbfs: -14.2, clips: 0, convDrops: 0, usbDrops: 0 } } : { driver: 'sdrplay' },
    // ★★★ b101-bg-in-range offered on every radio (an unlocked one types its centre)
    bgEverything: { offered: true, hf: true, locked: rx, wholeHf: rx, on: false, why: '', rateLock: false, rateFixed: false, lockedWait: false,
                    centre: rx ? 16200000 : 0, rate: rx ? 32400000 : rtl ? 2400000 : 8000000, families: [], slots: 128 } };
};
const json = (res, o, code = 200) => { const b = JSON.stringify(o); res.writeHead(code, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' }); res.end(b); };
const server = http.createServer((req, res) => {
  const u = new URL(req.url, 'http://x');
  let p = u.pathname;
  const m = p.match(/^\/r\/([^/]+)(\/.*)$/); const serial = m ? decodeURIComponent(m[1]) : RX; if (m) p = m[2];
  if (p === '/' || p === '/setup' || p === '/vibeserver/setup') { res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' }); res.end(PAGE); return; }
  if (p === '/vibeserver/auth') return json(res, { nonce: 'n0nce' });
  if (p === '/vibeserver/admin-ticket') return json(res, { ticket: 't1ck3t', ttl: 43200 });
  if (p === '/vibeserver/config') return json(res, CFG);
  if (p === '/vibeserver/radios') return json(res, { radios: CFG.radios.map((r, i) => ({ serial: r.serial, mine: i === 0, driver: r.driver })) });
  if (p === '/vibeserver/hardware') return json(res, hardware(serial));
  if (p === '/vibeserver/benchmark') return json(res, { ...BENCH[SCEN], wideOffer: [{ index: 0, serial: RX, driver: 'rx888', label: 'RX888 MkII', current: 32400000, rates: [32400000] }] });
  if (p === '/vibeserver/bgplan') {
    const out = execFileSync(EVBIN, [], { env: { ...process.env, VIBE_EV_PLANQ: `GET ${req.url.replace(/^\/r\/[^/]+/, '')} HTTP/1.1` } }).toString();
    res.writeHead(200, { 'Content-Type': 'application/json' }); res.end(out); return;
  }
  if (p === '/vibeserver/pocket/hello') return json(res, { pocket: false });
  return json(res, {});
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const port = server.address().port;

// ── Edge ─────────────────────────────────────────────────────────────────────────────────────────────────────────────
const dir = fs.mkdtempSync(path.join(process.env.TMPDIR || os.tmpdir(), 'rx888shots-'));
const dbg = 9300 + Math.floor(Math.random() * 500);
const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run',
  '--no-default-browser-check', `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
let wsC, send;
const errors = [];
try {
  let list = null;
  for (let i = 0; i < 40 && !list; i++) { await sleep(250); try { list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json(); } catch { /* starting */ } }
  wsC = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data);
    if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
    if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception ? m.params.exceptionDetails.exception.description : m.params.exceptionDetails.text);
    if (m.method === 'Page.javascriptDialogOpening') DIALOGS.push(m.params.message);
  };
  await new Promise((r) => { wsC.onopen = r; });
  send = (method, params = {}) => new Promise((r) => { const i = ++id; pend.set(i, r); wsC.send(JSON.stringify({ id: i, method, params })); });
  const DIALOGS = [];
  globalThis.DIALOGS = DIALOGS;
  await send('Page.enable'); await send('Runtime.enable');
  const ev = async (expr) => { const r = await send('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true }); return r.result && r.result.result ? r.result.result.value : undefined; };
  const size = (w, h, mobile) => send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: mobile ? 2 : 1, mobile });
  const shot = async (name, sel, w = 1280, h = 900, mobile = false) => {
    await size(w, h, mobile); await sleep(400);
    const clip = await ev(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; e.scrollIntoView({block:'start'});
      const r = e.getBoundingClientRect(); return { x: Math.max(0, r.left - 8), y: r.top + window.scrollY - 8, width: Math.min(r.width + 16, ${w}), height: r.height + 16, scale: 1 }; })()`);
    if (!clip) { ok(false, `${name}: ${sel} on the page`); return; }
    const r = await send('Page.captureScreenshot', { format: 'png', clip, captureBeyondViewport: true });
    fs.writeFileSync(path.join(OUT, name + '.png'), Buffer.from(r.result.data, 'base64'));
    console.log(`   → ${path.join(OUT, name + '.png')}`);
  };
  const load = async (scen) => {
    SCEN = scen;
    await size(1280, 900, false);
    await send('Page.navigate', { url: `http://127.0.0.1:${port}/` }); await sleep(1500);
    await ev(`document.getElementById('pass').value = 'x'; signIn(); 1`); await sleep(1500);
    await ev(`(() => { const b = document.querySelector('#radioTabs button[data-i="0"]'); if (b) b.click(); return !!b; })()`); await sleep(1500);
    await ev(`(() => { for (const c of document.querySelectorAll('.card.sec')) if (c.id === 'bgCard' || c.id === 'radioHwCard') secToggle(c, true); return 1; })()`);
    await sleep(700);
    await masterOn();
  };
  // ★★★ b101-bg-in-range Background Decoding is the master: everything else is under it
  const masterOn = async () => { await ev(`(() => { const m = document.getElementById('bgOn'); if (!m.checked) m.click(); return 1; })()`); await sleep(500); };
  const val = (id) => ev(`(document.getElementById(${JSON.stringify(id)}) || {}).value`);

  // ── 1. a fast box: suggested, tap applies ──
  console.log('── a box the wide benchmark says keeps up ──');
  await load('fast');
  await ev(`document.getElementById('bgOn').click(); 1`); await sleep(500);
  ok(await ev(`!document.getElementById('bgOn').checked && document.getElementById('bgBody').classList.contains('hide')`), 'master off: everything under Background Decoding folded away');
  await shot('00-master-off-desktop', '#bgCard');
  await masterOn();
  ok(await ev(`!document.getElementById('bgBody').classList.contains('hide')`), 'master on: the flow beneath it');
  ok(await ev(`!document.getElementById('rx888Onboard').classList.contains('hide')`), 'the RX888 tab shows the onboarding panel');
  ok(await ev(`document.getElementById('rx888Banner').classList.contains('rxGo') && /Suggested: Locked range, 0–32 MHz, 16\\.2 MHz centre/.test(document.getElementById('rx888Banner').textContent)`),
     'banner: suggested, tappable');
  await shot('01-banner-suggested-desktop', '#rx888Onboard');
  await shot('02-banner-suggested-phone', '#rx888Onboard', 390, 844, true);
  await ev(`document.getElementById('rx888Banner').click(); 1`); await sleep(500);
  ok(await val('rate') === '32400000' && await val('lockFreq') === '16200' && await ev(`radio().mode === 'locked' && radio().agcLock === 1 && document.getElementById('gainAgcLock').checked`),
     'tapped: locked range, 32.4 MS/s, 16 200 kHz, VibeAGC locked on');
  ok(await ev(`document.getElementById('rx888PresetBtn').classList.contains('on')`), 'the preset button reads on');
  await shot('03-preset-applied-desktop', '#rx888Onboard');
  await shot('04-preset-applied-phone', '#rx888Onboard', 390, 844, true);
  ok(await ev(`/0–32\\.4 MHz — ADC 64\\.8 MS\\/s \\(recommended\\)/.test(document.querySelector('#rate option[value="32400000"]').textContent)`), 'the rate list in ADC words');
  // ── 129.6: cancel, then accept ──
  await send('Page.setInterceptFileChooserDialog', { enabled: false });
  wsC.addEventListener('message', (e) => { const m = JSON.parse(e.data); if (m.method === 'Page.javascriptDialogOpening') send('Page.handleJavaScriptDialog', { accept: globalThis.ACCEPT === true }); });
  globalThis.ACCEPT = false;
  await ev(`(() => { const s = document.getElementById('rate'); s.value = '64800000'; s.dispatchEvent(new Event('change')); return 1; })()`); await sleep(400);
  ok(DIALOGS.length === 1 && /very hot/.test(DIALOGS[0]) && /stronger cooling/.test(DIALOGS[0]), '129.6 MS/s asks first (heat, cooling)');
  ok(await val('rate') === '32400000', '…cancel: back on 32.4 MS/s');
  globalThis.ACCEPT = true;
  await ev(`(() => { const s = document.getElementById('rate'); s.value = '64800000'; s.dispatchEvent(new Event('change')); return 1; })()`); await sleep(400);
  ok(DIALOGS.length === 2 && await val('rate') === '64800000', '…OK: 129.6 MS/s kept');
  await shot('05-rate-129-desktop', '#rateRow');
  await ev(`(() => { const s = document.getElementById('rate'); s.value = '32400000'; s.dispatchEvent(new Event('change')); return 1; })()`);
  // ── ★★★ b101-bg-in-range Decode everything in range on the RX888's locked range (a fast box) ──
  await ev(`(() => { const i = document.getElementById('bgEverything'); if (!i.checked) i.click(); return 1; })()`); await sleep(1500);
  ok(await ev(`!document.getElementById('bgFamCentreRO').classList.contains('hide') && document.getElementById('bgFamCentreRO').textContent === '16200'
               && document.getElementById('bgFamCentre').classList.contains('hide')`), 'locked range: RF centre 16200 kHz shown read-only');
  ok(await ev(`!document.getElementById('bgFamRateRO').classList.contains('hide') && /32\\.4 MS\\/s/.test(document.getElementById('bgFamRateRO').textContent)`), '…and its span, read-only');
  const sumFast = await ev(`document.getElementById('bgFamSum').textContent`);
  ok(/\d+ decoders in \d+ VFOs/.test(sumFast) && !/Not recommended/.test(sumFast), `everything in range on a 16-core box: ${sumFast.slice(0, 90)}`);
  ok(await ev(`document.getElementById('bgEvNotRec').classList.contains('hide')`), 'Decode everything in range: no badge on a fast box');
  ok(await ev(`!document.getElementById('bgAskLocked').classList.contains('hide') && document.getElementById('bgAskInRange').classList.contains('hide')
               && /The decoders selected will use \\d+ VFOs\\. Run them while people are listening, or wait until listeners leave and use their slots\\?/.test(document.getElementById('bgAskLockedQ').textContent)`),
     'locked range: the run-or-wait question with N from the plan; no in-range tick');
  // ★ groups: open HFDL, DSC and the band matrix
  await ev(`(() => { for (const g of ['hfdl','dsc','wefax','bands']) { const b = document.querySelector('button[data-tog="'+g+'"]'); if (b) b.click(); } return 1; })()`); await sleep(400);
  ok(await ev(`!!document.querySelector('[data-grp-row="hfdl"] input[data-st="Shannon"]') && !!document.querySelector('[data-grp-row="wefax"] .famSt')`), 'HFDL and WEFAX drawn station by station');
  ok(await ev(`!!document.querySelector('[data-grp-row="dsc"] .sosTag') && !document.querySelector('[data-grp-row="dsc"] input[data-st]')`), 'DSC by frequency, SOS-marked');
  ok(await ev(`!!document.querySelector('[data-grp-row="bands"] input[data-mcol="ft8"]') && !!document.querySelector('[data-grp-row="bands"] input[data-brow="40m"]')`), 'amateur band skimming: the matrix, FT8 column master, 40 m row');
  // ★ untick one HFDL station → the HFDL header unticks; re-tick → ticked
  await ev(`document.querySelector('[data-grp-row="hfdl"] input[data-st="Agana (Guam)"]').click(); 1`); await sleep(1200);
  ok(await ev(`!document.querySelector('input[data-grp="hfdl"]').checked && !document.querySelector('input[data-st="Agana (Guam)"]').checked`), 'Guam unticked: its tick and "Enable all" untick');
  await shot('15-in-range-locked-desktop', '#bgEvBox');
  await shot('16-in-range-locked-phone', '#bgEvBox', 390, 844, true);
  await ev(`document.querySelector('[data-grp-row="hfdl"] input[data-st="Agana (Guam)"]').click(); 1`); await sleep(1200);
  ok(await ev(`document.querySelector('input[data-grp="hfdl"]').checked`), '…re-ticked: "Enable all" ticked again');
  await ev(`document.querySelector('input[data-mcol="ft8"]').click(); 1`); await sleep(1200);
  ok(await ev(`[...document.querySelectorAll('[data-grp-row="bands"] input[data-cat="ft8"]')].every(i => !i.checked) && !document.querySelector('input[data-mcol="ft8"]').checked`), 'FT8 column master: FT8 off on every band');
  await ev(`document.querySelector('input[data-mcol="ft8"]').click(); 1`); await sleep(1200);
  await shot('17-question-locked-desktop', '#bgEvAsk');
  // ★★★ the band × mode table FITS the card: no sideways scroll at ~800 px or a 375 px phone, every mode column's tick visible
  for (const [w, mob] of [[800, false], [375, true]]) {
    await size(w, 900, mob); await sleep(500);
    const fit = await ev(`(() => { const box = document.getElementById('bgEvBox'), g = document.querySelector('[data-grp-row="bands"]');
      const br = box.getBoundingClientRect();
      const ins = [...g.querySelectorAll('input[data-mcol], input[data-item]')];
      const cols = [...g.querySelectorAll('input[data-mcol]')].length;
      const outside = ins.filter(i => { const r = i.getBoundingClientRect(); return r.right > br.right + 0.5 || r.left < br.left - 0.5; }).length;
      return { boxOk: box.scrollWidth <= box.clientWidth, docOk: document.documentElement.scrollWidth <= window.innerWidth, cols, outside, n: ins.length }; })()`);
    ok(fit.boxOk && fit.docOk && fit.outside === 0 && fit.cols >= 10,
       `${w} px: the section has no sideways scroll and all ${fit.cols} mode columns' ${fit.n} ticks are inside the card (${fit.outside} outside)`);
  }
  await shot('21-band-table-800', '[data-grp-row="bands"]', 800, 900, false);
  await shot('22-band-table-phone-375', '[data-grp-row="bands"]', 375, 844, true);

  // ── 2. a weak box: not suggested, badges ──
  console.log('── a box the wide benchmark says is too slow ──');
  await load('weak');
  ok(await ev(`!document.getElementById('rx888Banner').classList.contains('rxGo') && /not suggested on this machine/.test(document.getElementById('rx888Banner').textContent) && /94% of a core/.test(document.getElementById('rx888Banner').textContent)`),
     'banner: not suggested, the measured 94 %');
  ok(await ev(`!document.getElementById('rx888PresetBtn').disabled`), 'the preset is still there');
  await shot('08-banner-too-slow-desktop', '#rx888Onboard');
  await shot('09-banner-too-slow-phone', '#rx888Onboard', 390, 844, true);
  await ev(`document.getElementById('rx888PresetBtn').click(); 1`); await sleep(1200);
  ok(await ev(`!document.getElementById('bgEvNotRec').classList.contains('hide') && /Not recommended on this box: by the benchmark.s figures it needs about \\d+% of one core/.test(document.getElementById('bgEvWhyNot').textContent)`),
     'Decode everything in range: Not recommended, the reason in CPU %');
  ok(await ev(`!document.getElementById('bgEverything').disabled`), '…still clickable');
  await ev(`(() => { const i = document.getElementById('bgEverything'); if (!i.checked) i.click(); return 1; })()`); await sleep(1500);
  ok(await ev(`/Recommended here: waiting until listeners leave/.test(document.getElementById('bgAskAdvice').textContent)`), 'a Pi-class box: waiting recommended under the question');

  // ── 3. not measured ──
  console.log('── a box not measured yet ──');
  await load('none');
  ok(await ev(`/Not suggested yet/.test(document.getElementById('rx888Banner').textContent) && !!document.querySelector('#rx888Banner a[data-rxgo="bench"]')`), 'banner: not measured, a link to the wide benchmark');
  await shot('12-banner-unmeasured-desktop', '#rx888Onboard');

  // ── 4. an unlocked RSP: RF centre and rate typed, outside range counted ──
  console.log('── an unlocked radio (RSP, 8 MS/s) ──');
  SCEN = 'fast';
  await ev(`(() => { const b = document.querySelector('#radioTabs button[data-i="1"]'); if (b) b.click(); return !!b; })()`); await sleep(1500);
  await ev(`(() => { for (const c of document.querySelectorAll('.card.sec')) if (c.id === 'bgCard') secToggle(c, true); return 1; })()`);
  await masterOn();
  ok(await ev(`document.getElementById('rx888Onboard').classList.contains('hide')`), 'no RX888 panel on the RSP');
  ok(await ev(`!document.getElementById('bgFamCentre').classList.contains('hide') && !document.getElementById('bgFamRate').classList.contains('hide')`), 'an unlocked radio types its RF centre and picks its rate');
  ok(await ev(`document.getElementById('bgAskLocked').classList.contains('hide') && !document.getElementById('bgAskInRange').classList.contains('hide')`), '…and is asked the in-range question, not run-or-wait');

  // ── 5. ★★★ an RTL at 2.4 MS/s, RF centre 6 MHz (Stuart's example) ──
  console.log('── an RTL, 2.4 MS/s, RF centre 6 MHz ──');
  await ev(`(() => { const b = document.querySelector('#radioTabs button[data-i="2"]'); if (b) b.click(); return !!b; })()`); await sleep(1500);
  await ev(`(() => { for (const c of document.querySelectorAll('.card.sec')) if (c.id === 'bgCard') secToggle(c, true); return 1; })()`);
  await masterOn();
  ok(await ev(`!document.getElementById('bgEvBox').classList.contains('hide')`), 'Decode everything in range is offered on an RTL');
  await ev(`(() => { const i = document.getElementById('bgFamCentre'); i.value = '6000'; i.dispatchEvent(new Event('input')); const s = document.getElementById('bgFamRate'); s.value = '2400000'; s.dispatchEvent(new Event('change'));
              const e = document.getElementById('bgEverything'); if (!e.checked) e.click(); return 1; })()`); await sleep(1800);
  await ev(`(() => { for (const g of ['bands','hfdl','dsc']) { const b = document.querySelector('button[data-tog="'+g+'"]'); if (b && b.getAttribute('aria-expanded') !== 'true') b.click(); } return 1; })()`); await sleep(400);
  ok(await ev(`['ft8','ft4','js8','wspr','cw','rttyham'].every(m => !!document.querySelector('input[data-item="'+m+':40m"]'))`), '40 m FT8, FT4, JS8, WSPR, CW, RTTY listed');
  ok(await ev(`!!document.querySelector('input[data-item="dsc:6312"]') && !!document.querySelector('[data-grp-row="hfdl"] input[data-item]') && !document.querySelector('input[data-item="ft8:20m"]')`), '…DSC 6312 and HFDL; 20 m not');
  await shot('18-rtl-6mhz-desktop', '#bgCard');
  await shot('19-rtl-6mhz-phone', '#bgEvBox', 390, 844, true);
  // ★ the rate locked in the hardware section: greyed at that rate
  await ev(`(() => { const c = document.getElementById('rateLock'); if (!c.checked) c.click(); c.dispatchEvent(new Event('change')); return 1; })()`); await sleep(800);
  ok(await ev(`document.getElementById('bgFamRate').classList.contains('hide') && !document.getElementById('bgFamRateRO').classList.contains('hide') && /locked under This radio/.test(document.getElementById('bgFamRateHint').textContent)`),
     'rate locked in the hardware section: the flow\'s rate greyed at it');
  await shot('20-rtl-rate-locked-desktop', '#bgFamRateRow');
  ok(errors.length === 0, 'no script errors' + (errors.length ? ': ' + errors.slice(0, 3).join(' | ') : ''));
} finally {
  try { wsC && wsC.close(); } catch { /* gone */ }
  edge.kill('SIGKILL'); server.close();
  try { fs.rmSync(dir, { recursive: true, force: true }); } catch { /* temp */ }
}
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
