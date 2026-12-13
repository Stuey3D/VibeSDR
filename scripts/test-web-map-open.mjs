// test-web-map-open.mjs — ★★★ b101 12-02 HOW EACH WEB MAP OPENS (Stuart's four rules, b101-map-open):
//   1. AIR & SEA LIVE — the map WITH radio control opens OVER THE WATERFALL in the radio's own page (no new tab).
//   2. AIR & SEA VIEW (VIEWS' AIR & SEA) — "map in new tab with standard SDR screen in the previous tab": a noopener tab at
//      ?view=airsea, the viewer, no radio there; the radio tab exactly as it was (no map, same mode, audio running).
//   3. AMATEUR VIEW — the SAME way: a noopener tab at ?view=amateur, the amateur map, the radio tab as it was.
//   4. The ISM decoder's MAP — like AIR & SEA LIVE: over the waterfall in the radio's page (no new tab).
//   + THE BUG (Stuart 12-02: "why do we have to go through the front door to get the air and sea viewer map now"): the owner
//     shows NO maps on the landing screen (landingLinks off) and both VIEW tabs still open, straight into the map — the
//     landing never booted there. The landing's own MAP button and the directory's ?open=map still obey the setting.
//   + the "Map viewers" limit (mapViewers 1) still applies to a VIEW tab: a second one is refused and lands.
//   + a FRONT DOOR (/?view=airsea, /?view=amateur, no radio spawned): both boot into their map; the viewer reads the door's
//     own /vibeserver/* and the primary radio's /r/<id>/location.
// A real vibeserver from this tree (fake rtl_tcp), the REAL built page, headless Edge with --mute-audio (silent).
//   VIBESERVER_BIN=… node scripts/test-web-map-open.mjs      (exit 3 = not run)   screenshots: $SHOTS (default OS temp)
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { pageIds, newTab, attachTab } from './lib/view-tab.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!BIN || !fs.existsSync(BIN) || !fs.existsSync(EDGE)) { console.log('   not run — VIBESERVER_BIN and Edge needed'); process.exit(3); }
const SHOTS = process.env.SHOTS || os.tmpdir();
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const kids = [], dirs = [];
process.on('exit', () => { for (const k of kids) { try { k.kill('SIGTERM'); } catch {} } for (const d of dirs) { try { fs.rmSync(d, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} } });
const deadline = setTimeout(() => { console.log('   FAIL aborted — the 300 s deadline passed'); process.exit(1); }, 300000);

function seed(dir) {
  for (const d of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, d));
  const g = path.join(dir, 'data', 'gallery'); fs.mkdirSync(g);
  const now = Math.floor(Date.now() / 1000);
  // ★ a VOR map day card: something for the AIR & SEA viewer with no aircraft and no ships
  const body = JSON.stringify({ stations: [] });
  fs.writeFileSync(path.join(g, '20261127-100000-vormap-113m6-1002.json'), body);
  fs.writeFileSync(path.join(g, 'index.jsonl'), JSON.stringify({ f: '20261127-100000-vormap-113m6-1002.json', o: 'background', d: '', p: 'Profile 1', r: 'Test radio',
    bytes: body.length, k: 'vormap', t: now - 3600, title: 'VOR map', hz: 113600000, m: 'am' }) + '\n');
}
const COMMON = { configured: true, name: 'Map open test', locator: 'IO92nh', adminPass: 'mapopen-admin', landingLinks: 'off', landingLinksWhere: 'landing', mapViewers: 1 };

