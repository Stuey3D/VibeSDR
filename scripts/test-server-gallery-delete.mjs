// test-server-gallery-delete.mjs — ★★★ b101 THE OWNER'S GALLERY CLEAN-UP over HTTP, and its page (Mac Ha, Discord 12-03:
// "connect to the VibeServer without starting the radio, especially as admin … delete unwanted/bad Meteor images, without
// affecting whoever is listening or the background decoding"; Stuart: the landing's ADMIN unlocks it, and a small ADMIN key
// inside the gallery beside CLOSE). A real vibeserver from this tree on the fake dongle, the REAL built page, headless Edge
// with --mute-audio (silent). The store's half is vibeserver/test-gallery-admin-delete.cpp.
//   A. THE ENDPOINT — POST /vibeserver/gallery/delete
//      · no credential → 401; a wrong password → 401; the listener PIN alone → 401; nothing removed by any of them
//      · a path / dot file / the index among the names → 400, and NOTHING removed (not even the good name beside it)
//      · one item with the admin proof → gone from the list and the folder; ONE {"x":…} line in index.jsonl
//      · a batch of names in one request; a ticket from /vibeserver/admin-ticket works as the proof
//      · DELETE ALL SHOWN: dry=1 counts (and says its "until"), the sweep removes exactly that filter's items, nothing newer
//      · 1,001 names → 413; the listener count stays 0 throughout (no radio, no slot)
//   B. A SERVER WITH NO ADMIN PASSWORD → 403 (nothing can be deleted over the network), and the page draws no ADMIN key
//   C. THE PAGE (landing, radio off): GALLERY opens with no WebSocket; the gallery's ADMIN key asks for the password; a wrong
//      one says so; the right one → MANAGING and the clean-up bar; DELETE on an open item removes it; SELECT + DELETE
//      SELECTED; press MANAGING → the bar goes; the listener count stays 0 and no socket was ever opened.
// Screenshots: $SHOTS (default: the OS temp dir).  usage: VIBESERVER_BIN=… node scripts/test-server-gallery-delete.mjs
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

