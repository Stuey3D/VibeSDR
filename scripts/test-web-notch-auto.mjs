// test-web-notch-auto.mjs — ★ 12-13 the SDRplay notches' AUTO key (Stuart, on his Lenovo RSP1A: "there needs to be an auto
// button next to the notches so that after manually using them they can be put back to auto"). Pinned:
//   • the FILTERS row starts with AUTO, before RF NOTCH, on an RSP with notches; lit from rspstat autoNotch;
//   • the signed-in admin's AUTO sends rsp_control autonotch, the REAL server takes it (log) and SAVES it in the radio's
//     entry of config.json — and the admin's manual flip, which switches AUTO off, is saved too (it was not: the Lenovo
//     logged "automatic switched off" at 13:51 while config.json still said autoNotch:true);
//   • the tag beside FILTERS never says "· OPERATOR" to the signed-in admin (Stuart saw it as admin);
//   • a listener sees AUTO greyed (owner only) in its true state, and the server refuses their autonotch.
// ★ No RSP is needed: the real server runs on the fake rtl_tcp and a shim in the page dresses hwinfo as an RSP1A (and adds
//   `autoNotch` to ownerOnly, as an RSP server's hwinfo does) and feeds rspstat — autoNotch following what was sent, as the
//   server's next rspstat would. The dial-following rule itself (vsAutoNotchFor) is unchanged and needs real hardware.
// ★ Playwright's Chromium shell, never headless Edge. SILENT (--mute-audio).
//   VIBESERVER_BIN=…/vibeserver node scripts/test-web-notch-auto.mjs [shot-dir]   (exit 3 = not run)
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
const PW_SHELL = path.join(os.homedir(), 'Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const BROWSER = process.env.CHROME || PW_SHELL;
const OUT = process.argv[2] || process.env.VIBE_SHOT_DIR || fs.mkdtempSync(path.join(os.tmpdir(), 'vs-notchauto-out-'));
if (!BIN || !fs.existsSync(BIN)) { console.log('   (not run — set VIBESERVER_BIN)'); process.exit(3); }
if (!fs.existsSync(BROWSER)) { console.log('   (not run — no Chromium shell at ' + BROWSER + ')'); process.exit(3); }
fs.mkdirSync(OUT, { recursive: true });
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

const ADMIN = 'notchauto-admin';
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-notchauto-'));
for (const d of ['data', 'run', 'br']) fs.mkdirSync(path.join(dir, d));
const CFG = path.join(dir, 'config.json');
fs.writeFileSync(CFG, JSON.stringify({ configured: true, name: 'Notch AUTO', adminPass: ADMIN,
  radios: [{ serial: 'notchauto', label: 'Test radio', enabled: true, configured: true, users: 3, autoNotch: false }] }));
const LOG = path.join(dir, 'server.log');
const logHas = async (re, ms = 4000) => { for (let i = 0; i < ms / 100; i++) { if (re.test(fs.readFileSync(LOG, 'utf8'))) return true; await sleep(100); } return false; };
const savedAuto = () => { try { return JSON.parse(fs.readFileSync(CFG, 'utf8')).radios?.[0]?.autoNotch; } catch { return undefined; } };
const savedIs = async (want, ms = 4000) => { for (let i = 0; i < ms / 100; i++) { if (savedAuto() === want) return true; await sleep(100); } return false; };

const rtlPort = await freePort(), port = await freePort(), dbg = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2048000'], { stdio: 'ignore' });
await sleep(400);
const env = { ...process.env, VIBESERVER_CONFIG: CFG, VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2048000', '--freq', '3700000', '--mode', 'lsb', '--users', '3'],
                  { env, stdio: ['ignore', fs.openSync(LOG, 'w'), fs.openSync(LOG, 'a')] });
const br = spawn(BROWSER, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run',
  '--no-default-browser-check', '--autoplay-policy=no-user-gesture-required', `--user-data-dir=${path.join(dir, 'br')}`, '--window-size=520,1200', 'about:blank'], { stdio: 'ignore' });