async function radioServer() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-mapopen-r-')); dirs.push(dir); seed(dir);
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ ...COMMON, radios: [{ serial: 'mapopen', label: 'Test radio', enabled: true, configured: true, users: 4 }] }));
  const rtlPort = await freePort(); let port = await freePort(); while (port === rtlPort) port = await freePort();
  kids.push(spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' }));
  await sleep(400);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const srv = spawn('nice', ['-n', '10', BIN, '--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '4'],
                    { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] });
  kids.push(srv);
  for (let i = 0; i < 120; i++) { try { if ((await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).ok) break; } catch {} await sleep(250); }
  return { port, dir, srv };
}
async function doorServer() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-mapopen-d-')); dirs.push(dir); seed(dir);
  let port = 0;
  for (let i = 0; i < 20 && !port; i++) { const p = await freePort(); if (await new Promise((r) => { const s = net.createServer(); s.once('error', () => r(false)); s.listen(p + 1, '127.0.0.1', () => s.close(() => r(true))); })) port = p; }
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ ...COMMON, port, fullMode: true, mapViewers: 5,
    radios: [{ serial: 'mo-a', driver: 'rtlsdr', label: 'A', enabled: true, configured: true, users: 1 }, { serial: 'mo-b', driver: 'rtlsdr', label: 'B', enabled: true, configured: true, users: 1 }] }));
  const env = { ...process.env, VIBESERVER_NO_RADIO_SPAWN: '1', VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const srv = spawn(BIN, [], { env, stdio: ['ignore', fs.openSync(path.join(dir, 'door.log'), 'w'), 'ignore'] });
  kids.push(srv);
  for (let i = 0; i < 120; i++) { try { if ((await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).ok) break; } catch {} await sleep(250); }
  return { port, dir, srv };
}
async function browser(dir) {
  const cdp = await freePort();
  const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', '--disable-popup-blocking', '--autoplay-policy=no-user-gesture-required',
    `--remote-debugging-port=${cdp}`, '--no-first-run', '--no-default-browser-check', `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
  kids.push(edge);
  let list = null;
  for (let i = 0; i < 40 && !list; i++) { await sleep(250); try { list = await (await fetch(`http://127.0.0.1:${cdp}/json/list`)).json(); } catch {} }
  const T = await attachTab(cdp, list.find((t) => t.type === 'page'));
  await T.call('Page.enable');
  // ★ every WebSocket a page opens is counted (a VIEW tab must open none); applies to tabs opened later too? no — per target
  await T.call('Page.addScriptToEvaluateOnNewDocument', { source: `window.__ws=0;const W=window.WebSocket;window.WebSocket=function(u,p){window.__ws++;return new W(u,p);};window.WebSocket.prototype=W.prototype;Object.assign(window.WebSocket,W);` });
  await T.call('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  return { cdp, T, close: () => { T.close(); edge.kill(); } };
}
const shot = async (X, name) => { const r = await X.call('Page.captureScreenshot', { format: 'png' }); if (r.result?.data) fs.writeFileSync(path.join(SHOTS, name), Buffer.from(r.result.data, 'base64')); };
const getJson = async (port, p) => { try { return await (await fetch(`http://127.0.0.1:${port}${p}`)).json(); } catch { return null; } };

// The radio tab's state, as one string — the VIEW keys must leave it exactly so.
const RADIO_STATE = `JSON.stringify({ live: document.getElementById('app')?.classList.contains('live'),
  mapShown: !!document.querySelector('.trkView:not([hidden])'), airsea: !!(window.__vibeAirSea && window.__vibeAirSea()?.open),
  mode: (document.getElementById('mMode')?.textContent || '').trim(), splash: !document.getElementById('splash')?.classList.contains('hidden'),
  menu: !!document.querySelector('#menu.open'), href: location.href })`;
const AUDIO = `(() => { try { return window.__vibeAudio?.debugState()?.ctxState || ''; } catch { return ''; } })()`;

/** Press something in the radio tab that should open a VIEW tab; returns { tab, before, after }. */
async function viewPress(B, expr) {
  const before = await B.T.js(RADIO_STATE);
  const ids = await pageIds(B.cdp);
  await B.T.call('Runtime.evaluate', { expression: expr, userGesture: true, awaitPromise: true });
  const t = await newTab(B.cdp, ids, 10000);
  await sleep(1500);
  const after = await B.T.js(RADIO_STATE);
  return { t, before, after };
}

console.log('── a ONE-radio server, the owner shows NO maps on the landing screen, "Map viewers" 1 ──');
{
  const S = await radioServer();
  const B = await browser(S.dir);
  const u = `http://127.0.0.1:${S.port}`;
  try {
    const vj = await getJson(S.port, '/vibeserver.json');
    ok(vj && vj.landingMaps === false, `the landing flag is off (landingMaps ${vj?.landingMaps})`);

    // ── the landing setting still governs the LANDING and the DIRECTORY's link ──
    await B.T.call('Page.navigate', { url: `${u}/?open=map` });
    await B.T.until(`document.readyState === 'complete'`, 10000); await sleep(3000);
    ok(await B.T.js(`!!document.getElementById('splashAirSea')?.hidden && !document.getElementById('splash').classList.contains('hidden') && !document.querySelector('.trkView:not([hidden])')`) === true,
       'landing: no AIR & SEA MAP button, and the directory\'s ?open=map is still refused (the landing setting governs the landing)');

    // ── onto the radio ──
    await B.T.call('Page.navigate', { url: `${u}/` });
    await B.T.until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
    await B.T.js(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
    if (await B.T.until(`!!document.querySelector('#audioGate button')`, 8000)) {
      const r = JSON.parse(await B.T.js(`JSON.stringify(document.querySelector('#audioGate button').getBoundingClientRect())`));
      const x = r.x + r.width / 2, y = r.y + r.height / 2;
      await B.T.call('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
      await B.T.call('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
    }
    const live = await B.T.until(`document.getElementById('app')?.classList.contains('live') === true`, 20000);
    ok(live, 'the radio page is on the radio');
    await sleep(3000);
    const audio0 = await B.T.js(AUDIO);
    ok(audio0 === 'running', `…its audio context is running (${audio0})`);

    // ── RULE 2: AIR & SEA VIEW ──
    console.log('── rule 2: AIR & SEA VIEW — a new tab, the radio tab untouched ──');
    // the menu open first, as a person presses VIEWS' AIR & SEA from it
    await B.T.js(`document.getElementById('menuBtn')?.click(); true`); await sleep(500);
    const A = await viewPress(B, `window.__vibeOpenAirSeaViewer(); true`);
    ok(!!A.t, `a new tab opened (${A.t?.url || 'none'})`);
    ok(new RegExp(`^${u}/\\?view=airsea$`).test(A.t?.url || ''), '…at this page\'s own address with ?view=airsea');
    const sb = JSON.parse(A.before), sa = JSON.parse(A.after);
    ok(!sa.mapShown && !sa.airsea, 'the radio tab: no map, no overlay opened there');
    ok(sa.live && sa.mode === sb.mode && sa.href === sb.href && !sa.splash, `the radio tab: still on the radio, same mode (${sa.mode}), same address`);
    ok(!sa.menu, 'the radio tab: the menu closed back to the SDR screen');
    ok(await B.T.js(AUDIO) === 'running', 'the radio tab: audio context still running');
    let VA = null;
    if (A.t) {
      VA = await attachTab(B.cdp, A.t);
      ok(await VA.js(`window.opener === null`) === true, 'the VIEW tab has no opener (noopener: its own process)');
      ok(await VA.until(`document.getElementById('splash').classList.contains('hidden') && !!document.querySelector('.trkView:not([hidden])') && !document.getElementById('app').classList.contains('live')`, 15000),
         'the VIEW tab shows the AIR & SEA viewer, no radio there — though the landing shows no map (THE BUG)');
      const vt = await VA.js(`JSON.stringify(window.__vibeViewTab && window.__vibeViewTab())`);
      ok(/"view":"airsea".*"standalone":true.*"splashBooted":false/.test(vt || ''), `…straight in: the landing never booted there (${vt})`);
      ok(await VA.js(`!!window.__vibeAirSea && window.__vibeAirSea()?.open === true && document.querySelectorAll('[data-dial] button:not([hidden])').length === 0`) === true, '…a viewer: no TUNE keys');
      ok(await VA.js(`location.search`) === '?view=airsea', '…the marker kept (a reload is the viewer again)');
      await shot(VA, 'map-open-airsea-view.png');
      const vj2 = await getJson(S.port, '/vibeserver.json');
      ok(vj2 && Number(vj2.listeners) === 1, `the server counts one listener — the radio tab only (${vj2?.listeners})`);
    }

    // ── "Map viewers" 1: a SECOND AIR & SEA view tab is refused, and lands ──
    {
      const ids = await pageIds(B.cdp);
      await B.T.call('Runtime.evaluate', { expression: 'window.__vibeOpenAirSeaViewer(); true', userGesture: true, awaitPromise: true });
      const t2 = await newTab(B.cdp, ids, 10000);
      if (t2) {
        const V2 = await attachTab(B.cdp, t2);
        await sleep(4000);
        ok(await V2.js(`!document.querySelector('.trkView:not([hidden])') && !document.getElementById('splash').classList.contains('hidden')`) === true,
           'a second VIEW tab past "Map viewers" 1 is refused: no map, the landing (the limit still applies)');
        await V2.close();
      } else ok(false, 'a second VIEW tab opened');
    }
    if (VA) { await VA.close(); await sleep(500); }

    // ── RULE 3: AMATEUR VIEW ──
    console.log('── rule 3: AMATEUR VIEW — the same way: a new tab, the radio tab untouched ──');
    const M = await viewPress(B, `window.__vibeOpenDigiMap({ layer: 'spots' }); true`);
    ok(!!M.t, `a new tab opened (${M.t?.url || 'none'})`);
    ok(new RegExp(`^${u}/\\?view=amateur(&|$)`).test(M.t?.url || ''), '…at this page\'s own address with ?view=amateur (the same shape as AIR & SEA)');
    const mb = JSON.parse(M.before), ma = JSON.parse(M.after);
    ok(!ma.mapShown && !ma.airsea && ma.live && ma.mode === mb.mode && ma.href === mb.href && !ma.menu, 'the radio tab: no map, on the radio, same mode, menu closed');
    ok(await B.T.js(AUDIO) === 'running', 'the radio tab: audio context still running');
    if (M.t) {
      const VM = await attachTab(B.cdp, M.t);
      ok(await VM.js(`window.opener === null`) === true, 'the VIEW tab has no opener (noopener)');
      ok(await VM.until(`/Amateur|map/i.test(document.title) && !document.getElementById('app') && !!document.querySelector('canvas, .maplibregl-map, .leaflet-container')`, 20000),
         `the VIEW tab is the amateur map page, no radio page under it (title "${await VM.js('document.title')}")`);
      await shot(VM, 'map-open-amateur-view.png');
      await VM.close();
    }

    // ── RULE 1: AIR & SEA LIVE — over the waterfall, no new tab ──
    console.log('── rule 1: AIR & SEA LIVE — over the waterfall in the radio\'s page ──');
    {
      await B.T.js(`document.getElementById('mMode')?.click()`); await sleep(700);
      const KEY = `[...document.querySelectorAll('.mModeOpt')].find(b => /AIR & SEA/.test(b.textContent.trim()))`;
      const has = await B.T.js(`!!${KEY}`);
      if (!has) console.log(`   (no AIR & SEA LIVE key on this radio — rule 1 not run here; mode menu: ${await B.T.js(`[...document.querySelectorAll('.mModeOpt')].map(b => b.textContent.trim()).join(' | ')`)})`);
      else {
        const ids = await pageIds(B.cdp);
        await B.T.call('Runtime.evaluate', { expression: `${KEY}.click(); true`, userGesture: true });
        ok(await B.T.until(`!!window.__vibeAirSea && window.__vibeAirSea()?.open === true && !!document.querySelector('.trkView:not([hidden])')`, 15000),
           'AIR & SEA LIVE: the map opens in the radio\'s own page');
        // ★★★ 12-09 (Stuart, GitHub #86) NOTHING TAKEN ON ENTRY: no mode yet, TUNE open by itself with the question
        ok(await B.T.js(`!window.__vibeAirSea()?.mode`) === true, '…nothing tuned on entry: the radio is where it was');
        ok(await B.T.until(`(document.querySelector('.tuneAsk:not([hidden])')?.textContent || '') === 'Use this radio to decode?'`, 5000),
           '…TUNE opens by itself asking "Use this radio to decode?"');
        await B.T.js(`document.querySelector('.tunePop [data-tune]:not([aria-disabled])')?.click(); 1`);
        ok(await B.T.until(`!!window.__vibeAirSea()?.mode`, 15000), '…a row picked: the mode starts');
        ok(await B.T.js(`!document.querySelector('.tuneAsk:not([hidden])')`) === true, '…and the question is gone (later opens of TUNE are the plain list)');
        ok(await B.T.js(`document.getElementById('app').classList.contains('live') && !!window.__vibeAirSea()?.mode`) === true, `…live, tuned to ${await B.T.js('window.__vibeAirSea()?.mode')}`);
        ok(!(await newTab(B.cdp, ids, 2500)), '…and no new tab');
        await shot(B.T, 'map-open-airsea-live.png');
        await B.T.js(`[...document.querySelectorAll('.trkView:not([hidden]) button')].find(b => /^EXIT/.test(b.textContent.trim()))?.click(); true`);
        await sleep(2000);
      }
    }

    // ── RULE 4: the ISM decoder's MAP — over the waterfall, no new tab ──
    console.log('── rule 4: the ISM decoder\'s MAP — over the waterfall in the radio\'s page ──');
    {
      await B.T.js(`document.getElementById('mMode')?.click()`); await sleep(700);
      const isIsm = await B.T.js(`(() => { const b = [...document.querySelectorAll('.mModeOpt')].find(x => x.textContent.trim() === 'ISM'); b && b.click(); return !!b; })()`);
      const box = isIsm && await B.T.until(`!!document.getElementById('ismBox') && !document.getElementById('ismBox').hidden`, 8000);
      ok(box, 'the ISM box opens');
      if (box) {
        const ids = await pageIds(B.cdp);
        await B.T.call('Runtime.evaluate', { expression: `document.getElementById('ismMap').click(); true`, userGesture: true });
        ok(await B.T.until(`[...document.querySelectorAll('.trkView:not([hidden])')].some(v => /ISM/.test(v.textContent))`, 15000),
           'the ISM MAP opens in the radio\'s own page (the mesh nodes over the waterfall)');
        ok(await B.T.js(`document.getElementById('app').classList.contains('live')`) === true, '…the radio still on');
        ok(!(await newTab(B.cdp, ids, 2500)), '…and no new tab');
        await shot(B.T, 'map-open-ism-map.png');
      }
    }
  } finally { B.close(); S.srv.kill('SIGTERM'); }
}

console.log('── a FRONT DOOR (two radios, none started), no maps on the landing: both VIEW tabs open from the door\'s address ──');
{
  const S = await doorServer();
  const B = await browser(S.dir);
  const u = `http://127.0.0.1:${S.port}`;
  try {
    await B.T.call('Page.navigate', { url: `${u}/?view=airsea` });
    ok(await B.T.until(`document.getElementById('splash').classList.contains('hidden') && !!document.querySelector('.trkView:not([hidden])')`, 15000),
       'door /?view=airsea: the AIR & SEA viewer, though the landing shows no map');
    const vt = await B.T.js(`JSON.stringify(window.__vibeViewTab())`);
    ok(/"splashBooted":false.*"radios":2/.test(vt || ''), `…straight in, the door's radios read (${vt})`);
    const res = await B.T.js(`JSON.stringify(performance.getEntriesByType('resource').map(e => new URL(e.name).pathname).filter(p => /aircraft\\.json|airsea\\/join|location|ais-ships|gallery/.test(p)))`);
    const R = JSON.parse(res || '[]');
    ok(R.some((p) => p === '/vibeserver/airsea/join'), '…its ticket from the door\'s own /vibeserver/airsea/join');
    ok(R.some((p) => p.startsWith('/vibeserver/aircraft.json')) && !R.some((p) => /^\/r\/[^/]+\/vibeserver\/aircraft/.test(p)), '…aircraft from the door\'s /vibeserver/aircraft.json');
    ok(R.some((p) => /^\/r\/[0-9a-z]+\/location$/.test(p)), `…the receiver from the primary radio's /r/<id>/location (${R.filter((p) => /location/.test(p)).join(' ') || 'none'})`);
    await shot(B.T, 'map-open-door-airsea.png');
    await B.T.call('Page.navigate', { url: `${u}/?view=amateur&layer=spots` });
    ok(await B.T.until(`/Amateur|map/i.test(document.title) && !document.getElementById('app') && !!document.querySelector('canvas, .maplibregl-map, .leaflet-container')`, 20000),
       'door /?view=amateur: the amateur map page, though the landing shows no map');
    await shot(B.T, 'map-open-door-amateur.png');
  } finally { B.close(); S.srv.kill('SIGTERM'); }
}
clearTimeout(deadline);
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
