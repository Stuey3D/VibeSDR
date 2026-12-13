// test-setup-mode-groups.mjs — ★★★ b101 (Stuart 12-01) THE MODES LIST GROUPED BY BAND, DSC PER BAND, AND BACKGROUND
// DECODING THAT FOLLOWS AN UNSAVED LOCK. The REAL setup page (headless, MUTED Edge) against a real vibeserver on a fake rtl_tcp:
//   1. THE SERVER, per band (no browser): an old config's plain "dsc" still blocks BOTH bands (hwinfo `blocked`, `dsc`
//      false, both attaches refused); "dsc-vhf" alone refuses channel 70 and lets the MF/HF decoder attach; nothing
//      blocked lets both attach.
//   2. THE PAGE: the list drawn as Basic · VLF–HF · VHF · UHF · Satellites, each group alphabetical with its own ALL ON /
//      ALL OFF (buttons — keyboard reachable); "DSC – HF" in VLF–HF, "DSC – VHF" in VHF; the old "dsc" shows both
//      unticked; ticking DSC – HF back writes "dsc-vhf" alone; both off writes "dsc"; saved → the radio enforces it.
//   3. BACKGROUND DECODING follows the lock AS EDITED: the radio saved UNLOCKED; on the page (nothing saved) Locked is
//      pressed and the centre typed as 156525 kHz — "+ DSC watch" then adds channel 70 only (no HF frequencies outside
//      the window), and a NAVTEX VFO left on 518 kHz is FLAGGED outside the locked range, not deleted.
// Screenshots of the new sections go to $SHOTS (default: the test's own temp dir).
// ★ SILENT: no audio is played (--mute-audio, fake radio, the decoder sockets carry no audio). Exit 3 = not run.
//   usage: VIBESERVER_BIN=… [SHOTS=dir] node scripts/test-setup-mode-groups.mjs
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN to a vibeserver built from this tree)'); process.exit(3); }
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!fs.existsSync(EDGE)) { console.log('   (not run — no Microsoft Edge)'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const until = async (f, ms = 8000) => { for (let t = 0; t < ms; t += 100) { if (await f()) return true; await sleep(100); } return !!(await f()); };
const up = async (port) => { for (let i = 0; i < 150; i++) { if (await new Promise((r) => { const c = net.connect(port, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); })) return true; await sleep(100); } return false; };

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-modegroups-'));
const SHOTS = process.env.SHOTS || dir;
fs.mkdirSync(SHOTS, { recursive: true });
process.on('exit', () => { try { fs.rmSync(path.join(dir, 'edge'), { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} });
const kids = [];
const stopAll = () => { for (const p of kids) { try { p && p.kill('SIGKILL'); } catch {} } };
process.on('exit', stopAll);
for (const sig of ['SIGINT', 'SIGTERM']) process.on(sig, () => { stopAll(); process.exit(1); });
let peakChild = 0;
const abort = (why) => { console.log(`   FAIL aborted — ${why}`); stopAll(); process.exit(1); };
const guard = setInterval(() => {
  if (process.memoryUsage().rss > (1 << 30)) abort('the test itself passed 1 GB');
  const pids = kids.filter((p) => p && p.pid && p.exitCode === null).map((p) => p.pid).join(',');
  if (!pids) return;
  const ps = spawn('ps', ['-o', 'rss=', '-p', pids]); let out = '';
  ps.stdout.on('data', (d) => { out += d; });
  ps.on('close', () => { const kb = Math.max(0, ...out.split(/\s+/).filter(Boolean).map(Number)); peakChild = Math.max(peakChild, kb * 1024);
                         if (kb > 2 * 1048576) abort(`a child process reached ${(kb / 1024).toFixed(0)} MB`); });
}, 1000);
const deadline = setTimeout(() => abort('the 420 s deadline passed'), 420000);

/** A WebSocket client on a raw socket (Node has no ws module here): text frames collected, pings answered. */
function ws(port, pathq) {
  const key = crypto.randomBytes(16).toString('base64');
  const s = net.connect(port, '127.0.0.1');
  const st = { txt: [] };
  let hs = false, buf = Buffer.alloc(0);
  s.on('connect', () => s.write(`GET ${pathq} HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
  s.on('error', () => {});
  s.on('data', (d) => {
    buf = Buffer.concat([buf, d]);
    if (!hs) { const j = buf.indexOf('\r\n\r\n'); if (j < 0) return; hs = true; buf = buf.subarray(j + 4); }
    for (;;) {
      if (buf.length < 2) break;
      const op = buf[0] & 0x0f; let len = buf[1] & 0x7f, off = 2;
      if (len === 126) { if (buf.length < 4) break; len = buf.readUInt16BE(2); off = 4; }
      else if (len === 127) { if (buf.length < 10) break; len = Number(buf.readBigUInt64BE(2)); off = 10; }
      if (buf.length < off + len) break;
      const p = buf.subarray(off, off + len); buf = buf.subarray(off + len);
      if (op === 0x9) { const q = Buffer.alloc(6 + p.length); q[0] = 0x8a; q[1] = 0x80 | p.length; q.writeUInt32BE(0, 2); p.copy(q, 6); s.write(q); continue; }
      if (op === 0x1) st.txt.push(p.toString());
    }
  });
  st.send = (o) => {
    const b = Buffer.from(JSON.stringify(o));
    const h = Buffer.alloc(b.length < 126 ? 6 : 8);
    h[0] = 0x81;
    if (b.length < 126) { h[1] = 0x80 | b.length; h.writeUInt32BE(0, 2); } else { h[1] = 0x80 | 126; h.writeUInt16BE(b.length, 2); h.writeUInt32BE(0, 4); }
    s.write(Buffer.concat([h, b]));
  };
  st.close = () => { try { s.write(Buffer.from([0x88, 0x80, 0, 0, 0, 0])); } catch {} s.end(); };
  return st;
}

/** hwinfo's `blocked` (the ENFORCED list every client reads), from a spectrum socket's hwinfo frame. */
const hwBlocked = (st) => { for (const t of st.txt) { if (!t.includes('"type":"hwinfo"')) continue; try { const j = JSON.parse(t); if (Array.isArray(j.blocked)) return j.blocked; } catch {} } return null; };
async function hwBlockedAt(port, sid) {
  const sp = ws(port, `/ws/user-spectrum?user_session_id=${sid}&bins=256`);
  let b = null; await until(() => !!(b = hwBlocked(sp)), 8000); sp.close(); return b || [];
}
// ── 1. THE SERVER, PER BAND ──────────────────────────────────────────────────────────────────────────────────────────
/** A one-process server on a fake rtl_tcp: `extra` radio fields, `args` its command line, `env` more environment. */
async function startServer({ blocked = '', tag, freq = 4206800, mode = 'usb', extra = {}, env: envX = {} }) {
  const d = fs.mkdtempSync(path.join(dir, `srv-${tag}-`));
  for (const x of ['data', 'run']) fs.mkdirSync(path.join(d, x));
  fs.writeFileSync(path.join(d, 'config.json'), JSON.stringify({
    configured: true, name: 'Per band', adminPass: 'groups-admin', locator: 'IO92nh',
    radios: [{ serial: 'per-band', label: 'Test radio', enabled: true, configured: true, rate: 2048000, blockedModes: blocked, ...extra }],
  }));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' });
  kids.push(rtl);
  await sleep(300);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(d, 'config.json'), VIBESERVER_DATA_DIR: path.join(d, 'data'),
                VIBESERVER_RUNTIME_DIR: path.join(d, 'run'), HOME: d, ...envX };
  const logPath = path.join(d, 'server.log');
  const fd = fs.openSync(logPath, 'w');
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2048000', '--freq', String(freq), '--mode', mode, '--users', '1'],
                    { env, stdio: ['ignore', fd, fd] });
  kids.push(srv);
  let st = null;
  await until(async () => { try { st = await (await fetch(`http://127.0.0.1:${port}/vibeserver.json`, { signal: AbortSignal.timeout(2000) })).json(); return true; } catch { return false; } }, 20000);
  const log = () => fs.readFileSync(logPath, 'utf8');
  const stop = async () => { srv.kill('SIGTERM'); rtl.kill('SIGTERM'); await sleep(500); };
  return { port, st, log, stop };
}
/** A listener: spectrum (hwinfo, tune) and decoder sockets on session `sid`. */
async function listen(port, sid) {
  const spec = ws(port, `/ws/user-spectrum?user_session_id=${sid}&bins=256`);
  await sleep(400);
  const dx = ws(port, `/ws/dxcluster?user_session_id=${sid}`);
  await sleep(500);
  await until(() => !!hwBlocked(spec), 6000);
  return { spec, dx, close: () => { spec.close(); dx.close(); } };
}
/** Attach `msg` on `L.dx`; "attached" / "refused" from the log (the attach's own line, or a refusal). Detaches after unless `keep`. */
async function tryAttach(S, L, msg, keep = false) {
  const before = S.log().length;
  L.dx.send({ type: 'audio_extension_attach', ...msg });
  let res = '';
  await until(() => {
    const t = S.log().slice(before);
    if (/decoder attached: /.test(t)) { res = 'attached'; return true; }
    if (new RegExp(`decoder ${msg.extension_name} refused`).test(t)) { res = 'refused'; return true; }
    return false;
  }, 6000);
  if (!keep) { L.dx.send({ type: 'audio_extension_detach' }); await sleep(400); }
  return res;
}
async function oneServer(blocked, tag) {
  const S = await startServer({ blocked, tag });
  const L = await listen(S.port, 'grp' + tag.replace(/[^a-z0-9]/g, '').slice(0, 8) + '01');
  const r = { st: S.st, blocked: hwBlocked(L.spec) || [],
              hf: await tryAttach(S, L, { extension_name: 'dsc', band: 'hf', center_frequency: 1700 }),
              vhf: await tryAttach(S, L, { extension_name: 'dsc', band: 'vhf' }),
              refusals: L.dx.txt.filter((t) => t.includes('decoder_refused')) };
  L.close(); await S.stop();
  return r;
}

console.log('── 1. the server enforces DSC per band ──');
try {
  const old = await oneServer('dsc', 'old');
  const b = old.blocked;
  ok(['dsc', 'dsc-hf', 'dsc-vhf'].every((x) => b.includes(x)), `an OLD config's plain "dsc": hwinfo blocked = ${JSON.stringify(b)} (both bands off)`);
  ok(old.st && old.st.dsc === false, `…DSC not offered (dsc ${JSON.stringify(old.st && old.st.dsc)})`);
  ok(old.hf === 'refused' && old.vhf === 'refused', `…an MF/HF attach is ${old.hf}, a channel 70 attach ${old.vhf} — exactly as before b101`);

  const vhfOff = await oneServer('dsc-vhf,seen@96', 'vhfoff');
  const b2 = vhfOff.blocked;
  ok(b2.includes('dsc-vhf') && !b2.includes('dsc-hf') && !b2.includes('dsc'), `"DSC – VHF" off: blocked = ${JSON.stringify(b2)}`);
  ok(vhfOff.st && vhfOff.st.dsc === true, '…DSC still offered (HF is on)');
  ok(vhfOff.hf === 'attached', `…an MF/HF attach is ${vhfOff.hf}`);
  ok(vhfOff.vhf === 'refused', `…a channel 70 attach is ${vhfOff.vhf}`);
  ok(vhfOff.refusals.some((t) => /DSC \(VHF channel 70\)/.test(t) && /"reason":"blocked"/.test(t)), '…with words naming VHF DSC (decoder_refused)');

  const hfOff = await oneServer('dsc-hf,seen@96', 'hfoff');
  ok(hfOff.hf === 'refused' && hfOff.vhf === 'attached', `"DSC – HF" off: MF/HF ${hfOff.hf}, channel 70 ${hfOff.vhf}`);

  const none = await oneServer('', 'none');
  ok(none.hf === 'attached' && none.vhf === 'attached', `nothing blocked: MF/HF ${none.hf}, channel 70 ${none.vhf}`);

  console.log('── APRS per band (judged by the attach) ──');
  for (const [blocked, want300, wantVhf] of [['aprs', 'refused', 'refused'], ['aprs-vhf,seen@96', 'attached', 'refused'], ['aprs-hf,seen@96', 'refused', 'attached']]) {
    const S = await startServer({ blocked, tag: 'aprs' });
    const L = await listen(S.port, 'grpaprs01');
    const hf = await tryAttach(S, L, { extension_name: 'aprs', baud_rate: 300, packet: '300' });
    const vhf = await tryAttach(S, L, { extension_name: 'aprs', baud_rate: 1200, packet: 'auto' });
    ok(hf === want300 && vhf === wantVhf, `blocked "${blocked}": HF 300 ${hf}, VHF/UHF (AUTO) ${vhf}`);
    L.close(); await S.stop();
  }

  console.log('── SELCAL per band (judged by the dial — and re-judged on a retune) ──');
  {
    const S = await startServer({ blocked: 'selcal-vhf,seen@96', tag: 'selcal', freq: 8891000, mode: 'usb' });
    const L = await listen(S.port, 'grpselc01');
    L.spec.send({ type: 'tune', frequency: 8891000, mode: 'usb' });
    await sleep(500);
    ok((await tryAttach(S, L, { extension_name: 'selcal' }, true)) === 'attached', 'SELCAL – VHF off: on 8891 kHz (HF) it attaches');
    const before = S.log().length;
    L.spec.send({ type: 'tune', frequency: 127400000, mode: 'am' });
    ok(await until(() => /decoder selcal stopped after a retune/.test(S.log().slice(before)), 6000), '…a retune to 127.4 MHz (VHF airband) STOPS it');
    ok(await until(() => L.dx.txt.some((t) => /decoder_refused/.test(t) && /"ext":"selcal"/.test(t) && /SELCAL \(VHF airband\)/.test(t)), 3000),
       `…and the listener is told why (decoder_refused: ${L.dx.txt.filter((t) => /decoder_refused/.test(t)).join(' | ').slice(0, 200)})`);
    ok((await tryAttach(S, L, { extension_name: 'selcal' })) === 'refused', '…and on 127.4 MHz a new attach is refused');
    L.spec.send({ type: 'tune', frequency: 8891000, mode: 'usb' });
    await sleep(500);
    ok((await tryAttach(S, L, { extension_name: 'selcal' })) === 'attached', '…back on HF it attaches again');
    L.close(); await S.stop();
  }
  {
    const S = await startServer({ blocked: 'selcal', tag: 'selcalold' });
    const L = await listen(S.port, 'grpselo01');
    ok((await tryAttach(S, L, { extension_name: 'selcal' })) === 'refused', 'an old plain "selcal": refused (both bands, as before)');
    L.close(); await S.stop();
  }

  console.log('── BACKGROUND decoding is the owner\'s: DSC – VHF off for listeners, channel 70 still decoded in the background ──');
  {
    const BG = { on: true, waitMin: 5, profiles: [{ centre: 156525000, from: '00:00', to: '00:00', vfos: [{ hz: 156525000, mode: 'nfm', dec: 'dsc-vhf' }] }] };
    const S = await startServer({ blocked: 'dsc-vhf,seen@96', tag: 'bg', freq: 156525000, mode: 'nfm', extra: { bgDecode: JSON.stringify(BG) },
                                  env: { VIBESERVER_BG_WAIT_SEC: '1' } });
    ok(await until(() => /decoder attached: DSC \(VHF channel 70\)/.test(S.log()), 30000),
       'nobody listening: the background VFO on channel 70 RUNS, though DSC – VHF is off for listeners');
    await S.stop();
  }
} catch (e) { fail++; console.log(`   FAIL threw: ${e && e.stack || e}`); }

// ── 2 + 3. THE PAGE ──────────────────────────────────────────────────────────────────────────────────────────────────
const ADMIN = 'groups-admin-pass', SERIAL = 'groups-rtl';
const pd = path.join(dir, 'page');
for (const x of ['data', 'run']) fs.mkdirSync(path.join(pd, x), { recursive: true });
let P = 0;
for (let i = 0; i < 20 && !P; i++) {
  const p = await freePort();
  if (await new Promise((r) => { const s = net.createServer(); s.once('error', () => r(false)); s.listen(p + 1, '127.0.0.1', () => s.close(() => r(true))); })) P = p;
}
const cfgPath = path.join(pd, 'config.json');
// ★ an OLD config: plain "dsc" (both bands off), saved UNLOCKED ("single") at 100 MHz
fs.writeFileSync(cfgPath, JSON.stringify({
  configured: true, fullMode: true, name: 'Mode groups test', adminPass: ADMIN, port: P,
  radios: [{ serial: SERIAL, driver: 'rtlsdr', label: 'RTL', enabled: true, configured: true, users: 1, rate: 2400000,
             freq: 100000000, demodMode: 'wfm', mode: 'single', blockedModes: 'dsc' }],
}));
const taken = new Set([P, P + 1]);
const distinctPort = async () => { for (;;) { const q = await freePort(); if (!taken.has(q)) { taken.add(q); return q; } } };
const rtlPort = await distinctPort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' });
kids.push(rtl);
await sleep(300);
const env = { ...process.env, VIBESERVER_NO_RADIO_SPAWN: '1', VIBESERVER_CONFIG: cfgPath,
              VIBESERVER_DATA_DIR: path.join(pd, 'data'), VIBESERVER_RUNTIME_DIR: path.join(pd, 'run'), HOME: pd };
const doorFd = fs.openSync(path.join(pd, 'door.log'), 'w');
kids.push(spawn(BIN, [], { env, stdio: ['ignore', doorFd, doorFd] }));
let radio = null, radioN = 0;
const startRadio = () => {
  const fd = fs.openSync(path.join(pd, `radio-${++radioN}.log`), 'w');
  radio = spawn(BIN, ['--radio-serial', SERIAL, '--tcp', `127.0.0.1:${rtlPort}`], { env, stdio: ['ignore', fd, fd] });
  kids.push(radio);
};
const stopRadio = async () => { if (!radio) return; radio.kill('SIGTERM'); for (let i = 0; i < 100 && radio.exitCode === null && radio.signalCode === null; i++) await sleep(50); if (radio.exitCode === null && radio.signalCode === null) radio.kill('SIGKILL'); radio = null; };
const savedRadio = () => JSON.parse(fs.readFileSync(cfgPath, 'utf8')).radios.find((x) => x.serial === SERIAL) || {};
const savedCsv = () => String(savedRadio().blockedModes || '').split(',').filter((t) => t && !/^(seen|newmodes)@/.test(t)).sort().join(',');

const CDP = await distinctPort();
kids.push(spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', '--no-first-run', `--remote-debugging-port=${CDP}`,
                       `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' }));
let call, js;
const box = (id) => `document.querySelector('input[data-mode="${id}"]')`;
const click = (id) => js(`(() => { const b = ${box(id)}; if (!b || b.disabled) return false; b.click(); return true; })()`);
// ★ the owner's OFF words (a "+id" is a tick ON — ALL ON records one for a NEW switch, e.g. +sat on a pre-beta96 list)
const own = async () => (await js(`String(radio().blockedModes || "").split(",").filter(t => t && t[0] !== "+" && !/^(seen|newmodes)@/.test(t)).sort().join(",")`)) ?? '';
const shot = async (name, sel) => {
  const r = await js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; e.scrollIntoView({block:"start"});
                        const b = e.getBoundingClientRect(); return { x: b.left + scrollX, y: b.top + scrollY, w: b.width, h: b.height }; })()`);
  if (!r) { ok(false, `screenshot ${name}: ${sel} not found`); return; }
  // ★ the page's floating Save bar is hidden for the picture (it would sit over the list), and put back after
  await js(`(() => { for (const e of document.querySelectorAll("body *")) { const p = getComputedStyle(e).position; if (p === "fixed" || p === "sticky") { e.dataset.shotHid = e.style.visibility || "-"; e.style.visibility = "hidden"; } } return 1; })()`);
  await sleep(200);
  const s = await call('Page.captureScreenshot', { format: 'png', captureBeyondViewport: true,
                                                  clip: { x: Math.max(0, r.x - 8), y: Math.max(0, r.y - 8), width: Math.ceil(r.w + 16), height: Math.min(6000, Math.ceil(r.h + 16)), scale: 1 } });
  const data = s.result && s.result.data;
  if (data) { fs.writeFileSync(path.join(SHOTS, name), Buffer.from(data, 'base64')); console.log(`   (screenshot ${path.join(SHOTS, name)})`); }
  await js(`(() => { for (const e of document.querySelectorAll("[data-shot-hid]")) { e.style.visibility = e.dataset.shotHid === "-" ? "" : e.dataset.shotHid; delete e.dataset.shotHid; } return 1; })()`);
};
async function openSetup() {
  await call('Page.navigate', { url: `http://127.0.0.1:${P}/setup` });
  ok(await until(async () => await js(`(() => { const c = document.getElementById("signinCard"); return !!c && c.offsetParent !== null; })()`), 10000), 'the setup page asks to sign in');
  await js(`document.getElementById("pass").value = ${JSON.stringify(ADMIN)}; document.getElementById("signinBtn").click(); 1`);
  await until(async () => await js(`document.querySelectorAll("#radioTabs button").length > 0`), 10000);
  await js(`(() => { const b = [...document.querySelectorAll("#radioTabs button")].find(x => /RTL/.test(x.textContent)); b && b.click(); return 1; })()`);
  ok(await until(async () => await js(`!!document.querySelector(".modeGrp")`), 15000), 'signed in: the modes list is drawn');
  ok(await until(async () => await js(`!!(HW_CAPS && HW_CAPS.caps)`), 15000), "…and the radio's own caps have arrived");
  await js(`(() => { const b = document.getElementById("secOpenAll"); b && b.click(); return 1; })()`);
  await sleep(300);
}

try {
  ok(await up(P), `the front door is up (${P})`);
  startRadio();
  ok(await up(P + 1), `the radio's own process is up (${P + 1})`);
  let t; for (let i = 0; i < 60 && !t; i++) { try { t = (await (await fetch(`http://127.0.0.1:${CDP}/json`)).json()).find((x) => x.type === 'page'); } catch { await sleep(250); } }
  const cws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r) => { cws.onopen = r; });
  let id = 0; const pend = new Map(); cws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  call = (method, params = {}) => new Promise((r) => { const n = ++id; pend.set(n, r); cws.send(JSON.stringify({ id: n, method, params })); setTimeout(() => { if (pend.delete(n)) r({}); }, 15000); });
  js = async (e) => (await call('Runtime.evaluate', { expression: e, awaitPromise: true, returnByValue: true })).result?.result?.value;
  await call('Runtime.enable');
  await openSetup();

  console.log('── 2. the list, grouped by band ──');
  const groups = await js(`[...document.querySelectorAll("#modeBlockList > .modeGrp")].map(g => g.dataset.mgroup)`) || [];
  ok(JSON.stringify(groups) === JSON.stringify(['basic', 'amateur', 'hf', 'vhf', 'uhf', 'sat']), `the groups, in order: ${groups.join(' · ')}`);
  const titles = await js(`[...document.querySelectorAll("#modeBlockList .modeGrpTitle")].map(e => e.textContent)`) || [];
  ok(titles.join('|') === 'Basic|Amateur digital|VLF–HF|VHF|UHF|Satellites', `their names: ${titles.join(' · ')}`);
  const inGroup = async (g, mid) => js(`!!document.querySelector('.modeGrp[data-mgroup="${g}"] input[data-mode="${mid}"]')`);
  for (const [g, mid] of [['basic', 'am'], ['basic', 'wfm'], ['basic', 'usb'], ['hf', 'dsc-hf'], ['hf', 'navtex'], ['hf', 'wefax'], ['hf', 'drm'], ['hf', 'sitora'], ['hf', 'hfdl'],
                          ['amateur', 'cw'], ['amateur', 'spots'], ['amateur', 'psk'], ['amateur', 'rtty'], ['amateur', 'jtty'], ['amateur', 'mfsk'],
                          ['amateur', 'hell'], ['amateur', 'sstv'], ['amateur', 'ft8'], ['amateur', 'freedv'], ['amateur', 'm17'], ['amateur', 'spotsband'], ['amateur', 'ft8+deep'],
                          ['vhf', 'dsc-vhf'], ['vhf', 'rds'], ['vhf', 'dab'], ['vhf', 'ais'], ['vhf', 'dvsig'],
                          ['uhf', 'adsb'], ['uhf', 'ism'], ['sat', 'lrpt'], ['sat', 'sat'], ['sat', 'orbcomm'], ['sat', 'fctlm']])
    ok(await inGroup(g, mid), `"${mid}" is in ${g}`);
  ok(await js(`[...document.querySelectorAll('input[data-mode="dsc-hf"], input[data-mode="dsc-vhf"]')].map(b => b.parentElement.textContent.trim()).join("|")`) === 'DSC – HF|DSC – VHF',
     'DSC is listed once per band: "DSC – HF" and "DSC – VHF"');
  ok(await js(`!document.querySelector('input[data-mode="dsc"]')`), '…and never as one switch');
  const sorted = await js(`[...document.querySelectorAll(".modeGrp")].every(g => { const l = [...g.querySelectorAll(":scope > .modeGrpBody > .modeBox .lbl, :scope > .modeGrpBody > .modeGroup > .modeBox .lbl, :scope > .modeGrpBody > div > .modeBox .lbl")].map(e => e.textContent);
                                    return l.every((x, i) => !i || l[i - 1].localeCompare(x, "en", { sensitivity: "base", numeric: true }) <= 0); })`);
  ok(sorted, 'each group is alphabetical');
  ok(await js(`document.querySelectorAll(".modeGrp button[data-mgroup-set]").length === 12 && [...document.querySelectorAll(".modeGrp button[data-mgroup-set]")].every(b => b.tagName === "BUTTON" && b.tabIndex === 0)`),
     'each group has ALL ON and ALL OFF — real buttons, in the tab order (keyboard / TV remote)');
  ok(await js(`${box('rds')}.closest(".modeGrp").dataset.mgroup === "vhf"`), 'Advanced RDS is drawn in VHF (it still needs WFM)');
  { const g = await js(`(() => { const b = ${box('dvsig')}, t = b.parentElement.querySelector(".lbl"); b.scrollIntoView(); const r1 = b.getBoundingClientRect(), r2 = t.getBoundingClientRect();
                                return [Math.round(r1.left), Math.round(r1.right), Math.round(r1.top), Math.round(r1.bottom), Math.round(r2.left), Math.round(r2.top), getComputedStyle(b.parentElement).flexWrap, getComputedStyle(b.parentElement).display]; })()`) || [];
    ok(g[4] > g[1] - 1 && g[5] < g[3], `the long "Digital voice ID" label wraps BESIDE its tick box, not under it (${JSON.stringify(g)})`); }
  for (const [g, mid] of [['hf', 'aprs-hf'], ['vhf', 'aprs-vhf'], ['hf', 'selcal-hf'], ['vhf', 'selcal-vhf']]) ok(await inGroup(g, mid), `"${mid}" is in ${g}`);
  await click('wfm');
  ok(await js(`${box('rds')}.disabled && ${box('rds')}.offsetParent !== null`), '…WFM off greys it, still shown');
  await click('wfm');

  console.log('── DSC per band on the page ──');
  ok(await js(`!${box('dsc-hf')}.checked && !${box('dsc-vhf')}.checked`), 'the old config\'s plain "dsc": both DSC – HF and DSC – VHF show unticked');
  await click('dsc-hf');
  ok((await own()) === 'dsc-vhf', `ticking DSC – HF back leaves "dsc-vhf" alone (${await own()})`);
  await click('dsc-vhf');
  ok((await own()) === '', `ticking DSC – VHF too: nothing blocked (${await own()})`);
  await click('dsc-vhf'); await click('dsc-hf');
  ok((await own()) === 'dsc', `both off again are written as the plain "dsc" every older reader knows (${await own()})`);
  await click('dsc-hf');
  ok((await own()) === 'dsc-vhf', `back to DSC – VHF off only (${await own()})`);

  console.log('── a group\'s ALL OFF / ALL ON ──');
  const before = await own();
  await js(`document.querySelector('.modeGrp[data-mgroup="sat"] button[data-mgroup-set="0"]').click(); 1`);
  const satOff = (await own()).split(',');
  ok(['sat', 'satlabels', 'lrpt', 'fctlm', 'orbcomm'].every((x) => satOff.includes(x)) && !satOff.includes('wfm') && satOff.includes('dsc-vhf'),
     `Satellites ALL OFF: only that group's switches join the list (${satOff.join(',')})`);
  ok(/Satellites: everything off/.test(await js(`document.getElementById("modeAllNote").textContent`) || ''), '…and the note says which group');
  await js(`document.querySelector('.modeGrp[data-mgroup="sat"] button[data-mgroup-set="1"]').click(); 1`);
  ok((await own()) === before, `Satellites ALL ON: back as it was (${await own()})`);
  await js(`document.querySelector('.modeGrp[data-mgroup="basic"] button[data-mgroup-set="0"]').click(); 1`);
  ok(await js(`${box('wfm')}.checked && !${box('am')}.checked && !${box('usb')}.checked`), 'Basic ALL OFF keeps WFM, where new listeners land, and switches the rest off');
  await js(`document.querySelector('.modeGrp[data-mgroup="basic"] button[data-mgroup-set="1"]').click(); 1`);
  ok((await own()) === before, `Basic ALL ON: back as it was (${await own()})`);
  await shot('modes-groups.png', '#modeCard');
  await shot('modes-vhf-group.png', '.modeGrp[data-mgroup="vhf"]');

  console.log('── saved: the radio enforces DSC – VHF off only ──');
  const m0 = fs.statSync(cfgPath).mtimeMs;
  const visible = await js(`(() => { const b = document.getElementById("saveRadioBtn"); return !!b && !b.classList.contains("hide") && !b.disabled; })()`);
  await js(`document.getElementById(${JSON.stringify(visible ? 'saveRadioBtn' : 'saveBtn')}).click(); 1`);
  ok(await until(() => fs.statSync(cfgPath).mtimeMs > m0, 10000), 'saved through the page');
  ok(await until(() => savedCsv() === 'dsc-vhf', 5000), `config.json holds "dsc-vhf" (${savedCsv()})`);
  await stopRadio(); startRadio(); ok(await up(P + 1), 'the radio restarts on the saved list');
  let vj = {};
  await until(async () => { try { vj = await (await fetch(`http://127.0.0.1:${P + 1}/vibeserver.json`)).json(); return true; } catch { return false; } }, 10000);
  const hb = await hwBlockedAt(P + 1, 'grppage01');
  ok(hb.includes('dsc-vhf') && !hb.includes('dsc-hf') && !hb.includes('dsc') && vj.dsc === true,
     `hwinfo blocked ${JSON.stringify(hb)}, vibeserver.json dsc ${vj.dsc}`);

  console.log('── 3. background decoding follows the lock AS EDITED (nothing saved) ──');
  await openSetup();
  ok(savedRadio().mode !== 'locked', 'the radio is saved UNLOCKED');
  // the owner unblocks VHF DSC again (on the page only), turns background decoding on, leaves a NAVTEX VFO on 518 kHz
  await click('dsc-vhf');
  await js(`(() => { const c = document.getElementById("bgOn"); if (!c.checked) { c.checked = true; c.dispatchEvent(new Event("change")); } return 1; })()`);
  await js(`(() => { bgModel.profiles = [{ centre: 0, from: "00:00", to: "00:00", vfos: [{ hz: 518000, mode: "usb", dec: "navtex" }] }]; bgRender(); return 1; })()`);
  ok(await js(`!document.getElementById("bgLockedNote")`), 'unlocked: no locked-range note');
  // Locked, centre 156525 kHz — typed, NOT saved
  await js(`document.getElementById("modeLocked").click(); 1`);
  await js(`(() => { const f = document.getElementById("lockFreq"); f.value = "156525"; f.dispatchEvent(new Event("input")); return 1; })()`);
  ok(await until(async () => await js(`!!document.getElementById("bgLockedNote") && /\\(155\\.\\d{3}.157\\.\\d{3} MHz\\)/.test(document.getElementById("bgLockedNote").textContent)`), 4000),
     `the background editor follows the UNSAVED lock at once ("${(await js(`(document.getElementById("bgLockedNote") || {}).textContent || ""`) || '').slice(0, 60)}…")`);
  ok(savedRadio().mode !== 'locked', '…and nothing was saved');
  ok(await js(`(() => { const o = document.querySelector(".bgOutWin"); return !!o && !o.classList.contains("hide") && /518 kHz is outside this radio.s locked range/.test(o.textContent); })()`),
     'the NAVTEX VFO on 518 kHz is FLAGGED outside the locked range');
  ok(await js(`bgModel.profiles[0].vfos.some(v => v.hz === 518000)`), '…and kept (never silently deleted)');
  await js(`document.querySelector(".bgDscWatch").click(); 1`);
  await sleep(200);
  const vfos = await js(`bgModel.profiles[0].vfos.map(v => v.dec + "@" + v.hz)`) || [];
  ok(vfos.includes('dsc-vhf@156525000') && !vfos.some((v) => /^dsc@/.test(v)),
     `"+ DSC watch" adds channel 70 only — no HF frequency outside the window (${vfos.join(', ')})`);
  ok(/Added DSC on Ch 70/.test(await js(`(document.querySelector(".bgDscMsg") || {}).textContent || ""`) || ''), '…and says so');
  await shot('bg-unsaved-lock.png', '#hwBg');
  // VHF DSC switched off again: the watch adds nothing from VHF
  await js(`(() => { bgModel.profiles[0].vfos = [{ hz: 518000, mode: "usb", dec: "navtex" }]; bgRender(); return 1; })()`);
  await click('dsc-vhf');
  await js(`(() => { const b = document.querySelector(".bgDscWatch"); b && b.click(); return 1; })()`);
  await sleep(200);
  // ★★★ b101 (Stuart 12-01) background decoding is the OWNER'S: the listeners' DSC – VHF switch never limits it
  ok(await js(`bgModel.profiles[0].vfos.some(v => v.dec === "dsc-vhf")`), 'DSC – VHF switched off for LISTENERS: "+ DSC watch" still adds channel 70 for background');
  ok(await js(`[...document.querySelectorAll("#bgProfiles select.bgDec")].some(s => [...s.options].some(o => o.value === "dsc-vhf"))`),
     '…and the background decoder list still offers DSC (VHF channel 70)');
  ok(/These switches are what LISTENERS may use\. Background\s+decoding \(below\) is yours and is not limited by them\./.test(await js(`document.getElementById("modeListenersNote").textContent`) || ''),
     'the line under the modes list says so');
  ok(await js(`(() => { const b = document.querySelector(".bgAdds"); return !!b && b.children.length === 2 && getComputedStyle(b).display === "flex"; })()`),
     'the two add buttons sit on their own row, apart');
  ok(/^\d+ VFOs? \u00b7 up to 1 at once while nobody listens \(this radio\u2019s 1 user slot\)/.test(await js(`(document.querySelector(".bgSlotLine") || {}).textContent || ""`) || ''),
     `the slot line counts the VFOs and says "1 user slot" (${await js(`(document.querySelector(".bgSlotLine") || {}).textContent || ""`)})`);
  await shot('bg-after.png', '#hwBg');
  // back to unlocked: the window is the profile's RF centre again, the editor redraws without a save
  await js(`document.getElementById("modeSingle").click(); 1`);
  ok(await until(async () => await js(`!document.getElementById("bgLockedNote")`), 4000), 'Unlocked pressed: the locked note goes at once (nothing saved)');
} catch (e) {
  fail++; console.log(`   FAIL threw: ${e && e.stack || e}`);
} finally {
  clearInterval(guard); clearTimeout(deadline);
  stopAll();
  await sleep(500);
}
console.log(`\n${fail ? '✗' : '✓'} test-setup-mode-groups: ${pass} passed, ${fail} failed (peak child RSS ${(peakChild / 1048576).toFixed(0)} MB)`);
if (fail) console.log(`   (logs in ${dir})`); else if (SHOTS !== dir) fs.rmSync(dir, { recursive: true, force: true });
process.exit(fail ? 1 : 0);