const SHIM = `(() => {
  const V = window.__na = { auto: 0, rf: 1, dab: 1, sent: [], socks: [] };
  const radio = () => ({ driver: 'sdrplay', model: 'RSP1A', lnaStates: 10, ifGrMin: 20, ifGrMax: 59, agcSetPoint: true,
    ranges: [[1000, 2000000000]], rfNotch: true, dabNotch: true, biasT: true, biasTOn: false, antennas: [], antennaLocked: false,
    hdr: false, amNotch: false, extRef: false, vagcMode: 0, vagcAuto: true });
  const N = window.WebSocket;
  const dress = (ev) => {
    if (typeof ev.data !== 'string' || ev.data[0] !== '{') return ev;
    let m; try { m = JSON.parse(ev.data); } catch { return ev; }
    if (m.type !== 'hwinfo') return ev;
    m.radio = radio(); m.gains = []; m.agcLocked = false; m.gainLocked = false;
    if (Array.isArray(m.ownerOnly) && !m.ownerOnly.includes('autoNotch')) m.ownerOnly.push('autoNotch', 'vagcMode');
    return new MessageEvent('message', { data: JSON.stringify(m) });
  };
  class W extends N {
    constructor(u, p) { super(u, p); this.__spec = String(u).includes('spectrum'); if (this.__spec) V.socks.push(this); }
    set onmessage(fn) { this.__h = fn; super.onmessage = fn ? (ev) => fn.call(this, this.__spec ? dress(ev) : ev) : null; }
    get onmessage() { return this.__h; }
    addEventListener(t, fn, o) {
      if (t === 'message' && this.__spec) return super.addEventListener(t, (ev) => fn.call(this, dress(ev)), o);
      return super.addEventListener(t, fn, o);
    }
    send(d) {
      if (typeof d === 'string' && d.includes('rsp_control')) {
        try { const m = JSON.parse(d); V.sent.push(m);
          if (window.__admin) {   // as the real server would answer the owner
            if ('autonotch' in m) V.auto = m.autonotch ? 1 : 0;
            if ('rfnotch' in m) { V.auto = 0; V.rf = m.rfnotch; }
          }
        } catch {}
      }
      return super.send(d);
    }
  }
  window.WebSocket = W;
  setInterval(() => {
    const st = { type: 'rspstat', sysGain: 18.9, lna: 4, ifgr: 31, overload: 0, settling: 0, rfNotch: V.rf, dabNotch: V.dab, autoNotch: V.auto,
      userNotch: 1, rfAgc: 1, agcSet: -30, adcPeak: -21.4, adcClip: 0, lnaN: 7, agcReinit: 0, agcInit: 0, gainStuck: 0,
      vagc: 1, vst: 2, vrs: 0, vtgt: -20, vwpm: 12, vmiss: 0, vblind: 0, vrail: 0 };
    for (const s of V.socks) if (s.readyState === 1 && s.__h) s.__h.call(s, new MessageEvent('message', { data: JSON.stringify(st) }));
  }, 200);
})();`;

