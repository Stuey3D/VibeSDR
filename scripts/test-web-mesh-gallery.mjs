// test-web-mesh-gallery.mjs — THE HOURLY MESH LOG end to end (b98, vibe_mesh_gallery.h): the REAL server on the synthetic
// 868 MHz LoRa clip (test-lora --write-clip: a Meshtastic public text, a private-channel packet and a direct message, a
// MeshCore Public message and one on another channel — "PRIVATE-SECRET", "DIRECT-SECRET", "MESHCORE-SECRET"), then the
// REAL built web page in headless Edge.
//   1. the owner's switch OFF ("lora-meshlog" in the radio's list): ISM runs, the messages are on the live list, and the
//      gallery keeps NO mesh log;
//   2. ON (the default): a listener's ISM session → one item per network for the hour, LISTENER, titled with its count;
//      ★★★ no private / direct text in any gallery file or index line;
//   3. the web gallery: the MESH chip (with its glyph), each row with its network's glyph and its hour in local time; an
//      item opens as a list (not the raw lines), ALL NETWORKS joins the hour's two networks, a channel chip, the search,
//      LOCAL ↔ UTC, EXPORT .TXT / .CSV (what is shown), BACK; at 390 px nothing scrolls sideways.
// ★ SILENT: headless Edge with --mute-audio and --disable-audio-output; the node listener opens no audio socket.
//   VIBESERVER_BIN=… VIBE_LORA_CLIP=… node scripts/test-web-mesh-gallery.mjs
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { galleryDirOf } from './lib/gallery-dir.mjs';   // ★ gallery.noindex on a Mac (739dd2082)

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '', CLIP = process.env.VIBE_LORA_CLIP || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!BIN || !fs.existsSync(BIN) || !CLIP || !fs.existsSync(CLIP)) { console.log('   not run — set VIBESERVER_BIN and VIBE_LORA_CLIP (test-lora --write-clip clip.u8 868800000 2400000)'); process.exit(3); }
if (!fs.existsSync(EDGE)) { console.log('   (not run — no Edge for the headless page)'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const SECRETS = ['PRIVATE-SECRET', 'DIRECT-SECRET', 'MESHCORE-SECRET'];
const SHOTS = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-meshgal-shots-'));

/** A private test stack: its own config / data / runtime dirs, its own fake rtl_tcp and port. */
async function stack(tag, radio = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `vs-meshgal-${tag}-`));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Mesh gallery test', locator: 'IO92nh', adminPass: 'mesh-gal-admin',
    radios: [{ serial: `mg-${tag}`, label: 'Test radio', enabled: true, configured: true, users: 2, ...radio }] }));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000', '--ism868', CLIP], { stdio: 'ignore' });
  await sleep(400);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const logPath = path.join(dir, 'server.log'), log = fs.openSync(logPath, 'w');
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '2'], { env, stdio: ['ignore', log, log] });
  const H = `http://127.0.0.1:${port}`;
  for (let i = 0; i < 150; i++) { try { const r = await fetch(`${H}/vibeserver.json`, { signal: AbortSignal.timeout(2000) }); if (r.ok) break; } catch {} await sleep(100); }
  return { dir, port, H, logPath, gdir: galleryDirOf(path.join(dir, 'data')),
           stop: async () => { try { srv.kill('SIGTERM'); } catch {} try { rtl.kill('SIGTERM'); } catch {} await sleep(500); } };
}
/** A listener's ISM session on 868 until both public messages are on the live list, then ISM off (the log is written). */
async function ismSession(S) {
  const ws = new WebSocket(`ws://127.0.0.1:${S.port}/ws/user-spectrum?user_session_id=meshg${Math.floor(Math.random() * 1e6)}&bins=256&proto=1`);
  let last = null, off = false;
  ws.onmessage = (e) => { if (typeof e.data !== 'string') return; const j = JSON.parse(e.data); if (j.type === 'ism') last = j; if (j.type === 'ism_off') off = true; };
  await new Promise((r) => { ws.onopen = r; });
  await sleep(1000);
  ws.send(JSON.stringify({ type: 'ism', on: 1, band: '868' }));
  const both = () => last && Array.isArray(last.msgs) && last.msgs.some((m) => m.text === 'Hello from the Racecourse') && last.msgs.some((m) => m.text === 'anyone on the mesh tonight?');
  for (let i = 0; i < 600 && !both(); i++) await sleep(100);
  const heard = !!both();
  ws.send(JSON.stringify({ type: 'ism', on: 0 }));
  for (let i = 0; i < 50 && !off; i++) await sleep(100);
  ws.close();
  await sleep(1200);
  return { heard, msgs: (last && last.msgs) || [] };
}
const everything = (gdir) => { let all = ''; try { for (const f of fs.readdirSync(gdir)) { const p = path.join(gdir, f); if (fs.statSync(p).isFile()) all += fs.readFileSync(p, 'utf8') + '\n'; } } catch {} return all; };

