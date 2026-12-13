// test-web-digimsgs.mjs — ★★★ b101 THE AMATEUR MAP's MESSAGES TAB (Stuart 11-30: "is it possible to save the ft8 etc messages
// and view them in the list on the map with the expand and explain buttons?" — docs/v12/DIGI-MSGS.md).
// The REAL server (fake rtl_tcp, no signal needed) with a seeded day of decodes in its log folder (<data>/gallery/.digimsgs,
// vibe_digi_msglog.h's hourly files — 4 000 over the last 23 h), its RAM held to the floor (VIBE_MAP_RAM_MB=64 → 1 500 rows, so
// the answers reach the DISK); the REAL built page (web/dist) in headless Edge, MUTED (tests are silent), from a stand-in that
// serves it, the GPU map's files and a station store answer — and passes /vibeserver/digimsgs.json through to the real server.
// Checked:
//   · the server reads the day back (v:2, total, disk) and answers one station's whole day (key=);
//   · the map window: a MESSAGES tab beside the stations — "MESSAGES · last 24 h" and the server's TOTAL;
//   · pages of 100 (the page bar), newest first; the LAST page asks the server for an OLDER one (before=), never twice;
//   · EXPAND / EXPLAIN in the list's head: the detail line (locator, km, bearing, hh:mm:ssz, SNR, DT, MHz) and the plain
//     English (amateurExplain) with the message as decoded under it; EXPLAIN is the decoder box's own setting (vibe.cwPlain);
//   · a message tapped → its station centred on the map; a message from a station with no locator says so;
//   · a station tapped (its SPOTS row) → its OWN messages from the server (a 22 h old one too) + "Messages with …" and × ALL;
//     a station popup's MESSAGES › does the same;
//   · never faster than the 5 s floor; this server's own HTTP only;
//   · ★★★ 11-30 a STATION's CARD (a SPOTS row, a MESSAGES row): its details and its messages (EXPAND / EXPLAIN), the track
//     layer's card frame, its ×, inside the window at three sizes, one card at a time on a phone;
//   · ★★★ 11-30 CW / RTTY overs in the MESSAGES (120 characters, wrapped; EXPLAIN = the box's CW reader); LIVE — the
//     skimmers' view from a stand-in skimlive.json (pages of 100, unconfirmed rows, the 2 s floor, off = no asks); the last row
//     and the page bar clear of the bottom bar at three sizes;
//   · ★★★ 11-30 SPOTS (249 stations): pages of 100, the true total in the tab, the bar and the chip, page 3's last 49; the
//     BAND and MODE rows' ALL chips (pressed with every chip on → all off; else → all on), remembered;
//   · the tab, the keys and the rows on screen at 1440×900, 390×844 and 844×390.
//   VIBESERVER_BIN=…/vibeserver node scripts/test-web-digimsgs.mjs [screenshotDir]   (exit 3 = not run)
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import net from 'node:net';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const DIST = path.join(root, 'web/dist'), MAPKIT = path.join(root, 'web/mapkit'), DIRGL = path.join(root, 'directory/public/mapgl');
const EDGE = process.env.EDGE || process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell';
const BIN = process.env.VIBESERVER_BIN || '';
const SHOTS = process.argv[2] || '';
if (!fs.existsSync(EDGE) || !BIN || !fs.existsSync(BIN)) { console.log('   (not run — Edge and VIBESERVER_BIN needed)'); process.exit(3); }
if (!fs.existsSync(path.join(DIST, 'vibesdr.html'))) { console.log('   (not run — build the page first: node scripts/build-web.mjs)'); process.exit(3); }
if (SHOTS) fs.mkdirSync(SHOTS, { recursive: true });
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const T = fs.mkdtempSync(path.join(os.tmpdir(), 'digimsgs-'));
const procs = [];
const cleanup = () => { for (const p of procs) { try { p.kill('SIGKILL'); } catch {} } try { fs.rmSync(T, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} };
process.on('exit', cleanup);
setTimeout(() => { console.log('   FAIL deadline (300 s)'); process.exit(1); }, 300000).unref();

// ── a day of decodes in the log's own files (vibe_digi_msglog.h: seq t mode call grid band snr hz dt via how msg) ──
const SEEDED = 4000, KEY = 'DL7ARV', FILL = 240;
const CW_OVER = 'CQ CQ DE G3CWX G3CWX PSE K TNX FER CALL UR RST 599 599 NAME IS JOHN QTH IS LONDON HW CPY? BK DE G3CWX K 73 ES GL OM';   // 120
// ★★★ 11-30 the stand-in's skimlive.json (the server's background CW / RTTY skimmers, unconfirmed included): 150 signals
const SKIM_N = 150;
const skimLive = () => { const T = Date.now(); return { v: 1, t: T, lists: [
  { kind: 'cw', band: '40m', centre: 7030000, width: 48000, signals: Array.from({ length: SKIM_N - 2 }, (_, i) => ({ id: i + 1, hz: 7006000 + i * 160, audio: 0, wpm: 18 + (i % 12), wpmLo: 17 + (i % 12), wpmHi: 20 + (i % 12),
    snr: 3 + (i % 20), q: ['high', 'medium', 'low', 'poor'][i % 4], active: i % 3 !== 0, last: T - (i % 3 === 0 ? 40000 + i * 100 : 500 + i * 10), first: T - 120000,
    call: i % 5 === 0 ? '' : `G${i}CW`, country: i % 5 === 0 ? '' : 'England', text: i === 1 ? 'VVV VVV ' + 'QRL? '.repeat(40) + 'CQ CQ DE G1CW G1CW K' : `CQ DE G${i}CW K` })) },
  { kind: 'rtty', band: '20m', centre: 14085000, width: 48000, signals: [
    { id: 1, hz: 14083000, audio: 0, shift: 170, set: true, baud: 45.45, reverse: false, settings: '45.45 baud · 170 Hz shift · normal', snr: 11, q: 'high', active: true, last: T - 300, first: T - 60000, call: 'DL1RTY', country: 'Germany', text: 'CQ TEST DL1RTY DL1RTY' },
    { id: 2, hz: 14090000, audio: 0, shift: 170, set: false, baud: 0, reverse: false, settings: '', snr: 4, q: 'poor', active: true, last: T - 200, first: T - 3000, call: '', country: '', text: '' }] }] }; };
const skimAsks = [];
const CALLS = [['G4ABC', 'IO91'], ['EA8XYZ', 'IL18'], ['W1AW', 'FN31'], ['JA1ABC', 'PM95'], ['OH2BH', 'KP20'], ['VK2XYZ', 'QF56'], ['K1JT', 'FN20'], ['PY2ABC', 'GG66']];
function seed(dir) {
  const d = path.join(dir, 'data', 'gallery', '.digimsgs');
  fs.mkdirSync(d, { recursive: true });
  const now = Date.now() / 1000, from = now - 23 * 3600;
  const files = new Map();
  for (let i = 0; i < SEEDED; i++) {
    const t = Math.floor((from + (i / SEEDED) * (23 * 3600 - 300)) / 15) * 15;
    const [c, g] = CALLS[i % CALLS.length];
    let call = c, grid = g, msg = `CQ ${c} ${g}`, mode = 'FT8', how = '';
    if (i % 50 === 0) { call = KEY; grid = 'JO62'; msg = `CQ DX ${KEY} JO62`; }            // DL7ARV calls CQ every 50th
    else if (i % 50 === 25) { call = 'G4ABC'; grid = ''; msg = `${KEY} G4ABC -12`; }         // …and G4ABC answers it
    else if (i % 100 === 13) { call = 'G3CWX'; grid = ''; mode = 'CW'; how = 'TEXT'; msg = CW_OVER; }       // ★ 11-30 a CW over (the sent text, 120)
    else if (i % 100 === 63) { call = 'DL1RTY'; grid = ''; mode = 'RTTY'; how = 'TEXT'; msg = 'CQ TEST DL1RTY DL1RTY PSE K'; }   // …and an RTTY one
    else if (i % 7 === 3) { grid = ''; msg = `${CALLS[(i + 1) % CALLS.length][0]} ${c} RR73`; }
    const h = new Date(t * 1000); const name = `${h.getUTCFullYear()}${String(h.getUTCMonth() + 1).padStart(2, '0')}${String(h.getUTCDate()).padStart(2, '0')}-${String(h.getUTCHours()).padStart(2, '0')}.tsv`;
    const line = [i + 1, t.toFixed(1), mode, call, grid, '20m', -10 - (i % 12), 14074000 + (i % 2500), '0.10', '', how, msg].join('\t') + '\n';
    files.set(name, (files.get(name) || '') + line);
  }
  for (const [n, body] of files) fs.writeFileSync(path.join(d, n), body);
}

// ── the real server ──
for (const d of ['data', 'run', 'browser']) fs.mkdirSync(path.join(T, d), { recursive: true });
fs.writeFileSync(path.join(T, 'config.json'), JSON.stringify({ configured: true, name: 'Digital messages test', locator: 'IO90bs', adminPass: 'digimsgs-web-admin', galleryMb: 50,
  radios: [{ serial: 'digimsgs-web', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));
seed(T);
const rtlPort = await freePort(), vsPort = await freePort();
procs.push(spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' }));
await sleep(400);
procs.push(spawn('nice', ['-n', '10', BIN, '--tcp', `127.0.0.1:${rtlPort}`, '--port', String(vsPort), '--rate', '2400000', '--freq', '14074000', '--mode', 'usb', '--users', '1'],
  { env: { ...process.env, VIBESERVER_CONFIG: path.join(T, 'config.json'), VIBESERVER_DATA_DIR: path.join(T, 'data'), VIBESERVER_RUNTIME_DIR: path.join(T, 'run'), VIBE_MAP_RAM_MB: '64' },
    stdio: ['ignore', fs.openSync(path.join(T, 'server.log'), 'a'), 'ignore'] }));
for (let i = 0; i < 80; i++) { try { const r = await fetch(`http://127.0.0.1:${vsPort}/vibeserver.json`); if (r.ok) break; } catch {} await sleep(250); }
const getJ = async (q) => { try { const r = await fetch(`http://127.0.0.1:${vsPort}/vibeserver/digimsgs.json?${q}`); return r.ok ? await r.json() : null; } catch { return null; } };

// ── the stand-in: the built page, the map's files, a station store; the log passed through to the real server ──
const now = () => Math.floor(Date.now() / 1000);
const ST = [[KEY, 'JO62', 'FT8', '20m', 52.5, 13.0, 930, 'Germany'], ...CALLS.map(([c, g], i) => [c, g, 'FT8', '20m', [51.5, 28.5, 41.5, 35.5, 60.2, -33.5, 40.4, -23.5][i], [-0.5, -16, -72.5, 139, 24.9, 151, -74.6, -46.5][i], 1000 + i * 1000, '']),
  // ★★★ 11-30 a busy window: 240 more stations (older than the ones above) on 40 m and in FT4 too — the SPOTS list in pages of 100
  //   with its true total, and the BAND / MODE rows' ALL chips
  ...Array.from({ length: FILL }, (_, i) => [`M${i}TST`, 'JO01', i % 3 === 0 ? 'FT4' : 'FT8', i % 2 ? '40m' : '20m', -60 + (i * 7) % 120, -170 + (i * 13) % 340, 2000 + i * 10, ''])];
const stations = () => ({ now: now(), window: '24h', since: 0, total: ST.length, count: ST.length, truncated: 0, decodesToday: SEEDED,
  stations: ST.map(([call, grid, mode, band, lat, lon, km, country], i) => ({ call, grid, mode, band, lat, lon, km, country, freq: 14074000, count: 3, snr: -10, first: now() - 7200, last: now() - 30 - i * 10, src: 1, modes: [mode], bands: [band] })) });
const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.pbf': 'application/x-protobuf', '.png': 'image/png', '.pmtiles': 'application/octet-stream' };
function sendFile(req, res, f) {
  const size = fs.statSync(f).size, type = TYPES[path.extname(f)] || 'application/octet-stream';
  const m = /^bytes=(\d+)-(\d*)$/.exec(req.headers.range || '');
  if (m) { const a = Number(m[1]), b = m[2] ? Math.min(Number(m[2]), size - 1) : size - 1;
    res.writeHead(206, { 'content-type': type, 'content-range': `bytes ${a}-${b}/${size}`, 'content-length': b - a + 1, 'accept-ranges': 'bytes' }); fs.createReadStream(f, { start: a, end: b }).pipe(res); }
  else { res.writeHead(200, { 'content-type': type, 'content-length': size }); fs.createReadStream(f).pipe(res); }
}
const inDir = (base, rel) => { const f = path.join(base, path.normalize(rel).replace(/^(\.\.[/\\])+/, '')); return f.startsWith(base) && fs.existsSync(f) && fs.statSync(f).isFile() ? f : null; };
const asks = [];   // every digimsgs.json the page asked for: [ms, query]
const srv = http.createServer(async (req, res) => {
  const u = new URL(req.url, 'http://x'), p = decodeURIComponent(u.pathname);
  if (/stations\.json$/.test(p)) { res.writeHead(200, { 'content-type': 'application/json' }); res.end(JSON.stringify(stations())); return; }
  if (p === '/vibeserver/skimlive.json') { skimAsks.push(Date.now()); res.writeHead(200, { 'content-type': 'application/json' }); res.end(JSON.stringify(skimLive())); return; }
  if (p === '/vibeserver/digimsgs.json') {
    asks.push([Date.now(), u.search]);
    try { const r = await fetch(`http://127.0.0.1:${vsPort}${p}${u.search}`); const b = await r.text(); res.writeHead(r.status, { 'content-type': 'application/json' }); res.end(b); }
    catch { res.writeHead(502); res.end(); }
    return;
  }
  if (p === '/' || p === '/index.html') return sendFile(req, res, path.join(DIST, 'vibesdr.html'));
  if (p.startsWith('/vs/')) { const f = inDir(DIST, p); if (f) return sendFile(req, res, f); }
  if (p.startsWith('/mapgl/')) {
    const rel = p.slice(7);
    const f = rel === 'vibemap-style.json' ? path.join(MAPKIT, rel) : rel.startsWith('vendor/') ? inDir(path.join(MAPKIT, 'vendor'), rel.slice(7)) || inDir(path.join(DIRGL, 'vendor'), rel.slice(7))
      : (MAPKIT && inDir(MAPKIT, rel)) || inDir(DIRGL, rel);
    if (f) return sendFile(req, res, f);
  }
  res.writeHead(404); res.end();
});
// ★★★ 11-30 every WebSocket either tab asks for (the radio session's sockets): the map's own tab must ask for none
let upgrades = 0;
srv.on('upgrade', (req, sock) => { upgrades++; sock.destroy(); });
const PORT = await new Promise((r) => srv.listen(0, '127.0.0.1', () => r(srv.address().port)));

// ── the browser (muted) ──
const cdp = await freePort();
procs.push(spawn('nice', ['-n', '10', EDGE, '--headless=new', '--mute-audio', '--disable-audio-output', '--no-first-run', '--no-default-browser-check',
  '--disable-extensions', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist', '--disable-popup-blocking',
  `--remote-debugging-port=${cdp}`, `--user-data-dir=${path.join(T, 'browser')}`, '--window-size=1440,900', 'about:blank'], { stdio: 'ignore' }));
const list = async () => { try { return await (await fetch(`http://127.0.0.1:${cdp}/json/list`)).json(); } catch { return []; } };
async function attach(t) {
  const ws = new WebSocket(t.webSocketDebuggerUrl); let id = 0; const pend = new Map(); const errors = [];
  ws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
    if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text); };
  await new Promise((r) => (ws.onopen = r));
  const call = (method, params = {}) => Promise.race([new Promise((r) => { const n = ++id; pend.set(n, r); ws.send(JSON.stringify({ id: n, method, params })); }), sleep(15000).then(() => ({}))]);
  const js = async (x, gesture = false) => (await call('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true, userGesture: gesture })).result?.result?.value;
  const until = async (x, ms = 15000) => { const end = Date.now() + ms; while (Date.now() < end) { if (await js(x)) return true; await sleep(200); } return false; };
  await call('Runtime.enable'); await call('Page.enable');
  return { ws, call, js, until, errors };
}
let page;
for (let i = 0; i < 60 && !page; i++) { page = (await list()).find((t) => t.type === 'page'); if (!page) await sleep(250); }
const P = await attach(page);
const shot = async (W, name) => { if (!SHOTS) return; const r = await W.call('Page.captureScreenshot', { format: 'png' }); if (r.result) { fs.writeFileSync(path.join(SHOTS, name), Buffer.from(r.result.data, 'base64')); console.log(`   (screenshot ${name})`); } };

try {
  console.log('── the server keeps the day (vibe_digi_msglog.h) ──');
  const j0 = await getJ('window=86400&max=5');
  ok(j0 && j0.v === 2 && j0.total === SEEDED && j0.disk === true && j0.seq === SEEDED, `the day read back: v ${j0?.v}, total ${j0?.total}, seq ${j0?.seq}, disk ${j0?.disk}`);
  const jk = await getJ(`window=86400&max=1500&key=${KEY.toLowerCase()}`);
  const keyN = SEEDED / 50 * 2;
  ok(jk && jk.total === keyN && jk.msgs.length === keyN && jk.msgs.at(-1).t < Date.now() / 1000 - 20 * 3600, `key=${KEY}: ${jk?.total} (its CQs and G4ABC's replies) over the day, the oldest ${jk ? ((Date.now() / 1000 - jk.msgs.at(-1).t) / 3600).toFixed(1) : '?'} h ago`);
  ok(j0 && j0.msgs[0].msg && j0.msgs[0].call && j0.msgs[0].dt === 0.1, `a message's fields: ${JSON.stringify(j0?.msgs[0])}`);

  console.log('── the AMATEUR map window, its MESSAGES tab ──');
  await P.call('Page.navigate', { url: `http://127.0.0.1:${PORT}/` });
  ok(await P.until(`typeof window.__vibeOpenDigiMap === 'function'`, 20000), 'the radio page loaded');
  await P.js(`localStorage.removeItem('vibe.cwPlain'); localStorage.removeItem('vibesdr.digiMsgsExpand'); true`);
  await sleep(1000);
  const before = new Set((await list()).map((t) => t.id));
  await P.js(`window.__vibeOpenDigiMap({ layer: 'spots' }); true`, true);
  let mt = null;
  for (let i = 0; i < 60 && !mt; i++) { await sleep(250); mt = (await list()).find((t) => t.type === 'page' && !before.has(t.id)); }
  ok(!!mt, 'the map window opened');
  // ★★★ 11-30 ITS OWN TAB (viewTab.ts — Stuart: the maps open in a separate tab, so a busy map never stalls the radio's audio)
  ok(/\/\?view=amateur&layer=spots&window=24h(&|$)/.test(mt?.url || ''), `…as a NEW TAB on this page's address with ?view=amateur (${mt?.url})`);
  const M = await attach(mt);
  ok(await M.js(`window.opener === null`) === true, '…opened with noopener: no opener (its own process, no handle back)');
  await M.call('Emulation.setDeviceMetricsOverride', { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });
  ok(await M.until(`typeof DMF !== 'undefined' && !!DMF && !!window.VibeDigiMsgs && typeof stored !== 'undefined' && stored.size === ${ST.length}`, 25000), 'the messages code (window.VibeDigiMsgs) and the stations are there');
  ok(await M.until(`DMF.all.ok === true && DMF.all.msgs.length >= 1500`, 20000), `the newest page on open: ${await M.js(`JSON.stringify({ ok: DMF.all.ok, n: DMF.all.msgs.length, total: DMF.all.total, more: DMF.all.more })`)}`);
  const TAB = `document.querySelector('.trkList .hd .tab[data-tab="messages"]')`;
  ok(await M.until(`!!${TAB}`, 5000), 'a MESSAGES tab beside the stations');
  const tabTxt = await M.js(`${TAB}.textContent`);
  ok(/MESSAGES · last 24 h/.test(tabTxt) && (tabTxt.includes(SEEDED.toLocaleString('en-GB')) || tabTxt.includes(String(SEEDED))), `the tab says the window and the server's total: "${tabTxt}"`);
  ok(await M.js(`[...document.querySelectorAll('.trkList .hd .tab')].map(t => t.dataset.tab).join()`) === 'spots,messages', 'SPOTS · MESSAGES');
  await M.js(`MC.card('list', true); ${TAB}.click(); true`); await sleep(600);
  const R = `[...document.querySelectorAll('.trkList .rows .dmRow')]`;
  ok(await M.js(`${R}.length`) === 100, `a page of 100 rows (${await M.js(`${R}.length`)})`);
  ok(await M.js(`${R}[0].dataset.key`) === `m:${SEEDED}` && await M.js(`!!document.querySelector('.trkList .rows .trkPager')`), `newest first (${await M.js(`${R}[0].dataset.key`)}), the page bar`);
  ok(await M.js(`/CQ|RR73|-1\\d/.test(${R}[0].querySelector('.id small').textContent) && /FT8 · 20m/.test(${R}[0].querySelector('.id small').textContent)`), `a collapsed row: mode · band · the message ("${await M.js(`${R}[0].querySelector('.id small').textContent`)}")`);
  ok(await M.js(`/^\\d\\d:\\d\\d:\\d\\d$/.test(${R}[0].querySelector('.agL').textContent)`), 'the UTC time on the right');
  { // ★ 11-30 a CW over: the station's sent text, 120 characters, wrapped in the row (never clipped)
    const c = JSON.parse(await M.js(`JSON.stringify((() => { const r = ${R}.find(x => x.dataset.call === 'G3CWX'); if (!r) return null; const sm = r.querySelector('small.dmSec'); const lh = parseFloat(getComputedStyle(sm).lineHeight) || 14;
      return { txt: sm.textContent, lines: Math.round(sm.getBoundingClientRect().height / lh), clip: sm.scrollWidth > sm.clientWidth + 1, inRow: sm.getBoundingClientRect().bottom <= r.getBoundingClientRect().bottom + 0.5 }; })())`));
    ok(c && c.txt.includes(CW_OVER) && /^CW · 20m · /.test(c.txt), `a CW over in the MESSAGES: its whole sent text ("${c?.txt.slice(0, 50)}…")`);
    ok(c && c.lines >= 2 && !c.clip && c.inRow, `…wrapped cleanly in its row (${c?.lines} lines, clipped ${c?.clip})`);
    ok(await M.js(`${R}.some(x => x.dataset.call === 'DL1RTY' && /RTTY · 20m · CQ TEST DL1RTY/.test(x.textContent))`), 'an RTTY over too');
  }
  await shot(M, 'digimsgs-1440-collapsed.png');

  console.log('── EXPAND and EXPLAIN (the decoder box\'s) ──');
  const KEYS = `[...document.querySelectorAll('.trkList .hd .lKeys button')]`;
  ok(await M.js(`${KEYS}.map(b => b.textContent).join()`) === 'LIVE,EXPAND,EXPLAIN', `the keys in the list's bar: ${await M.js(`${KEYS}.map(b => b.textContent).join()`)}`);
  await M.js(`${KEYS}[1].click(); true`); await sleep(300);
  const dkey = await M.js(`(() => { const r = [...document.querySelectorAll('.trkList .rows .dmRow')].find(x => x.dataset.call === '${KEY}'); return r ? r.querySelector('.dmDet').textContent : ''; })()`);
  ok(/JO62/.test(dkey) && /\d\d:\d\d:\d\dz/.test(dkey) && /-\d+\sdB/.test(dkey) && /DT\s\+0\.1\ss/.test(dkey) && /14\.07\d+\sMHz/.test(dkey) && /Germany/.test(dkey), `EXPAND: the detail line "${dkey}"`);
  // ★ the stand-in has no /location, so the window has no receiver: the distance and bearing from one, through the same code
  const withRx = await M.js(`(() => { const d = document.createElement('div'); d.innerHTML = VibeDigiMsgs.rowHtml(DMF.all.msgs.find(m => m.call === '${KEY}'), { me: { lat: 51.0, lon: -1.0 }, expand: true, explain: false }); return d.querySelector('.dmDet').textContent; })()`);
  ok(/ · 9\d\d\skm · \d+° · /.test(withRx), `…with a receiver (IO91): the distance and bearing too ("${withRx}")`);
  ok(await M.js(`${R}.every(r => !!r.querySelector('.dmMsg'))`) && await M.js(`localStorage.getItem('vibesdr.digiMsgsExpand')`) === '1', 'EXPAND: every row its message line; remembered');
  await M.js(`${KEYS}[2].click(); true`); await sleep(300);
  const ex = await M.js(`(() => { const r = [...document.querySelectorAll('.trkList .rows .dmRow')].find(x => x.dataset.call === '${KEY}'); return r ? [r.querySelector('.dmExpl')?.textContent || '', r.querySelector('.dmRaw')?.textContent || ''] : null; })()`);
  ok(ex && /DL7ARV/.test(ex[0]) && /(long-distance|DX)/i.test(ex[0]) && ex[0] !== ex[1] && /CQ DX DL7ARV JO62/.test(ex[1]), `EXPLAIN: "${ex?.[0]}" with the message as decoded under it ("${ex?.[1]}")`);
  ok(await M.js(`localStorage.getItem('vibe.cwPlain')`) === '1' && await M.js(`${KEYS}.map(b => b.textContent).join()`) === 'LIVE,COLLAPSE,RAW', 'EXPLAIN is the decoder box\'s own setting (vibe.cwPlain); the keys say COLLAPSE · RAW');
  { const c = JSON.parse(await M.js(`JSON.stringify((() => { const r = ${R}.find(x => x.dataset.call === 'G3CWX'); return r ? { ex: r.querySelector('.dmExpl')?.textContent || '', raw: r.querySelector('.dmRaw')?.textContent || '', want: VibeDigiMsgs.plainEnglish(${JSON.stringify(CW_OVER)}) } : null; })())`));
    ok(c && c.ex === c.want && c.ex !== CW_OVER && c.raw === CW_OVER, `EXPLAIN on the CW over: the decoder box's CW reader ("${c?.ex.slice(0, 60)}…"), the text as sent under it`); }
  await shot(M, 'digimsgs-1440-explained.png');

  console.log('── a message → its station; a station → its messages ──');
  await M.js(`window.__sv = []; const o = map.setView.bind(map); map.setView = (c, z) => { window.__sv.push(c); return o(c, z); }; true`);
  await M.js(`[...document.querySelectorAll('.trkList .rows .dmRow')].find(x => x.dataset.call === '${KEY}').click(); true`); await sleep(500);
  const sv = await M.js(`JSON.stringify(window.__sv.at(-1) || null)`);
  ok(sv && Math.abs(JSON.parse(sv)[0] - 52.5) < 1 && Math.abs(JSON.parse(sv)[1] - 13.0) < 2, `a ${KEY} message tapped: the map centred on its station (${sv})`);
  const CARD = `document.querySelector('.vtl-card:not([hidden]) .stCard')`;
  ok(await M.until(`!!${CARD} && ${CARD}.querySelector('.stH').textContent === '${KEY}'`, 5000) && await M.js(`/whole day in the MESSAGES tab/.test(${CARD}.textContent) && ${CARD}.querySelectorAll('.dmRow').length > 0`),
    `…and its station's card opens: its held messages, the way to its whole day (${await M.js(`${CARD} ? ${CARD}.querySelectorAll('.dmRow').length : -1`)} rows)`);
  await M.js(`document.querySelector('.trkList .hd .tab[data-tab="spots"]').click(); true`); await sleep(400);
  await M.js(`document.querySelector('.trkList .rows .trkRow[data-key="${KEY}"]').click(); true`); await sleep(300);
  ok(await M.js(`msgKey`) === KEY, `its SPOTS row tapped: the MESSAGES follow ${KEY}`);
  console.log('── a station\'s CARD (its SPOTS row) ──');
  ok(await M.until(`!!${CARD} && DMF.one && DMF.one.ok === true && /MESSAGES · 160/.test(${CARD}.textContent)`, 12000), `its card, its whole day from the server: "${await M.js(`${CARD} ? ${CARD}.querySelector('.stS').textContent : ''`)}"`);
  { const c = JSON.parse(await M.js(`JSON.stringify((() => { const c = ${CARD}; return { t: c.textContent, rows: c.querySelectorAll('.dmRow').length, g4: [...c.querySelectorAll('.dmRow')].some(r => r.dataset.call === 'G4ABC'), sel: document.querySelector('.trkList .rows .trkRow.sel')?.dataset.key || '',
      frame: !!c.closest('.vtl-card') && !!c.closest('.vtl-card').querySelector(':scope > .vtl-x') && !!c.closest('.vtl-sc') }; })())`));
    ok(/Germany/.test(c.t) && /JO62/.test(c.t) && /930 km/.test(c.t) && /FT8 · 20m/.test(c.t) && /Last heard \d\d:\d\d:\d\d UTC/.test(c.t) && /Heard by|decod/i.test(c.t), `the details: country, locator, distance, mode · band, last heard, how ("${c.t.slice(0, 160)}…")`);
    ok(c.rows === 50 && c.g4 && /All 160 in the MESSAGES tab/.test(c.t), `its messages, newest first: ${c.rows} rows (what it sent and what was sent to it) + "All 160 in the MESSAGES tab ›"`);
    ok(c.frame && c.sel === KEY, `the track layer's card frame (× on the frame, the body scrolling); its LIST row lit (${c.sel})`); }
  ok(await M.js(`(() => { const r = [...${CARD}.querySelectorAll('.dmRow')].find(x => x.dataset.call === '${KEY}'); return !!r && !!r.querySelector('.dmExpl') && !!r.querySelector('.dmDet'); })()`), 'EXPAND / EXPLAIN as set (the detail line, the plain English)');
  await M.js(`${CARD}.querySelector('[data-stk="explain"]').click(); true`); await sleep(400);
  ok(await M.js(`localStorage.getItem('vibe.cwPlain') === '0' && !${CARD}.querySelector('.dmExpl') && ${CARD}.querySelector('[data-stk="explain"]').textContent === 'EXPLAIN'`), 'the card\'s EXPLAIN key: the same setting (now RAW)');
  await M.js(`${CARD}.querySelector('[data-stk="explain"]').click(); true`); await sleep(300);
  await M.js(`document.querySelector('.vtl-card:not([hidden]) .vtl-x').click(); true`); await sleep(300);
  ok(await M.js(`!document.querySelector('.vtl-card:not([hidden])') && !document.querySelector('.trkList .rows .trkRow.sel')`), 'its × closes it (the row unlit)');
  await M.js(`${TAB}.click(); true`);
  ok(await M.until(`DMF.one && DMF.one.ok === true && DMF.one.key === '${KEY}'`, 12000), `its own list from the server (key=): ${await M.js(`JSON.stringify(DMF.one && { key: DMF.one.key, n: DMF.one.msgs.length, total: DMF.one.total })`)}`);
  await sleep(400);
  ok((await M.js(`${TAB}.textContent`)).includes(String(keyN)), `the tab's count: its ${keyN} (${await M.js(`${TAB}.textContent`)})`);
  { const r = JSON.parse(await M.js(`JSON.stringify({ n: ${R}.length, all: ${R}.every(r => r.dataset.call === '${KEY}' || r.textContent.indexOf('${KEY}') >= 0), g4: ${R}.filter(r => r.dataset.call === 'G4ABC').length,
      tot: document.querySelector('.trkList .trkPager .pgTot')?.textContent || '' })`));
    ok(r.n === 100 && r.all && r.g4 > 0 && r.tot.includes(String(keyN)), `its rows (a page of 100 of ${keyN}): what it sent and what was sent to it (G4ABC's replies) — ${JSON.stringify(r)}`); }
  ok(await M.js(`DMF.one.msgs.at(-1).t < Date.now() / 1000 - 20 * 3600`), 'back to its oldest, 20+ h ago (the whole day, from the disk)');
  const filt = await M.js(`document.querySelector('.trkList .filt').textContent`);
  ok(/Messages with DL7ARV/.test(filt) && /ALL/.test(filt), `the filter line: "${filt}"`);
  await M.js(`document.querySelector('.trkList .filt button').click(); true`); await sleep(400);
  ok(await M.js(`msgKey === '' && document.querySelector('.trkList .filt').hidden && ${R}.length === 100`), '× ALL: every message again');
  await M.js(`document.body.insertAdjacentHTML('beforeend', '<div class="pop"><a class="dmLink" href="#" data-dmcall="EA8XYZ" id="dmT">MESSAGES</a></div>'); document.getElementById('dmT').click(); true`); await sleep(300);
  ok(await M.js(`msgKey === 'EA8XYZ' && document.querySelector('.trkList .hd .tab[aria-selected="true"]').dataset.tab === 'messages'`), "a station's popup MESSAGES ›: its messages, the tab shown");
  await M.js(`document.querySelector('.trkList .filt button').click(); true`); await sleep(300);

  console.log('── older pages from the server (the last page) ──');
  const held0 = await M.js(`DMF.all.msgs.length`);
  await M.js(`(() => { const b = [...document.querySelectorAll('.trkList .trkPager .pg')].filter(x => /^\\d+$/.test(x.textContent)).at(-1); b && b.click(); return !!b; })()`); await sleep(300);
  await M.js(`(() => { const b = [...document.querySelectorAll('.trkList .trkPager .pg')].filter(x => /^\\d+$/.test(x.textContent)).at(-1); b && b.click(); return !!b; })()`);
  ok(await M.until(`DMF.all.msgs.length > ${held0}`, 15000), `the last page reached: an older page fetched (${held0} → ${await M.js(`DMF.all.msgs.length`)})`);
  const ids = await M.js(`JSON.stringify(DMF.all.msgs.map(m => m.id))`);
  { const v = JSON.parse(ids); ok(v.every((x, i) => i === 0 || v[i - 1] - x === 1), `contiguous, never twice (${v.length}, ${v[0]} … ${v.at(-1)})`); }
  ok(asks.some(([, q]) => /before=\d+/.test(q)), 'asked with before=');

  console.log('── the floor, this server\'s own HTTP ──');
  await sleep(11000);
  const gaps = asks.slice(1).map(([t], i) => t - asks[i][0]);
  ok(asks.length >= 3 && Math.min(...gaps) >= 4600, `never faster than every 5 s: ${asks.length} asks, the shortest gap ${Math.min(...gaps)} ms`);
  ok(await M.js(`performance.getEntriesByType('resource').filter(e => /digimsgs\\.json/.test(e.name)).every(e => new URL(e.name).host === '127.0.0.1:${PORT}')`), 'every ask to this server (the page\'s own host), never elsewhere');

  console.log('── SPOTS: every station, pages of 100, the true total (no 300 cap) ──');
  await M.js(`MC.card('list', true); document.querySelector('.trkList .hd .tab[data-tab="spots"]').click(); true`); await sleep(500);
  const SR = `[...document.querySelectorAll('.trkList .rows .trkRow[data-key]')]`;
  const spotTab = await M.js(`document.querySelector('.trkList .hd .tab[data-tab="spots"]').textContent`);
  ok(spotTab.includes(String(ST.length)), `the SPOTS tab says every station: "${spotTab}" (${ST.length})`);
  ok(await M.js(`${SR}.length`) === 100 && (await M.js(`document.querySelector('.trkList .trkPager .pgTot')?.textContent || ''`)) === `${ST.length} stations`,
    `a page of 100 rows (${await M.js(`${SR}.length`)}), the bar's total "${await M.js(`document.querySelector('.trkList .trkPager .pgTot')?.textContent || ''`)}"`);
  ok(await M.js(`[...document.querySelectorAll('.mDock[data-dock="list"] .cn')].every(c => c.textContent === '${ST.length}')`), `the list chip: ${await M.js(`[...document.querySelectorAll('.mDock[data-dock="list"] .cn')].map(c => c.textContent).join()`)}`);
  ok(await M.js(`${SR}[0].dataset.key`) === KEY, `latest first (${await M.js(`${SR}[0].dataset.key`)})`);
  await M.js(`[...document.querySelectorAll('.trkList .trkPager .pg')].find(b => b.textContent === '3').click(); true`); await sleep(400);
  { const last = ST.length - 200; ok(await M.js(`${SR}.length`) === last && await M.js(`${SR}.at(-1).dataset.key`) === ST.at(-1)[0], `page 3: the last ${last} (${await M.js(`${SR}.length`)}), ending with the oldest (${await M.js(`${SR}.at(-1).dataset.key`)})`); }
  await M.js(`[...document.querySelectorAll('.trkList .trkPager .pg')].find(b => b.textContent === '1').click(); true`); await sleep(300);

  console.log('── MAP CONTROLS: ALL on the BAND and MODE rows ──');
  const CH = (a) => `[...MC.controls().querySelectorAll('[${a}]')]`;
  const pressed = (a) => M.js(`${CH(a)}.map(b => b.getAttribute('aria-pressed')).join()`);
  ok(await M.js(`${CH('data-band-all')}.length === 1 && ${CH('data-mode-all')}.length === 1 && MC.controls().querySelector('[data-band-all]').nextElementSibling.hasAttribute('data-band') && MC.controls().querySelector('[data-mode-all]').nextElementSibling.hasAttribute('data-mode')`),
    'an ALL chip at the start of each row');
  ok(await M.js(`MC.controls().querySelector('[data-band-all]').className === MC.controls().querySelector('[data-band]').className`), 'ALL wears the rows\' own chip style');
  ok(await pressed('data-band-all') === 'true' && await pressed('data-band') === 'true,true', `every band on: ALL pressed (${await pressed('data-band')})`);
  await M.js(`MC.controls().querySelector('[data-band-all]').click(); true`); await sleep(400);
  ok(await pressed('data-band-all') === 'false' && await pressed('data-band') === 'false,false' && await M.js(`spots.length`) === 0, `ALL pressed: every band off (${await pressed('data-band')}), no spots (${await M.js(`spots.length`)})`);
  await M.js(`MC.controls().querySelector('[data-band]').click(); true`); await sleep(300);
  ok(await pressed('data-band-all') === 'false' && /^(true,false|false,true)$/.test(await pressed('data-band')), `one band back on: ALL not pressed (${await pressed('data-band')})`);
  await M.js(`MC.controls().querySelector('[data-band-all]').click(); true`); await sleep(400);
  ok(await pressed('data-band-all') === 'true' && await pressed('data-band') === 'true,true' && await M.js(`spots.length`) === ST.length, `ALL again: every band on (${await M.js(`spots.length`)} spots)`);
  await M.js(`MC.controls().querySelector('[data-mode-all]').click(); true`); await sleep(400);
  ok(await pressed('data-mode-all') === 'false' && await pressed('data-mode') === 'false,false' && await M.js(`spots.length`) === 0, `MODE ALL: every mode off (${await pressed('data-mode')})`);
  await M.js(`MC.controls().querySelector('[data-mode-all]').click(); true`); await sleep(400);
  ok(await pressed('data-mode-all') === 'true' && await pressed('data-mode') === 'true,true' && await M.js(`spots.length`) === ST.length, `MODE ALL again: every mode on (${await M.js(`spots.length`)} spots)`);
  ok(await M.js(`(() => { const f = JSON.parse(localStorage.getItem('vibesdr.digiMapFilter') || '{}'); return f.bandOff.length === 0 && f.modeOff.length === 0; })()`), 'the filter remembered: none off');

  console.log('── LIVE: the CW / RTTY skimmers\' view (skimlive.json) ──');
  {
    await M.js(`document.querySelector('.trkList .hd .tab[data-tab="spots"]').click(); true`); await sleep(300);
    const LK = `[...document.querySelectorAll('.trkList .hd .lKeys button')]`;
    ok(await M.js(`${LK}.map(b => b.textContent).join()`) === 'LIVE', `SPOTS: a LIVE key (${await M.js(`${LK}.map(b => b.textContent).join()`)})`);
    ok(await M.js(`(() => { const b = ${LK}[0], s = document.querySelector('.trkList .hd .srt'); return b.closest('.hd') === s.closest('.hd') && s.nextElementSibling === b.parentElement && !MC.controls().contains(b); })()`), 'in the list\'s bottom bar, beside the sort (not in MAP CONTROLS)');
    const n0 = skimAsks.length;
    await M.js(`${LK}[0].click(); true`);
    ok(await M.until(`document.querySelectorAll('.trkList .rows .skRow').length === 100`, 6000), `LIVE on: a page of 100 skimmer rows (${await M.js(`document.querySelectorAll('.trkList .rows .skRow').length`)})`);
    const lv = JSON.parse(await M.js(`JSON.stringify({ keys: ${LK}.map(b => b.textContent + (b.getAttribute('aria-pressed') === 'true' ? '*' : '')).join(), tabs: [...document.querySelectorAll('.trkList .hd .tab')].filter(t => t.offsetParent).length,
      tot: document.querySelector('.trkList .trkPager .pgTot')?.textContent || '', first: document.querySelector('.trkList .rows .skRow').textContent, chip: document.querySelector('.mDock[data-dock="list"] .cn')?.textContent,
      store: localStorage.getItem('vibesdr.digiMapLive') })`));
    ok(lv.keys.startsWith('LIVE*') && lv.tabs === 0 && lv.tot === `${SKIM_N} signals` && lv.chip === String(SKIM_N) && lv.store === '1', `LIVE pressed, no tabs, "${lv.tot}", the chip ${lv.chip}, remembered`);
    const rw = JSON.parse(await M.js(`JSON.stringify((() => { const rs = [...document.querySelectorAll('.trkList .rows .skRow')]; const u = rs.find(r => r.querySelector('.nmT.none')); const c = rs.find(r => r.dataset.call === 'G1CW'); const w = rs.find(r => /waiting for parameter/.test(r.textContent));
      const tx = c && c.querySelector('.skTx'); return { unc: u ? u.querySelector('.nmT').textContent : null, cw: c ? c.textContent : '', ell: tx ? getComputedStyle(tx).direction === 'rtl' && tx.scrollWidth > tx.clientWidth : false, wait: !!w, rtty: rs.some(r => /DL1RTY/.test(r.textContent) && /RTTY/.test(r.textContent) && r.textContent.includes("45/170")) }; })())`));
    ok(rw.unc === '\u2014' && rw.wait && rw.rtty, `unconfirmed rows (no call: "${rw.unc}"), RTTY still finding its settings, RTTY with its settings`);
    ok(/G1CW/.test(rw.cw) && /7\.0062 MHz/.test(rw.cw) && /40m/.test(rw.cw) && /wpm/.test(rw.cw) && /dB/.test(rw.cw) && rw.ell, `a CW row: MHz · band · CW · wpm · SNR, its long text ellipsised from the left ("${rw.cw.slice(0, 70)}…")`);
    ok(await M.js(`/^\u25cf/.test(document.querySelector('.trkList .rows .skRow .agL').textContent)`), 'heard-now signals first');
    await sleep(5200);
    const ga = skimAsks.slice(n0); const gaps = ga.slice(1).map((t, i) => t - ga[i]);
    ok(ga.length >= 2 && ga.length <= 5 && Math.min(...gaps) >= 1850, `polled every 2 s, never faster: ${ga.length} asks, the shortest gap ${Math.min(...gaps)} ms`);
    ok(await M.js(`performance.getEntriesByType('resource').filter(e => /skimlive\.json/.test(e.name)).every(e => new URL(e.name).host === '127.0.0.1:${PORT}')`), 'this server\'s own HTTP');
    await M.js(`[...document.querySelectorAll('.trkList .hd .lKeys button')][0].click(); true`); await sleep(400);
    const n1 = skimAsks.length;
    ok(await M.js(`!document.querySelector('.trkList .rows .skRow') && [...document.querySelectorAll('.trkList .hd .tab')].length >= 2 && localStorage.getItem('vibesdr.digiMapLive') === '0'`), 'LIVE off: back to the tabs, remembered');
    await sleep(4500);
    ok(skimAsks.length === n1, `…and no more asks (${skimAsks.length - n1} in 4.5 s)`);
  }

  console.log('── the last row and the page bar clear of the bottom bar ──');
  for (const [w, h, name] of [[1440, 900, 'desktop'], [390, 844, 'phone'], [844, 390, 'phone landscape']]) {
    await M.call('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: w < 900 });
    await sleep(900);
    await M.js(`MC.card('list', true); document.querySelector('.trkList .hd .tab[data-tab="spots"]').click(); true`); await sleep(700);
    const g = JSON.parse(await M.js(`(async () => { const rows = document.querySelector('.trkList .rows'); rows.scrollTop = rows.scrollHeight; await new Promise(r => setTimeout(r, 250));
      const rs = [...rows.querySelectorAll('.trkRow')]; const last = rs.at(-1), pg = rows.querySelector('.trkPager'), hd = document.querySelector('.trkList .hd'), chip = document.querySelector('.mDock[data-dock="list"]');
      const b = (e) => e ? e.getBoundingClientRect() : null; const L = b(last), P = b(pg), H = b(hd), C = b(chip), R = b(rows);
      const over = (a, c) => !!(a && c && c.width > 0 && a.left < c.right && a.right > c.left && a.top < c.bottom && a.bottom > c.top + 2);   // ★ the chip's rim (1 px) sits on the bar's top line
      return JSON.stringify({ last: L && Math.round(L.bottom), pager: P && Math.round(P.bottom), bar: H && Math.round(H.top), rowsB: R && Math.round(R.bottom), chipT: C && Math.round(C.top),
        clear: !!(L && P && H) && L.bottom <= H.top + 0.5 && P.bottom <= H.top + 0.5 && L.bottom <= R.bottom + 0.5 && P.bottom <= R.bottom + 0.5 && !over(L, C) && !over(P, C) }); })()`));
    ok(g.clear, `${name} ${w}×${h}: scrolled to the end, the last row and the page bar above the bar and the chip (${JSON.stringify(g)})`);
    const kb = JSON.parse(await M.js(`JSON.stringify((() => { const s = document.querySelector('.trkList .hd .srt'), t = s.querySelector('.srtT'), k = document.querySelector('.trkList .hd .lKeys'), hd = document.querySelector('.trkList .hd');
      const r = (e) => { const b = e.getBoundingClientRect(); return [Math.round(b.left), Math.round(b.right)]; };
      return { srt: r(s), btn: r(t), btnSW: t.scrollWidth, btnCW: t.clientWidth, keys: r(k), bar: r(hd), cs: getComputedStyle(t).maxWidth + '/' + getComputedStyle(t).overflow + '/' + getComputedStyle(s).flex + '/' + getComputedStyle(t).flexShrink,
        ok: t.getBoundingClientRect().right <= k.getBoundingClientRect().left + 0.5 && t.scrollWidth <= t.clientWidth + 1 && k.getBoundingClientRect().right <= hd.getBoundingClientRect().right + 0.5 }; })())`));
    ok(kb.ok, `${name}: the sort and LIVE side by side in the bar, neither cut (${JSON.stringify(kb)})`);
    await shot(M, `digimsgs-end-${w}x${h}.png`);
    await M.js(`document.querySelector('.trkList .rows').scrollTop = 0; true`);
  }
  console.log('── the station card on a phone: it fits, one card at a time ──');
  for (const [w, h, name] of [[390, 844, 'phone'], [844, 390, 'phone landscape'], [1440, 900, 'desktop']]) {
    await M.call('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: w < 900 });
    await sleep(800);
    await M.js(`(() => { const r = document.querySelector('.trkList .rows'); r.scrollTop = 0; document.querySelector('.trkList .hd .tab[data-tab="spots"]').click(); return true; })()`); await sleep(400);
    await M.js(`document.querySelector('.trkList .rows .trkRow[data-key="G4ABC"]').click(); true`);
    ok(await M.until(`!!document.querySelector('.vtl-card:not([hidden]) .stCard')`, 5000), `${name}: G4ABC's row → its card`);
    const g = JSON.parse(await M.js(`JSON.stringify((() => { const c = document.querySelector('.vtl-card:not([hidden])').getBoundingClientRect(), x = document.querySelector('.vtl-card:not([hidden]) .vtl-x').getBoundingClientRect();
      const vw = document.documentElement.clientWidth, vh = document.documentElement.clientHeight;
      const hit = document.elementFromPoint(x.left + x.width / 2, x.top + x.height / 2);
      return { inside: c.left >= -1 && c.right <= vw + 1 && c.top >= -1 && c.bottom <= vh + 1, x: !!hit && !!hit.closest('.vtl-x'), w: Math.round(c.width), h: Math.round(c.height), vw, vh }; })())`));
    ok(g.inside && g.x, `${name} ${w}×${h}: the card inside the window, its × on top (${JSON.stringify(g)})`);
    if (w < 600) {   // ★ a phone held upright (mapCards.ts CARD_NARROW_W): one card at a time; landscape shows more, side by side
      await M.js(`MC.card('stats', true); true`); await sleep(400);
      ok(await M.js(`!document.querySelector('.vtl-card:not([hidden])')`), `${name}: STATS opened → the card shuts (one card at a time)`);
      await M.js(`document.querySelector('.trkList .rows .trkRow[data-key="G4ABC"]').click(); true`); await sleep(500);
      ok(await M.js(`!!document.querySelector('.vtl-card:not([hidden])') && !MC.view.isCardOpen('stats')`), `${name}: the card again → STATS shuts`);
    }
    await shot(M, `digimsgs-card-${w}x${h}.png`);
    await M.js(`document.querySelector('.vtl-card:not([hidden]) .vtl-x')?.click(); true`); await sleep(300);
  }
  await M.call('Emulation.setDeviceMetricsOverride', { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });

  console.log('── on screen at each size ──');
  for (const [w, h, name] of [[1440, 900, 'desktop'], [390, 844, 'phone'], [844, 390, 'phone landscape']]) {
    await M.call('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: w < 900 });
    await sleep(900);
    await M.js(`MC.card('list', true); ${TAB}.click(); true`); await sleep(700);
    const vis = await M.js(`(() => { const ins = (el) => { if (!el) return false; const r = el.getBoundingClientRect(); return r.width > 0 && r.height > 0 && r.left >= -1 && r.right <= innerWidth + 1 && r.top >= -1 && r.bottom <= innerHeight + 1; };
      const keys = [...document.querySelectorAll('.trkList .hd .lKeys button')]; const row = document.querySelector('.trkList .rows .dmRow');
      return JSON.stringify({ tab: ins(${TAB}) || !!${TAB}, keys: keys.length === 3 && keys.every(ins), row: ins(row) }); })()`);
    const o = JSON.parse(vis || '{}');
    ok(o.tab && o.keys && o.row, `${name} ${w}×${h}: the tab, EXPAND / EXPLAIN and a row on screen (${vis})`);
    await shot(M, `digimsgs-${w}x${h}.png`);
  }
  /* ★★★ 11-30 THE TAB AND THE RADIO PAGE TALK OVER THE CHANNEL (BroadcastChannel 'vibesdr-amap'). This stand-in has no radio,
   *  so the radio page's own push (only while on a radio) is played by a second channel in the radio page — the same payload
   *  pushSpotsToMap posts; the radio page's main.ts still answers the tab's window choice and the "opened again" press. */
  console.log('── the map\'s own tab: no radio session, the channel both ways ──');
  ok(upgrades === 0, `no WebSocket asked for by either tab — no radio session, no audio or spectrum in the map's tab (${upgrades})`);
  ok(await M.js(`!document.getElementById('app') && !document.getElementById('splash')`) === true, 'the map tab holds the map page only (no landing, no receiver)');
  await P.js(`window.__amap = []; window.__amapBc = new BroadcastChannel('vibesdr-amap'); window.__amapBc.onmessage = (e) => window.__amap.push(e.data); true`);
  await P.js(`window.__amapBc.postMessage({ type: 'vibesdr-spots', live: 'spots', spots: [{ callsign: 'TE5T<b>', grid: 'IO91', mode: 'FT8', fam: 'FT8', band: '20m', snr: -7, frequency: 14074000, timestamp: Date.now(), lat: 51.5, lon: -0.1, country: 'England<script>', km: 12, colour: '#FF0000', letter: 'F', ink: '#000000' }] }); true`);
  ok(await M.until(`live.some(s => s.callsign === 'TE5Tb') && live.every(s => !/[<>]/.test(s.country))`, 5000),
     `a radio tab's live spot arrives over the channel, cleaned (${await M.js(`JSON.stringify(live.map(s => [s.callsign, s.country]))`)})`);
  await M.js(`pickWindow('7d'); true`);
  ok(await P.until(`window.__amap.some(m => m.type === 'vibesdr-digimap-window' && m.window === '7d')`, 5000), "the map's window choice goes back over the channel");
  ok(await P.until(`JSON.parse(localStorage.getItem('vibesdr_web_prefs_v1') || '{}').digiMapWindow === '7d'`, 5000), '…and the radio page remembers it for the next opening');
  const nT = (await list()).filter((t) => t.type === 'page').length;
  await M.js(`window.__fk = []; { const f0 = focusOnce; focusOnce = function () { window.__fk.push(focusKey); return f0.apply(this, arguments); }; } true`);
  await P.js(`window.__vibeOpenDigiMap({ layer: 'spots', focus: 'EA8XYZ' }); true`, true);
  ok(await M.until(`window.__fk.includes('EA8XYZ') && openedOn === 'spots'`, 5000), 'opened again while the tab is alive: the tab is told the station (no second tab)');
  await sleep(1200);
  ok((await list()).filter((t) => t.type === 'page').length === nT, '…no new tab opened');
  ok(/open in its own tab/.test(await P.js(`document.getElementById('vsPill')?.textContent || ''`) || ''), `…and a pill on the radio page says where it is ("${await P.js(`document.getElementById('vsPill')?.textContent || ''`)}")`);
  await sleep(1500);
  ok(!/did not answer/.test(await P.js(`document.getElementById('vsPill')?.textContent || ''`) || ''), '…the tab answered the ping (no "did not answer")');
  ok(M.errors.length === 0, `no script errors in the map window${M.errors.length ? ': ' + M.errors.slice(0, 3).join(' | ') : ''}`);
} catch (e) { ok(false, 'threw: ' + (e && e.stack || e)); }
console.log(`test-web-digimsgs: ${pass} passed, ${fail} failed`);
cleanup();
process.exit(fail ? 1 : 0);
