// test-web-avmap.mjs — V12 2026-11-16 THE AVIATION MAP in the web client (docs/v12/AVIATION.md §The aviation map), against
// TWO REAL radio processes on one runtime directory: radio A in ADS-B (fake rtl_tcp, `test-adsb --write-clip`), radio B in
// the DATALINK mode on VDL2 (`test-vdl2 --write-clip`) — the page is radio B's, in headless Edge with --mute-audio (tests
// are silent), at desktop and 390 px. Checked: DATALINK's view IS the AVIATION MAP; 4CA97B ONCE in the list, "VDL2 + ADS-B";
// 400F11 (radio A's ADS-B only) under OTHER SOURCES and on the map; the layer keys (ADS-B, VDL2, ACARS, ADS-C, AIRPORTS —
// no HFDL: nothing heard there); ADS-B off hides 400F11 and keeps 4CA97B; AIRPORTS off switches the basemap to
// 'aero-plain'; the card says which sources heard it; the KEY; never a message body; the HFDL decoder's MAP opens the map
// standalone (CLOSE MAP). Needs the page BUILT INTO the server (node scripts/build-web.mjs, then the server rebuilt).
//   VIBESERVER_BIN=…/vibeserver VIBE_VDL2_CLIP=…/v.cu8 VIBE_ADSB_SYN_CLIP=…/a.u8 node scripts/test-web-avmap.mjs
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { distEdgeFlags, distOverride } from './lib/web-dist-override.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '', CLIP = process.env.VIBE_VDL2_CLIP || '', ADSB = process.env.VIBE_ADSB_SYN_CLIP || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!BIN || !fs.existsSync(BIN) || !CLIP || !fs.existsSync(CLIP) || !ADSB || !fs.existsSync(ADSB) || !fs.existsSync(EDGE)) { console.log('   not run — VIBESERVER_BIN, VIBE_VDL2_CLIP, VIBE_ADSB_SYN_CLIP and Edge needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

// ── radio A: ADS-B, driven over its socket (a second listener's radio on the same server) ─────────────────────────────
const RUN = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-avmap-run-'));
process.on('exit', () => { try { fs.rmSync(RUN, { recursive: true, force: true }); } catch {} });
async function radioA() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-avmapA-'));
  fs.mkdirSync(path.join(dir, 'data'));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Aviation map web test A', locator: 'IO92nh', adminPass: 'avmap-web-admin',
    radios: [{ serial: 'avmapA-web', label: 'ADS-B radio', enabled: true, configured: true, users: 2 }] }));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000', '--adsb', ADSB], { stdio: 'ignore' });
  await sleep(400);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: RUN };
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '2', '--idle-grace', '0'],
                    { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] });
  for (let i = 0; i < 60; i++) { try { const r = await fetch(`http://127.0.0.1:${port}/vibeserver.json`); if (r.ok) break; } catch {} await sleep(250); }
  const key = crypto.randomBytes(16).toString('base64');
  const s = net.connect(port, '127.0.0.1');
  s.on('error', () => {});
  await new Promise((r) => s.on('connect', r));
  s.write(`GET /ws/user-spectrum?user_session_id=avmapwebA&bins=256&proto=1 HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`);
  s.on('data', () => {});
  const send = (o) => { const b = Buffer.from(JSON.stringify(o)); const h = Buffer.alloc(6); h[0] = 0x81; h[1] = 0x80 | b.length; h.writeUInt32BE(0, 2); s.write(Buffer.concat([h, b])); };
  await sleep(1500);
  send({ type: 'adsb', on: 1 });
  const keep = setInterval(() => { try { send({ type: 'ping' }); } catch {} }, 10000);   // ★ 30 s silent drop
  return { port, adsb: (on) => send({ type: 'adsb', on: on ? 1 : 0 }), stop: () => { clearInterval(keep); try { s.end(); } catch {} srv.kill('SIGTERM'); rtl.kill('SIGTERM'); try { fs.rmSync(dir, { recursive: true, force: true }); } catch {} } };
}

async function session(tag, clip, centre, freq, mode, run, runDir) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `vs-web${tag}-`));
  // ★ The browser profile (~0.5 GB) never outlives the run — a failed or timed-out run keeps its logs, not Edge's cache
  //   (53 kept waterfall-history runs held 25 GB of /var/folders, 2026-10-31).
  process.on('exit', () => { try { fs.rmSync(path.join(dir, 'edge'), { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} });
  for (const d of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, d));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Datalink web test', locator: 'IO90bs', adminPass: 'avdata-web-admin',
    radios: [{ serial: `${tag}-web`, label: 'Test radio', enabled: true, configured: true, users: 1 }] }));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000', '--hf', clip, '--hf-centre', String(centre)], { stdio: 'ignore' });
  await sleep(400);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: runDir || path.join(dir, 'run') };
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', String(freq), '--mode', mode, '--users', '1'],
                    { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] });
  const failBefore = fail;
  try { await browse(tag, port, dir, run); }
  finally {
    srv.kill('SIGTERM'); rtl.kill('SIGTERM');
    await sleep(600);
    if (fail === failBefore) fs.rmSync(dir, { recursive: true, force: true }); else console.log(`   (kept ${dir})`);
  }
}
/** ★ beta96 a page in headless Edge on a server already running (`dir` holds its profile): START, the audio gate, run. */
async function browse(tag, port, dir, run) {
  fs.mkdirSync(path.join(dir, 'edge'), { recursive: true });
  const dbg = await freePort();
  const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
    `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', ...distEdgeFlags(), 'about:blank'], { stdio: 'ignore' });
  let wsC;
  try {
    await sleep(3000);
    const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
    wsC = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
    let id = 0; const pend = new Map();
    wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
    await new Promise((r) => { wsC.onopen = r; });
    const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
    const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
    const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(os.tmpdir(), `vibesdr-avmap-${name}.png`); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
    const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if (await ev(x)) return true; await sleep(250); } return false; };
    await send('Page.enable'); await send('Runtime.enable');
    await distOverride(send, wsC, port);   // ★ b98 VIBE_WEB_DIST: a fresh build-web against this binary
    await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
    await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
    await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
    await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
    await until(`!!document.querySelector('#audioGate button')`, 15000);
    {
      const r = JSON.parse(await ev(`JSON.stringify(document.querySelector('#audioGate button').getBoundingClientRect())`));
      const x = r.x + r.width / 2, y = r.y + r.height / 2;
      await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
      await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
    }
    // ★ beta96 a page joining a radio in ADS-B gets the map at once (the mode's screen, nothing to hear): the gate waits under it
    ok(await until(`!document.getElementById('audioGate') || document.getElementById('audioGate').style.display === 'none' || !document.getElementById('audioGate').isConnected || [...document.querySelectorAll('.trkView')].some(v => !v.hidden)`, 8000), `${tag}: START RADIO pressed (or the mode's map is up)`);
    await sleep(2500);
    await run({ ev, send, shot, until });
  } catch (e) { ok(false, `${tag} driver: ${e}`); }
  finally {
    try { wsC?.close(); } catch {}
    edge.kill();
    await sleep(300);
  }
}