// ★★ 12-08 (739dd2082): on macOS the server keeps its gallery in <data>/gallery.noindex (Spotlight leaves it alone); elsewhere <data>/gallery
const GAL = process.platform === 'darwin' ? 'gallery.noindex' : 'gallery';
const BIN = process.env.VIBESERVER_BIN || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!BIN || !fs.existsSync(BIN)) { console.log('   not run — VIBESERVER_BIN needed'); process.exit(3); }
const SHOTS = process.env.SHOTS || os.tmpdir();
fs.mkdirSync(SHOTS, { recursive: true });
const ADMIN = 'gdel-admin-pass', PIN = '4321';
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const kids = [], dirs = [];
process.on('exit', () => { for (const k of kids) { try { k.kill('SIGTERM'); } catch {} } for (const d of dirs) { try { fs.rmSync(d, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} } });
const PNG = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAIAAAD91JpzAAAAFklEQVR4nGP4z8DAwMDAxMDAwMDAAAANHQEDasKb6QAAAABJRU5ErkJggg==', 'base64');

async function server(tag, { adminPass = ADMIN, pin = '' } = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `vs-gdel-${tag}-`)); dirs.push(dir);
  for (const d of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, d));
  const g = path.join(dir, 'data', GAL); fs.mkdirSync(g);
  const now = Math.floor(Date.now() / 1000);
  let index = '';
  const add = (f, body, row) => { fs.writeFileSync(path.join(g, f), body); index += JSON.stringify({ f, o: 'background', hz: 137900000, m: 'lrpt', d: '', p: 'Profile 1', r: 'Test radio', ...row }) + '\n'; };
  for (let i = 0; i < 12; i++) add(`20261203-0${String(i).padStart(2, '0')}000-lrpt-137m9-${1000 + i}.png`, PNG, { k: 'lrpt', t: now - 5400 + i * 300, title: `METEOR-M2 4 picture ${i}` });
  for (let i = 0; i < 5; i++) add(`20261203-1${i}0000-wefax-4610k0-${2000 + i}.png`, PNG, { k: 'wefax', t: now - 3600 + i * 60, title: `WEFAX chart ${i}`, hz: 4610000, m: 'usb' });
  add('20261203-120000-navtex-518k0-3000.txt', 'ZCZC GA01\nTEST\nNNNN\n', { k: 'navtex', t: now - 600, title: 'NAVTEX GA01', hz: 518000, m: 'usb' });
  fs.writeFileSync(path.join(g, 'index.jsonl'), index);
  fs.writeFileSync(path.join(dir, 'secret.txt'), 'do not delete me');
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Gallery delete test', adminPass, pin,
    radios: [{ serial: 'gdel', label: 'Test radio', enabled: true, configured: true, users: 4, rate: 2048000 }] }));
  const rtlPort = await freePort(), port = await freePort();
  kids.push(spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' }));
  await sleep(300);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2048000', '--users', '4'],
                    { env, stdio: ['ignore', 'ignore', fs.openSync(path.join(dir, 'server.log'), 'w')] });   // ★ the log lines are stderr
  kids.push(srv);
  for (let i = 0; i < 120; i++) { try { if ((await fetch(`http://127.0.0.1:${port}/vibeserver.json`)).ok) break; } catch {} await sleep(250); }
  return { port, dir, g, now, base: `http://127.0.0.1:${port}` };
}
const nonceOf = async (base) => (await (await fetch(`${base}/vibeserver/auth`, { cache: 'no-store' })).json()).nonce;
const adminQ = async (base, pw = ADMIN) => { const n = await nonceOf(base); return `vs_admin_nonce=${n}&vs_admin_auth=${crypto.createHmac('sha256', pw).update(n).digest('hex')}`; };
const pinQ = async (base) => { const n = await nonceOf(base); return `vs_nonce=${n}&vs_auth=${crypto.createHmac('sha256', PIN).update(n).digest('hex')}`; };
const del = async (base, q, body) => { const r = await fetch(`${base}/vibeserver/gallery/delete${q ? `?${q}` : ''}`, { method: 'POST', body: body ?? '' }); return { status: r.status, j: await r.json().catch(() => null) }; };
const list = async (base, q = '') => (await (await fetch(`${base}/vibeserver/gallery.json?offset=0&limit=100${q}&${await adminQ(base)}`)).json());
const listeners = async (base) => { try { return (await (await fetch(`${base}/vibeserver.json`)).json()).listeners; } catch { return -1; } };