let edge = null; const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-meshgal-edge-'));
const stacks = [];
try {
  console.log('── 1. the owner\'s switch OFF: nothing kept ──');
  {
    const S = await stack('off', { blockedModes: 'lora-meshlog' }); stacks.push(S);
    const r = await ismSession(S);
    ok(r.heard, `ISM shows the public messages live (${r.msgs.map((m) => m.text).join(' | ')})`);
    const g = await fetch(`${S.H}/vibeserver/gallery.json?offset=0&limit=25&kind=meshlog`).then((x) => x.json());
    ok(g.total === 0, `switched off: no mesh log in the gallery (${g.total})`);
    await S.stop();
  }
  console.log('── 2. ON (the default): one item per network for the hour ──');
  const S = await stack('on'); stacks.push(S);
  const r = await ismSession(S);
  ok(r.heard, 'ISM heard both public messages');
  const g = await fetch(`${S.H}/vibeserver/gallery.json?offset=0&limit=25&kind=meshlog`).then((x) => x.json());
  const byNet = Object.fromEntries((g.items || []).map((it) => [it.mnet, it]));
  ok(g.total === 2 && byNet.meshcore && byNet.meshtastic, `two items, MeshCore and Meshtastic (${(g.items || []).map((x) => x.title).join(' | ')})`);
  const hour = Math.floor(Date.now() / 3600000) * 3600;
  ok(Object.values(byNet).every((it) => it.o === 'live' && it.t === hour && /^meshlog-(meshcore|meshtastic)-\d{4}-\d\d-\d\d-\d\d$/.test(it.s)),
     'each a LISTENER\'s, listed at this UTC hour\'s start, with its slot');
  ok(byNet.meshcore && byNet.meshcore.mn >= 1 && /^MeshCore public · \d\d:00–\d\d:00 UTC · \d+ messages?$/.test(byNet.meshcore.title), `the title: ${byNet.meshcore && byNet.meshcore.title}`);
  const all = everything(S.gdir) + fs.readFileSync(path.join(S.gdir, 'index.jsonl'), 'utf8');
  for (const bad of SECRETS) ok(!all.includes(bad), `★★★ "${bad}" is in no gallery file and no index line`);
  ok(all.includes('Hello from the Racecourse') && all.includes('anyone on the mesh tonight?'), 'the public messages are kept');
  const mcBody = await fetch(`${S.H}/vibeserver/gallery/file/${encodeURIComponent(byNet.meshcore.f)}`).then((x) => x.text());
  ok(/\n\d\d:\d\d:\d\d · Public · Alice · .* · anyone on the mesh tonight\?\n/.test(mcBody), 'the MeshCore line: time · Public · Alice · … · the message');

  console.log('── 3. the web gallery ──');
  const cdp = await freePort();
  edge = spawn(EDGE, ['--headless=new', `--remote-debugging-port=${cdp}`, '--no-first-run', '--no-default-browser-check', '--mute-audio',
    '--disable-audio-output', `--user-data-dir=${prof}`, '--window-size=1280,800', 'about:blank'], { stdio: 'ignore' });
  let page = null;
  for (let i = 0; i < 50 && !page; i++) { await sleep(200); page = await fetch(`http://127.0.0.1:${cdp}/json/list`).then((x) => x.json()).then((l) => l.find((t) => t.type === 'page')).catch(() => null); }
  const ws = new WebSocket(page.webSocketDebuggerUrl);
  let id = 0; const pend = new Map(); const errs = [];
  ws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
                          if (m.method === 'Runtime.exceptionThrown') errs.push(m.params.exceptionDetails?.exception?.description || 'exception'); };
  await new Promise((res) => { ws.onopen = res; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); ws.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => (await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const p = path.join(SHOTS, name); fs.writeFileSync(p, Buffer.from(s.result.data, 'base64')); return p; };
  const until = async (expr, ms = 6000) => { for (let t = 0; t < ms; t += 150) { if (await ev(expr)) return true; await sleep(150); } return !!(await ev(expr)); };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Emulation.setTimezoneOverride', { timezoneId: 'America/New_York' });   // ★ the viewer's own zone, not the server's
  await send('Page.navigate', { url: `${S.H}/index.html?join` });
  await sleep(4000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()) && x.offsetParent); if (b) b.click(); return !!b; })()`);
  for (let i = 0; i < 60 && !(await ev(`!!document.querySelector('#audioGate button')`)); i++) await sleep(250);
  {   // ★ a TRUSTED click on START RADIO (silent: --mute-audio, --disable-audio-output), so the screenshots show the gallery
    const g = JSON.parse(await ev(`JSON.stringify(document.querySelector('#audioGate button')?.getBoundingClientRect() || {x:0,y:0,width:0,height:0})`));
    const x = g.x + g.width / 2, y = g.y + g.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  }
  for (let i = 0; i < 40 && !(await ev(`!!document.getElementById('galleryBtn').onclick`)); i++) await sleep(250);
  await sleep(2000);
  // ★ capture the exports (the page makes a Blob link and clicks it)
  await ev(`window.__dl = []; (() => { const blobs = new Map(), mk = URL.createObjectURL.bind(URL);
    URL.createObjectURL = (b) => { const u = mk(b); blobs.set(u, b); return u; };
    const c = HTMLAnchorElement.prototype.click; HTMLAnchorElement.prototype.click = function () {
    const b = blobs.get(this.href); if (b) { const name = this.download; b.text().then(t => window.__dl.push({ name, t })); return; } return c.call(this); }; })()`);
  await ev(`document.getElementById('galleryBtn').click()`);
  ok(await until(`!!document.querySelector('#galFilter [data-kind="meshlog"] svg.modeIco') && document.querySelector('#galFilter [data-kind="meshlog"]').textContent === 'MESH'`),
     'the MESH chip, with its glyph');
  await ev(`document.querySelector('#galFilter [data-kind="meshlog"]').click()`);
  const rowsX = `[...document.querySelectorAll('#galList .sres[role=button]')]`;
  ok(await until(`${rowsX}.length === 2`), 'MESH: two rows');
  const rows = JSON.parse(await ev(`JSON.stringify(${rowsX}.map(r => ({ t: r.textContent, g: r.querySelectorAll('.n svg.modeIco').length })))`));
  const nyHour = new Date(hour * 1000).toLocaleTimeString('en-GB', { timeZone: 'America/New_York', hour: '2-digit', minute: '2-digit', hour12: false });
  ok(rows.every((x) => x.g === 1), 'each row wears its network\'s glyph');
  ok(rows.some((x) => x.t.includes(`MeshCore public · ${nyHour}–`)) && rows.some((x) => x.t.includes(`Meshtastic public · ${nyHour}–`)),
     `the hour in the VIEWER's zone (New York ${nyHour}): ${rows.map((x) => x.t.slice(0, 60)).join(' | ')}`);
  ok(rows.every((x) => x.t.includes('LISTENER') && x.t.includes('THIS HOUR') && x.t.includes('so far')), 'LISTENER · THIS HOUR, "so far"');
  await shot('mesh-gallery-desktop-list.png');
  await ev(`${rowsX}.find(r => /MeshCore public/.test(r.textContent)).click()`);
  ok(await until(`!document.getElementById('galMesh').hidden && document.querySelectorAll('#galMeshList .mlRow').length >= 1`), 'the item opens as a LIST of messages');
  ok(await ev(`document.getElementById('galText').hidden`), '…not the raw lines');
  ok(await until(`[...document.querySelectorAll('#galMesh .mlBar button')].some(b => b.textContent === 'ALL NETWORKS')`), 'the hour\'s two networks: the network chips');
  const st = () => ev(`JSON.stringify({ rows: [...document.querySelectorAll('#galMeshList .mlRow')].map(r => r.textContent),
    times: [...document.querySelectorAll('#galMeshList .mlRow .mlTime')].map(r => r.textContent), foot: document.getElementById('galMeshFoot').textContent,
    keys: [...document.querySelectorAll('#galMesh .mlBar button')].map(b => b.textContent + (b.getAttribute('aria-pressed') === 'true' ? '*' : '')) })`).then(JSON.parse);
  let s = await st();
  ok(s.keys.includes('MeshCore*') && s.rows.every((x) => !x.includes('Racecourse')) && s.rows.some((x) => x.includes('anyone on the mesh tonight?')),
     `opened on its own network (MeshCore): ${s.rows.map((x) => x.slice(0, 50)).join(' | ')}`);
  await ev(`[...document.querySelectorAll('#galMesh .mlBar button')].find(b => b.textContent === 'ALL NETWORKS').click()`);
  s = await st();
  ok(s.rows.some((x) => x.includes('Hello from the Racecourse')) && s.rows.some((x) => x.includes('anyone on the mesh tonight?')) && /times in America\/New_York/.test(s.foot),
     `ALL NETWORKS: both, times in the viewer's zone ("${s.foot}")`);
  const t0 = s.times[0];
  await ev(`[...document.querySelectorAll('#galMesh .mlBar button')].find(b => b.textContent === 'LOCAL').click()`);
  s = await st();
  ok(s.keys.includes('UTC*') && s.times[0] !== t0 && /times in UTC/.test(s.foot), `LOCAL → UTC: ${t0} → ${s.times[0]}`);
  await ev(`(() => { const q = document.getElementById('galMeshSearch'); q.value = 'racecourse'; q.dispatchEvent(new Event('input')); })()`);
  s = await st();
  ok(s.rows.length === 1 && s.rows[0].includes('Hello from the Racecourse') && /^1 of 2 messages/.test(s.foot), `the search: "${s.foot}"`);
  ok(await ev(`document.activeElement && document.activeElement.id === 'galMeshSearch'`), 'the search box keeps the focus while typing');
  await ev(`[...document.querySelectorAll('#galMesh .mlBar button')].find(b => b.textContent === 'EXPORT .TXT').click()`);
  await ev(`[...document.querySelectorAll('#galMesh .mlBar button')].find(b => b.textContent === 'EXPORT .CSV').click()`);
  await until(`window.__dl.length >= 2`);
  const dl = JSON.parse(await ev(`JSON.stringify(window.__dl)`));
  const txt = dl.find((d) => d.name.endsWith('.txt')), csv = dl.find((d) => d.name.endsWith('.csv'));
  ok(txt && /^Mesh public \d{4}-\d\d-\d\d \d{4} UTC\.txt$/.test(txt.name) && txt.t.includes('Meshtastic') && txt.t.includes('Hello from the Racecourse') && !txt.t.includes('anyone on the mesh'),
     `EXPORT .TXT: what is shown (${txt && txt.name})`);
  ok(csv && csv.t.replace(/^\ufeff/, '').startsWith('utc,local,network,channel,sender,sender_id,hops,route,snr_db,level_dbfs,mhz,message\r\n') && csv.t.split('\r\n').length === 3,
     `EXPORT .CSV: a header and the one row shown (${csv && csv.name})`);
  ok(dl.every((d) => SECRETS.every((x) => !d.t.includes(x))), '★★★ no private text in an export');
  await shot('mesh-gallery-desktop-item.png');
  console.log('── phone width, 390 px ──');
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await sleep(1000);
  const fit = JSON.parse(await ev(`JSON.stringify({ w: document.getElementById('galleryPanel').clientWidth, s: document.getElementById('galleryPanel').scrollWidth,
    doc: document.documentElement.scrollWidth, list: document.getElementById('galMeshList').scrollWidth - document.getElementById('galMeshList').clientWidth })`));
  ok(fit.s <= fit.w + 1 && fit.doc <= 391 && fit.list <= 1, `nothing scrolls sideways (panel ${fit.s} ≤ ${fit.w}, page ${fit.doc}, list ${fit.list})`);
  await shot('mesh-gallery-phone-item.png');
  await ev(`document.getElementById('galBack').click()`);
  ok(await until(`document.getElementById('galMesh').hidden && !document.getElementById('galList').hidden && ${rowsX}.length === 2`), 'BACK: the list again, the mesh view gone');
  console.log('── 4. a chat thread: oldest at the top, the running hour opened at its newest, new messages below ──');
  {
    // ★ a busy MeshCom hour seeded beside the live ones (this hour, 120 messages) — the gallery reads its index's new tail
    await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 800, deviceScaleFactor: 1, mobile: false });
    const p2 = (n) => String(n).padStart(2, '0');
    const d = new Date(hour * 1000), stamp = `${d.getUTCFullYear()}-${p2(d.getUTCMonth() + 1)}-${p2(d.getUTCDate())}-${p2(d.getUTCHours())}`;
    const nowSec = Math.floor(Date.now() / 1000) - hour;
    const line = (i, s0) => { const sec = Math.min(3599, s0); return `${p2(Math.floor(sec / 3600) + d.getUTCHours())}:${p2(Math.floor(sec / 60) % 60)}:${p2(sec % 60)} · all · G4XYZ-${i % 7} · G4XYZ-${i % 7} · 1 · - · 3.0 · - · 433.175 · seeded message ${i}`; };
    const f = `${stamp.replace(/-/g, '').slice(0, 8)}-${p2(d.getUTCHours())}0000-meshlog-433175k0-beef.txt`;
    let body = 'MeshCom public messages · seeded\n\n';
    for (let i = 0; i < 120; i++) body += line(i, Math.floor(i * Math.max(1, nowSec - 5) / 120)) + '\n';
    fs.writeFileSync(path.join(S.gdir, f), body);
    fs.appendFileSync(path.join(S.gdir, 'index.jsonl'), JSON.stringify({ f, k: 'meshlog', o: 'background', t: hour, hz: 433175000, m: '', d: 'lora', p: 'Profile 1', r: '',
      title: 'MeshCom public · seeded', s: `meshlog-meshcom-${stamp}`, mnet: 'meshcom', mn: 120, mx: 0 }) + '\n');
    await ev(`document.querySelector('#galFilter [data-kind="meshlog"]').click()`);
    ok(await until(`${rowsX}.length === 3`), 'the seeded MeshCom hour is listed');
    await ev(`${rowsX}.find(r => /MeshCom public/.test(r.textContent)).click()`);
    ok(await until(`document.querySelectorAll('#galMeshList .mlRow').length === 120`), 'it opens: 120 bubbles');
    const L = `document.getElementById('galMeshList')`;
    const pos = () => ev(`JSON.stringify({ top: ${L}.scrollTop, gap: ${L}.scrollHeight - ${L}.scrollTop - ${L}.clientHeight, n: ${L}.querySelectorAll('.mlRow').length,
      first: ${L}.querySelector('.mlRow .mlText').textContent, last: [...${L}.querySelectorAll('.mlRow .mlText')].pop().textContent,
      head: ${L}.querySelector('.mlRow .mlHead').textContent })`).then(JSON.parse);
    await sleep(600);
    let q = await pos();
    ok(q.first === 'seeded message 0' && q.last === 'seeded message 119', `OLDEST at the top, the newest at the bottom ("${q.first}" … "${q.last}")`);
    ok(/^G4XYZ-0\d\d:\d\d:\d\d$/.test(q.head), `each bubble: the sender and the time above the text ("${q.head}")`);
    ok(q.gap < 24 && q.top > 0, `★ the running hour opens at its NEWEST — scrolled to the bottom (gap ${q.gap} px)`);
    await shot('mesh-gallery-thread.png');
    // scrolled up → a re-read adds below and keeps the place; at the bottom → the new ones come into view
    await ev(`${L}.scrollTop = 200`);
    fs.appendFileSync(path.join(S.gdir, f), line(120, nowSec + 2) + '\n' + line(121, nowSec + 3) + '\n');
    ok(await until(`document.querySelectorAll('#galMeshList .mlRow').length === 122`, 75000), 'the minute\'s re-read: 2 new messages');
    q = await pos();
    ok(q.last === 'seeded message 121' && Math.abs(q.top - 200) < 2, `scrolled up: they are added at the bottom and the reader's place is kept (top ${q.top})`);
    await ev(`${L}.scrollTop = ${L}.scrollHeight`);
    fs.appendFileSync(path.join(S.gdir, f), line(122, nowSec + 4) + '\n');
    ok(await until(`document.querySelectorAll('#galMeshList .mlRow').length === 123`, 75000), 'the next re-read: 1 new message');
    q = await pos();
    ok(q.gap < 24, `at the bottom: the new message comes into view (gap ${q.gap} px)`);
  }
  ok(errs.length === 0, `no exception in the page${errs.length ? ': ' + errs[0] : ''}`);
  console.log(`   screenshots: ${SHOTS}`);
} catch (e) {
  fail++; console.log(`   FAIL threw: ${e && e.stack || e}`);
} finally {
  try { edge && edge.kill(); } catch {}
  for (const S of stacks) await S.stop();
  try { fs.rmSync(prof, { recursive: true, force: true }); } catch {}
  if (!fail) for (const S of stacks) try { fs.rmSync(S.dir, { recursive: true, force: true }); } catch {}
  else for (const S of stacks) console.log(`   (server log: ${S.logPath})`);
}
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
