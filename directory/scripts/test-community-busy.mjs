// test-community-busy.mjs — ★★★ beta98-2 THE COMMUNITY MAP ON A BUSY DAY, MEASURED (Stuart 11-29: "any limits like that on
// any map need to be removed so that if on a strong day loads come in such as aircraft etc then they need to display" —
// and of the community map: "that has so much data that it can get overwhelmed"). Six contributors, each a busy receiver
// (3 000 aircraft, 2 000 ships, 1 500 APRS stations, 300 DSC calls; a third of the aircraft heard by two of them), read
// DIRECTLY from each fake server as the page does (the Worker stand-in only lists them). In a headless, MUTED Edge on a
// PHONE viewport (390 × 844 @3x, touch), unthrottled and at 4× CPU throttle:
//   · every item is in the map's GPU sources (none cut), and a single aircraft is drawn as itself once zoomed in;
//   · the load time, the JS heap, the time one full re-render takes, and the frame intervals while the map zooms and pans.
// Software GL (swiftshader) — a real phone's GPU draws faster; the numbers are a pessimistic floor.
// usage: node directory/scripts/test-community-busy.mjs            (exit 3 = not run: no Edge)
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import net from 'node:net';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const PUB = path.join(here, '..', 'public');
const EDGE = process.env.EDGE || '/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge';
if (!fs.existsSync(EDGE)) { console.log('   (not run — Edge needed)'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const procs = [], servers = [];
const T = fs.mkdtempSync(path.join(os.tmpdir(), 'cmbusy-'));
const cleanup = () => { for (const p of procs) { try { p.kill('SIGKILL'); } catch {} } for (const s of servers) { try { s.close(); } catch {} } try { fs.rmSync(T, { recursive: true, force: true }); } catch {} };
process.on('exit', cleanup);
const deadline = setTimeout(() => { console.log('   FAIL deadline (300 s)'); process.exit(1); }, 300000);
const listen = (srv) => new Promise((r) => { servers.push(srv); srv.listen(0, '127.0.0.1', () => r(srv.address().port)); });

// ── the busy answer of receiver n (vibe_community.h's compact rows) ──
const K = 6, AC = 3000, SH = 2000, AP = 1500, DS = 300, SHARED_AC = 1000;
function busyAnswer(n, now) {
  const many = (k, f) => Array.from({ length: k }, (_, i) => f(i));
  const lon0 = -10 + n * 4;   // each receiver its own patch of sky / sea; the first SHARED_AC aircraft are heard by its neighbour too
  const a = many(AC, (i) => {
    const shared = i < SHARED_AC, id = shared ? 0x400000 + ((n >> 1) << 12) + i : 0x700000 + n * 0x10000 + i;
    const lon = shared ? -10 + (n >> 1) * 8 + (i % 50) * 0.08 : lon0 + (i % 60) * 0.06;
    return [id.toString(16).toUpperCase(), 40 + Math.floor(i / 60) * 0.3, lon, i % 120, 30000 + (i % 40) * 200, (i * 37) % 360, 420, 1, 'TST' + n + i, '', 'A320'];
  });
  const s = many(SH, (i) => [230000000 + n * 100000 + i, 55 + Math.floor(i / 50) * 0.15, lon0 + (i % 50) * 0.07, now - (i % 3000), 11, (i * 13) % 360, 'cargo', 'A', `SHIP ${n}-${i}`, '']);
  const p = many(AP, (i) => [`N${n}C${i}-9`, `N${n}C${i}-9`, 45 + Math.floor(i / 40) * 0.12, lon0 + (i % 40) * 0.08, now - (i % 6000), '/>', 'station', 'mobile']);
  const d = many(DS, (i) => [now - i * 60, 52 + (i % 20) * 0.2, lon0 + Math.floor(i / 20) * 0.2, i % 7 ? 0 : 1, `DSC routine from ${232000000 + n * 1000 + i}`, `dsc-${n}-${i}.txt`]);
  return { v: 2, on: true, now, layers: ['adsb', 'ais', 'dsc', 'aprs'], a, s, d, p, tot: { a: AC, s: SH, d: DS, p: AP } };
}
const hits = {}, sizes = {}, ports = {};
for (let n = 0; n < K; n++) {
  const id = 'busy' + n;
  hits[id] = 0;
  const srv = http.createServer((req, res) => {
    const u = new URL(req.url, 'http://x');
    const h = { 'content-type': 'application/json', 'access-control-allow-origin': '*', 'cache-control': 'public, max-age=30' };
    if (u.pathname === '/vibeserver/community.json') {
      hits[id]++;
      const body = JSON.stringify(busyAnswer(n, Math.floor(Date.now() / 1000)));
      sizes[id] = body.length;
      res.writeHead(200, h); res.end(body);
    } else if (u.pathname === '/vibeserver/aircraft.json') { res.writeHead(200, h); res.end(JSON.stringify({ now: Math.floor(Date.now() / 1000), count: 0, aircraft: [] }));
    } else { res.writeHead(404, h); res.end(); }
  });
  ports[id] = await listen(srv);
}
const list = { servers: Array.from({ length: K }, (_, n) => ({ id: 'busy' + n, name: `Busy receiver ${n}`, country: 'GB', slug: 'busy' + n, address: null, url: `http://127.0.0.1:${ports['busy' + n]}`,
  grid: 'IO91', lat: 48 + n, lon: -8 + n * 4, layers: ['adsb', 'ais', 'dsc', 'aprs'], listeners: 0, maxListeners: 4, pin: false, temporary: false, updatedAt: 0 })) };
list.count = list.total = K;
const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.pbf': 'application/x-protobuf', '.png': 'image/png' };
const dirSrv = http.createServer((req, res) => {
  const u = new URL(req.url, 'http://x');
  if (u.pathname === '/api/community') { res.writeHead(200, { 'content-type': 'application/json' }); res.end(JSON.stringify(list)); return; }
  let p = decodeURIComponent(u.pathname);
  if (p === '/community-map') p = '/community-map.html';
  const f = path.join(PUB, path.normalize(p).replace(/^(\.\.[/\\])+/, ''));
  if (!f.startsWith(PUB) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { res.writeHead(404); res.end(); return; }
  const size = fs.statSync(f).size, type = TYPES[path.extname(f)] || 'application/octet-stream';
  const m = /^bytes=(\d+)-(\d*)$/.exec(req.headers.range || '');
  if (m) {
    const a = Number(m[1]), b = m[2] ? Math.min(Number(m[2]), size - 1) : size - 1;
    res.writeHead(206, { 'content-type': type, 'content-range': `bytes ${a}-${b}/${size}`, 'content-length': b - a + 1, 'accept-ranges': 'bytes' });
    fs.createReadStream(f, { start: a, end: b }).pipe(res);
  } else { res.writeHead(200, { 'content-type': type, 'content-length': size }); fs.createReadStream(f).pipe(res); }
});
const DP = await listen(dirSrv);

// ── the browser: a phone ──
const cdpPort = await new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
procs.push(spawn('nice', ['-n', '10', EDGE, '--headless=new', '--mute-audio', '--disable-audio-output', '--no-first-run', '--no-default-browser-check',
  '--disable-extensions', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist', '--enable-precise-memory-info',
  `--remote-debugging-port=${cdpPort}`, `--user-data-dir=${path.join(T, 'browser')}`, '--window-size=390,844', 'about:blank'], { stdio: 'ignore' }));
let target;
for (let i = 0; i < 60 && !target; i++) { try { target = (await (await fetch(`http://127.0.0.1:${cdpPort}/json`)).json()).find((t) => t.type === 'page'); } catch {} if (!target) await sleep(250); }
const ws = new WebSocket(target.webSocketDebuggerUrl);
await new Promise((r) => (ws.onopen = r));
let mid = 0; const pending = new Map(); const errors = [];
ws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); }
  if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text); };