console.log('── A. the endpoint: admin only, names only looked up, one / batch / filtered ──');
{
  const S = await server('api', { pin: PIN });
  const names = (await list(S.base)).items.map((x) => x.f);
  ok(names.length === 18, `18 items to begin with (${names.length})`);
  const one = names.find((f) => f.includes('-lrpt-'));
  let r = await del(S.base, '', `${one}\n`);
  ok(r.status === 401, `no credential → 401 (${r.status})`);
  r = await del(S.base, await adminQ(S.base, 'not-the-password'), `${one}\n`);
  ok(r.status === 401, `a wrong password → 401 (${r.status})`);
  r = await del(S.base, await pinQ(S.base), `${one}\n`);
  ok(r.status === 401, `the listener PIN alone → 401 (${r.status})`);
  ok(fs.existsSync(path.join(S.g, one)) && (await list(S.base)).items.length === 18, '★ nothing removed by any of them');
  for (const bad of ['../secret.txt', '../config.json', 'index.jsonl', '.lock', '/etc/hosts']) {
    r = await del(S.base, await adminQ(S.base), `${one}\n${bad}\n`);
    ok(r.status === 400, `"${bad}" among the names → 400 (${r.status})`);
  }
  ok(fs.existsSync(path.join(S.dir, 'secret.txt')) && fs.existsSync(path.join(S.dir, 'config.json')) && fs.existsSync(path.join(S.g, 'index.jsonl'))
     && fs.existsSync(path.join(S.g, one)), '★ secret.txt, config.json, the index — and the good name beside the bad — all still there');
  const before = fs.readFileSync(path.join(S.g, 'index.jsonl'), 'utf8');
  r = await del(S.base, await adminQ(S.base), `${one}\n`);
  ok(r.status === 200 && r.j?.removed === 1 && r.j?.bytes === PNG.length, `★ one item with the admin password: removed 1 (${JSON.stringify(r.j)})`);
  const after = fs.readFileSync(path.join(S.g, 'index.jsonl'), 'utf8');
  ok(!fs.existsSync(path.join(S.g, one)) && after.startsWith(before) && after.slice(before.length) === `{"x":"${one}"}\n`, '★ its file gone; exactly ONE {"x":…} line appended');
  ok(!(await list(S.base)).items.some((x) => x.f === one), 'gone from gallery.json');
  // a ticket as the proof, and a batch
  const t = await (await fetch(`${S.base}/vibeserver/admin-ticket?${await adminQ(S.base)}`)).json();
  const wefax = (await list(S.base, '&kind=wefax')).items.map((x) => x.f);
  r = await del(S.base, `vs_admin_ticket=${encodeURIComponent(t.ticket)}`, wefax.slice(0, 3).join('\n') + '\n');
  ok(r.status === 200 && r.j?.removed === 3, `★ a batch of 3 with the admin TICKET: removed 3 (${r.j?.removed})`);
  ok((await list(S.base, '&kind=wefax')).total === 2, '2 WEFAX left');
  // the filtered sweep: METEOR in the last hour (6 of the remaining 11 are older than 1 h)
  const tq = `vs_admin_ticket=${encodeURIComponent(t.ticket)}`;
  const shown = (await list(S.base, '&kind=lrpt&since=3600')).total;
  r = await del(S.base, `all=1&kind=lrpt&since=3600&dry=1&${tq}`);
  ok(r.status === 200 && r.j?.matched === shown && r.j?.until > 0 && r.j?.bytes === shown * PNG.length, `dry run: ${r.j?.matched} matched = the list's ${shown}, with "until"`);
  r = await del(S.base, `all=1&kind=lrpt&since=3600&${tq}`);
  ok(r.status === 400, `★ a sweep with no until= is refused (${r.status})`);
  const until = (await del(S.base, `all=1&kind=lrpt&since=3600&dry=1&${tq}`)).j.until;
  r = await del(S.base, `all=1&kind=lrpt&since=3600&until=${until}&${tq}`);
  ok(r.status === 200 && r.j?.removed === shown && r.j?.more === 0, `★ DELETE ALL SHOWN removed ${r.j?.removed}, more 0`);
  ok((await list(S.base, '&kind=lrpt&since=3600')).total === 0 && (await list(S.base, '&kind=lrpt')).total === 11 - shown
     && (await list(S.base, '&kind=wefax')).total === 2 && (await list(S.base, '&kind=navtex')).total === 1, 'only that view went: older METEOR, WEFAX, NAVTEX untouched');
  r = await del(S.base, tq, Array.from({ length: 1001 }, (_, i) => `x${i}.png`).join('\n'));
  ok(r.status === 413, `1,001 names → 413 (${r.status})`);
  ok((await listeners(S.base)) === 0, '★ the listener count stayed 0 — no radio, no slot');
  const log = fs.readFileSync(path.join(S.dir, 'server.log'), 'utf8');
  ok(/\[gallery\] admin .* deleted 1 item .*lrpt x1/.test(log) && /clean-up REFUSED/.test(log), 'the server log says who deleted what, and the refused name');
}