console.log('── the AIR & SEA MAP (beta96, docs/v12/ONE-MAP.md) in the web client (two radios, one table) ──');
const A = await radioA();
try {
  await session('avm', CLIP, 136850000, 96100000, 'wfm', async ({ ev, send, shot, until }) => {
    const V = `document.querySelector('.trkView:not([hidden])')`;
    await ev(`document.getElementById('mMode')?.click()`);
    await sleep(700);
    // ★★★ beta96 the mode menu has ONE AIR & SEA LIVE (MAP-SHARED.md): last used = the DATALINK → it lands there
    await ev(`localStorage.setItem('vibesdr.airSeaLast', 'av'); document.getElementById('mModeAirSea')?.click(); /* ★★★ 12-09 AIR & SEA LIVE asks first: pick the mode on TUNE */ (async () => { for (let i = 0; i < 200; i++) { const b = document.querySelector('.tunePop [data-tune^="av:"]:not([aria-disabled])'); if (b) { b.click(); return true; } await new Promise((r) => setTimeout(r, 50)); } return false; })()`);
    ok(await until(`!!${V}`, 6000), 'DATALINK opens its view');
    ok(/^AVIATION & MARITIME · DATALINK$/.test(await ev(`${V}?.querySelector('.ttl')?.textContent`) || ''), `…the AIR & SEA map, DATALINK live (${await ev(`${V}?.querySelector('.ttl')?.textContent`)})`);
    ok(await ev(`${V}.querySelector('.exit').textContent`) === 'EXIT DATALINK', 'EXIT DATALINK (the map is the mode)');
    // ★★★ beta96 the DATALINK's bands are TUNE rows now (MAP-SHARED.md: the TUNE chip's list), no longer [data-rng] keys
    await until(`!!${V}.querySelector('.tunePop [data-tune="av:vdl2"]')`, 8000);
    await ev(`(() => { const r = ${V}.querySelector('.tunePop [data-tune="av:vdl2"]'); if (r && r.getAttribute('aria-checked') !== 'true') r.click(); return !!r; })()`);
    // ★★★ 12-14 (4f2f06206, Stuart) DATALINK opens on the AIRCRAFT list (was MESSAGES since beta96); MESSAGES is one tap away
    ok(await until(`${V}?.querySelector('.trkList .hd .tab[aria-selected="true"]')?.dataset.tab === 'aircraft'`, 4000), 'DATALINK opens on the AIRCRAFT tab');
    // ★ the MESSAGES tab is drawn once the log holds one (liveTabs' tabHave) — pressed as soon as it is there
    ok(await until(`(() => { const t = ${V}?.querySelector('.trkList .hd .tab[data-tab="messages"]'); if (t && t.getAttribute('aria-selected') !== 'true') t.click(); return t?.getAttribute('aria-selected') === 'true'; })()`, 45000), '…its MESSAGES tab');
    ok(await until(`[...${V}.querySelectorAll('.trkRow.trkMsg')].length >= 3`, 45000), `MESSAGES: the feed (${await ev(`${V}.querySelectorAll('.trkRow.trkMsg').length`)} messages)`);
    { const ts = JSON.parse(await ev(`JSON.stringify([...${V}.querySelectorAll('.trkRow.trkMsg .ag')].map(e => e.textContent))`) || '[]');
      ok(ts.every((t, i) => i === 0 || t <= ts[i - 1]), `MESSAGES newest first (${ts.slice(0, 5).join(' ')})`); }
    ok(!(await ev(`/TEST MESSAGE BODY|EGLLXYA|#M1BPOS/.test(${V}.querySelector('.rows').textContent)`)), '★ MESSAGES: labels only, never a body (not the owner)');
    await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="aircraft"]').click()`);
    ok(await until(`${V}?.querySelector('.trkList .hd .tab[aria-selected="true"]')?.dataset.tab === 'aircraft'`, 3000), 'the AIRCRAFT tab');
    ok(await ev(`${V}.querySelector('.trkList .hd .srt .srtT')?.dataset.srt`) === 'latest', 'DATALINK: the aircraft sort is LATEST (the one sort toggle wears the current sort)');
    const rowsTxt = () => ev(`${V}?.querySelector('.rows')?.textContent || ''`);
    ok(await until(`/BAW117/.test(${V}?.querySelector('.rows')?.textContent || '') && /VDL2 \\+ ADS-B|ADS-B \\+ VDL2/.test(${V}?.querySelector('.rows')?.textContent || '')`, 45000),
       `radio A's ADS-B joins radio B's datalink: ${(await rowsTxt()).slice(0, 300)}`);
    const n4 = await ev(`[...${V}.querySelectorAll('.trkRow')].filter(r => r.dataset.key === 'a:4CA97B').length`);
    ok(n4 === 1, `4CA97B is ONE row (${n4})`);
    ok(await ev(`[...${V}.querySelectorAll('.trkRow')].some(r => r.dataset.key === 'a:400F11')`), '400F11 (ADS-B only, radio A) is on the AIRCRAFT list beside the datalink\'s');
    /* ★★★ beta96 OTHER RADIOS ON THIS SERVER (mapScope.ts) on a REAL two-radio server: the aircraft table now says which radio
     *  heard each aircraft (vibe_aircraft_share.h radios) — radio A's tag is seen on radio B's page, so the switch is drawn;
     *  OFF hides 400F11 (radio A's ADS-B only) and keeps 4CA97B (heard by both: A's ADS-B and B's VDL2) */
    if (!process.env.SKIP_SCOPE) {
      // ★ tweak 3: OTHER RADIOS is the other radio's row in MAP CONTROLS → SOURCES
      const SCOPE = `[...(${V}?.querySelectorAll('.srcBody [data-src]') || [])].find(b => /a radio on this server/.test(b.textContent || ''))`;
      ok(await until(`!!${SCOPE}`, 8000), 'two radios: radio A has its SOURCES row on radio B\'s map');
      await ev(`${SCOPE}.click(); true`);
      ok(await until(`![...${V}.querySelectorAll('.trkRow')].some(r => r.dataset.key === 'a:400F11')`, 6000), 'OFF: 400F11 (radio A\'s ADS-B only) is hidden on radio B\'s map');
      ok(await ev(`[...${V}.querySelectorAll('.trkRow')].some(r => r.dataset.key === 'a:4CA97B')`), 'OFF: 4CA97B stays (radio B heard it too, on VDL2)');
      await ev(`${SCOPE}.click(); true`);
      ok(await until(`[...${V}.querySelectorAll('.trkRow')].some(r => r.dataset.key === 'a:400F11')`, 6000), 'ON again: 400F11 is back');
      await ev(`localStorage.removeItem('vibesdr.mapOtherRadios'); true`);
    }
    // ★ NEAREST: the rows by range (the receiver's own position)
    await ev(`(() => { const t = ${V}.querySelector('.trkList .hd .srt .srtT'); if (t && t.dataset.srt !== 'nearest') t.click(); return 1; })()`);
    { const nm = JSON.parse(await ev(`JSON.stringify([...${V}.querySelectorAll('.trkRow')].map(r => [...r.querySelectorAll('.kv span')].map(s => s.textContent || '').find(t => /nm$/.test(t))).filter(Boolean).map(t => parseFloat(t)).filter(x => x === x))`) || '[]');
      ok(nm.length >= 2 && nm.every((x, i) => i === 0 || x >= nm[i - 1]), `NEAREST: by range (${nm.join(', ')} NM)`); }
    ok(await ev(`localStorage.getItem('vibesdr.airSeaSort')`) === 'nearest', '…remembered');
    await until(`[...${V}.querySelectorAll('[data-tgl]')].map(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim()).join(',').startsWith('VDL2,ACARS,ADS-C,ADS-B,AIRPORTS')`, 15000);
    const tg = await ev(`[...${V}.querySelectorAll('[data-tgl]')].map(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim()).join(',')`);
    ok(/^VDL2,ACARS,ADS-C,ADS-B,AIRPORTS(,SEA AREAS)?$/.test(tg || ''), `the layer keys, the live ones first: ${tg} (no HFDL: nothing heard there)`);
    ok(await ev(`JSON.stringify([...${V}.querySelectorAll('[data-tgl].live')].map(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim()))`) === JSON.stringify(['VDL2', 'ACARS', 'ADS-C']), 'the DATALINK\'s layers marked LIVE');
    ok(await ev(`[...${V}.querySelectorAll('[data-tgl]')].filter(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim() !== 'SEA AREAS').every(b => b.getAttribute('aria-pressed') === 'true')`), 'every layer on by default (AIRPORTS too)');
    ok(await ev(`[...${V}.querySelectorAll('[data-tgl]')].every(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim() !== 'SEA AREAS' || b.getAttribute('aria-pressed') === 'false')`), 'SEA AREAS (where offered) off by default with nothing maritime here');
    // ★★ beta90 the aircraft are the ADS-B layer's (adsblayer.js): its controls, its rings, every aircraft drawn by it
    const AC = `(window.__vibeAcLayer ? window.__vibeAcLayer.shown().length : -1)`;
    ok(await until(`${AC} >= 2`, 15000), `beta90: aircraft drawn by the ADS-B layer: ${await ev(AC)}`);
    // ★★ beta91 the ADS-B aircraft data on every source (vibe_aircraft_info.h): the VDL2-only 3C6548 carries its country's
    //    flag; 4CA97B's row names its operator (from its flight — the starter tables, no download in a test)
    const rowTxt = (k) => `[...${V}.querySelectorAll('.trkRow')].find(r => r.dataset.key === '${k}')?.textContent || ''`;
    ok(await until(`/\u{1F1E9}\u{1F1EA}|\bDE\b/u.test(${rowTxt('a:3C6548')})`, 15000), `beta91: VDL2-only 3C6548's row has Germany's flag (${await ev(rowTxt('a:3C6548'))})`);
    ok(await until(`/Ryanair/.test(${rowTxt('a:4CA97B')})`, 15000), `beta91: 4CA97B's row names its operator (${await ev(rowTxt('a:4CA97B'))})`);
    // ★★ Stuart 16:53: the licence words live in HELP with the map's other credits — never in the LIST
    ok(await until(`/Mictronics/.test(${V}?.querySelector('.trkCard2[data-card="help"] .hCredit')?.textContent || '') && !!${V}?.querySelector('.trkCard2[data-card="help"] .hCredit a[href="https://opendatacommons.org/licenses/by/1-0/"]') && !${V}?.querySelector('.rows .avCredit')`, 6000),
       `beta91: the ODC-By notice is in HELP, not the list (${await ev(`${V}?.querySelector('.trkCard2[data-card="help"] .hCredit')?.textContent`)})`);
    ok(await ev(`[...document.querySelectorAll('.trkView:not([hidden]) .slot-ctl .acKeys button')].map(b => b.textContent).join(',')`) === 'RINGS,RANGE,LABELS,⌖' && !(await ev(`!!document.querySelector('.trkView:not([hidden]) .vsadsb-ctl')`)),   // ★ beta97 the layer builds no keys (keys:false): the MAP card draws them (AUTO / FIT are the card's own row)
       `beta90: the ADS-B map's controls on the aviation map, drawn by the MAP card (${await ev(`[...document.querySelectorAll('.trkView:not([hidden]) .slot-ctl .acKeys button')].map(b => b.textContent).join(',')`)})`);
    ok(await ev(`document.querySelectorAll('.trkView:not([hidden]) .vtl-mk[data-key^="a:"]').length === 0`), 'beta90: no aircraft drawn twice (the track layer has only the stations)');
    // ★ map cards: the scale is the vertical edge chip, NM on an aviation map (Stuart 11-27)
    const scale = await ev(`document.querySelector('.trkView:not([hidden]) .mScale .vsLbl')?.dataset.t || ''`);
    ok(/nm$/.test(scale || ''), `the vertical scale, in NM on the aviation map (${scale})`);
    // ★★ beta90 a datalink aircraft (no track, no speed): two fixes → it faces the bearing between them and GLIDES there
    //    ★ beta97-2 (ce231d7a1 derivedFace): the two fixes are from ONE source (posSrc, as every server sends) and the second
    //    is newer (seen_pos 30 → 0); the bearing only TURNS the icon (face) — track stays null, nothing dead-reckons on it
    const glide = JSON.parse(await ev(`(() => { const L = window.__vibeAcLayer; const a = { hex: '~abc123', flight: 'TST1', lat: 51.0, lon: -1.0, alt_baro: 35000, sparse: true, seen_pos: 30, posSrc: 'VDL2' };
      L.update([a]); L.update([Object.assign({}, a, { lat: 51.0, lon: 0.0, seen_pos: 0 })]);
      const s = L.shown().find(x => x.hex === '~abc123'); return JSON.stringify(s || null); })()`) || 'null');
    ok(glide && glide.track == null && Math.abs(glide.face - 90) < 2 && glide.gliding && glide.sparse, `beta90: a sparse aircraft faces east (${glide && glide.face?.toFixed(1)}°, track ${glide && glide.track}) and glides to its new fix (${glide && glide.gliding})`);
    // ★★ beta96 THE CLICK ORDER (receiver → points → lines → areas; Stuart's community-map bug): an aircraft over a sea area's
    //    marker — a press there opens the AIRCRAFT's card, never the area's
    {
      await ev(`[...${V}.querySelectorAll('[data-tgl]')].find(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim() === 'SEA AREAS' && b.getAttribute('aria-pressed') === 'false')?.click()`);
      const areaSel = `[...document.querySelectorAll('.trkView:not([hidden]) .vtl-mk')].find(e => / sea area/.test(e.getAttribute('aria-label') || '') && getComputedStyle(e).display !== 'none' && !e.closest('.vtl-yhid') && e.getBoundingClientRect().width > 0 && (() => { const r = e.getBoundingClientRect(); return r.left > 60 && r.top > 120 && r.right < innerWidth - 60 && r.bottom < innerHeight - 200; })())`;
      const got = await until(`!!${areaSel}`, 12000);
      ok(got, 'SEA AREAS on: a sea area\'s marker in view');
      if (got) {
        // ★ the camera held still (AUTO off), so the marker and the aircraft stay where they are put
        await ev(`window.__vibeAcLayer.setPrefs({ autoZoom: false })`);
        await sleep(1500);
        const put = `(() => { try {
          const el = document.querySelector('[data-test-area="1"]') || ${areaSel}; if (!el) return JSON.stringify({ err: 'no area marker' });
          el.setAttribute('data-test-area', '1');
          const r = el.getBoundingClientRect(); const x = r.left + r.width / 2, y = r.top + r.height / 2;
          // ★ GPU map (a map pack) or the Leaflet fallback (none in this test's data dir) — both press the same way
          const m = window.__vibeTrkMap, gl = m._gl; let ll;
          if (gl) { const c = gl.getCanvas().getBoundingClientRect(); ll = gl.unproject([x - c.left, y - c.top]); }
          else { const c = m.getContainer().getBoundingClientRect(); ll = m.containerPointToLatLng([x - c.left, y - c.top]); }
          // ★ the feed hands the layer the WHOLE list each time — the test's aircraft rides along with every update
          const A = window.__vibeAcLayer; window.__testOversea = { hex: '~a5ea00', flight: 'OVERSEA', lat: ll.lat, lon: ll.lng, alt_baro: 30000, seen_pos: 1 };
          if (!A.__upd) { A.__upd = A.update; A.update = (list) => A.__upd([...(list || []).filter((a) => a.hex !== '~a5ea00'), ...(window.__testOversea ? [window.__testOversea] : [])]); }
          A.update([...A.shown().filter((a) => a.hex !== '~a5ea00').map((a) => ({ hex: a.hex, lat: a.lat, lon: a.lon, seen_pos: 1 })), window.__testOversea]);
          return JSON.stringify({ x, y });
        } catch (e) { return JSON.stringify({ err: String(e) }); } })()`;
        let pt = JSON.parse(await ev(put) || '{}');
        await sleep(1500);
        pt = JSON.parse(await ev(put) || '{}');   // ★ again, where it now is (a glide in, a declutter)
        await sleep(600);
        await ev(`document.querySelectorAll('.vtl-card .vtl-x').forEach((b) => b.click())`);
        await ev(`(() => { const el = document.querySelector('[data-test-area="1"]'); el && el.dispatchEvent(new MouseEvent('click', { bubbles: true, cancelable: true, clientX: ${pt.x || 0}, clientY: ${pt.y || 0}, view: window })); })()`);
        await sleep(800);
        const res = JSON.parse(await ev(`(() => { const ac = document.querySelector('.vsadsb-pop-dark'); const vc = document.querySelector('.vtl-card:not([hidden])');
          return JSON.stringify({ ac: ac ? ac.textContent.slice(0, 80) : '', area: vc ? vc.textContent.slice(0, 60) : '' }); })()`) || '{}');
        ok(!pt.err && /OVERSEA/.test(res.ac || '') && !res.area, `beta96: a press on a sea area with an aircraft over it opens the aircraft (${JSON.stringify({ pt, res })})`);
        await ev(`(() => { const A = window.__vibeAcLayer; window.__testOversea = null; if (A.__upd) { A.update = A.__upd; delete A.__upd; } A.setPrefs({ autoZoom: true }); })()`);
        await ev(`document.querySelectorAll('.vsadsb-pop-dark .maplibregl-popup-close-button, .vsadsb-pop-dark [class*="close"]').forEach((b) => b.click())`);
        await ev(`[...${V}.querySelectorAll('[data-tgl]')].find(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim() === 'SEA AREAS')?.click()`);
      }
    }
    // ★ beta88 the status line counts NOW: radio A's ADS-B is decoding, its three aircraft heard within the minute
    ok(await until(`/\\bADS-B 3\\b/.test(${V}?.querySelector('.st')?.textContent || '') && !/ADS-B:/.test(${V}?.querySelector('.st')?.textContent || '')`, 10000),
       `beta88: the status line counts ADS-B now (${await ev(`${V}?.querySelector('.st')?.textContent`)})`);
    await sleep(4000);   // ★ the next poll gives the layer the real list back (the test aircraft fades)
    const mk0 = await ev(AC);
    ok(!/TEST MESSAGE BODY|EGLLXYA|#M1BPOS/.test(await ev(`document.body.innerHTML`) || ''), '★ never a message body on the page');
    // the card: which sources heard it
    await ev(`[...${V}.querySelectorAll('.trkRow')].find(r => r.dataset.key === 'a:4CA97B')?.click()`);
    const CARD = `document.querySelector('.vsadsb-pop-dark')`;
    ok(await until(`/Heard on/.test(${CARD}?.textContent || '') && /ADS-B/.test(${CARD}?.textContent || '') && /VDL2/.test(${CARD}?.textContent || '')`, 6000),
       `the card (the ADS-B layer's) names both sources: ${(await ev(`${CARD}?.textContent`) || '').slice(0, 200)}`);
    // ADS-B off: 400F11 goes, 4CA97B stays
    await ev(`[...${V}.querySelectorAll('[data-tgl]')].find(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim() === 'ADS-B').click()`);
    ok(await until(`!/BAW117/.test(${V}?.querySelector('.rows')?.textContent || '')`, 6000), 'ADS-B off: 400F11 leaves the list');
    ok(/FR1234/.test(await rowsTxt()), '…4CA97B stays (VDL2 heard it too)');
    ok(await until(`${AC} < ${mk0}`, 6000), `…and the map (${mk0} → ${await ev(AC)})`);
    await ev(`[...${V}.querySelectorAll('[data-tgl]')].find(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim() === 'ADS-B').click()`);
    // AIRPORTS off: the basemap profile
    ok(await ev(`(window.__vibeTrkProfile || 'aero') === 'aero'`), `AIRPORTS on: the 'aero' basemap (${await ev(`window.__vibeTrkProfile`)})`);
    await ev(`[...${V}.querySelectorAll('[data-tgl]')].find(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim() === 'AIRPORTS').click()`);
    ok(await until(`window.__vibeTrkProfile === 'aero-plain'`, 4000), `AIRPORTS off: 'aero-plain' (${await ev(`window.__vibeTrkProfile`)})`);
    ok(await until(`(() => { try { return JSON.parse(localStorage.getItem('vibesdr.airSeaLayers')).airports === false; } catch { return false; } })()`, 2000), 'remembered');
    await ev(`[...${V}.querySelectorAll('[data-tgl]')].find(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim() === 'AIRPORTS').click()`);
    ok(await until(`window.__vibeTrkProfile === 'aero'`, 4000), 'AIRPORTS back on: aero');
    const key = await ev(`${V}?.querySelector('.trkKey')?.textContent || ''`);
    ok(/last two fixes/.test(key) && /Airports and runways/.test(key) && /datalink/.test(key), `the KEY (the ADS-B layer's tones): ${key.slice(0, 160)}`);
    console.log('   screenshot', await shot('desktop'));
    await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
    await sleep(1200);
    const sw = await ev(`document.documentElement.scrollWidth`);
    ok(sw <= 390, `no sideways scroll at 390 px (${sw})`);
    console.log('   screenshot', await shot('phone'));
    await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
    await sleep(600);
    await ev(`${V}.querySelector('.exit').click()`);
    ok(await until(`![...document.querySelectorAll('.trkView')].some(v => !v.hidden)`, 6000), 'EXIT DATALINK closes the view');
    await sleep(1500);
    // ★★ beta96 a MODE CHANGE while the map is open: the chrome follows (the map is recomputed, never left on DATALINK)
    ok(!(await ev(`/DATALINK/.test(document.querySelector('.trkView')?.querySelector('.ttl')?.textContent || '')`)) || await ev(`document.querySelector('.trkView').hidden`), 'the map is not left titled DATALINK');
    // the HFDL decoder box's MAP: the same map, standalone, HFDL first
    await ev(`document.querySelector('#decodersPanel [data-dec="hfdl"]')?.click()`);
    ok(await until(`getComputedStyle(document.getElementById('hfdlMapBtn')).display !== 'none'`, 4000), 'the HFDL box has MAP');
    await ev(`document.getElementById('hfdlMapBtn').click()`);
    ok(await until(`!!${V} && /^AVIATION & MARITIME · HFDL$/.test(${V}.querySelector('.ttl')?.textContent || '')`, 5000), `MAP opens the AIR & SEA map, HFDL live (${await ev(`${V}?.querySelector('.ttl')?.textContent`)})`);
    ok(await ev(`${V}.querySelector('.exit').textContent`) === 'CLOSE MAP', '…CLOSE MAP (the decoder carries on)');
    // ★★ b101 (Stuart 12-02: "no messages per minute count though for HFDL") the SERVER's HFDL rate, on the poll the map
    //   already makes (aircraft.json "hfdlRate") — a decoder runs, nothing on air here: "HFDL 0/min", never hidden as no rate
    ok(await until(`fetch('/vibeserver/aircraft.json', { cache: 'no-store' }).then(r => r.json()).then(j => j.hfdlRate === 0)`, 10000),
       `aircraft.json says the server's HFDL rate while the decoder runs (${await ev(`fetch('/vibeserver/aircraft.json', { cache: 'no-store' }).then(r => r.json()).then(j => JSON.stringify(j.hfdlRate))`)})`);
    ok(await until(`/HFDL\\s*0\\/min/.test(${V}.querySelector('.mDock[data-dock="rate"]')?.textContent || '')`, 10000),
       `the RATE chip, top right: HFDL 0/min (${await ev(`${V}.querySelector('.mDock[data-dock="rate"]')?.textContent`)})`);
    // ★★★ 12-14 (4f2f06206, Stuart) HFDL's map opens on AIRCRAFT too (was MESSAGES)
    ok(await ev(`${V}.querySelector('.trkList .hd .tab[aria-selected="true"]')?.dataset.tab`) === 'aircraft', '…on AIRCRAFT');
    await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="aircraft"]').click()`);
    // ★★ tap an aircraft → MESSAGES filtered to it
    await until(`[...${V}.querySelectorAll('.trkRow')].some(r => r.dataset.key === 'a:4CA97B')`, 8000);
    await ev(`[...${V}.querySelectorAll('.trkRow')].find(r => r.dataset.key === 'a:4CA97B')?.click()`);
    await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="messages"]').click()`);
    ok(await until(`!${V}.querySelector('.trkList .filt').hidden && [...${V}.querySelectorAll('.trkRow.trkMsg')].length > 0 && [...${V}.querySelectorAll('.trkRow.trkMsg')].every(r => r.dataset.focus === 'a:4CA97B')`, 4000),
       `tap an aircraft → MESSAGES shows only its messages (${await ev(`${V}.querySelector('.trkList .filt')?.textContent`)})`);
    await ev(`${V}.querySelector('.trkList .filt button').click()`);
    ok(await until(`${V}.querySelector('.trkList .filt').hidden && [...${V}.querySelectorAll('.trkRow.trkMsg')].some(r => r.dataset.focus !== 'a:4CA97B')`, 3000), '× ALL: every message again');
    await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="aircraft"]').click()`);
    const tg2 = await ev(`[...${V}.querySelectorAll('[data-tgl]')].map(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim()).join(',')`);
    ok(/^HFDL,HFDL STATIONS,/.test(tg2 || '') && /ADS-B/.test(tg2 || ''), `HFDL first (what it was opened for), the others after: ${tg2}`);
    ok(await until(`/BAW117/.test(${V}?.querySelector('.rows')?.textContent || '')`, 8000), 'the other radios\' aircraft are on it');
    // ★★ beta88 Stuart's case (the Pi 500 in ACARS mode on the V4L that normally does ADS-B: "there should be 0 then"):
    //    radio A leaves ADS-B. Within kAdsbLiveSec (10 s) + a poll, no radio is decoding ADS-B: the ADS-B-only aircraft
    //    leave the map, 4CA97B stays for its VDL2 with its ADS-B position "last seen", and the status line says why.
    A.adsb(false);
    ok(await until(`/ADS-B: this server's ADS-B radio is in use for something else/.test(${V}?.querySelector('.st')?.textContent || '')`, 30000),
       `beta88: radio A left ADS-B — the status line says so (${await ev(`${V}?.querySelector('.st')?.textContent`)})`);
    ok(await until(`!/BAW117/.test(${V}?.querySelector('.rows')?.textContent || '')`, 6000), '…ADS-B-only BAW117 is off the list (0 ADS-B, not the hour\'s)');
    ok(!/\bADS-B \d/.test(await ev(`${V}?.querySelector('.st')?.textContent`) || ''), '…and no ADS-B count in the status line');
    ok(/FR1234|EI-EST|4CA97B/.test(await ev(`${V}?.querySelector('.rows')?.textContent || ''`) || ''), '…4CA97B stays, for its VDL2');
    ok(/ADS-B last seen \d\d:\d\d UTC/.test(await ev(`[...${V}.querySelectorAll('.trkRow')].find(r => r.dataset.key === 'a:4CA97B')?.textContent || ''`) || ''),
       `…its ADS-B position is "last seen HH:MM UTC" (${(await ev(`[...${V}.querySelectorAll('.trkRow')].find(r => r.dataset.key === 'a:4CA97B')?.textContent || ''`) || '').slice(0, 140)})`);
    await sleep(800);
    console.log('   screenshot', await shot('adsb-in-use'));
    ok(/CLOSE MAP/.test(await ev(`${V}.querySelector('.exit').textContent`) || ''), 'CLOSE MAP');
    await ev(`${V}.querySelector('.exit').click()`);
    ok(await until(`![...document.querySelectorAll('.trkView')].some(v => !v.hidden)`, 4000), 'CLOSE MAP closes it');
  }, RUN);
  // ★★★ beta96 STAGE 4: ADS-B MODE IS THE AIR & SEA MAP's ADS-B-LIVE STATE (#adsbView retired) — a page on radio A, which
  //     another listener has put in ADS-B: the map is the mode's screen, its list ADS-B's own, its chrome moved in
  {
    const dirA = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webavmA-'));
    process.on('exit', () => { try { fs.rmSync(path.join(dirA, 'edge'), { recursive: true, force: true }); } catch {} });
    const failA = fail;
    A.adsb(true);   // ★ radio A back in ADS-B (the datalink session took it out for its beta88 checks)
    await sleep(6000);
    await browse('adsb', A.port, dirA, async ({ ev, send, shot, until }) => {
      const V = `document.querySelector('.trkView:not([hidden])')`;
      ok(await until(`/ADS-B/.test(${V}?.querySelector('.ttl')?.textContent || '')`, 20000), `ADS-B mode opens the AIR & SEA map (${await ev(`${V}?.querySelector('.ttl')?.textContent`)})`);
      ok(await ev(`${V}.querySelector('.ttl').textContent`) === 'AVIATION & MARITIME · ADS-B 1090 MHz', '…titled AVIATION & MARITIME · ADS-B 1090 MHz');
      ok(await ev(`${V}.querySelector('.exit').textContent`) === 'EXIT ADS-B', '…EXIT ADS-B (the map is the mode)');
      ok(await ev(`!document.getElementById('adsbView')`), '#adsbView is retired');
      // ★★ Stuart 16:53: ONE list in ADS-B live too — the old ADS-B table and its chips are gone from the card; this radio's
      //    aircraft are rows like every other, keyed as their map item (adsb:<hex>); FURTHEST / LONGEST are the STATS card's
      const AROW = `${V}.querySelectorAll('.trkCard2[data-card="list"] .rows .trkRow[data-key^="adsb:"]')`;
      ok(await until(`${AROW}.length >= 3`, 30000), `AIRCRAFT lists this radio's live aircraft as rows (${await ev(`${AROW}.length`)})`);
      ok(await ev(`(${V}.querySelector('.trkList .hd .tab[aria-selected="true"]')?.dataset.tab || ${V}.querySelector('.trkList .hd .lt')?.textContent || '').toLowerCase()`) === 'aircraft', 'on AIRCRAFT');
      ok(await ev(`!${V}.querySelector('#adsbList') && !${V}.querySelector('#adsbChips') && !${V}.querySelector('.trkCard2[data-card="list"] .adsbCredit, .trkCard2[data-card="list"] .avCredit')`), '…no old ADS-B table, chips or credit in the drawer');
      ok(await ev(`!${V}.querySelector('.trkList .hd .srt').hidden`), '…nearest / latest, as every list');
      ok(await until(`[...${V}.querySelectorAll('[data-tgl].live')].map(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim()).join(',') === 'ADS-B' || (!${V}.querySelector('[data-tgl]'))`, 8000),
         `the ADS-B key is LIVE (or the only layer: no chip row) (${await ev(`[...${V}.querySelectorAll('[data-tgl]')].map(b => [...b.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim() + (b.classList.contains('live') ? '*' : '')).join(',')`)})`);
      ok(await ev(`!document.getElementById('adsbChat') && !!${V}.querySelector('.slot-tune #adsbGain') && !!${V}.querySelector('.slot-tune #adsbCapture')`), 'GAIN and the capture warning in the TUNE card; no old ADS-B CHAT key (CHAT is the map\'s chip)');
      ok(await until(`!${V}.querySelector('.mDock[data-dock="stats"]').hidden`, 20000), 'NEWEST / FURTHEST / LONGEST are the STATS card\'s');
      ok(await ev(`!!${V}.querySelector('.slot-over #adsbFeedWarn') && !!${V}.querySelector('.slot-over #adsbGainPop')`), 'the antenna warning and the gain pop-over are over the map');
      ok(await until(`(window.__vibeAcLayer ? window.__vibeAcLayer.shown().length : 0) >= 3`, 15000), `the live aircraft on the map (${await ev(`window.__vibeAcLayer ? window.__vibeAcLayer.shown().length : -1`)})`);
      ok(await ev(`${V}.querySelectorAll('.vtl-mk[data-key^="adsb:"]').length === 0`), '…drawn by the ADS-B layer only, never twice');
      ok((await ev(`${V}.querySelector('.trkTop .st').textContent`) || '').length > 3, `the status line is ADS-B's (${await ev(`${V}.querySelector('.trkTop .st').textContent`)})`);
      // a row pressed: that aircraft's card on the map, the row lit across the redraws
      const key = await ev(`(() => { const r = [...${AROW}].find(x => !x.classList.contains('nopos')); r && r.click(); return r ? r.dataset.key : ''; })()`);
      const hex = String(key || '').replace(/^adsb:/, '');
      ok(!!hex && await until(`!!document.querySelector('.vsadsb-pop-dark') && /${hex}/i.test(document.querySelector('.vsadsb-pop-dark').textContent)`, 5000), `a row pressed opens its aircraft's card (${hex})`);
      ok(await until(`!!${V}.querySelector('.trkRow.sel[data-key="${key}"]')`, 3000), '…and its row is lit');
      await sleep(2500);
      ok(await ev(`!!${V}.querySelector('.trkRow.sel[data-key="${key}"]')`), '…still lit after more reports');
      /* ★★★ b98 (Stuart 11-28, a card's × that did not close it): the aircraft's × pressed with a REAL mouse — the card
       *  goes and the row is no longer lit; then Escape with the focus off the map (the page's one back — gamepad.ts → main.ts
       *  hooks.back) closes an aircraft's card and does NOT leave ADS-B (it left the mode with the card still up) */
      const mouseAt = async (sel) => { const r = JSON.parse(await ev(`JSON.stringify((() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; const b = e.getBoundingClientRect(); return { x: (b.left + b.right) / 2, y: (b.top + b.bottom) / 2 }; })())`));
        if (!r) return false;
        for (const type of ['mouseMoved', 'mousePressed', 'mouseReleased']) await send('Input.dispatchMouseEvent', { type, x: r.x, y: r.y, button: 'left', clickCount: 1 });
        return true; };
      const xHit = await ev(`(() => { const x = document.querySelector('.vsadsb-pop-dark .maplibregl-popup-close-button, .vsadsb-pop-dark .leaflet-popup-close-button'); if (!x) return 'no × in ' + (document.querySelector('.vsadsb-pop-dark')?.outerHTML || 'no card').slice(0, 300); const b = x.getBoundingClientRect(); const h = document.elementFromPoint((b.left + b.right) / 2, (b.top + b.bottom) / 2);
        return (h === x || x.contains(h) ? 'x' : h ? h.tagName + '.' + String(h.className).slice(0, 60) : 'none') + ' @' + Math.round(b.left) + ',' + Math.round(b.top) + ' ' + Math.round(b.width) + '×' + Math.round(b.height); })()`);
      ok(await mouseAt('.vsadsb-pop-dark .maplibregl-popup-close-button, .vsadsb-pop-dark .leaflet-popup-close-button') && await until(`!document.querySelector('.vsadsb-pop-dark')`, 3000), `the aircraft card's × (a real mouse press) closes it (under its centre: ${xHit})`);
      ok(await until(`!${V}.querySelector('.trkRow.sel')`, 2000), '…and its row is no longer lit');
      await ev(`(() => { const r = [...${AROW}].find(x => !x.classList.contains('nopos')); r && r.click(); return 1; })()`);
      ok(await until(`!!document.querySelector('.vsadsb-pop-dark')`, 5000), 'the row again: its card again');
      await ev(`(() => { document.activeElement?.blur?.(); return 1; })()`);
      await send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 }); await send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
      await sleep(800);
      ok(!(await ev(`!!document.querySelector('.vsadsb-pop-dark')`)) && await ev(`!${V}.querySelector('.trkRow.sel')`), 'Escape (focus off the map) closes the aircraft\'s card, nothing chosen');
      ok(await ev(`!!${V}`), '…and the ADS-B map is still up (the first back shuts the card, it does not leave the mode)');
      console.log('   screenshot', await shot('adsb-mode'));
      await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
      await sleep(1500);
      ok(await ev(`document.documentElement.scrollWidth <= 390`), `no sideways scroll at 390 px (${await ev('document.documentElement.scrollWidth')})`);
      // ★ beta96 polish: an aircraft's card stays inside a 390 px map (the Leaflet card sat partly off its left edge)
      for (const pick of ['first', 'last']) {
        await ev(`(() => { const rs = [...${V}.querySelectorAll('.trkCard2[data-card="list"] .rows .trkRow[data-key^="adsb:"]')].filter(x => !x.classList.contains('nopos')); const r = ${pick === 'first' ? 'rs[0]' : 'rs[rs.length - 1]'}; r && r.click(); return !!r; })()`);
        await sleep(1500);
        const fit = await ev(`(() => { const w = document.querySelector('.vsadsb-pop-dark .leaflet-popup-content-wrapper, .vsadsb-pop-dark .maplibregl-popup-content'); const m = ${V}.querySelector('.trkMapHost');
          if (!w || !m) return 'no card'; const a = w.getBoundingClientRect(), b = m.getBoundingClientRect();
          const z = ${V}.querySelector('.leaflet-top.leaflet-left .leaflet-control, .maplibregl-ctrl-top-left .maplibregl-ctrl-group')?.getBoundingClientRect();
          const underZoom = !!z && a.left < z.right - 1 && a.right > z.left + 1 && a.top < z.bottom - 1 && a.bottom > z.top + 1;   // ★ a real overlap (the zoom keys sit top-RIGHT since the map cards)
          return a.left >= b.left - 1 && a.right <= b.right + 1 && a.top >= b.top - 1 && !underZoom ? 'in'
            : 'out ' + Math.round(a.left) + '–' + Math.round(a.right) + ' × ' + Math.round(a.top) + '–' + Math.round(a.bottom) + ' of ' + Math.round(b.left) + '–' + Math.round(b.right) + ' × ' + Math.round(b.top) + (underZoom ? ' (under the zoom keys)' : ''); })()`);
        ok(fit === 'in', `the ${pick} aircraft's card is inside the 390 px map (${fit})${fit === 'in' ? '' : ' obstacles ' + await ev(`JSON.stringify((window.__vibeTrkView?.chromeRects?.() || []).map(o => [Math.round(o.l), Math.round(o.t), Math.round(o.r), Math.round(o.b), o.w ?? 1]))`)}`);
      }
      console.log('   screenshot', await shot('adsb-mode-phone'));
      await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
      await sleep(800);
      await ev(`${V}.querySelector('.exit').click()`);
      ok(await until(`![...document.querySelectorAll('.trkView')].some(v => !v.hidden)`, 8000), 'EXIT ADS-B: the map goes with the mode');
      ok(await ev(`document.getElementById('adsbGain').parentElement.id === 'adsbChrome' && document.getElementById('adsbChrome').hidden`), '…its chrome parked again');
    });
    if (fail === failA) fs.rmSync(dirA, { recursive: true, force: true }); else console.log(`   (kept ${dirA})`);
  }
} finally { A.stop(); }
console.log(`${fail ? 'FAILED' : 'ok'}: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
