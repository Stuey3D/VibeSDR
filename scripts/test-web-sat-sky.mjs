#!/usr/bin/env node
// test-web-sat-sky.mjs — ★★★ b100 THE SATELLITE BOX'S SKY PLOT FOR EVERY BIRD THAT FEEDS IT (Stuart 11-29: "shouldnt the
// heatmap apply to all satellites we can get a reading off such as meteor etc?"), the web page against the REAL server (a
// fake rtl_tcp; the 2026-11-19 orbit fixture with its epochs an hour ago — no network; the receiver placed under the bird so
// it is up) and a gallery seeded by vibeserver/tool-skyplot-fixtures --all (SYNTHETIC ORBCOMM, Meteor, FUNcube, a UHF
// carrier), in headless Edge with --mute-audio (tests are silent):
//   · a METEOR pick: its own SKY PLOT row under the picture, the dome on METEOR (its dots, not ORBCOMM's), ALL one key away,
//     the key hides / shows the dome, no ORBCOMM panel;
//   · a FUNcube telemetry pick: SKY PLOT in the telemetry's head beside CHARTS, the dome on FUNCUBE;
//   · a METEOR pick on an EMPTY store: the key and the dome with "No dots yet" (never a dead control), no source keys.
// Needs the page BUILT INTO the server (node scripts/build-web.mjs, then the server rebuilt).
// usage: VIBESERVER_BIN=… SKYFIX_BIN=… node scripts/test-web-sat-sky.mjs   (exit 3 = not run)
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '', FIX = process.env.SKYFIX_BIN || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!BIN || !fs.existsSync(BIN) || !FIX || !fs.existsSync(FIX) || !fs.existsSync(EDGE)) { console.log('   not run — VIBESERVER_BIN, SKYFIX_BIN and Edge needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

function locator(lat, lon) {
  const L = 'ABCDEFGHIJKLMNOPQRSTUVWX';
  let x = lon + 180, y = lat + 90;
  const a = L[Math.floor(x / 20)], b = L[Math.floor(y / 10)];
  x %= 20; y %= 10;
  const c = Math.floor(x / 2), d = Math.floor(y);
  x -= c * 2; y -= d;
  return `${a}${b}${c}${d}${L[Math.floor(x * 12)].toLowerCase()}${L[Math.floor(y * 24)].toLowerCase()}`;
}
function seedOrbits(dataDir) {
  fs.mkdirSync(path.join(dataDir, 'sat'), { recursive: true });
  const iso = new Date(Date.now() - 3600e3).toISOString().replace('Z', '');
  const d = JSON.parse(fs.readFileSync(path.join(root, 'vibeserver/testdata-sat/sats-2026-11-19.json'), 'utf8'));
  for (const s of d.satellites) if (s.omm) s.omm.EPOCH = iso;
  for (const g of Object.keys(d.orbits)) d.orbits[g].fetched = new Date(Date.now() - 5 * 3600e3).toISOString();
  fs.writeFileSync(path.join(dataDir, 'sat', 'sats.json'), JSON.stringify(d));
  const t = Math.floor(Date.now() / 1000);
  fs.writeFileSync(path.join(dataDir, 'sat', 'sync-state'), `checked ${t}\nattempt ${t}\nseed 0\n`);
}
async function startServer(dir, loc, seed) {
  for (const d of ['data', 'run', 'data/gallery']) fs.mkdirSync(path.join(dir, d), { recursive: true });
  seedOrbits(path.join(dir, 'data'));
  if (seed) execFileSync(FIX, ['--all', path.join(dir, 'data/gallery')], { stdio: 'ignore' });
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Satellite sky test', locator: loc, adminPass: 'sat-sky-admin',
    radios: [{ serial: 'satsky', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000'], { stdio: 'ignore' });
  await sleep(300);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '137500000', '--mode', 'nfm', '--users', '1'],
                    { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] });
  for (let i = 0; i < 100; i++) { try { const r = await fetch(`http://127.0.0.1:${port}/vibeserver.json`, { signal: AbortSignal.timeout(1000) }); if (r.ok) break; } catch {} await sleep(150); }
  return { port, stop: () => { try { srv.kill('SIGTERM'); } catch {} try { rtl.kill('SIGTERM'); } catch {} } };
}
/** Where the satellites are now — one sat_list over a bare socket. */
async function satsNow(port) {
  return await new Promise((res) => {
    const key = crypto.randomBytes(16).toString('base64');
    const s = net.connect(port, '127.0.0.1'); let buf = Buffer.alloc(0), hs = false, done = false;
    const end = (v) => { if (done) return; done = true; try { s.destroy(); } catch {} res(v); };
    setTimeout(() => end(null), 6000);
    s.on('connect', () => s.write(`GET /ws/user-spectrum?user_session_id=satskyq1&bins=256&proto=1 HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
    s.on('error', () => end(null));
    s.on('data', (d) => {
      buf = Buffer.concat([buf, d]);
      if (!hs) { const j = buf.indexOf('\r\n\r\n'); if (j < 0) return; hs = true; buf = buf.subarray(j + 4);
        const b = Buffer.from(JSON.stringify({ type: 'sat_list' })); const h = Buffer.from([0x81, 0x80 | b.length, 0, 0, 0, 0]); s.write(Buffer.concat([h, b])); }
      for (;;) {
        if (buf.length < 2) break;
        let len = buf[1] & 0x7f, off = 2;
        if (len === 126) { if (buf.length < 4) break; len = buf.readUInt16BE(2); off = 4; } else if (len === 127) { if (buf.length < 10) break; len = Number(buf.readBigUInt64BE(2)); off = 10; }
        if (buf.length < off + len) break;
        const p = buf.subarray(off, off + len).toString(); buf = buf.subarray(off + len);
        if (p.includes('"type":"sat_list"')) { try { end(JSON.parse(p).sats); } catch { end(null); } }
      }
    });
  });
}

const top = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-websatsky-'));
let n = 0;
/** One server with the receiver under `id`, the page in SATELLITE, the row whose text matches `rowRe` picked → steps. */
async function run(tag, id, rowRe, seed, steps) {
  console.log(`── ${tag} ──`);
  const dir = path.join(top, `${++n}`);
  let S = await startServer(path.join(dir, 'a'), 'IO92ng', false);
  const sats = await satsNow(S.port);
  S.stop(); await sleep(500);
  const b = sats?.find((x) => x.id === id);
  ok(!!b && Number.isFinite(b.lat), `${id} now over ${b?.lat}, ${b?.lon}`);
  S = await startServer(path.join(dir, 'b'), b ? locator(b.lat, b.lon) : 'IO92ng', seed);
  const dbg = await freePort();
  fs.mkdirSync(path.join(dir, 'edge'));
  const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
    `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=700,1300', 'about:blank'], { stdio: 'ignore' });
  let c;
  try {
    await sleep(3000);
    const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
    c = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
    let i = 0; const pend = new Map();
    c.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
    await new Promise((r) => { c.onopen = r; });
    const send = (method, params = {}) => new Promise((res) => { const k = ++i; pend.set(k, res); c.send(JSON.stringify({ id: k, method, params })); });
    const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
    const until = async (x, ms) => { for (let k = 0; k < ms / 250; k++) { if (await ev(x)) return true; await sleep(250); } return false; };
    await send('Page.enable'); await send('Runtime.enable');
    await send('Emulation.setDeviceMetricsOverride', { width: 700, height: 1300, deviceScaleFactor: 1, mobile: false });
    await send('Page.navigate', { url: `http://127.0.0.1:${S.port}/` });
    await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
    await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
    await until(`!!document.querySelector('#audioGate button')`, 15000);
    {
      const r = JSON.parse(await ev(`JSON.stringify(document.querySelector('#audioGate button').getBoundingClientRect())`));
      const x = r.x + r.width / 2, y = r.y + r.height / 2;
      await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
      await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
    }
    await sleep(2500);
    await ev(`document.getElementById('mMode')?.click()`);
    await sleep(700);
    await ev(`(() => { const b = [...document.querySelectorAll('.mModeOpt')].find(x => x.textContent.trim() === 'SATELLITE'); b && b.click(); return !!b; })()`);
    ok(await until(`!!document.getElementById('satPanel') && !document.getElementById('satPanel').hidden`, 4000), 'the SATELLITE window opens');
    const rowJs = `[...document.querySelectorAll('#satPanel button.sat-row')].find(x => ${rowRe}.test(x.textContent))`;
    ok(await until(`!!${rowJs}`, 8000), `the row ${rowRe}: ${String(await ev(`(${rowJs})?.textContent || 'none'`)).slice(0, 90)}`);
    await ev(`(${rowJs})?.click()`);
    ok(await until(`!document.querySelector('#satPanel .sat-box').hidden && /TRACK|COAST/.test(document.querySelector('#satPanel .sat-ro').textContent)`, 8000), 'the box with the lock');
    await sleep(1500);
    await steps({ ev, until });
  } catch (e) { ok(false, `driver: ${e && e.stack || e}`); }
  finally { try { c?.close(); } catch {} edge.kill(); S.stop(); await sleep(800); }
}
const dome = (blk) => `(() => { const h = document.querySelector('#satPanel ${blk}'); const s = h?.querySelector('.sat-sky svg');
  return JSON.stringify({ shown: !!h && !h.hidden && !!h.offsetParent, svg: !!s && !s.closest('[hidden]'), dots: s ? s.querySelectorAll('circle').length : -1, heat: s ? s.querySelectorAll('path[data-heat]').length : -1,
    key: h?.querySelector('button[data-act="skyplot"]')?.classList.contains('on') ?? null,
    src: [...(h?.querySelectorAll('button[data-act="skysrc"]') || [])].map((b) => b.textContent.trim() + (b.classList.contains('on') ? '*' : '')).join(','),
    sum: [...(h?.querySelectorAll('.sat-skys') || [])].map((d) => d.textContent).join(' | '),
    orb: !document.querySelector('#satPanel [data-s="orb"]').hidden }); })()`;
const deadline = setTimeout(() => { console.log('   deadline'); process.exit(1); }, 420000);

await run('a METEOR pick (the seeded store)', 'METEOR-M2-3', '/Meteor-M2-3[^]*137\\.900/', true, async ({ ev, until }) => {
  ok(await until(`!!document.querySelector('#satPanel [data-s="skyb"] .sat-sky svg')`, 8000), 'the dome under the Meteor pick');
  await sleep(500);
  let s = JSON.parse(await ev(dome('[data-s="skyb"]')));
  console.log(`      ${JSON.stringify(s)}`);
  ok(s.shown && s.svg && s.key === true && !s.orb, 'its own SKY PLOT row (lit), the dome; no ORBCOMM panel');
  ok(/METEOR\*/.test(s.src) && /^ALL,/.test(s.src) && /ORBCOMM/.test(s.src), `the source keys open on METEOR, ALL offered: ${s.src}`);
  ok(!/No dots yet/.test(s.sum) && !/ORBCOMM [\d]/.test(s.sum) && (s.dots > 0 || s.heat > 0), `Meteor's history only: ${s.dots} dots / ${s.heat} cells — ${s.sum}`);
  await ev(`document.querySelector('#satPanel [data-s="skyb"] button[data-act="skysrc"][data-k="all"]').click()`);
  ok(await until(`!!document.querySelector('#satPanel [data-s="skyb"] button.on[data-act="skysrc"][data-k="all"]')`, 8000), 'ALL chosen');
  await sleep(800);
  s = JSON.parse(await ev(dome('[data-s="skyb"]')));
  ok(/ORBCOMM [\d,]+ · METEOR [\d,]+/.test(s.sum) || s.heat > 0, `ALL: every bird's history — ${s.sum}`);
  await ev(`document.querySelector('#satPanel [data-s="skyb"] button[data-act="skyplot"]').click()`);
  await sleep(300);
  s = JSON.parse(await ev(dome('[data-s="skyb"]')));
  ok(s.key === false && !s.svg, 'SKY PLOT off: the dome goes, the key stays');
  await ev(`document.querySelector('#satPanel [data-s="skyb"] button[data-act="skyplot"]').click()`);
  ok(await until(`!!document.querySelector('#satPanel [data-s="skyb"] .sat-sky:not([hidden]) svg')`, 3000), 'SKY PLOT on: the dome back');
});
await run('a FUNcube telemetry pick (the seeded store)', 'AO-73', '/AO-73[^]*145\\.935/', true, async ({ ev, until }) => {
  ok(await until(`!!document.querySelector('#satPanel [data-s="tlm"] button[data-act="skyplot"]')`, 8000), 'SKY PLOT in the telemetry head');
  ok(await ev(`!!document.querySelector('#satPanel [data-s="tlm"] button[data-act="tlmcharts"]')`) === true, '…beside CHARTS');
  ok(await until(`!!document.querySelector('#satPanel [data-s="skyb"] .sat-sky svg')`, 8000), 'the dome under the telemetry');
  await sleep(500);
  const s = JSON.parse(await ev(dome('[data-s="skyb"]')));
  console.log(`      ${JSON.stringify(s)}`);
  ok(await ev(`!document.querySelector('#satPanel [data-s="skyb"] button[data-act="skyplot"]')`) === true, 'no second key (the row of its own only for Meteor)');
  ok(/FUNCUBE\*/.test(s.src) && /^ALL,/.test(s.src), `the source keys open on FUNCUBE: ${s.src}`);
  ok(!/No dots yet/.test(s.sum) && /RS bytes|cells heard|dots/.test(s.sum), `FUNcube's history: ${s.sum}`);
});
await run('a METEOR pick on an EMPTY store', 'METEOR-M2-3', '/Meteor-M2-3[^]*137\\.900/', false, async ({ ev, until }) => {
  ok(await until(`!!document.querySelector('#satPanel [data-s="skyb"] .sat-sky svg')`, 8000), 'the key and the dome all the same');
  await sleep(800);
  const s = JSON.parse(await ev(dome('[data-s="skyb"]')));
  console.log(`      ${JSON.stringify(s)}`);
  ok(/No dots yet/.test(s.sum) && s.src === '' && s.key === true, `"No dots yet", no source keys: ${s.sum}`);
});
clearTimeout(deadline);
if (!fail) fs.rmSync(top, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 }); else console.log(`   (kept ${top})`);
console.log(`\ntest-web-sat-sky: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
