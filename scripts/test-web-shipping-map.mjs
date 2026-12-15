// test-web-shipping-map.mjs — V12 2026-11-02 THE SHIPPING MAP in the REAL web page from a REAL vibeserver (headless Edge,
// --mute-audio): a gallery holding the NAVTEX fixtures, a SHIP STORE (written by `test-ais-store --write`, as an AIS radio
// on the same machine would) and a pinned DSC DISTRESS call (as vibe_dsc_gallery.h writes one). Checks:
//   · the ship store over HTTP (/vibeserver/gallery/ais-ships.json) and the met JSON's wind arrows
//   · the map's title, its layers (SHIPS · DSC · STATIONS · WARNINGS · WEATHER — only those with data), each layer's
//     markers, the weather drawn as arrows, the KEY with ship / DSC / arrow rows, a ship's card
//   · the gallery's DSC row opens the map with DSC FIRST, on that call; an empty layer is never a toggle
//   · ★ the SEA AREAS (2026-11-02): the toggle, the outlines, the names in capitals, a GALE forecast's area tinted red
//     with its arrow inside, the KEY rows; a screenshot over the UK (sea-areas-uk.png)
//   VIBESERVER_BIN=… VIBE_AIS_STORE_BIN=…/test-ais-store [VIBE_SHOT_DIR=…] node scripts/test-web-shipping-map.mjs
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '', STORE = process.env.VIBE_AIS_STORE_BIN || '', SET = path.join(root, 'scripts/navtex-fixtures');
const SHOTS = process.env.VIBE_SHOT_DIR || os.tmpdir();
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (![BIN, STORE, EDGE].every((f) => f && fs.existsSync(f))) { console.log('   not run — VIBESERVER_BIN, VIBE_AIS_STORE_BIN and Edge needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const watchdog = setTimeout(() => { console.log('   FAIL watchdog: 240 s'); process.exit(1); }, 240_000);

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webship-'));
for (const d of ['data', 'run', 'edge', 'data/gallery']) fs.mkdirSync(path.join(dir, d), { recursive: true });
const gal = path.join(dir, 'data/gallery');
const lines = fs.readFileSync(path.join(SET, 'index.jsonl'), 'utf8').split('\n').filter((l) => l.startsWith('{'));
const keep = [];
for (const l of lines) { const j = JSON.parse(l); const src = path.join(SET, 'files', j.f); if (fs.existsSync(src)) { fs.copyFileSync(src, path.join(gal, j.f)); keep.push(l); } }
keep.reverse();
// ★ the fixtures were heard on 2026-11-01: moved to end an hour ago, so their forecasts are CURRENT (a forecast over a day
//   old is never drawn — latest wins) and the arrows show.
// ★ V12 2026-11-16 the FILE NAME moves with the time: a gallery file is named when it is heard (YYYYMMDD-HHMMSS-…), and
//   with the old 1–2 Nov names kept the map opened elsewhere from 16 Nov on (the Humber arrow out of view) — a server
//   never holds a name and a time two weeks apart
const now = Math.floor(Date.now() / 1000);
{
  const tMax = Math.max(...keep.map((l) => JSON.parse(l).t));
  for (let i = 0; i < keep.length; i++) {
    const j = JSON.parse(keep[i]); const was = j.f; j.t = j.t - tMax + now - 3600;
    j.f = new Date(j.t * 1000).toISOString().replace(/[-:]/g, '').replace('T', '-').slice(0, 15) + was.slice(15);
    fs.rmSync(path.join(gal, was), { force: true });
    fs.copyFileSync(path.join(SET, 'files', was), path.join(gal, j.f));
    keep[i] = JSON.stringify(j);
  }
}
// ★ a DSC DISTRESS alert with its position, as vibe_dsc_gallery.h saveAlert writes it (newest)
const dscF = '20261102-120000-dsc-2187k5-a1b2.txt';
fs.writeFileSync(path.join(gal, dscF), 'DSC DISTRESS · heard now on 2187.5 kHz\n\nDISTRESS 232001234 sinking 50°10′N 001°10′W\n');
keep.push(JSON.stringify({ f: dscF, k: 'dsc', o: 'background', t: now - 120, hz: 2187500, m: 'usb', d: 'dsc', p: 'Profile 1', r: 'Test radio',
  title: 'DSC DISTRESS 232001234 sinking', plat: 50.1667, plon: -1.1667, lv: 3 }));
// ★★ V12 11-30 a DSC DAY LOG (vibe_dsc_gallery.h's shape) with two coast-station calls: a ship calling Lyngby Radio (on the
//   published list — a mast) and one calling 002349480 (not on it — listed, not placed); the DSC COAST STATIONS layer
const dscDay = Math.floor((now - 300) / 86400) * 86400, hms = (t) => new Date(t * 1000).toISOString().slice(11, 19);
const dayF = `${new Date(dscDay * 1000).toISOString().slice(0, 10).replace(/-/g, '')}-000000-dsc-12577k-c0a5.txt`;
fs.writeFileSync(path.join(gal, dayF), 'DSC · 12577.0 kHz · today (UTC)\nDigital Selective Calling (ITU-R M.493), one line per call as decoded.\n\n'
  + `${hms(now - 300)}  12577.0 kHz  SAFETY TEST · to coast station 002191000 (Denmark) · from 257123000 (Norway) · acknowledgement requested\n`
  + `${hms(now - 240)}  12577.0 kHz  ROUTINE · to coast station 002349480 (United Kingdom) · from 235000111 (United Kingdom)\n`);
keep.push(JSON.stringify({ f: dayF, k: 'dsc', o: 'background', t: dscDay, hz: 12575300, m: 'usb', d: 'dsc', p: 'Profile 1', r: 'Test radio',
  s: `day-${new Date(dscDay * 1000).toISOString().slice(0, 10).replace(/-/g, '')}-12577000`, title: 'DSC 12577.0 kHz · 2 calls', bytes: 300 }));
// ★ the SEA AREAS: a shipping forecast with a GALE for Dogger and a near gale for Humber (newest, so it wins)
const fcF = '20261102-110000-navtex-517k5-5ea5.txt';
fs.writeFileSync(path.join(gal, fcF), 'NAVTEX · G · Cullercoats, United Kingdom 🇬🇧 · Weather forecast · #99\nReceived now\n517.500 kHz USB\n\nZCZC GE99\n'
  + 'SHIPPING FORECAST ISSUED BY THE MET OFFICE\n\nDOGGER\nSOUTHWEST 7 TO SEVERE GALE 9, VEERING WEST GALE 8 LATER. VERY ROUGH OR HIGH. RAIN. MODERATE OR POOR.\n'
  + 'HUMBER\nSOUTHWEST 5 TO 7. ROUGH. SHOWERS. GOOD.\nNNNN\n');
keep.push(JSON.stringify({ f: fcF, k: 'navtex', o: 'background', t: now - 60, hz: 517500, m: 'usb', d: 'navtex', p: 'Profile 1', r: 'Test radio',
  title: 'G · Cullercoats, United Kingdom 🇬🇧 · Weather forecast · #99', bytes: 300 }));
// ★ V12 2026-11-02 (pass 2) beyond the UK: a Rogaland forecast with a gale for INNER SKAGERRAK (MET Norway's outline), a
//   Valentia one naming a chain of headlands at force 7 (Met Éireann's stretches, amber) and a Niton one with a gale
//   for BISCAY — for the screenshots over France / Biscay and Norway / Skagerrak
const pass2 = [
  ['20261102-105000-navtex-517k5-0a01.txt', 'L · Rogaland, Norway 🇳🇴 · Weather forecast · #98', 'ZCZC LE98\nWEATHER BULLETIN ISSUED BY NORWEGIAN METEOROLOGICAL INSTITUTE\n  FORECAST VALID NEXT 36 HOURS:\n  INNER SKAGERRAK\nSW GALE 8, OCNL SEVERE GALE 9. ROUGH. RAIN, MOD.\n  OUTER SKAGERRAK\nSW 6. MOD. DRY, GOOD.\nNNNN\n', 70],
  ['20261102-104000-navtex-517k5-0a02.txt', 'W · Valentia, Ireland 🇮🇪 · Weather forecast · #97', 'ZCZC WE97\nVALENTIA COAST GUARD\nFORECAST FOR ROCHES POINT TO SLYNE HEAD TO MALIN HEAD\nWIND: SOUTHWESTERLY FORCE 5 TO 7.\nWEATHER: RAIN.\nVISIBILITY: MODERATE.\nOUTLOOK FOR A FURTHER 24 HOURS\nNNNN\n', 80],
  ['20261102-103000-navtex-490k-0a03.txt', 'E · Niton, United Kingdom 🇬🇧 · Weather forecast · #96', 'ZCZC EE96\nSHIPPING FORECAST ISSUED BY THE MET OFFICE\n\nBISCAY\nSOUTHWEST GALE 8 TO STORM 10. VERY HIGH. RAIN. POOR.\nNNNN\n', 90],
];
for (const [f, title, body, ago] of pass2) {
  fs.writeFileSync(path.join(gal, f), `NAVTEX · ${title}\nReceived now\n517.500 kHz USB\n\n${body}`);
  keep.push(JSON.stringify({ f, k: 'navtex', o: 'background', t: now - ago, hz: 517500, m: 'usb', d: 'navtex', p: 'Profile 1', r: 'Test radio', title, bytes: body.length + 60 }));
}
fs.writeFileSync(path.join(gal, 'index.jsonl'), keep.join('\n') + '\n');
execFileSync(STORE, ['--write', gal], { stdio: 'ignore' });
console.log(`   a gallery of ${keep.length - 1} NAVTEX messages, one DSC distress call and a ship store`);
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Shipping map web test', locator: 'IO90ir', adminPass: 'ship-map-admin',
  galleryMb: 100, radios: [{ serial: 'ship-map', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));
const rtlPort = await freePort(), port = await freePort(), dbg = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' });
await sleep(400);
const MAPGL = path.join(dir, 'mapgl'); fs.mkdirSync(MAPGL);
for (const n of fs.readdirSync(path.join(root, 'directory/public/mapgl'))) fs.symlinkSync(path.join(root, 'directory/public/mapgl', n), path.join(MAPGL, n));
fs.copyFileSync(path.join(root, 'web/mapkit/vibemap-style.json'), path.join(MAPGL, 'vibemap-style.json'));
const env = { ...process.env, VIBESERVER_MAPGL_DIR: MAPGL, VIBESERVER_MAPDATA_DIR: path.join(root, 'assets/mapdata'), VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '518000', '--mode', 'usb', '--users', '1'],
                  { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] });
