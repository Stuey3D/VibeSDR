// test-web-map-pages.mjs — ★★★ 11-30 THE MAP LIST IN PAGES OF 100, NO CAP (Stuart: "message limit was removed but aircraft
// still limited to 300" · "100 the last line is the pages"). The real page from a real vibeserver (the VDL2 clip on a fake
// rtl_tcp: the DATALINK live), the shared aircraft table answered with 4 000 aircraft (CDP Fetch — the page's own poll of
// /vibeserver/aircraft.json), headless Edge, --mute-audio:
//   · the AIRCRAFT tab says 4000, the page bar (the list's last line) "4,000 aircraft", 40 pages, ≤ 100 DOM rows;
//   · every one of the 4 000 reached by paging (▶), the last page the 4 000th;
//   · off page 1 the order is held ("order held") and the rows stay put through the 3 s polls; page 1 live again;
//   · PageDown / PageUp and left / right on a highlighted row step a page, the highlight on the new page's first row;
//   · an aircraft chosen on the map (its key) opens the page its row is on, the row lit;
//   · the cost: rows in the DOM and ms per list update (mapChrome update) with 4 000 aircraft, every second.
//   VIBESERVER_BIN=…/vibeserver VIBE_VDL2_CLIP=…/v.cu8 node scripts/test-web-map-pages.mjs     (exit 3 = not run)
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '', CLIP = process.env.VIBE_VDL2_CLIP || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (![BIN, CLIP, EDGE].every((f) => f && fs.existsSync(f))) { console.log('   not run — VIBESERVER_BIN, VIBE_VDL2_CLIP and Edge needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const kids = [], dirs = [];
process.on('exit', () => { for (const k of kids) { try { k.kill('SIGKILL'); } catch {} } for (const d of dirs) { try { fs.rmSync(d, { recursive: true, force: true }); } catch {} } });
const watchdog = setTimeout(() => { console.log('   FAIL watchdog: 240 s'); process.exit(1); }, 240_000);
async function up(url) { for (let i = 0; i < 120; i++) { try { const r = await fetch(url); if (r.status < 500) return true; } catch {} await sleep(250); } return false; }

// ── 4 000 aircraft, the shared table's shape (vibe_aircraft_share.h; aviationMap.ts sharedSanitise) ──
const N = 4000;
function table() {
  const now = Math.floor(Date.now() / 1000);
  const aircraft = Array.from({ length: N }, (_, i) => {
    const icao = (0x400000 + i).toString(16).toUpperCase();
    return { key: icao, icao, flight: `TST${String(i).padStart(4, '0')}`, lat: 52.3 + ((i % 80) - 40) * 0.05, lon: -1.6 + (Math.floor(i / 80) - 25) * 0.08,
             alt: 30000, gs: 420, trk: (i * 7) % 360, src: ['VDL2'], srcAge: { VDL2: 5 + (i % 50) }, age: 5 + (i % 50), n: 0 };
  });
  return Buffer.from(JSON.stringify({ now, count: N, aircraft, stations: [] })).toString('base64');
}

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-pages-')); dirs.push(dir);
for (const x of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, x));
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Map pages', locator: 'IO92nh',
  radios: [{ serial: 'pg-one', label: 'Only radio', enabled: true, configured: true, users: 1 }] }));
const rtlPort = await freePort(), port = await freePort();
kids.push(spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000', '--hf', CLIP, '--hf-centre', '136850000'], { stdio: 'ignore' }));
await sleep(400);
const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
kids.push(spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '1'], { env, stdio: ['ignore', 'ignore', 'ignore'] }));
ok(await up(`http://127.0.0.1:${port}/vibeserver.json`), 'the radio is up');

