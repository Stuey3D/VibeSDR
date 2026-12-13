// test-web-landing-map.mjs — ★★ b98-2 THREE FAULTS STUART HIT ON beta98 (11-29 10:56, the Pi 500's page in Mac Safari, RTL V4L on
// ISM 868 with the landing "open the amateur map on ISM 868"), against the REAL server (fake rtl_tcp — never one of Stuart's
// servers) in headless Edge with --mute-audio (tests are silent):
//   1. THE LANDING MAP OPENS: a radio whose owner lands new listeners on the Amateur map in ISM 868 — the page lands in ISM
//      AND its map opens by itself (the server's {"type":"landed"}; src/utils/landedMap.ts), once: CLOSE MAP keeps it shut
//      while the reports go on. The same radio with no landing map: ISM by hand never opens the map by itself.
//      Both the plain landing and the Pi 500's case (ISM is the background mode too, so the radio is already in it).
//   2. THE DRAWER'S CHANNEL LABELS SURVIVE A LoRa RESTART: the server's LoRa engine restarting sends reports with no `lora`
//      section (simulated in the page: every other 4 s of reports stripped) — the labels stay, the drawer never says
//      "(the capture)", its waterfall's history is never broken (src/utils/ismChannels.ts ismChsHold).
//   3. THE LIST: the nodes (a fake set added to the server's own reports in the page) are rows in the drawer's list.
//   screenshots ~/Desktop/landing-map-{opened,labels,list,closed}.png (LANDING_MAP_SHOTS to change)
//   VIBESERVER_BIN=… node scripts/test-web-landing-map.mjs    (exit 3 = not run)
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
const SHOTS = process.env.LANDING_MAP_SHOTS || path.join(os.homedir(), 'Desktop');
const EDGE = process.env.EDGE || process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell';
if (![BIN, EDGE].every((f) => f && fs.existsSync(f))) { console.log('   not run — VIBESERVER_BIN and Edge needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const procs = [];
const dirs = [];
const cleanup = () => { for (const p of procs) { try { p.kill('SIGTERM'); } catch {} } for (const d of dirs) { try { fs.rmSync(d, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} } };
process.on('exit', cleanup);
const watchdog = setTimeout(() => { console.log('   FAIL watchdog: 300 s'); cleanup(); process.exit(1); }, 300_000);

const node = (key, kind, name, ntype, role, lat, lon, hops, seen) => ({
  key, kind, make: kind === 'meshcore' ? 'MeshCore' : 'Meshtastic', model: role, name, long: name, role, ntype, lat, lon, hops,
  line: `${kind === 'meshcore' ? 'MeshCore' : 'Meshtastic'} · ${name} · ${role} · ${lat.toFixed(4)}, ${lon.toFixed(4)} · ${hops} hops`,
  freq: kind === 'meshcore' ? 869.618e6 : 869.525e6, level: -80, snr: 5.5, seen, age: seen + 3600, count: 6, sf: kind === 'meshcore' ? 8 : 11, bw: kind === 'meshcore' ? 62500 : 250000,
});
const FAKE = [
  node('f1', 'meshcore', 'Benson', 'repeater', 'repeater', 51.6223, -1.1028, 7, 40),
  node('f2', 'meshcore', 'M0SWM AL3 7', 'repeater', 'repeater', 51.7990, -0.3967, 8, 300),
  node('f3', 'meshcore', 'MeshCore Repeater', 'repeater', 'repeater', 52.2060, -0.9080, 3, 120),
  node('f4', 'meshcore', 'Daventry Room', 'room', 'room server', 52.2570, -1.1610, 2, 900),
  node('f5', 'meshtastic', 'Hilltop Router', 'repeater', 'router', 52.3990, -0.7260, 4, 600),
  node('f6', 'meshcore', 'Kettering Hill', 'repeater', 'repeater', 52.4300, -0.6400, 5, 1200),
];
/* ★ The page's only trick: the fake nodes added to every ISM report, and — when window.__flap is set — the LoRa engine's
 *  restart simulated: every other 4 s, the report as the server sends it while lora_.running() is false (no `lora`). */
const INJECT = `(() => {
  const FAKE = ${JSON.stringify(FAKE)};
  window.__landed = [];
  const tweak = (e) => {
    if (typeof e.data !== 'string') return e;
    if (e.data.indexOf('"type":"landed"') >= 0) { try { window.__landed.push(JSON.parse(e.data)); } catch {} return e; }
    if (e.data.indexOf('"type":"ism"') < 0) return e;
    try { const j = JSON.parse(e.data); if (j.type !== 'ism') return e;
      window.__ismReports = (window.__ismReports || 0) + 1;
      j.devices = [...FAKE, ...(j.devices || [])];
      if (window.__flap && Math.floor(Date.now() / 4000) % 2) { delete j.lora; delete j.msgs; window.__flapped = (window.__flapped || 0) + 1; }
      return new MessageEvent('message', { data: JSON.stringify(j), origin: e.origin });
    } catch { return e; }
  };
  const P = WebSocket.prototype, d = Object.getOwnPropertyDescriptor(P, 'onmessage');
  Object.defineProperty(P, 'onmessage', { configurable: true, get() { return d.get.call(this); },
    set(h) { d.set.call(this, typeof h === 'function' ? (e) => h.call(this, tweak(e)) : h); } });
})();`;

async function server(tag, radio) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `vs-landmap-${tag}-`)); dirs.push(dir);
  for (const d of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, d));
  const MAPGL = path.join(dir, 'mapgl'); fs.mkdirSync(MAPGL);
  for (const n of fs.readdirSync(path.join(root, 'directory/public/mapgl'))) fs.symlinkSync(path.join(root, 'directory/public/mapgl', n), path.join(MAPGL, n));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Landing map web test', locator: 'IO92nh', adminPass: 'landing-map-admin',
    radios: [{ serial: 'landmap', label: 'Test radio', enabled: true, configured: true, users: 1, ...radio }] }));
  const rtlPort = await freePort(), port = await freePort(), dbg = await freePort();
  procs.push(spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' }));
  await sleep(400);
  const env = { ...process.env, VIBESERVER_MAPGL_DIR: MAPGL, VIBESERVER_MAPDATA_DIR: path.join(root, 'assets/mapdata'), VIBESERVER_CONFIG: path.join(dir, 'config.json'),
                VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const srv = spawn('nice', ['-n', '10', BIN, '--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '1'],
                    { env, stdio: ['ignore', 'pipe', 'pipe'] });
  { const lf = fs.openSync(path.join(dir, 'server.log'), 'w'); srv.stdout.on('data', (b) => fs.writeSync(lf, b)); srv.stderr.on('data', (b) => fs.writeSync(lf, b)); }
  procs.push(srv);
  const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
    `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1440,900', 'about:blank'], { stdio: 'ignore' });
  procs.push(edge);
  await sleep(3000);
  const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
  const wsC = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map(); const errs = [];
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
    if (m.method === 'Runtime.exceptionThrown') errs.push((m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text || '').slice(0, 300)); };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.exception?.description ?? r.result?.exceptionDetails?.text; };
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(SHOTS, name); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if ((await ev(x)) === true) return true; await sleep(250); } return false; };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Page.addScriptToEvaluateOnNewDocument', { source: INJECT });
  await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });
  const open = async () => {
    await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
    await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
    await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
    await until(`!!document.querySelector('#audioGate button')`, 15000);
    const r = JSON.parse(await ev(`JSON.stringify(document.querySelector('#audioGate button')?.getBoundingClientRect() || null)`) || 'null');
    if (r) { const x = r.x + r.width / 2, y = r.y + r.height / 2;
      await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
      await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 }); }
    return until(`!!(window.__vibeWf && window.__vibeWf())`, 15000);
  };
  const log = () => { try { return fs.readFileSync(path.join(dir, 'server.log'), 'utf8'); } catch { return ''; } };
  return { ev, send, shot, until, open, log, errs, close: () => { try { wsC.close(); } catch {} srv.kill('SIGTERM'); edge.kill('SIGTERM'); } };
}
const VIEW = `[...document.querySelectorAll('.trkView')].find(v => !v.hidden && /mesh nodes/i.test(v.textContent))`;
const mapUp = `!!${VIEW}`;

try {
  for (const [tag, radio, what] of [
    ['land', { landingMap: 'amateur', landingModes: 'ism:868' }, 'the landing alone'],
    ['bg', { landingMap: 'amateur', landingModes: 'ism:868', mapKeep: true, bgMode: 'ism:868' }, 'ISM also the background mode (the Pi 500 V4L: the radio already in ISM)'],
  ]) {
    console.log(`── 1. the landing map opens — ${what} ──`);
    const S = await server(tag, radio);
    if (tag === 'bg') ok(await (async () => { for (let i = 0; i < 60; i++) { if (/ISM/.test(S.log()) && /mode ON|kept|whenever nobody/i.test(S.log())) return true; await sleep(250); } return false; })(), 'the server keeps ISM 868 running with nobody here');
    ok(await S.open(), 'the page is up');
    ok(await S.until(`!!document.getElementById('ismBox') && !document.getElementById('ismBox').hidden`, 15000), 'landed in ISM (the box is up)');
    ok(await S.until(mapUp, 15000), 'the ISM map opened BY ITSELF — nobody pressed MAP');
    ok(await S.ev(`window.__landed.length >= 1 && window.__landed.every(m => JSON.stringify(m) === '{"type":"landed","map":"amateur","mode":"ism","band":"868"}')`) === true,
       `the server said so once: ${await S.ev(`JSON.stringify(window.__landed)`)}`);
    ok(/868/.test(await S.ev(`document.getElementById('ismBandName')?.textContent || ''`)), 'on 868');
    await sleep(1500);
    ok(!/\[ISM\][^\n]*an exact frequency/.test(S.log()), 'the page never turned the landing into an "exact frequency" (its first-config tune) — the band plan, LoRa on');
    ok(await S.until(`(window.__vibeIsmChannels?.() || []).length > 0`, 10000), `the LoRa channels are labelled on the spectrum (${await S.ev(`(window.__vibeIsmChannels?.() || []).length`)})`);
    if (tag === 'land' && !(await S.ev(mapUp))) console.log('   (no map — the rest of this server\'s checks need it)');
    else if (tag === 'land') {
      await sleep(2500);
      console.log('   screenshot', await S.shot('landing-map-opened.png'));
      // ★★ b100 (Stuart 11-29, this screenshot: the auto-zoom icon was missing beside the time) — never an empty slot; with no
      //    auto fit running it is the zoom lens under the red no-entry
      ok(await S.ev(`(() => { const z = document.querySelector('.trkView:not([hidden]) .mDock[data-dock="map"] .zst'); return !!z && z.innerHTML.trim() !== '' && z.getBoundingClientRect().height > 4; })()`) === true,
         `b100: the MAP chip shows the auto-zoom state beside the time (${await S.ev(`document.querySelector('.trkView:not([hidden]) .mDock[data-dock="map"]')?.dataset.zoom || 'none'`)})`);
      // ── 3. the list: the nodes are rows ──
      console.log('── 3. the list shows its rows ──');
      await S.ev(`(() => { const v = ${VIEW}; if (v.querySelector('.trkList')?.dataset.pane === 'wf') v.querySelector('.lSwap')?.click(); if (!v.querySelector('.trkList')?.getClientRects().length) v.querySelector('.lSwapC, .mDock[data-dock="list"] .hTab, .mDock[data-dock="list"] button')?.click(); return 1; })()`);
      ok(await S.until(`${VIEW}.querySelectorAll('.trkList .trkRow').length >= ${FAKE.length}`, 8000), `the list has a row per node (${await S.ev(`${VIEW}.querySelectorAll('.trkList .trkRow').length`)} of ${FAKE.length})`);
      const vis = JSON.parse(await S.ev(`JSON.stringify([...${VIEW}.querySelectorAll('.trkList .trkRow')].slice(0, 3).map(r => { const b = r.getBoundingClientRect(); return { h: b.height, txt: r.textContent.slice(0, 40) }; }))`));
      ok(vis.length >= 3 && vis.every((r) => r.h > 10 && r.txt.trim()), `…drawn, with words (${vis.map((r) => r.txt.trim()).join(' | ')})`);
      console.log('   screenshot', await S.shot('landing-map-list.png'));
      // ── 2. the drawer's waterfall: labels through a LoRa restart ──
      console.log('── 2. the drawer\'s channel labels survive a LoRa restart ──');
      await S.ev(`(() => { const v = ${VIEW}; const b = v.querySelector('.lSwap'); if (v.querySelector('.trkList')?.dataset.pane !== 'wf') (b || v.querySelector('.lSwapC'))?.click(); return 1; })()`);
      ok(await S.until(`${VIEW}.querySelector('.trkList')?.dataset.pane === 'wf' && document.querySelectorAll('.mapWf .mwLbl').length > 0`, 10000),
         `the drawer's waterfall with its channel labels (${await S.ev(`document.querySelectorAll('.mapWf .mwLbl').length`)})`);
      const b0 = await S.ev(`window.__vibeMapWf?.()?.breaks ?? -1`);
      await S.ev(`window.__flap = true; window.__flapped = 0; 1`);
      let minL = 99, capture = 0;
      for (let i = 0; i < 24; i++) {
        await sleep(500);
        const st = JSON.parse(await S.ev(`JSON.stringify({ n: document.querySelectorAll('.mapWf .mwLbl').length, info: ${VIEW}.querySelector('.wfInfo')?.textContent || '' })`));
        minL = Math.min(minL, st.n); if (/the capture/.test(st.info)) capture++;
      }
      const flapped = await S.ev(`window.__flapped`), b1 = await S.ev(`window.__vibeMapWf?.()?.breaks ?? -1`);
      ok(flapped >= 3, `${flapped} reports arrived with no lora section (the engine restarting)`);
      ok(minL > 0, `the labels never left (fewest seen: ${minL})`);
      ok(capture === 0, `the drawer never fell back to "(the capture)" (${capture} of 24 looks)`);
      ok(b1 === b0, `the waterfall's history never broke (breaks ${b0} → ${b1})`);
      ok(await S.ev(`(window.__vibeIsmChannels?.() || []).length > 0`), 'the radio\'s own spectrum keeps its channel labels too');
      await sleep(4000);   // the waterfall fills — the drawer is not a strip over black
      console.log('   screenshot', await S.shot('landing-map-labels.png'));
      await S.ev(`window.__flap = false; 1`);
      // ── 1. once: CLOSE MAP keeps it shut ──
      console.log('── 1. once per landing: a closed map stays closed ──');
      await S.ev(`(() => { ${VIEW}.querySelector('.exit')?.click(); return 1; })()`);
      ok(await S.until(`!(${mapUp})`, 5000), 'CLOSE MAP closes it');
      const n0 = await S.ev(`window.__ismReports`);
      await sleep(6000);
      ok(await S.ev(`window.__ismReports`) > n0 + 3 && !(await S.ev(mapUp)), `…and it stays closed while the reports go on (${await S.ev(`window.__ismReports`) - n0} more)`);
      ok(!!(await S.ev(`!!document.getElementById('ismBox') && !document.getElementById('ismBox').hidden`)), '…still in ISM, on the box');
      console.log('   screenshot', await S.shot('landing-map-closed.png'));
    }
    ok(!S.errs.length, `no page errors${S.errs.length ? ': ' + S.errs.join(' / ') : ''}`);
    if (fail) console.log(S.log().split('\n').filter((l) => /LANDING|\[MAP\]|\[ISM\]|BACKGROUND|landing/.test(l)).slice(0, 14).map((l) => '     | ' + l).join('\n'));
    S.close();
    await sleep(500);
  }

  console.log('── no landing map: ISM by hand never opens the map by itself ──');
  { const S = await server('hand', {});
    ok(await S.open(), 'the page is up (plain landing, WFM)');
    await S.ev(`document.getElementById('mMode')?.click()`); await sleep(700);
    await S.ev(`(() => { const b = [...document.querySelectorAll('.mModeOpt')].find(x => x.textContent.trim() === 'ISM'); b && b.click(); return !!b; })()`);
    ok(await S.until(`!!document.getElementById('ismBox') && !document.getElementById('ismBox').hidden`, 8000), 'ISM by hand: the box');
    await sleep(5000);
    ok(!(await S.ev(mapUp)) && await S.ev(`JSON.stringify(window.__landed)`) === '[]', 'no landing message, no map by itself');
    ok(!S.errs.length, `no page errors${S.errs.length ? ': ' + S.errs.join(' / ') : ''}`);
    S.close();
  }
} catch (e) { fail++; console.log('   FAIL', e?.stack || e); }
clearTimeout(watchdog);
console.log(`\ntest-web-landing-map: ${pass} passed, ${fail} failed`);
cleanup();
process.exit(fail ? 1 : 0);