// ★★ TESTS MUST BE SILENT: --mute-audio on every headless browser
const edge = spawn(EDGE, ['--headless=new', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
  `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1400,900', 'about:blank'], { stdio: 'ignore' });
const H = `http://127.0.0.1:${port}`;
let wsC;
try {
  for (let i = 0; i < 150; i++) { if (await new Promise((r) => { const c = net.connect(port, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); })) break; await sleep(100); }
  await sleep(1500);
  console.log('── the server ──');
  const S = await fetch(`${H}/vibeserver/gallery/ais-ships.json?tracks=1`).then((r) => r.json());
  ok(S.count === 3 && S.vessels.map((v) => v.name).join(',') === 'SOLENT TRADER,ISLAND FERRY,NAB PILOT', `the ship store: ${S.vessels.map((v) => v.name).join(', ')}`);
  ok(S.vessels.every((v) => Array.isArray(v.pts) && v.pts.length === 3 && v.stored === 1), 'each with its short track');
  const S2 = await fetch(`${H}/vibeserver/gallery/ais-ships.json?range=1`).then((r) => r.json());
  ok(S2.count === 0, `?range=1 km from the receiver (IO90ir, 25 km away): none (${S2.count})`);
  await fetch(`${H}/vibeserver/gallery/navtex-warnings.json`);   // ★ builds the index the met request reads
  const M = await fetch(`${H}/vibeserver/gallery/navtex-met.json`).then((r) => r.json());
  const withWind = M.areas.filter((a) => a.fc[0].wind);
  ok(withWind.length > 0 && withWind.every((a) => ['a', 'v', 'c', 'n'].includes(a.fc[0].wind.k)), `the met JSON carries the arrows (${withWind.length} of ${M.areas.length} areas)`);
  const a0 = withWind.find((a) => a.fc[0].wind.k === 'a');
  ok(!!a0 && Math.abs(((a0.fc[0].wind.from + 180) % 360) - a0.fc[0].wind.to) < 0.2, `an arrow points downwind: ${a0 && a0.name} from ${a0 && a0.fc[0].wind.from} → to ${a0 && a0.fc[0].wind.to}`);

  console.log('── the page ──');
  const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
  wsC = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(SHOTS, name); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
  const until = async (x, ms2) => { for (let i = 0; i < ms2 / 250; i++) { if (await ev(x)) return true; await sleep(250); } return false; };
  const view = `[...document.querySelectorAll('.trkView')].find(v => !v.hidden)`;
  await send('Page.enable'); await send('Runtime.enable');
  await send('Page.navigate', { url: `${H}/` });
  await send('Emulation.setDeviceMetricsOverride', { width: 1400, height: 900, deviceScaleFactor: 1, mobile: false });
  await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
  await sleep(3000);
  for (let i = 0; i < 40 && !(await ev(`!!document.getElementById('galleryBtn')?.onclick`)); i++) await sleep(250);
  await ev(`document.getElementById('galleryBtn').click()`);
  ok(await until(`!!document.querySelector('#galList .galNav')`, 10000), 'the gallery\'s standing SHIPPING MAP row');
  ok(/^AVIATION & MARITIME MAP · NAVTEX stations received/.test(await ev(`document.querySelector('#galList .galNav .n')?.textContent || ''`)), '…named AVIATION & MARITIME MAP (beta96)');
  await ev(`document.querySelector('#galList .galNav .galMap').click()`);
  // ★★ beta96 THE AIR & SEA MAP (docs/v12/ONE-MAP.md): opened from the gallery's NAVTEX row with no NAVTEX decoder running —
  //   nothing is live (a stored layer is never called live), NAVTEX's layers are put first
  ok(await until(`!!${view} && ${view}.querySelector('.ttl').textContent === 'AVIATION & MARITIME'`, 8000), `the title: ${await ev(`${view}?.querySelector('.ttl')?.textContent`)}`);
  ok(await ev(`${view}.querySelector('.exit').textContent`) === 'CLOSE MAP', 'CLOSE MAP (a box\'s map: the mode carries on)');
  const tg = `JSON.stringify([...${view}.querySelectorAll('[data-tgl]')].map(b => (b.textContent.slice(0, b.textContent.length - (b.querySelector('.n')?.textContent.length || 0)))))`;   // ★ beta96 SHOW: the chip's count (.n) is not its name
  ok(await until(`${tg} === JSON.stringify(['NAVTEX','WARNINGS','WEATHER','SHIPS','DSC','DSC COAST STATIONS','SEA AREAS'])`, 15000), `the layers, NAVTEX first (opened from NAVTEX's row), SEA AREAS last: ${await ev(tg)}`);
  ok(await ev(`${view}.querySelectorAll('[data-tgl].live').length`) === 0, 'no decoder running: no layer marked LIVE');
  ok(await ev(`JSON.stringify([...${view}.querySelectorAll('.tgl .grp')].map(g => g.textContent))`) === JSON.stringify(['MARITIME']) || await ev(`${view}.querySelectorAll('.tgl .grp').length`) === 0, 'one group drawn: no group names, or MARITIME once');
  ok(!(await ev(`!!${view}.querySelector('.vsadsb-ctl, [class*="vsadsb-ctl"], .acKeys')`)), 'no aircraft here: the ADS-B layer\'s AUTO / RINGS keys are not made (no dead controls)');
  ok(await until(`[...document.querySelectorAll('.vtl-mk')].filter(e => /^(SOLENT TRADER|ISLAND FERRY|NAB PILOT):/.test(e.getAttribute('aria-label') || '')).length === 3`, 10000), 'the three stored ships on the map');
  ok(await until(`[...document.querySelectorAll('.vtl-mk')].some(e => /^DSC DISTRESS from MMSI 232001234/.test(e.getAttribute('aria-label') || '') && e.innerHTML.includes('SOS'))`, 5000), 'the DSC distress pin, with SOS');
  // ★★ V12 11-30 DSC COAST STATIONS: Lyngby Radio a mast (placed from the list); 002349480 not on the map (not placed)
  ok(await until(`[...document.querySelectorAll('.vtl-mk')].some(e => /^DSC coast station Lyngby Radio, called 1×/.test(e.getAttribute('aria-label') || ''))`, 8000), 'DSC COAST STATIONS: Lyngby Radio\'s mast, "called 1×"');
  ok(!(await ev(`[...document.querySelectorAll('.vtl-mk')].some(e => /002349480/.test(e.getAttribute('aria-label') || ''))`)), '…an unlisted coast station is not placed by guess');
  // ★★ beta90 a scale bar on every map — NM beside km on the sea map (vibemapgl.js / vibemap.js, TrackView 'marine')
  // ★ map cards: the map's scale lines live in the SCALE chip now (scaleDock — .mChipsScale), not the map's own corner
  { const sc = await ev(`[...${view}.querySelectorAll('.mChipsScale .vsLbl, .maplibregl-ctrl-scale, .leaflet-control-scale-line')].map(e => e.textContent).join(' | ')`);
    // ★ map cards: the SCALE chip draws ONE line in the map's own unit — nautical miles on the sea map (scaleKind)
    ok(/\bnm\b|NM/.test((sc || '').replace(/(\d)(nm)/g, '$1 $2')), `beta90: the scale bar, in nautical miles on the sea map (${sc})`); }
  const arrows = Number(await ev(`[...document.querySelectorAll('.vtl-mk')].filter(e => /^Sea area/.test(e.getAttribute('aria-label') || '') && e.querySelector('.nvWind svg g[transform^="rotate("]')).length`));
  ok(arrows > 0, `the weather drawn as arrows (${arrows} sea areas)`);
  // ★★ beta96 the lists are TABS: NAVTEX (opened on it) and SHIPS (ships + DSC)
  const tabs = JSON.parse(await ev(`JSON.stringify([...${view}.querySelectorAll('.trkList .hd .tab')].map(t => [t.dataset.tab, t.getAttribute('aria-selected')]))`));
  ok(JSON.stringify(tabs) === JSON.stringify([['ships', 'false'], ['navtex', 'true']]), `the tabs SHIPS · NAVTEX, on NAVTEX: ${JSON.stringify(tabs)}`);
  let rows = JSON.parse(await ev(`JSON.stringify([...${view}.querySelectorAll('.trkList .rows .sec')].map(s => s.textContent))`));
  ok(rows.includes('NAVTEX STATIONS') && !rows.includes('SHIPS'), `the NAVTEX tab: ${rows.join(' · ')}`);
  await ev(`${view}.querySelector('.trkList .hd .tab[data-tab="ships"]').click()`);
  await sleep(300);
  rows = JSON.parse(await ev(`JSON.stringify([...${view}.querySelectorAll('.trkList .rows .sec')].map(s => s.textContent))`));
  ok(rows.includes('SHIPS') && rows.includes('DSC') && !rows.includes('NAVTEX STATIONS'), `the SHIPS tab: ${rows.join(' · ')}`);
  ok(rows.includes('DSC COAST STATIONS') && rows.includes('SHIPS IN COAST-STATION CALLS — NO POSITION SENT'), '…with the coast stations heard and the ships in their calls');
  { const t = await ev(`${view}.querySelector('.trkList .rows').textContent`);
    ok(/Lyngby Radio/.test(t) && /Coast station 002349480 \(United Kingdom\)/.test(t) && /not placed/.test(t), '…Lyngby Radio, and the unlisted one "not placed"');
    ok(/MMSI 257123000/.test(t) && /called Lyngby Radio/.test(t), '…the ship listed without a position, "called Lyngby Radio"'); }
  const key = await ev(`${view}.querySelector('.trkKey .kb').textContent`);
  ok(/DSC coast station heard/.test(key), 'the KEY: the coast station mast');
  ok(/Ship under way/.test(key) && /DSC DISTRESS position/.test(key) && /points DOWNWIND/.test(key) && /Gale force 8 or more: red/.test(key), 'the KEY: ships, DSC and the arrows beside the hazards');
  ok(/Sea area tinted red: a gale/.test(key) && /Sea areas: Met Office definitions/.test(key), 'the KEY: the sea-area outline, amber and red rows, and the sources');
  console.log('   screenshot', await shot('shipping-map.png'));
  console.log('── the sea areas ──');
  // ★★★ beta96 map cards: FIT frames ONE layer now (the ships by default on this map — three in the Solent, close in);
  //     the sea-area sweep below wants the old wide view, so FIT TO the NAVTEX stations (they span the coasts)
  ok(await ev(`(() => { const b = ${view}.querySelector('.fitSel [data-fit="navst"]'); if (!b) return false; b.click(); return true; })()`), 'MAP card: FIT TO NAVTEX STATIONS');
  await sleep(3000);
  const aria = (re) => `[...document.querySelectorAll('.vtl-mk')].filter(e => ${re}.test(e.getAttribute('aria-label') || ''))`;
  ok(Number(await ev(`${aria('/^(Viking|Dogger|Wight|Plymouth|Portland|Thames|Fastnet|Malin) sea area/')}.length`)) === 8, 'the UK areas on the map (Viking, Dogger, Wight, Plymouth …)');
  ok(await until(`${aria('/^Dogger sea area: gale in force/')}.length === 1`, 8000), 'Dogger: a gale in force (its severe gale 9 forecast)');
  ok(await until(`${aria('/^Humber sea area: near gale/')}.length === 1`, 3000), 'Humber: near gale (force 7) — amber');
  const shapes = Number(await ev(`Number(document.querySelector('.trkView:not([hidden]) [data-vtl-chart]')?.getAttribute('data-vtl-chart') || 0)`));
  ok(shapes >= 31, `the sea-area outlines drawn, counted apart from the warnings (${shapes} shapes)`);
  // over the UK, close enough for the names (zoom 5): the map is the layer's; zoom it through the GPU map's own control
  const zoomed = await ev(`(() => { const m = window.__vtlMap || null; const v = ${view}; const host = v && v.querySelector('.maplibregl-map, .leaflet-container'); const gl = host && (host.__gl || null);
    const b = [...document.querySelectorAll('.maplibregl-ctrl-zoom-in, .leaflet-control-zoom-in')].find(x => v.contains(x)); for (let i = 0; i < 1 && b; i++) b.click(); return !!b; })()`);
  await sleep(1500);
  const names = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('.vtl-mk:not(.vtl-zhid):not(.vtl-yhid)')].map(e => e.textContent.trim()).filter(t => /^(VIKING|FORTIES|FISHER|PORTLAND|PLYMOUTH|FASTNET|MALIN|IRISH SEA|SHANNON|LUNDY|SOLE|ROCKALL|HEBRIDES|BAILEY|THAMES|DOVER|WIGHT|TYNE|FORTH|CROMARTY|FAIR ISLE|FAEROES|BISCAY|GERMAN BIGHT)$/.test(t)))`));
  ok(names.length >= 3, `names in capitals at their label points (zoom-in ${zoomed}): ${names.join(', ')}`);
  console.log('   screenshot', await shot('sea-areas-uk.png'));
  const centreOn = async (re) => {
    for (let k = 0; k < 4; k++) {
      const r = JSON.parse(await ev(`JSON.stringify((() => { const v = ${view}; const host = v.querySelector('.maplibregl-map, .leaflet-container') || v; const hb = host.getBoundingClientRect();
        const e = [...v.querySelectorAll('.vtl-mk')].find(x => ${re}.test(x.getAttribute('aria-label') || '') && x.getBoundingClientRect().width > 0);
        if (!e) return null; const b = e.getBoundingClientRect(); return { x: b.left + b.width / 2, y: b.top + b.height / 2, cx: hb.left + hb.width / 2, cy: hb.top + hb.height / 2 }; })())`));
      if (!r) return false;
      if (Math.abs(r.x - r.cx) < 40 && Math.abs(r.y - r.cy) < 40) return true;
      // drag from the middle by the marker's offset, in steps (MapLibre and Leaflet both pan on a mouse drag)
      const x0 = r.cx, y0 = r.cy, dx = r.cx - r.x, dy = r.cy - r.y;
      await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: x0, y: y0, button: 'left', clickCount: 1 });
      for (let s = 1; s <= 12; s++) { await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: x0 + (dx * s) / 12, y: y0 + (dy * s) / 12, button: 'left', buttons: 1 }); await sleep(16); }
      await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: x0 + dx, y: y0 + dy, button: 'left', clickCount: 1 });
      await sleep(1200);
    }
    return true;
  };
  // ★★ 12-15 FIT TO NAVTEX STATIONS frames EVERY station heard (the layer's own rule — 11-27 — with only the furthest 5 % left
  //    out), and these fixtures were heard from Coruña to Odessa and Algiers to the Bothnian Bay: the fit centres on the Alps
  //    (z 2.8), and a zoom button zooms about the centre, so two steps in put Humber off the top of the map. That framing is
  //    right for the button (the listener asked for the stations); the check wants the UK close up, so it pans there first,
  //    as a person would, before the step in — on Cullercoats' mast (Humber's own markers are gathered at this zoom).
  ok(await centreOn('/^Station Cullercoats/'), 'the map panned to Cullercoats (the Humber coast)');
  // one step closer: the forecasts' arrows inside their outlines (Humber's near gale in its amber area; Dogger's red area
  // runs off the top — its own arrow is there, giving way to the Cullercoats name at the step before)
  const zb = await ev(`(() => { const m = window.__vibeTrkView?.vm?.map || window.__vibeTrkView?.lmap; return m ? Math.round(m.getZoom() * 100) / 100 : -1; })()`);
  // ★★ 12-15 CLOSE = a ZOOM LEVEL (GL ≥ 5.5, the county-scale view the arrows are laid out for), not "the fit + 2 steps": the
  //    fit's level depends on how far apart the stations are. At GL 4.8 Humber's arrow rightly gives way to Cullercoats' name.
  let stepsIn = 0;
  do {
    await ev(`(() => { const v = ${view}; const b = [...document.querySelectorAll('.maplibregl-ctrl-zoom-in, .leaflet-control-zoom-in')].find(x => v.contains(x)); b && b.click(); })()`);
    await sleep(2500); stepsIn++;
  } while (stepsIn < 3 && Number(await ev(`(() => { const m = window.__vibeTrkView?.vm?.map; return m ? m.getZoom() : 99; })()`)) < 5.5);
  const za = await ev(`(() => { const m = window.__vibeTrkView?.vm?.map || window.__vibeTrkView?.lmap; return m ? Math.round(m.getZoom() * 100) / 100 : -1; })()`);
  console.log('   zoom', zb, '→', za);
  const gale = await ev(`(() => { const e = [...document.querySelectorAll('.vtl-mk:not(.vtl-yhid):not(.vtl-clhid):not(.vtl-zhid)')].find(x => /^Sea area Humber/.test(x.getAttribute('aria-label') || '') && x.querySelector('.nvWind svg')); return e ? e.textContent.replace(/\\s+/g, ' ').trim() : ''; })()`);
  ok(/HUMBER/i.test(gale) && /7/.test(gale), `Humber's near-gale arrow drawn inside its amber area: "${gale}"`);
  console.log('   screenshot', await shot('sea-areas-close.png'));
  // ★ V12 2026-11-02 (pass 2) over France / Biscay and over Norway / Skagerrak: back out to the names' zoom, the map dragged (a real
  //   mouse drag, as a person pans) until the area's marker is in the middle
  ok(await until(`${aria('/^(Loop Head to Slyne Head|Mizen Head to Valentia) sea area: near gale/')}.length === 2`, 3000), 'the Irish stretches of a ROCHES POINT TO SLYNE HEAD TO MALIN HEAD forecast at force 7: amber');
  for (let i = 0; i < stepsIn; i++) {   // ★ back out as many steps as went in (the areas near the view are made again)
    await ev(`(() => { const v = ${view}; const b = [...document.querySelectorAll('.maplibregl-ctrl-zoom-out, .leaflet-control-zoom-out')].find(x => v.contains(x)); b && b.click(); })()`);
    await sleep(1500);
  }
  // ★★ beta95 SEA AREAS WORLDWIDE (b95-webfix): the layer makes only the areas whose box meets the padded VIEW, so the
  //    Skagerrak's and Biscay's markers exist once the map is out again — not while it is zoomed in on Humber.
  ok(await until(`${aria('/Inner Skagerrak sea area: gale in force/')}.length === 1`, 5000), 'Inner Skagerrak (MET Norway\'s outline): a gale — red');
  ok(await until(`${aria('/^Biscay sea area: gale in force/')}.length === 1`, 3000), 'Biscay: a gale (storm 10) — red');
  // ★ the names ON SCREEN (inside the map's box), not every marker the layer holds
  const visibleNames = async () => JSON.parse(await ev(`JSON.stringify((() => { const v = ${view}; const hb = (v.querySelector('.maplibregl-map, .leaflet-container') || v).getBoundingClientRect();
    return [...v.querySelectorAll('.vtl-mk:not(.vtl-zhid):not(.vtl-yhid)')].filter(e => { const b = e.getBoundingClientRect(); return b.width > 0 && b.left >= hb.left && b.right <= hb.right && b.top >= hb.top && b.bottom <= hb.bottom; })
      .map(e => e.textContent.trim()).filter(t => /^[A-Z][A-Z .'-]{2,40}$/.test(t)); })())`));
  ok(await centreOn('/Biscay/'), 'the map panned to Biscay');
  await sleep(1000);
  const nb = await visibleNames();
  console.log('   names over France / Biscay:', nb.slice(0, 20).join(', '));
  ok(nb.length >= 3, `names drawn over France / Biscay (${nb.length})`);
  console.log('   screenshot', await shot('sea-areas-biscay.png'));
  // ★ the Skagerrak's own markers are its forecasts' arrows (they may give way to a station's name): pan on Fisher's name,
  //   or Rogaland's station, then one step in
  ok(await centreOn('/^Fisher sea area|Rogaland/'), 'the map panned to the Skagerrak');
  await ev(`(() => { const v = ${view}; const b = [...document.querySelectorAll('.maplibregl-ctrl-zoom-in, .leaflet-control-zoom-in')].find(x => v.contains(x)); b && b.click(); })()`);
  await sleep(1800);
  await sleep(1000);
  const nn = await visibleNames();
  console.log('   names over Norway / Skagerrak:', nn.slice(0, 20).join(', '));
  ok(nn.some((t) => /^(EAST-TAMPEN|STOREGGA|OUTER SKAGERRAK|FROEYA BANK|HALTEN BANK|FISHER|VIKING|NORTH UTSIRE|SOUTH UTSIRE)$/.test(t)), 'MET Norway / North Sea names drawn over Norway');
  const shapes2 = Number(await ev(`Number(document.querySelector('.trkView:not([hidden]) [data-vtl-chart]')?.getAttribute('data-vtl-chart') || 0)`));
  ok(shapes2 >= 31, `outlines drawn (${shapes2})`);
  console.log('   screenshot', await shot('sea-areas-skagerrak.png'));
  // a stored ship's card
  await ev(`(() => { const r = [...${view}.querySelectorAll('.trkRow')].find(x => /ISLAND FERRY/.test(x.textContent)); r && r.click(); })()`);
  await sleep(2000);
  const card = await ev(`(document.querySelector('.vtl-card:not([hidden])') || {}).textContent || ''`);
  ok(/ISLAND FERRY/.test(card) && /MMSI235100002|MMSI 235100002/.test(card.replace(/\s+/g, ' ')) && /passenger/.test(card), `a ship's card: ${card.slice(0, 160)}`);
  // SHIPS off: the ships go, the toggle stays (it has data)
  await ev(`${view}.querySelector('[data-tgl="ships"]').click()`);
  ok(await until(`[...document.querySelectorAll('.vtl-mk')].filter(e => /^(SOLENT TRADER|ISLAND FERRY|NAB PILOT):/.test(e.getAttribute('aria-label') || '')).length === 0`, 5000), 'SHIPS off: the ships go');
  ok(await ev(`(localStorage.getItem('vibesdr.airSeaLayers') || '').includes('"ships":false')`), '…remembered');
  await ev(`${view}.querySelector('[data-tgl="ships"]').click()`);
  await ev(`${view}.querySelector('.exit').click()`);
  await sleep(800);
  // the gallery's DSC row: DSC FIRST, on that call
  await ev(`document.getElementById('galleryBtn').click()`);
  ok(await until(`[...document.querySelectorAll('#galList .sres')].some(r => /DSC DISTRESS 232001234/.test(r.textContent) && r.querySelector('.galMap'))`, 8000), 'the gallery\'s DSC call has MAP');
  await ev(`[...document.querySelectorAll('#galList .sres')].find(r => /DSC DISTRESS 232001234/.test(r.textContent)).querySelector('.galMap').click()`);
  ok(await until(`!!${view} && JSON.parse(${tg})[0] === 'DSC'`, 10000), `opened from the DSC call: DSC first (${await ev(`${view} ? ${tg} : ''`)})`);
  ok(await until(`!!document.querySelector('.vtl-card:not([hidden])') && /DSC DISTRESS/.test(document.querySelector('.vtl-card:not([hidden])').textContent)`, 8000), '…on that call (its card open)');
  console.log('   screenshot', await shot('shipping-map-dsc.png'));
  await ev(`${view}.querySelector('.exit').click()`);
  ok(await until(`![...document.querySelectorAll('.trkView')].some(v => !v.hidden)`, 4000), 'CLOSE MAP');
} catch (e) { fail++; console.log('   FAIL', e?.message || e); }
finally {
  clearTimeout(watchdog);
  try { wsC?.close(); } catch { /* gone */ }
  edge.kill(); srv.kill('SIGTERM'); rtl.kill('SIGTERM');
  await sleep(600);
  if (!fail) fs.rmSync(dir, { recursive: true, force: true }); else console.log(`   (kept ${dir})`);
}
console.log(`${fail ? 'FAILED' : 'ok'}: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