// ── the page in headless Edge (muted), the aircraft table answered by us ──
const dbg = await freePort();
const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
  `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1440,1180', 'about:blank'], { stdio: 'ignore' });
kids.push(edge);
await sleep(2500);
const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
const ws = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
let id = 0; const pend = new Map(); const errs = []; let served = 0;
const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); ws.send(JSON.stringify({ id: i, method, params })); });
ws.onmessage = (e) => {
  const m = JSON.parse(e.data);
  if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
  if (m.method === 'Runtime.exceptionThrown') errs.push(m.params.exceptionDetails?.exception?.description?.slice(0, 300) || 'exception');
  if (m.method === 'Fetch.requestPaused') {
    served++;
    void send('Fetch.fulfillRequest', { requestId: m.params.requestId, responseCode: 200, responseHeaders: [{ name: 'Content-Type', value: 'application/json' }, { name: 'Cache-Control', value: 'no-store' }], body: table() });
  }
};
await new Promise((r) => { ws.onopen = r; });
const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.exception?.description; };
const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if (await ev(x)) return true; await sleep(250); } return false; };
const key = async (k, code = 0) => { await send('Input.dispatchKeyEvent', { type: 'keyDown', key: k, code: k, windowsVirtualKeyCode: code }); await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code: k, windowsVirtualKeyCode: code }); };
await send('Page.enable'); await send('Runtime.enable');
await send('Fetch.enable', { patterns: [{ urlPattern: '*/vibeserver/aircraft.json*', requestStage: 'Request' }] });
await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 1, mobile: true });

const V = `document.querySelector('.trkView:not([hidden])')`;
const R = `${V}.querySelector('.trkCard2[data-card="list"] .rows')`;
try {
  await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
  await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 20000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
  await until(`!!document.querySelector('#audioGate button')`, 15000);
  await ev(`document.querySelector('#audioGate button')?.click(); 1`);
  await sleep(2500);
  await ev(`document.getElementById('mMode')?.click()`); await sleep(600);
  await ev(`localStorage.setItem('vibesdr.airSeaLast', 'av'); document.getElementById('mModeAirSea')?.click(); /* ★★★ 12-09 AIR & SEA LIVE asks first: pick the mode on TUNE */ (async () => { for (let i = 0; i < 200; i++) { const b = document.querySelector('.tunePop [data-tune^="av:"]:not([aria-disabled])'); if (b) { b.click(); return true; } await new Promise((r) => setTimeout(r, 50)); } return false; })()`);
  ok(await until(`!!${V}`, 10000), 'the AIR & SEA map is up (the DATALINK live)');
  await ev(`(() => { const t = ${V}.querySelector('.trkCard2[data-card="list"]'); if (!t || t.hidden) ${V}.querySelector('[data-cbtn="list"]')?.click(); return 1; })()`);
  ok(await until(`!!${V}.querySelector('.trkList .hd .tab[data-tab="aircraft"]') && Number(${V}.querySelector('.trkList .hd .tab[data-tab="aircraft"] .tn').textContent) >= ${N}`, 20000),
     `the shared table's ${N} aircraft arrived (served ${served}×)`);
  await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="aircraft"]').click(); 1`); await sleep(1200);
  const S = `JSON.stringify((() => { const r = ${R}; const b = r.querySelector('.trkPager'); const tab = ${V}.querySelector('.trkList .hd .tab[data-tab="aircraft"] .tn');
    return { rows: r.querySelectorAll('.trkRow').length, keys: [...r.querySelectorAll('.trkRow')].map((x) => x.dataset.key), tab: Number(tab.textContent),
             tot: b ? b.querySelector('.pgTot').textContent : '', held: b ? b.querySelector('.pgHeld').textContent : '', last: !!b && r.lastElementChild === b,
             cur: b ? Number((b.querySelector('[aria-current="page"]') || {}).dataset?.pg || 0) : 0, pages: b ? Math.max(...[...b.querySelectorAll('[data-pgk^="p"]')].map((x) => Number(x.dataset.pg))) : 0,
             chip: (${V}.querySelector('.mDock[data-dock="list"] .cn') || {}).textContent || '', page: window.__vibeAvLog ? null : null,
             hiRow: (() => { const h = document.querySelector('.gpFocus'); return h && h.classList.contains('trkRow') ? h.dataset.key : ''; })() }; })())`;
  const st = async () => JSON.parse(await ev(S));
  let s = await st();
  ok(s.tab >= N && s.tot === `${s.tab.toLocaleString('en-GB')} aircraft`, `the tab says ${s.tab} and the page bar "${s.tot}" — the TRUE count, no 300`);
  ok(s.rows === 100 && s.last && s.cur === 1, `page 1: ${s.rows} DOM rows (100), the page bar the list's last line, page ${s.cur}`);
  ok(s.pages === Math.ceil(s.tab / 100), `${s.pages} pages`);
  ok(Number(s.chip) >= s.tab, `the list chip says the true count (${s.chip}), not the rows drawn`);

  // ── the cost: rows in the DOM, ms per list update (mapChrome update — the host's page HTML included) at 4 000, live ──
  const cost = JSON.parse(await ev(`(async () => { const v = window.__vibeTrkView; const t = []; const o = v.update; v.update = function (...a) { const t0 = performance.now(); const r = o.apply(this, a); t.push(performance.now() - t0); return r; };
    const pt = []; const op = v['pageRows']; v['pageRows'] = function (...a) { const t0 = performance.now(); const r = op.apply(this, a); pt.push(performance.now() - t0); return r; };
    let lt = 0; const po = new PerformanceObserver((l) => { for (const e of l.getEntries()) lt += e.duration; }); try { po.observe({ type: 'longtask', buffered: false }); } catch {}
    await new Promise((r) => setTimeout(r, 6500)); v.update = o; v['pageRows'] = op; po.disconnect(); t.sort((a, b) => a - b); pt.sort((a, b) => a - b);
    // the old way, in this page: 300 rows of this list's own markup set as the rows' HTML (what each update did before)
    const r = ${R}; const html = [...r.querySelectorAll('.trkRow')].map((x) => x.outerHTML).join(''); const big = html + html + html; const q = []; const keep = r.innerHTML;
    for (let i = 0; i < 6; i++) { const t0 = performance.now(); r.innerHTML = big; void r.offsetHeight; q.push(performance.now() - t0); r.innerHTML = html; void r.offsetHeight; }
    r.innerHTML = keep; q.sort((a, b) => a - b);
    const p = []; for (let i = 0; i < 6; i++) { const t0 = performance.now(); r.innerHTML = html; void r.offsetHeight; p.push(performance.now() - t0); } r.innerHTML = keep; p.sort((a, b) => a - b);
    return JSON.stringify({ n: t.length, median: +t[t.length >> 1].toFixed(2), max: +t[t.length - 1].toFixed(2), longTaskMs: Math.round(lt), dom: document.querySelectorAll('*').length,
      set300: +q[q.length >> 1].toFixed(2), set100: +p[p.length >> 1].toFixed(2), page: +(pt[pt.length >> 1] || 0).toFixed(2), markers: document.querySelectorAll('.vtl-mk, .maplibregl-marker').length }); })()`));
  console.log(`   COST at ${N} aircraft: ${cost.n} list updates in 6.5 s, median ${cost.median} ms (max ${cost.max}) per update; long tasks ${cost.longTaskMs} ms; ${s.rows} rows in the DOM; ${cost.dom} elements in the document`);
  console.log(`   of which the LIST's page (keys → the page's 100 rows' HTML + the bar): median ${cost.page} ms; DOM map markers ${cost.markers}`);
  console.log(`   (in this page: 300 rows of the list's markup set + laid out ${cost.set300} ms · 100 rows ${cost.set100} ms)`);
  ok(cost.n >= 2 && cost.median < 50, `a list update at ${N} aircraft costs ${cost.median} ms (median)`);

  if (process.env.PAGES_PROFILE) {   // where the main thread goes at 4 000 aircraft (self time by function, 4 s)
    await send('Profiler.enable'); await send('Profiler.start'); await sleep(4000);
    const pr = (await send('Profiler.stop')).result.profile; const self = new Map(); const dt = pr.timeDeltas; const byId = new Map(pr.nodes.map((n) => [n.id, n]));
    pr.samples.forEach((sid, i) => { const n = byId.get(sid); const k = `${n.callFrame.functionName || '(anon)'} ${n.callFrame.url.split('/').pop()}:${n.callFrame.lineNumber}`; self.set(k, (self.get(k) || 0) + (dt[i] || 0) / 1000); });
    console.log('   PROFILE (self ms in 4 s):', [...self.entries()].sort((a, b) => b[1] - a[1]).slice(0, 14).map(([k, v]) => `${Math.round(v)} ${k}`).join(' | '));
    console.log('   ELEMENTS:', await ev(`JSON.stringify(Object.entries([...document.querySelectorAll('*')].reduce((m, e) => { const k = e.tagName + '.' + (e.getAttribute('class') || '').split(' ')[0]; m[k] = (m[k] || 0) + 1; return m; }, {})).sort((a, b) => b[1] - a[1]).slice(0, 6))`));
  }
  // ── every one reached by paging: ▶ from page 1 to the last ──
  const seen = new Set(s.keys);
  for (let i = 2; i <= s.pages + 3 && !(await ev(`${R}.querySelector('.trkPager [data-pgk="next"]').disabled`)); i++) {   // ★ a new one sorting last joins the held order's end
    await ev(`${R}.querySelector('.trkPager [data-pgk="next"]').click(); 1`);
    const t = await st(); t.keys.forEach((k) => seen.add(k));
    if (t.cur !== i) { ok(false, `▶ reached page ${t.cur}, wanted ${i}`); break; }
  }
  s = await st();
  ok(seen.size >= N && await ev(`${R}.querySelector('.trkPager [data-pgk="next"]').disabled`), `every one of the ${s.tab} reached by paging: ${seen.size} different rows, ▶ off on the last page (${s.cur} of ${s.pages})`);
  ok(/^order held/.test(s.held), `off page 1 the order is held, and says so quietly ("${s.held}")`);
  await sleep(3500);   // a poll and a few re-renders
  const s2 = await st();
  ok(JSON.stringify(s2.keys) === JSON.stringify(s.keys) && s2.cur === s.cur, 'the held page keeps its rows through the polls');
  await ev(`${R}.querySelector('.trkPager [data-pg="1"]').click(); 1`); await sleep(300);
  s = await st();
  ok(s.cur === 1 && s.held === '' && s.rows === 100, 'page 1: live again');

  // ── the keyboard: PageDown / PageUp, left / right on a row; the highlight lands on the new page's first row ──
  await key('PageDown', 34); await sleep(400);
  s = await st();
  ok(s.cur === 2 && s.hiRow && s.hiRow === s.keys[0], `PageDown: page ${s.cur}, the highlight on its first row (${s.hiRow})`);
  const dbgHi = async (w) => console.log('   ·', w, await ev(`JSON.stringify((() => { const h = document.querySelector('.gpFocus'); return { pg: window.__vibeTrkView.pageNow.page, hi: h ? h.className + ' ' + (h.dataset.key || '') : null, par: h && h.parentElement ? h.parentElement.className + (h.parentElement.hasAttribute('data-navpage') ? ' [navpage]' : '') : '', conn: h ? h.isConnected : null, act: document.activeElement && document.activeElement.className }; })())`));
  if (process.env.PAGES_DEBUG) await dbgHi('before right');
  await key('ArrowRight', 39); await sleep(400);
  if (process.env.PAGES_DEBUG) await dbgHi('after right');
  s = await st();
  ok(s.cur === 3 && s.hiRow === s.keys[0], `right on a row: page ${s.cur}, the highlight on its first row`);
  await key('ArrowLeft', 37); await sleep(400); await key('PageUp', 33); await sleep(400);
  s = await st();
  ok(s.cur === 1 && s.hiRow === s.keys[0], `left, then PageUp: page ${s.cur}, the highlight on ${s.hiRow} (first ${s.keys[0]})`);
  await key('ArrowDown', 40); await sleep(250);
  s = await st();
  ok(s.cur === 1 && s.hiRow === s.keys[1], `up / down still walk the rows (page ${s.cur}, on ${s.hiRow}, second ${s.keys[1]})`);

  // ── an aircraft chosen on the map opens its row's page (mapChrome markSel — the ADS-B / track layers' onSelect) ──
  const far = JSON.parse(await ev(`(() => { const v = window.__vibeTrkView; const ks = v['pgSrc'].keys; const i = ks.length - 150; return JSON.stringify({ k: ks[i], page: Math.floor(i / 100) + 1 }); })()`));
  await ev(`window.__vibeTrkView['markSel'](${JSON.stringify(far.k)}); 1`); await sleep(400);
  s = await st();
  const lit = await ev(`!!${R}.querySelector('.trkRow.sel[data-key="${far.k}"]')`);
  ok(s.cur === far.page && s.keys.includes(far.k) && lit, `chosen on the map, ${far.k} — its page (${s.cur}, wanted ${far.page}, of ${s.pages}) opens, its row lit`);
  await ev(`window.__vibeTrkView['markSel'](''); 1`);
  ok(errs.length === 0, `no page errors (${errs.slice(0, 3).join(' | ')})`);
} catch (e) { ok(false, 'threw: ' + (e && e.stack || e)); }
clearTimeout(watchdog);
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