let code = 0;
const deadline = setTimeout(() => { console.log('   deadline'); try { br.kill(); srv.kill('SIGTERM'); rtl.kill('SIGTERM'); } catch {} process.exit(1); }, 150000);
const browser = async () => {
  const ver = await (await fetch(`http://127.0.0.1:${dbg}/json/version`)).json();
  const bw = new WebSocket(ver.webSocketDebuggerUrl);
  await new Promise((r) => { bw.onopen = r; });
  let bid = 0; const bp = new Map();
  bw.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && bp.has(m.id)) { bp.get(m.id)(m); bp.delete(m.id); } };
  return (method, params = {}) => new Promise((res) => { const i = ++bid; bp.set(i, res); bw.send(JSON.stringify({ id: i, method, params })); });
};
const drive = async (wsUrl) => {
  const c = new WebSocket(wsUrl);
  let id = 0; const pend = new Map();
  c.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { c.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); c.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
  const until = async (x, ms = 5000) => { for (let i = 0; i < ms / 100; i++) { if (await ev(x)) return true; await sleep(100); } return false; };
  const click = (sel) => ev(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return false; e.click(); return true; })()`);
  await send('Page.enable'); await send('Runtime.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 520, height: 1200, deviceScaleFactor: 1, mobile: false });
  await send('Page.addScriptToEvaluateOnNewDocument', { source: SHIM });
  await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
  await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
  if (await until(`!!document.querySelector('#audioGate button')`, 8000)) {
    const r = JSON.parse(await ev(`JSON.stringify(document.querySelector('#audioGate button').getBoundingClientRect())`));
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  }
  await sleep(1500);
  await until(`!document.getElementById('rspCtls')?.hidden`, 15000);
  await click('#mMenu');
  await sleep(600);
  const shot = async (name) => {
    if (!(await ev(`(() => { const r = document.getElementById('rowRspNotch').getBoundingClientRect(); return r.width > 0 && r.height > 0; })()`))) { await click('#mMenu'); await sleep(600); }
    await ev(`document.getElementById('rowRspNotch').scrollIntoView({ block: 'center' })`);
    await sleep(300);
    const q = JSON.parse(await ev(`JSON.stringify((() => { const b = document.getElementById('rowRspNotch').getBoundingClientRect();
      const m = document.getElementById('menu').getBoundingClientRect(); return { x: m.x, y: Math.max(0, b.y - 60), w: m.width, h: b.height + 120 }; })())`));
    const sh = await send('Page.captureScreenshot', { format: 'png', clip: { x: q.x, y: q.y, width: q.w, height: q.h, scale: 1 } });
    const file = path.join(OUT, `notch-auto-${name}.png`);
    fs.writeFileSync(file, Buffer.from(sh.result.data, 'base64'));
    console.log(`   wrote ${file}`);
  };
  return { ev, until, click, shot };
};
const keyState = `(() => { const b = document.getElementById('rspNotchAuto'); return b ? (b.hidden ? 'hidden' : (b.classList.contains('on') ? 'on' : 'off') + (b.disabled ? ',disabled' : '')) : 'none'; })()`;

try {
  await sleep(2500);
  const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
  const A = await drive(list.find((t) => t.type === 'page').webSocketDebuggerUrl);

  console.log('── the owner, signed in, AUTO off ──');
  await A.until(`!document.getElementById('adminPwRow').hidden`);
  await A.ev(`(() => { document.getElementById('adminPwInput').value = ${JSON.stringify(ADMIN)}; return true; })()`);
  await A.click('#adminPwGo');
  ok(await A.until(`!document.getElementById('adminServerRow').hidden`, 6000), 'signed in through the page');
  await A.ev(`window.__admin = true`);
  ok(await A.until(`${keyState} === 'off'`, 4000), `AUTO key drawn, not lit, live (${await A.ev(keyState)})`);
  ok(await A.ev(`(() => { const s = [...document.querySelectorAll('#rowRspNotch .seg .btn')].filter(b => !b.hidden).map(b => b.id); return s[0] === 'rspNotchAuto' && s[1] === 'rspRfNotch'; })()`),
     'AUTO comes first, before RF NOTCH');
  ok(await A.ev(`document.getElementById('notchOwner').hidden`), '★ no "· OPERATOR" beside FILTERS for the signed-in admin');
  ok(/hand them back/.test(await A.ev(`document.getElementById('rspNotchAuto').title`)), 'its title says how to hand them back');

  console.log('── AUTO on: sent, taken by the real server, saved ──');
  await A.click('#rspNotchAuto');
  ok(await A.until(`window.__na.sent.some(m => m.autonotch === 1)`, 2000), 'rsp_control autonotch 1 sent');
  ok(await logHas(/notches: automatic switched ON by the signed-in admin/), 'the server switched AUTO on (log)');
  ok(await savedIs(true), `saved: config.json radios[0].autoNotch = ${savedAuto()}`);
  ok(await A.until(`${keyState} === 'on'`, 3000), 'AUTO lit');
  ok(await A.ev(`document.getElementById('notchOwner').hidden`), 'no tag either (the key says AUTO)');

  console.log('── the admin flips RF NOTCH by hand: AUTO off, and THAT is saved too ──');
  await A.click('#rspRfNotch');
  ok(await A.until(`window.__na.sent.some(m => 'rfnotch' in m)`, 2000), 'rsp_control rfnotch sent (the admin\'s flip goes)');
  ok(await logHas(/notches: automatic switched off by the signed-in admin \(a manual flip\)/), 'the server switched AUTO off (log)');
  ok(await savedIs(false), `★ saved: config.json radios[0].autoNotch = ${savedAuto()} (was never folded before)`);
  ok(await A.until(`${keyState} === 'off'`, 3000), 'AUTO no longer lit');

  console.log('── and back to AUTO ──');
  await A.click('#rspNotchAuto');
  ok(await savedIs(true), `AUTO again, saved (${savedAuto()})`);
  ok(await A.until(`${keyState} === 'on'`, 3000), 'AUTO lit again');

  console.log('── a listener: AUTO greyed in its true state; the server refuses theirs ──');
  const bsend = await browser();
  const ctx = (await bsend('Target.createBrowserContext')).result.browserContextId;
  const tid = (await bsend('Target.createTarget', { url: 'about:blank', browserContextId: ctx })).result.targetId;
  const B = await drive(`ws://127.0.0.1:${dbg}/devtools/page/${tid}`);
  await B.ev(`window.__na.auto = 1`);
  ok(await B.until(`${keyState} === 'on,disabled'`, 6000), `AUTO shown lit and disabled (${await B.ev(keyState)})`);
  ok(await B.ev(`document.getElementById('rspNotchAuto').classList.contains('ownerLocked')`), '…with the owner-only treatment');
  const before = fs.readFileSync(LOG, 'utf8').split('automatic switched').length;
  await B.ev(`(() => { const s = window.__na.socks.find(x => x.readyState === 1); s && s.send(JSON.stringify({ type: 'rsp_control', autonotch: 0 })); return !!s; })()`);
  await sleep(1500);
  ok(fs.readFileSync(LOG, 'utf8').split('automatic switched').length === before, 'a listener\'s autonotch 0 changed nothing (no log line)');
  ok(savedAuto() === true, `…and nothing saved (${savedAuto()})`);
} catch (e) { console.log(`   driver: ${e && e.stack || e}`); code = 1; }
finally {
  clearTimeout(deadline);
  br.kill(); srv.kill('SIGTERM'); rtl.kill('SIGTERM');
  await sleep(600);
  fs.rmSync(dir, { recursive: true, force: true });
}
console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(code || fail ? 1 : 0);