const call = (method, params = {}) => new Promise((r) => { const n = ++mid; pending.set(n, r); ws.send(JSON.stringify({ id: n, method, params })); });
const js = async (expr) => (await call('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true })).result?.result?.value;
const until = async (expr, ms = 30000) => { const end = Date.now() + ms; while (Date.now() < end) { if (await js(expr)) return true; await sleep(250); } return false; };
await call('Runtime.enable'); await call('Page.enable'); await call('Performance.enable');
await call('Network.enable'); await call('Network.setBlockedURLs', { urls: ['*adsbdb.com*', '*hexdb.io*'] });
await call('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 3, mobile: true });
await call('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 });
const heapMb = async () => { const m = (await call('Performance.getMetrics')).result.metrics; const g = (n) => (m.find((x) => x.name === n) || {}).value || 0; return { js: +(g('JSHeapUsedSize') / 1048576).toFixed(1), nodes: g('Nodes') }; };
/** Frame intervals (ms) over `ms` while the map zooms in / out and pans — rAF in the page. */
const frames = (ms) => js(`new Promise((done) => {
  const t = []; let last = performance.now(), end = last + ${ms}, step = 0;
  const c = gl.getCenter(), z0 = gl.getZoom();
  const moves = [() => gl.easeTo({ zoom: z0 + 2.5, duration: 900 }), () => gl.panBy([160, 90], { duration: 700 }), () => gl.easeTo({ zoom: z0, center: c, duration: 900 }), () => gl.panBy([-160, -90], { duration: 700 })];
  const tick = (now) => { t.push(now - last); last = now; if (now < end) requestAnimationFrame(tick); else { const s = t.slice(2).sort((a, b) => a - b);
    done({ n: s.length, fps: +(1000 * s.length / ${ms}).toFixed(1), median: +s[Math.floor(s.length / 2)].toFixed(1), p95: +s[Math.floor(s.length * 0.95)].toFixed(1), max: +s[s.length - 1].toFixed(1),
           over50: s.filter((x) => x > 50).length }); } };
  const mv = setInterval(() => { moves[step++ % moves.length](); }, 1000);
  setTimeout(() => clearInterval(mv), ${ms});
  requestAnimationFrame(tick);
})`);
/** One full re-render (every source's setData) until the map is idle again, ms. */
const rerender = () => js(`new Promise((done) => { const t0 = performance.now(); render().then(() => gl.once('idle', () => done(Math.round(performance.now() - t0)))); })`);

const EXPECT = { aircraft: K * AC - (K / 2) * SHARED_AC, ship: K * SH, aprs: K * AP, dsc: K * DS };
const results = {};
try {
  for (const rate of [1, 4]) {
    await call('Emulation.setCPUThrottlingRate', { rate });
    console.log(`── ${K} busy receivers on a phone, CPU ×${rate} ──`);
    const t0 = Date.now();
    await call('Page.navigate', { url: `http://127.0.0.1:${DP}/community-map?cb=${rate}` });
    const loaded = await until(`window.__cm && window.__cm.up === ${K} && window.__cm.items >= ${EXPECT.aircraft + EXPECT.ship + EXPECT.aprs}`, rate > 1 ? 120000 : 60000);
    const wall = Date.now() - t0;
    ok(loaded, `all ${K} receivers read and merged (${await js('window.__cm && window.__cm.up')} up, ${await js('window.__cm && window.__cm.items')} items) in ${(wall / 1000).toFixed(1)} s`);
    await until(`gl && gl.loaded() && !gl.isMoving()`, 30000);
    await sleep(1500);
    const c = await js('window.__cm');
    const by = c.byKind || {};
    ok(by.aircraft === EXPECT.aircraft && by.ship === EXPECT.ship && by.aprs === EXPECT.aprs && by.dsc === EXPECT.dsc,
       `★★★ every item SHOWN — none cut: ${JSON.stringify({ aircraft: by.aircraft, ship: by.ship, aprs: by.aprs, dsc: by.dsc })} (want ${JSON.stringify(EXPECT)})`);
    const src = await js(`Object.fromEntries(DENSE_KINDS.map((k) => [k, gl.getSource('cm-d-' + k).serialize().data.features.length]))`);
    ok(src.aircraft === EXPECT.aircraft && src.ship === EXPECT.ship && src.aprs === EXPECT.aprs, `…and every one in the GPU sources (clustered symbol layers): ${JSON.stringify(src)}`);
    ok(c.perf && !(await js('window.__cmTrimmed && Object.keys(window.__cmTrimmed).length')), 'nothing reported trimmed (the servers sent everything they held)');
    // ★ a single aircraft, zoomed in, is drawn as itself (not a cluster): every item reachable
    const one = await js(`(() => { const it = [...ITEMS].find((i) => i.kind === 'aircraft' && i.heard.length === 1); MC.fitPause(); gl.jumpTo({ center: [it.lon, it.lat], zoom: 11 }); return it.key; })()`);
    await until(`gl.loaded() && !gl.isMoving()`, 20000); await sleep(800);
    const seen = await js(`(() => { const p = gl.project(ITEM_BY_KEY.get(${JSON.stringify(one)}) ? [ITEM_BY_KEY.get(${JSON.stringify(one)}).lon, ITEM_BY_KEY.get(${JSON.stringify(one)}).lat] : [0, 0]);
      return gl.queryRenderedFeatures([[p.x - 12, p.y - 12], [p.x + 12, p.y + 12]]).some((f) => f.properties && f.properties.id === ${JSON.stringify(one)}); })()`);
    ok(seen, `zoomed in, one aircraft (${one}) is drawn as itself — every item reachable`);
    await js(`gl.jumpTo({ center: [2, 47], zoom: 4.2 }); true`);
    await until(`gl.loaded() && !gl.isMoving()`, 20000); await sleep(800);
    const heap = await heapMb();
    heap.live = await js(`document.querySelectorAll('*').length`);
    heap.rows = await js(`document.querySelectorAll('.trkRow').length`);
    heap.markers = await js(`document.querySelectorAll('.maplibregl-marker').length`);
    const rr = await rerender();
    const fr = await frames(6000);
    results['x' + rate] = { loadS: +(wall / 1000).toFixed(1), perf: c.perf, heapMb: heap.js, domNodes: heap.nodes, rerenderMs: rr, frames: fr };
    console.log(`   load ${(wall / 1000).toFixed(1)} s (page: ${JSON.stringify({ firstData: c.perf.firstData, firstDraw: c.perf.firstDraw, full: c.perf.full })}) · JS heap ${heap.js} MB · DOM nodes ${heap.nodes}`);
    console.log(`   one full re-render (every source's setData, to idle): ${rr} ms · frames while zooming / panning: ${JSON.stringify(fr)}`);
    ok(heap.js < 400, `JS heap bounded on a phone (${heap.js} MB for ${c.items} items)`);
    /* ★★★ 11-30 THE LIST IN PAGES (Stuart: "100 the last line is the pages"): no cap — every item of the tab reachable, 100 DOM
     *  rows at most, the page bar the list's last line with the TRUE total (the tab's), the chip every item in the list */
    const pg = await js(`(() => { const b = document.querySelector('.rows .trkPager'); const tab = document.querySelector('.trkList .tab[aria-selected="true"]');
      return { rows: document.querySelectorAll('.rows .trkRow').length, tot: b ? b.querySelector('.pgTot').textContent : '', tab: tab ? tab.dataset.tab : '',
               tabN: tab ? Number(tab.querySelector('.tn').textContent) : 0, last: b ? b.lastElementChild && b.parentElement.lastElementChild === b : false,
               pages: b ? Math.max(...[...b.querySelectorAll('[data-pg]')].map((x) => Number(x.dataset.pg))) : 0,
               chip: (document.querySelector('.mDock[data-dock="list"] .cn') || {}).textContent || '' }; })()`);
    const nounOf = { air: 'aircraft', msgs: 'messages', sea: 'ships', navtex: 'NAVTEX items', other: 'items' };
    ok(pg.rows > 0 && pg.rows <= 100, `the LIST draws one page: ${pg.rows} DOM rows (≤ 100) of ${pg.tabN}`);
    ok(pg.tabN > 300 && pg.tot === `${pg.tabN.toLocaleString('en-GB')} ${nounOf[pg.tab]}`, `the page bar's total is the tab's TRUE count: "${pg.tot}" (tab ${pg.tab} ${pg.tabN}) — no 300 cap`);
    ok(pg.last, 'the page bar is the list\'s last line');
    ok(pg.pages === Math.ceil(pg.tabN / 100), `${pg.pages} pages for ${pg.tabN} (100 a page)`);
    ok(Number(pg.chip) >= pg.tabN, `the list chip says every item in the list (${pg.chip}), never the rows drawn`);
    if (rate === 1) {
      // the LAST page: the oldest item reachable; the order held off page 1; page 1 again: live
      await js(`document.querySelector('.rows .trkPager [data-pg="${pg.pages}"]').click(); true`); await sleep(400);
      const lp = await js(`(() => { const b = document.querySelector('.rows .trkPager'); return { rows: document.querySelectorAll('.rows .trkRow').length,
        cur: b.querySelector('[aria-current="page"]').dataset.pg, held: b.querySelector('.pgHeld').textContent,
        lastKey: [...document.querySelectorAll('.rows .trkRow')].pop().dataset.key }; })()`);
      const oldest = await js(`(() => { const t = LIST_TABS.find((x) => x.id === ${JSON.stringify(pg.tab)}); const its = SHOWN.filter((i) => t.kinds.includes(i.kind)).sort((a, b) => b.t - a.t); return its[its.length - 1].key; })()`);
      ok(Number(lp.cur) === pg.pages && lp.rows === pg.tabN - (pg.pages - 1) * 100, `the last page (${lp.cur}): ${lp.rows} rows — every one of ${pg.tabN} reachable`);
      ok(lp.lastKey === oldest || /^order held/.test(lp.held), `…its last row is the oldest item, or the order is held (${lp.lastKey} / ${oldest})`);
      ok(/^order held/.test(lp.held), `off page 1 the order is held, and says so quietly ("${lp.held}")`);
      await sleep(2500);   // a few re-renders: the held page keeps its rows
      const lp2 = await js(`[...document.querySelectorAll('.rows .trkRow')].pop().dataset.key`);
      ok(lp2 === lp.lastKey, 'the held page keeps its rows through the re-renders');
      await js(`document.querySelector('.rows .trkPager [data-pg="1"]').click(); true`); await sleep(400);
      ok(await js(`document.querySelector('.rows .trkPager .pgHeld').textContent === '' && document.querySelectorAll('.rows .trkRow').length === 100`), 'page 1: live again, 100 rows');
    }
    console.log(`   DOM: ${heap.live} elements in the document (${heap.rows} list rows, ${heap.markers} DOM markers); ${heap.nodes} nodes incl. unswept`);
    ok(heap.markers < 100 && heap.live < 6000, `the markers are GPU symbols, not DOM (${heap.markers} DOM markers, ${heap.live} elements)`);
    ok(fr.n > 0 && fr.median < (rate > 1 ? 120 : 60), `the map keeps moving (median frame ${fr.median} ms, p95 ${fr.p95} ms, ${fr.fps} fps)`);
  }
  ok(errors.length === 0, `no page errors (${errors.slice(0, 3).join(' | ')})`);
  console.log(`   (answer size per receiver: ${Math.round(Object.values(sizes)[0] / 1024)} KB raw; results ${JSON.stringify(results)})`);
  if (process.env.BUSY_RESULTS) fs.writeFileSync(process.env.BUSY_RESULTS, JSON.stringify(results, null, 2));
} catch (e) { ok(false, 'threw: ' + (e && e.stack || e)); }
clearTimeout(deadline);
console.log(`\n${pass} passed, ${fail} failed`);
cleanup();
process.exit(fail ? 1 : 0);
