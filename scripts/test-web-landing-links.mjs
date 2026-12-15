// test-web-landing-links.mjs — ★★ V12 beta98 MAPS AND GALLERY ON THE LANDING SCREEN AND THE DIRECTORY (Stuart 11-28: "sharing
// and maps need an option for showing the gallery and map buttons on the landing screen, and I am thinking of adding a direct
// link in the directory too"). A real vibeserver from this tree on the fake dongle, the REAL built page, headless Edge with
// --mute-audio (silent). For each owner setting (landingLinks × landingLinksWhere × "Everyone may see the gallery"):
//   · the server publishes the resolved flags in vibeserver.json AND /vibeserver/radios: landingMaps, landingGallery,
//     dirMaps, dirGallery (vibe_landing_viewers.h);
//   · the landing draws AIR & SEA MAP / GALLERY exactly as they say;
//   · nothing to show → every flag false (a directory link never opens an empty viewer);
//   · the directory's links land: /?open=gallery opens the gallery viewer, /?open=map the AIR & SEA viewer, with no radio
//     (no WebSocket); a link to a viewer the owner does not show leaves the landing and says so; the URL is cleaned.
// Screenshots: $SHOTS (default: the OS temp dir).  usage: VIBESERVER_BIN=… node scripts/test-web-landing-links.mjs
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
const SHOTS = process.env.SHOTS || os.tmpdir();
fs.mkdirSync(SHOTS, { recursive: true });
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const kids = [], dirs = [];
process.on('exit', () => { for (const k of kids) { try { k.kill('SIGTERM'); } catch {} } for (const d of dirs) { try { fs.rmSync(d, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} } });
const deadline = setTimeout(() => { console.log('   FAIL aborted — the 300 s deadline passed'); process.exit(1); }, 300000);

async function server(tag, cfgExtra, { items = true } = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `vs-llinks-${tag}-`)); dirs.push(dir);
  for (const d of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, d));
  const g = path.join(dir, 'data', 'gallery'); fs.mkdirSync(g);
  const now = Math.floor(Date.now() / 1000);
  let index = '';
  if (items) {
    const add = (f, body, row) => { fs.writeFileSync(path.join(g, f), body); index += JSON.stringify({ f, o: 'background', d: '', p: 'Profile 1', r: 'Test radio', bytes: body.length, ...row }) + '\n'; };
    /* ★ The names carry the item's UTC stamp, and the server judges a VOR day card fresh BY ITS NAME (7 days — local_sdr_shim
     *  landing offer, 12-03): a fixed 20261127 name went stale on 12-04 and every "maps" case failed. Stamped from now. */
    const stamp = (t) => new Date(t * 1000).toISOString().replace(/[-:]/g, '').replace('T', '-').slice(0, 15);
    add(`${stamp(now - 4 * 3600)}-navtex-518k0-1001.txt`, 'ZCZC GA01\nLANDING LINKS TEST MESSAGE\nNNNN\n', { k: 'navtex', t: now - 4 * 3600, title: 'NAVTEX GA01', hz: 518000, m: 'usb' });
    // ★ a VOR map day card: something on the AIR & SEA map with no aircraft and no ships (the map's "VOR stations")
    add(`${stamp(now - 3600)}-vormap-113m6-1002.json`, JSON.stringify({ stations: [] }), { k: 'vormap', t: now - 3600, title: 'VOR map', hz: 113600000, m: 'am' });
  }
  fs.writeFileSync(path.join(g, 'index.jsonl'), index);
  const { feed, radioPin, door, ...cfgRest } = cfgExtra;
  // ★ an aircraft feed waiting for a BaseStation sender on a local port: something on the AIR & SEA map that is not the gallery's
  if (feed) cfgRest.aircraftFeeds = JSON.stringify([{ fmt: 'sbs', dir: 'listen', port: await freePort(), label: 'hfdl', name: 'Test feed' }]);
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Landing links test', adminPass: 'llinks-admin', ...cfgRest,   // ★ no top-level "pin" unless a case sets one (a hand-written file)
    radios: [{ serial: 'llinks', label: 'Test radio', enabled: true, configured: true, users: 4, rate: 2048000, ...(radioPin ? { pin: radioPin } : {}) }] }));
  if (feed || door) {
    // ★ a FRONT DOOR (two radios configured, none spawned): the door owns the server-level feeds and serves the landing
    let port = 0;
    for (let i = 0; i < 20 && !port; i++) { const p = await freePort(); if (await new Promise((r) => { const s = net.createServer(); s.once('error', () => r(false)); s.listen(p + 1, '127.0.0.1', () => s.close(() => r(true))); })) port = p; }
    const c = JSON.parse(fs.readFileSync(path.join(dir, 'config.json'), 'utf8'));
    Object.assign(c, { port, fullMode: true, radios: [{ serial: 'll-a', driver: 'rtlsdr', label: 'A', enabled: true, configured: true, users: 1, ...(radioPin ? { pin: radioPin } : {}) },   // ★ the PRIMARY radio's own PIN (beta98: it no longer locks the door)
                                                      { serial: 'll-b', driver: 'rtlsdr', label: 'B', enabled: true, configured: true, users: 1 }] });
    fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify(c));
    const env = { ...process.env, VIBESERVER_NO_RADIO_SPAWN: '1', VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
    const srv = spawn(BIN, [], { env, stdio: ['ignore', fs.openSync(path.join(dir, 'door.log'), 'w'), 'ignore'] });
    kids.push(srv);
    for (let i = 0; i < 120; i++) { try { if ((await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).ok) break; } catch {} await sleep(250); }
    await sleep(16000);   // ★ past the server's 15 s "nothing yet" re-check, so the feed has been counted
    return { port, dir, srv };
  }
  const rtlPort = await freePort();
  let port = await freePort(); while (port === rtlPort) port = await freePort();
  kids.push(spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' }));
  await sleep(300);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2048000', '--users', '4'],
                    { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] });
  kids.push(srv);
  for (let i = 0; i < 120; i++) { try { if ((await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).ok) break; } catch {} await sleep(250); }
  return { port, dir, srv };
}
async function browser(dir) {
  const dbg = await freePort();
  const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', '--disable-popup-blocking', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
    `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
  kids.push(edge);
  let list = null;
  for (let i = 0; i < 40 && !list; i++) { await sleep(250); try { list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json(); } catch {} }
  const T = await attachTo(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  await T.send('Page.addScriptToEvaluateOnNewDocument', { source: `window.__ws=0;const W=window.WebSocket;window.WebSocket=function(u,p){window.__ws++;return new W(u,p);};window.WebSocket.prototype=W.prototype;Object.assign(window.WebSocket,W);` });
  const targets = async () => { try { return await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json(); } catch { return []; } };
  return { ...T, targets, close: () => { T.close(); edge.kill(); } };
}
/** ★ CDP on one target (the first page, or a tab the page opened). */
async function attachTo(wsUrl) {
  const wsC = new WebSocket(wsUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if (await ev(x) === true) return true; await sleep(250); } return false; };
  const shot = async (name) => { const r = await send('Page.captureScreenshot', { format: 'png' }); if (r.result?.data) fs.writeFileSync(path.join(SHOTS, name), Buffer.from(r.result.data, 'base64')); };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  return { ev, until, send, shot, close: () => { try { wsC.close(); } catch {} } };
}
const getJson = async (port, p) => { try { return await (await fetch(`http://127.0.0.1:${port}${p}`)).json(); } catch { return null; } };
const MAP = `document.getElementById('splashAirSea')`, GAL = `document.getElementById('splashGallery')`;
const SETTLED = `(() => { const a = ${MAP}, g = ${GAL}; return !!a && !!g && (!a.hidden || !g.hidden || performance.now() > 6000); })()`;
const flagsOf = (j) => j ? `${j.landingMaps}/${j.landingGallery}/${j.dirMaps}/${j.dirGallery}` : 'none';

// [tag, config, items, expected landingMaps/landingGallery/dirMaps/dirGallery]
const CASES = [
  ['default', {}, true, [true, true, false, false], 'an older config (no setting): maps + gallery on the landing, not in the directory'],
  ['off', { landingLinks: 'off', landingLinksWhere: 'landing+directory' }, true, [false, false, false, false], 'Off: nothing anywhere (whatever Where? says)'],
  ['maps-landing', { landingLinks: 'maps', landingLinksWhere: 'landing' }, true, [true, false, false, false], 'Maps only, landing only'],
  ['maps-dir', { landingLinks: 'maps', landingLinksWhere: 'landing+directory' }, true, [true, false, true, false], 'Maps only, landing + directory'],
  ['both-landing', { landingLinks: 'maps+gallery', landingLinksWhere: 'landing' }, true, [true, true, false, false], 'Maps and gallery, landing only'],
  ['both-dir', { landingLinks: 'maps+gallery', landingLinksWhere: 'landing+directory' }, true, [true, true, true, true], 'Maps and gallery, landing + directory'],
  // ★ a private gallery hides what the map would read from it (the VOR card), so this map's something is an aircraft feed
  ['private', { landingLinks: 'maps+gallery', landingLinksWhere: 'landing+directory', galleryPublic: false, feed: true }, true, [true, false, true, false], 'Maps and gallery with a PRIVATE gallery: the maps only'],
  ['private-nomap', { landingLinks: 'maps+gallery', landingLinksWhere: 'landing+directory', galleryPublic: false }, true, [false, false, false, false], 'a PRIVATE gallery and nothing else on the map: nothing (the map would be empty)'],
  ['empty', { landingLinks: 'maps+gallery', landingLinksWhere: 'landing+directory' }, false, [false, false, false, false], 'nothing to show: no flag, no button'],
  // ★★★ PINs (Stuart 11-28). A WHOLE-SERVER PIN: no directory links (the landing's keys are test-web-landing-gallery C — the
  //     PIN is asked from a LAN address; this page is loopback, which is exempt). A RADIO's own PIN: everything as normal.
  ['serverpin', { landingLinks: 'maps+gallery', landingLinksWhere: 'landing+directory', pin: '4242' }, true, [true, true, false, false], 'a WHOLE-SERVER PIN: no directory links', true],
  // ★ a radio's own PIN is only that radio's on a server of several (a one-radio server's radio PIN IS the server's)
  ['radiopin', { landingLinks: 'maps+gallery', landingLinksWhere: 'landing+directory', radioPin: '5555', door: true }, true, [true, true, true, true], 'only the PRIMARY radio has a PIN (a front door of two, no top-level "pin"): the door, gallery, maps and links open'],
  ['radiopin-one', { landingLinks: 'maps+gallery', landingLinksWhere: 'landing+directory', radioPin: '5555' }, true, [true, true, true, true], 'a ONE-radio server whose radio has a PIN: the map and gallery open, the radio locked'],
];

for (const [tag, cfg, items, exp, what, flagsOnly] of CASES) {
  console.log(`── ${what} ──`);
  const S = await server(tag, cfg, { items });
  const B = await browser(S.dir);
  try {
    const vj = await getJson(S.port, '/vibeserver.json'), rj = await getJson(S.port, '/vibeserver/radios');
    const want = exp.join('/');
    ok(flagsOf(vj) === want, `vibeserver.json: ${flagsOf(vj)} (want ${want})`);
    ok(flagsOf(rj) === want, `/vibeserver/radios: ${flagsOf(rj)} (want ${want})`);
    if (tag === 'radiopin') {
      const au = await getJson(S.port, '/vibeserver/auth');
      ok(au && au.required === false, `the door asks no PIN (${JSON.stringify(au)})`);
      ok(vj && vj.landingPin === false, 'landingPin false: no whole-server PIN');
      const ra = rj && Array.isArray(rj.radios) ? rj.radios.find((r) => r.label === 'A') : null;
      ok(!!ra && ra.pinLocked === true, `…while radio A says it is PIN-locked (${JSON.stringify(ra && { pinLocked: ra.pinLocked })})`);
    }
    if (tag === 'radiopin-one') {
      const au = await getJson(S.port, '/vibeserver/auth');
      ok(au && au.required === true, 'the radio itself still asks for its PIN (listening is locked)');
      ok(vj && vj.landingPin === false, '…but landingPin is false: no whole-server PIN');
      // ★ the gallery read from a LAN address (loopback is exempt) is test-web-landing-gallery D
    }
    if (tag === 'serverpin') ok(vj && vj.landingPin === true, 'landingPin true: the whole server has a PIN');
    if (flagsOnly) continue;
    await B.send('Page.navigate', { url: `http://127.0.0.1:${S.port}/` });
    await B.until(`document.readyState === 'complete'`, 10000);
    await B.until(SETTLED, 12000);
    await sleep(1500);   // ★ both offers answered
    const shown = await B.ev(`[!${MAP}.hidden, !${GAL}.hidden].join('/')`);
    ok(shown === `${exp[0]}/${exp[1]}`, `the landing: AIR & SEA MAP / GALLERY shown = ${shown} (want ${exp[0]}/${exp[1]})`);
    if (tag === 'both-dir' || tag === 'maps-dir' || tag === 'off') await B.shot(`landing-links-${tag}.png`);
    if (tag === 'both-dir') {
      await B.send('Page.navigate', { url: `http://127.0.0.1:${S.port}/?open=gallery` });
      ok(await B.until(`document.getElementById('galleryPanel').classList.contains('open') && document.getElementById('splash').classList.contains('hidden')`, 12000),
         'the directory\'s GALLERY link (?open=gallery) opens the gallery viewer over the landing');
      ok(await B.ev(`location.search`) === '', `…and the URL is cleaned ("${await B.ev('location.search')}")`);
      ok(await B.ev(`window.__ws`) === 0, '…with no radio (no WebSocket)');
      await B.shot('landing-links-open-gallery.png');
      await B.send('Page.navigate', { url: `http://127.0.0.1:${S.port}/?open=map` });
      ok(await B.until(`document.getElementById('splash').classList.contains('hidden') && !document.getElementById('galleryPanel').classList.contains('open')`, 12000),
         'the directory\'s MAPS link (?open=map) opens the AIR & SEA viewer');
      ok(await B.ev(`window.__ws`) === 0, '…with no radio (no WebSocket)');
      await B.shot('landing-links-open-map.png');
    }
    if (tag === 'off') {
      /* ★★★ 11-30 A RADIO PAGE's VIEWS' AIR & SEA opens its own tab at ?view=airsea (viewTab.ts): the viewer opens at once,
       *  even where the owner shows no map on the landing (that setting is the landing's; the listener was on a radio that
       *  offered the viewer), with no radio. ★ b101 12-02: straight into the viewer (bootViewTab), the marker kept. */
      await B.send('Page.navigate', { url: `http://127.0.0.1:${S.port}/?view=airsea` });
      ok(await B.until(`document.getElementById('splash').classList.contains('hidden') && !!document.querySelector('.trkView:not([hidden])')`, 15000),
         '?view=airsea (a radio page\'s AIR & SEA tab) opens the viewer though the landing shows no map');
      ok(await B.ev(`location.search`) === '?view=airsea', `…the marker kept — a reload is the viewer again ("${await B.ev('location.search')}")`);
      ok(await B.ev(`window.__vibeViewTab().splashBooted`) === false, '…straight in: the landing never booted (b101 12-02)');
      ok(await B.ev(`window.__ws`) === 0, '…with no radio (no WebSocket)');
    }
    if (tag === 'both-dir') {
      /* ★★★ 11-30 THE WHOLE PATH: on a radio, VIEWS' AIR & SEA opens a NEW TAB with noopener (Stuart: "not over the radio") */
      await B.send('Page.navigate', { url: `http://127.0.0.1:${S.port}/` });
      await B.until(`document.readyState === 'complete'`, 10000); await sleep(1500);
      await B.ev(`document.getElementById('connForm').requestSubmit(); true`);
      const live = await B.until(`document.getElementById('app')?.classList.contains('live') === true`, 20000);
      ok(live, 'the radio page is on the radio');
      if (live) {
        await sleep(2500);
        const before = new Set((await B.targets()).map((t) => t.id));
        await B.send('Runtime.evaluate', { expression: 'window.__vibeOpenAirSeaViewer(); true', userGesture: true, awaitPromise: true });
        let nt = null;
        for (let i = 0; i < 40 && !nt; i++) { await sleep(250); nt = (await B.targets()).find((t) => t.type === 'page' && !before.has(t.id)); }
        ok(!!nt, `VIEWS' AIR & SEA opened a new tab (${nt?.url || 'none'})`);
        ok(new RegExp(`^http://127\\.0\\.0\\.1:${S.port}/\\?view=airsea$`).test(nt?.url || ''), `…this page's own address (?view=airsea: ${nt?.url})`);
        ok(await B.ev(`!document.querySelector('.trkView:not([hidden])') && document.getElementById('app').classList.contains('live')`) === true,
           '…and nothing opened over the radio, which plays on');
        if (nt) {
          const N = await attachTo(nt.webSocketDebuggerUrl);
          ok(await N.ev(`window.opener === null`) === true, 'the new tab has no opener (noopener: its own process, no handle back)');
          ok(await N.until(`document.getElementById('splash').classList.contains('hidden') && !!document.querySelector('.trkView:not([hidden])')`, 15000),
             'the new tab shows the AIR & SEA viewer');
          ok(await N.ev(`!document.getElementById('app').classList.contains('live') && location.search === '?view=airsea'`) === true, '…no radio started there, the marker kept');
          const vj2 = await getJson(S.port, '/vibeserver.json');
          ok(vj2 && Number(vj2.listeners) === 1, `the server counts one listener — the radio tab only (${vj2?.listeners})`);
          await N.shot('landing-links-airsea-tab.png');
          N.close();
        }
      }
    }
    if (tag === 'maps-dir') {
      await B.send('Page.navigate', { url: `http://127.0.0.1:${S.port}/?open=gallery` });
      await B.until(SETTLED, 12000); await sleep(2000);
      ok(await B.ev(`!document.getElementById('galleryPanel').classList.contains('open') && !document.getElementById('splash').classList.contains('hidden')`) === true,
         'a GALLERY link to a server showing maps only: the landing stays, nothing opens');
      ok(await B.ev(`location.search`) === '', '…and the URL is cleaned');
    }
  } finally { B.close(); S.srv.kill('SIGTERM'); }
}
clearTimeout(deadline);
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