console.log('── B. no admin password: nothing can be deleted over the network ──');
{
  const S = await server('nopw', { adminPass: '' });
  const one = (await (await fetch(`${S.base}/vibeserver/gallery.json?offset=0&limit=1`)).json()).items[0].f;
  const r = await del(S.base, '', `${one}\n`);
  ok(r.status === 403 && fs.existsSync(path.join(S.g, one)), `403, the item still there (${r.status})`);
}

console.log('── C. the page: the landing, radio off — the gallery\'s ADMIN key ──');
if (!fs.existsSync(EDGE)) console.log('   (not run — Edge needed)');
else {
  const S = await server('page');
  const dbg = await freePort();
  const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
    `--user-data-dir=${path.join(S.dir, 'edge')}`, '--window-size=390,844', 'about:blank'], { stdio: 'ignore' });
  kids.push(edge);
  let tl = null;
  for (let i = 0; i < 40 && !tl; i++) { await sleep(250); try { tl = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json(); } catch {} }
  const wsC = new WebSocket(tl.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if (await ev(x) === true) return true; await sleep(250); } return false; };
  const shot = async (name) => { const r = await send('Page.captureScreenshot', { format: 'png' }); if (r.result?.data) fs.writeFileSync(path.join(SHOTS, name), Buffer.from(r.result.data, 'base64')); };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Page.addScriptToEvaluateOnNewDocument', { source: `window.__ws=0;const W=window.WebSocket;window.WebSocket=function(u,p){window.__ws++;return new W(u,p);};window.WebSocket.prototype=W.prototype;Object.assign(window.WebSocket,W);window.confirm=()=>true;window.alert=()=>{};` });
  // ★ phone width: the key, the password row and the bar must fit
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  try {
    await send('Page.navigate', { url: `${S.base}/` });
    ok(await until(`!document.getElementById('splashGallery').hidden`, 20000), 'the landing draws GALLERY');
    await ev(`document.getElementById('splashGallery').click()`);
    ok(await until(`document.getElementById('galleryPanel').classList.contains('open') && document.querySelectorAll('#galList .sres[data-f]').length > 0`, 15000), 'the gallery opens with its items');
    ok(await ev(`!document.getElementById('galAdminKey').hidden && document.getElementById('galAdminKey').textContent === 'ADMIN'`), '★ the small ADMIN key is beside CLOSE');
    ok(await ev(`document.getElementById('galAdmin').hidden && document.getElementById('galDel').hidden`), 'no delete controls before signing in');
    await ev(`document.getElementById('galAdminKey').click()`);
    ok(await ev(`!document.getElementById('galPwRow').hidden`), 'ADMIN asks for the password');
    await ev(`document.getElementById('galPwInput').value='wrong';document.getElementById('galPwRow').requestSubmit()`);
    ok(await until(`/Wrong admin password/.test(document.getElementById('galPwMsg').textContent)`, 8000), 'a wrong password says so');
    await ev(`document.getElementById('galPwInput').value=${JSON.stringify(ADMIN)};document.getElementById('galPwRow').requestSubmit()`);
    ok(await until(`document.getElementById('galAdminKey').textContent === 'MANAGING' && !document.getElementById('galAdmin').hidden`, 8000), '★ the right one: MANAGING, and the clean-up bar');
    ok(await ev(`document.getElementById('galPwInput').value === '' && document.getElementById('galPwRow').hidden`), 'the password is off the screen');
    ok(await ev(`document.documentElement.scrollWidth <= 390 && document.getElementById('galleryPanel').scrollWidth <= document.getElementById('galleryPanel').clientWidth + 1`), 'phone width: no sideways scroll');
    await shot('gallery-delete-managing.png');
    const n0 = (await list(S.base)).total;
    // DELETE on an open item
    const first = await ev(`document.querySelector('#galList .sres[data-f]').dataset.f`);
    await ev(`document.querySelector('#galList .sres[data-f]').click()`);
    ok(await until(`!document.getElementById('galView').hidden && !document.getElementById('galDel').hidden`, 5000), 'an open item shows DELETE');
    await shot('gallery-delete-item.png');
    await ev(`document.getElementById('galDel').click()`);
    ok(await until(`!document.getElementById('galList').hidden && /Deleted/.test(document.getElementById('galAdminMsg').textContent)`, 8000), 'deleted, back on the list, said so');
    ok(!fs.existsSync(path.join(S.g, first)) && (await list(S.base)).total === n0 - 1, `★ ${first} gone from the server`);
    // SELECT two + DELETE SELECTED
    await ev(`[...document.querySelectorAll('#galAdminRow .btn')].find(b=>b.textContent==='SELECT').click()`);
    ok(await until(`document.querySelectorAll('#galList .galTick').length > 1`, 3000), 'SELECT draws ticks on the rows');
    const two = await ev(`(()=>{const r=[...document.querySelectorAll('#galList .sres[data-f]')].slice(0,2);r.forEach(x=>x.click());return r.map(x=>x.dataset.f);})()`);
    ok(await ev(`/DELETE SELECTED \\(2\\)/.test(document.getElementById('galAdminRow').textContent)`), 'two ticked: DELETE SELECTED (2)');
    await shot('gallery-delete-select.png');
    await ev(`[...document.querySelectorAll('#galAdminRow .btn')].find(b=>/DELETE SELECTED/.test(b.textContent)).click()`);
    ok(await until(`/Deleted 2 items/.test(document.getElementById('galAdminMsg').textContent)`, 8000), 'Deleted 2 items');
    ok(two.every((f) => !fs.existsSync(path.join(S.g, f))) && (await list(S.base)).total === n0 - 3, '★ both gone from the server');
    // leave admin mode
    await ev(`document.getElementById('galAdminKey').click()`);
    ok(await until(`document.getElementById('galAdminKey').textContent === 'ADMIN' && document.getElementById('galAdmin').hidden`, 3000), 'MANAGING pressed: admin mode left, the bar gone');
    ok(await ev(`sessionStorage.getItem('vsAdminTicket') === null`), 'the ticket the gallery took is dropped');
    ok((await ev('window.__ws')) === 0 && (await listeners(S.base)) === 0, '★ no WebSocket was ever opened; the listener count stayed 0');
    // ── the landing's own ADMIN route: SIGN IN ONLY (a one-radio server) → GALLERY CLEAN-UP, opened managing ──
    await send('Page.navigate', { url: `${S.base}/` });
    ok(await until(`!document.getElementById('btnAdmin').hidden`, 15000), 'the landing offers ADMIN');
    await ev(`document.getElementById('btnAdmin').click()`);
    ok(await ev(`!document.getElementById('gateAdminOnlyRow').hidden`), 'ADMIN shows SIGN IN ONLY beside the password box');
    await ev(`document.getElementById('gateAdminPw').value=${JSON.stringify(ADMIN)};document.getElementById('btnAdminSignIn').click()`);
    ok(await until(`!document.getElementById('splashAdminBanner').hidden && !document.getElementById('splashAdminGalRow').hidden`, 10000), '★ ADMIN MODE with GALLERY CLEAN-UP, radio not started');
    ok(await ev(`document.getElementById('btnSplashSetup').hidden`), 'no SETUP key on a one-radio server (no dead key)');
    await shot('gallery-delete-landing-admin.png');
    await ev(`document.getElementById('btnSplashGallery').click()`);
    ok(await until(`document.getElementById('galleryPanel').classList.contains('open') && document.getElementById('galAdminKey').textContent === 'MANAGING' && !document.getElementById('galAdmin').hidden`, 10000),
       '★ GALLERY CLEAN-UP opens the gallery already MANAGING');
    ok((await ev('window.__ws')) === 0 && (await listeners(S.base)) === 0, 'still no WebSocket, listeners 0');
  } finally { try { wsC.close(); } catch {} edge.kill(); }
}

console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
