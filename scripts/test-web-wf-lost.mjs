// test-web-wf-lost.mjs — THE BROWSER TAKES THE GPU AWAY from the web waterfall (12-20, Mac Ha: a tab left skimming 24 h+ showed
// a solid red block over the passband and no waterfall, "refreshing returns everything to normal"). The real drawing path
// (scripts/web-wf-fan-driver.ts) in Playwright's headless Chromium, the loss made with WEBGL_lose_context:
//   • the history is back, the same picture, at the next draw; new rows go on arriving; a second loss too;
//   • while the browser will not give a context, the passband's tint and the stamps are never painted over themselves;
//   • a small-memory browser (no copy kept) starts a fresh history instead.
//   node scripts/test-web-wf-lost.mjs            (WF_ROOT=<another tree> runs that tree's waterfall)
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import net from 'node:net';
import { spawn, spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { build } from 'esbuild';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!fs.existsSync(EDGE)) { console.log('   not run — Edge needed'); process.exit(3); }
const PNG = process.env.WFSTAMP_PNG || '';
if (PNG) fs.mkdirSync(PNG, { recursive: true });
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-wflost-'));
await build({ entryPoints: [path.join(process.env.WF_ROOT || root, 'scripts/web-wf-fan-driver.ts')], bundle: true, format: 'iife', target: ['chrome110'],
              outfile: path.join(dir, 'drv.js'), logLevel: 'error' });
fs.writeFileSync(path.join(dir, 'index.html'), '<!doctype html><html><body style="margin:0;background:#000"><canvas id="wf" style="display:block"></canvas><script src="drv.js"></script></body></html>');

const dbg = await freePort();
fs.mkdirSync(path.join(dir, 'edge'));
// ★ WFFAN_GPU=1: the Mac's own GPU (for the CPU figures — SwiftShader draws WebGL on the CPU and swamps them)
const GL_FLAGS = process.env.WFFAN_GPU ? ['--use-angle=metal', '--enable-gpu'] : ['--use-angle=swiftshader', '--enable-unsafe-swiftshader'];
const edge = spawn('nice', ['-n', '10', EDGE, '--headless=new', '--mute-audio', '--disable-audio-output', ...GL_FLAGS,
  `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check', '--allow-file-access-from-files',
  `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1400,1000', 'about:blank'], { stdio: 'ignore' });
const deadline = setTimeout(() => { console.log('   FAIL deadline (600 s)'); try { edge.kill(); } catch {} process.exit(1); }, 600000);

try {
  await sleep(2500);
  const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
  const wsC = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true });
    if (r.result?.exceptionDetails) throw new Error(JSON.stringify(r.result.exceptionDetails).slice(0, 600)); return r.result?.result?.value; };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Page.enable');

  // ★ ≤ 12 of 255: Chromium draws the overlays' text and edges on the CPU or the GPU as it likes; a lost row differs by 100s
  const D = (x) => ev(`__wfDrv.${x}`);
  const start = async () => {
    await send('Emulation.setDeviceMetricsOverride', { width: 1400, height: 1000, deviceScaleFactor: 1, mobile: false });
    await send('Page.navigate', { url: 'file://' + path.join(dir, 'index.html') });
    for (let i = 0; i < 50 && !(await ev('typeof __wfDrv !== "undefined"')); i++) await sleep(100);
    ok(await ev(`__wfDrv.setup('webgl', 1000, 600, 'default', true)`), 'drawing with WebGL, stamps on');
    await D('run(4000)'); await D('ask(7150000, 48000)'); await D('run(6000)');
    await ev(`(() => { const w = __wfDrv.wf; delete w._drawVfo;   // (the driver leaves the needle out)
       w.vfoHz = 7150000; w.filterLow = -8000; w.filterHigh = 8000; w.vfoColor = '#ff3030';
      window.px = () => { w.draw(); const c = document.getElementById('wf'), top = c.height - w.wf.height; return c.getContext('2d').getImageData(0, top, c.width, w.wf.height).data; };
      window.lose = () => w.glCanvas.getContext('webgl').getExtension('WEBGL_lose_context').loseContext();
      window.mean = (d) => { let n = 0; for (let i = 0; i < d.length; i += 4) n += d[i] + d[i + 1] + d[i + 2]; return n / (d.length / 4); };
      window.diff = (a, b) => { let n = 0; for (let i = 0; i < a.length; i++) n = Math.max(n, Math.abs(a[i] - b[i])); return n; };
      for (let i = 0; i < 12; i++) px();   // ★ Chromium moves a canvas it reads often to the CPU, whose text edges differ: past that first
      return true; })()`);
  };
  const shot = async (name) => { if (!PNG) return; const u = await ev('document.getElementById("wf").toDataURL()'); fs.writeFileSync(path.join(PNG, name + '.png'), Buffer.from(u.split(',')[1], 'base64')); };

  await start();
  await ev('window.was = px(), true'); await shot('1-before');
  ok(await ev('mean(was)') > 20, 'a waterfall is drawn');
  await ev('lose(), true'); await sleep(300);
  await ev('(() => { for (let i = 0; i < 200; i++) px(); })()'); await shot('2-lost-200-frames');
  ok(await ev('diff(was, px())') <= 12, `the GPU taken away: the same picture is back, history and all (largest difference ${await ev('diff(was, px())')} of 255)`);
  await D('run(1000)');
  ok(await ev('diff(was, px())') > 20, 'new rows go on arriving');
  await ev('window.was = px(), lose(), true'); await sleep(300);
  ok(await ev('diff(was, px())') <= 12, 'and a second time');

  console.log('   ── the browser gives no context back ──');
  await start();
  await ev(`(() => { window.real = HTMLCanvasElement.prototype.getContext; HTMLCanvasElement.prototype.getContext = function (t, ...a) { return /webgl/.test(t) && !this.__keep ? null : real.call(this, t, ...a); };
    __wfDrv.wf.glCanvas.__keep = true; window.was = px(); lose(); return true; })()`); await sleep(300);
  await ev('window.one = px(), true'); await ev('(() => { for (let i = 0; i < 300; i++) px(); })()'); await shot('3-none-300-frames');
  ok(await ev('diff(one, px())') <= 2, `301 frames look as one does: nothing is painted over itself (largest difference ${await ev('diff(one, px())')})`);
  await ev('HTMLCanvasElement.prototype.getContext = real, true'); await sleep(2300);
  ok(await ev('diff(was, px())') <= 12, 'given one again: the history is back');

  console.log('   ── no copy kept (a small-memory browser) ──');
  await start();
  await ev('__wfDrv.wf.gl.copy = null, __wfDrv.wf.gl.keepCopy = false, window.was = px(), lose(), true'); await sleep(300);
  await ev('px(), true'); await D('run(3000)'); await shot('4-no-copy');
  ok(await ev('!__wfDrv.wf.gl.lost && mean(px())') > 5, 'a fresh history fills from the top');
} catch (e) { console.log('   FAIL', e?.message || e); fail++; }
clearTimeout(deadline);
try { edge.kill(); } catch {}
await sleep(500);
try { fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 }); } catch {}
console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
