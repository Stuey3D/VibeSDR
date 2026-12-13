// test-web-sat-row.mjs — ★★ b101 THE PASS ROW'S LINE 1 (Mac Ha 12-03, Galaxy A30, large text: "ORBCOMM FM108 · ORB…  AOS
// 12:30 (in …" — the AOS cut while the space above the ▶ / SCHEDULE keys sat empty). In the BUILT page (web/dist) in headless
// Edge with --mute-audio, a fake sat_list with ORBCOMM FM108 (two downlinks, both labelled ORBCOMM) on a private radio (so
// SCHEDULE keys) with the receiver's position known (so ▶ keys):
//   · the name is "ORBCOMM FM108", not "ORBCOMM FM108 · ORBCOMM" (the frequency line still says ORBCOMM);
//   · line 1 spans the row and sits ABOVE the keys; the keys sit beside the lines under it, right-aligned;
//   · at 360 px with text ×1.0 / ×1.3 / ×1.6 / ×2.0 (CSS zoom on the window — larger text in a narrower box, as Android's
//     font scale does) the AOS + countdown are never cut: either the whole line fits, or it scrolls (.mq, a ping-pong that
//     reaches the end of the countdown), and with reduced motion it never scrolls and the countdown is still whole (the
//     NAME gives way, or the AOS drops to its own line);
//   · the scroll runs only while the row is on screen (IntersectionObserver), stops when the list is closed;
//   · default / silver / black / transparency off / full, desktop + 360 px: no sideways scroll.
// Needs web/dist (node scripts/build-web.mjs). Screenshots to $SAT_SHOTS (default $TMPDIR).
//     node scripts/test-web-sat-row.mjs
import * as esbuild from 'esbuild';
import http from 'node:http';
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const DIST = process.env.WEB_DIST || path.join(root, 'web/dist');
if (!fs.existsSync(EDGE) || !fs.existsSync(path.join(DIST, 'vibesdr.html'))) { console.log('   not run — Edge and web/dist needed'); process.exit(3); }
const SHOTS = process.env.SAT_SHOTS || os.tmpdir();
fs.mkdirSync(SHOTS, { recursive: true });
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

const bundle = (await esbuild.build({ stdin: { contents: "export { SatPanel } from './web/client/src/satellites.ts'; export { parseSatList } from './src/services/satellites.ts'; export { applyControlLook, readLook } from './web/client/src/controlColours.ts';", resolveDir: root, loader: 'ts' },
  bundle: true, write: false, format: 'iife', globalName: '__Sat', platform: 'browser', target: 'es2020', logLevel: 'silent' })).outputFiles[0].text;

const port = await freePort();
const types = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.webp': 'image/webp', '.png': 'image/png', '.svg': 'image/svg+xml', '.json': 'application/json' };
const srv = http.createServer((q, r) => {
  const u = decodeURIComponent((q.url || '/').split('?')[0]);
  const f = u === '/' ? path.join(DIST, 'vibesdr.html') : path.join(DIST, path.normalize(u).replace(/^(\.\.[/\\])+/, ''));
  if (!f.startsWith(DIST) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': types[path.extname(f)] || 'application/octet-stream' }); fs.createReadStream(f).pipe(r);
}).listen(port, '127.0.0.1');

const NOW = 1764763200;   // a fixed clock; the passes are 7 h 38 min and later away (the longest countdown text)
const orb = (k, name, aos) => ({ id: `O${k}`, name, norad: 41180 + k, note: '', age: 1, ageState: 'fresh', el: -20,
  tx: [{ label: 'ORBCOMM', hz: 137460000, mode: 'nfm', loop: 'none', reach: true, use: 'data' },
       { label: 'ORBCOMM', hz: 137712500, mode: 'nfm', loop: 'none', reach: true, use: 'data' }],
  passes: [{ aos, tca: aos + 300, los: aos + 700, maxEl: 24, aosAz: 40, losAz: 200 }] });
const list = {
  type: 'sat_list', time: 'ok', located: true, now: NOW,
  source: { orbits: 'Orbits: CelesTrak (celestrak.org) GP data', via: 'vibesdr.net', fetched: NOW - 600, synced: NOW - 600, fetching: false, pickPrivate: true },
  sats: [orb(0, 'ORBCOMM FM108', NOW + 7 * 3600 + 38 * 60), orb(1, 'ORBCOMM FM117', NOW + 9 * 3600 + 2 * 60),
    { id: 'M24', name: 'METEOR-M2 4 (LRPT, very long name for the row)', norad: 59051, note: '', age: 1, ageState: 'fresh', el: -20,
      tx: [{ label: 'LRPT', hz: 137900000, mode: 'nfm', loop: 'none', reach: true, use: 'image' }],
      passes: [{ aos: NOW + 10 * 3600, tca: NOW + 10 * 3600 + 400, los: NOW + 10 * 3600 + 800, maxEl: 56, aosAz: 10, losAz: 190 }] }],
};

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-satrow-'));
const dbg = await freePort();
const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
  `--user-data-dir=${dir}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
const deadline = setTimeout(() => { console.log('   FAIL deadline (150 s)'); try { edge.kill('SIGKILL'); } catch {} process.exit(1); }, 150000);
let wsC;
try {
  let tabs = [];
  for (let i = 0; i < 40 && !tabs.some((t) => t.type === 'page'); i++) { await sleep(250); try { tabs = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json(); } catch {} }
  wsC = new WebSocket(tabs.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map(); const errors = [];
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
    if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails?.exception?.description || m.params.exceptionDetails?.text); };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.exception?.description ?? r.result?.exceptionDetails?.text; };
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(SHOTS, `sat-row-${name}.png`); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 50; i++) { if (await ev(x)) return true; await sleep(50); } return false; };
  const desk = () => send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  const phone = () => send('Emulation.setDeviceMetricsOverride', { width: 360, height: 780, deviceScaleFactor: 2, mobile: true });
  const motion = (v) => send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: 'dark' }, { name: 'prefers-reduced-motion', value: v }] });
  await send('Page.enable'); await send('Runtime.enable');
  await desk(); await motion('no-preference');
  await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
  ok(await until(`document.readyState === 'complete' && !!document.getElementById('decImgWrap')`, 15000), 'the built page loads');
  await sleep(800);
  await ev(`(() => { const s = document.getElementById('splash'); if (s) s.style.display = 'none'; return true; })()`);
  await ev(`(() => { ${bundle}; window.__Sat = __Sat; return true; })()`);
  await ev(`(() => {
    window.__fake = ${NOW * 1000};
    window.__p = new __Sat.SatPanel({
      list: () => {}, pick: () => true, doppler: () => {}, drop: () => {}, track: () => {},
      rxPos: () => ({ lat: 51.5, lon: -0.1 }), follow: () => {}, left: () => {}, image: () => {},
      rxName: () => 'Test', serverKey: () => 'test', connected: () => true, now: () => window.__fake,
      skyGet: () => Promise.resolve('{}'), skyRadio: () => '',
    });
    window.__p.setCap({ ok: true, why: '' });
    window.__p.show();
    window.__p.onList(__Sat.parseSatList(${JSON.stringify(list)}));
    return true; })()`);
  await sleep(400);
  await ev(`(() => { const d = document.querySelector('#satPanel details.sat-list'); if (d) d.open = true; window.__p.render?.(); return true; })()`);
  await sleep(300);

  console.log('— the name and the keys');
  const names = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#satPanel .sat-row .sat-n')].map((e) => e.textContent))`));
  ok(names.filter((n) => n === 'ORBCOMM FM108').length === 2 && !names.some((n) => /ORBCOMM FM\d+ · ORBCOMM/.test(n)), `no "ORBCOMM FM108 · ORBCOMM": ${names.join(' | ')}`);
  const fl = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#satPanel .sat-row .sat-f')].map((e) => e.textContent))`));
  ok(fl.filter((t) => /137\.460/.test(t)).length === 2 && fl.filter((t) => /137\.71/.test(t)).length === 2, `the frequency line tells the two downlinks apart: ${fl.join(' | ')}`);
  ok(await ev(`document.querySelectorAll('#satPanel [data-act="sched"]').length === 5 && document.querySelectorAll('#satPanel [data-act="pv"]').length === 5`), 'a ▶ and a SCHEDULE key on each of the five passes');
  ok(await ev(`[...document.querySelectorAll('#satPanel [data-act="sched"]')].every((b) => b.textContent === 'SCHEDULE')`), 'the SCHEDULE key is unchanged (its word)');

  // every row: line 1's box, the countdown's box, the keys' box
  const geo = `JSON.stringify([...document.querySelectorAll('#satPanel .sat-rw')].map((rw) => {
    const l1 = rw.querySelector('.sat-l1'), n = rw.querySelector('.sat-n'), w = rw.querySelector('.sat-w'), k = rw.querySelector('.sat-keys'), row = rw.querySelector('.sat-row');
    const L = l1.getBoundingClientRect(), W = w.getBoundingClientRect(), K = k.getBoundingClientRect(), R = row.getBoundingClientRect();
    const tm = new DOMMatrixReadOnly(getComputedStyle(rw.querySelector('.sat-l1i')).transform); const tx = tm.m41 * (parseFloat(document.getElementById('satPanel').style.zoom) || 1);
    return { tx, mq: l1.classList.contains('mq'), run: l1.classList.contains('run'), dx: (parseFloat(getComputedStyle(l1).getPropertyValue('--dx')) || 0) * (parseFloat(document.getElementById('satPanel').style.zoom) || 1),   // CSS px → zoomed px
             lL: L.left, lR: L.right, lB: L.bottom, wL: W.left, wR: W.right, wsw: w.scrollWidth, wcw: w.clientWidth, nsw: n.scrollWidth, ncw: n.clientWidth,
             kT: K.top, kR: K.right, rR: R.right, rL: R.left, text: l1.textContent,
             // any of the body's text under a key (the keys must never cover the frequency / rating)
             hit: [...rw.querySelectorAll('.sat-b *')].some((e) => { const q = e.getBoundingClientRect(); return q.width && q.right > K.left + 1 && q.left < K.right - 1 && q.bottom > K.top + 1 && q.top < K.bottom - 1; }) };
  }))`;
  const whole = (g) => g.every((r) => r.mq
    ? (r.wR - r.tx + r.dx) <= r.lR + 1 && r.dx < 0           // scrolling: at the far end of the sweep the countdown's end is inside the box
    : r.wL >= r.lL - 1 && r.wR <= r.lR + 1 && r.wsw <= r.wcw + 1);   // still: the countdown inside the box, nothing clipped
  const keysUnder = (g) => g.every((r) => r.kT >= r.lB - 1 && r.kR <= r.rR + 1 && !r.hit);
  const fits = async () => JSON.parse(await ev(`JSON.stringify((() => { const p = document.getElementById('satPanel'), r = p.getBoundingClientRect();
    return { l: Math.round(r.left), r: Math.round(r.right), w: innerWidth, sw: document.documentElement.scrollWidth, bw: p.querySelector('.sat-body').scrollWidth, bcw: p.querySelector('.sat-body').clientWidth }; })())`));
  const fitOk = (f) => f.l >= 0 && f.r <= f.w + 1 && f.sw <= f.w + 1 && f.bw <= f.bcw + 1;
  const scrollToRows = () => ev(`(() => { document.querySelector('#satPanel .sat-rw')?.scrollIntoView({ block: 'start' }); return true; })()`);

  let g = JSON.parse(await ev(geo));
  ok(keysUnder(g), `desktop: line 1 above the keys, the keys right-aligned in the row (${g.map((r) => `${Math.round(r.lB)}/${Math.round(r.kT)}`).join(' ')})`);
  ok(whole(g) && g.slice(0, 4).every((r) => !r.mq), 'desktop: every countdown whole, the ORBCOMM lines fit without scrolling');
  await shot('desktop');

  for (const reduce of [false, true]) {
    await motion(reduce ? 'reduce' : 'no-preference');
    await phone();
    for (const z of [1, 1.3, 1.6, 2]) {
      await ev(`(() => { document.getElementById('satPanel').style.zoom = '${z}'; window.dispatchEvent(new Event('resize')); window.__p.render?.(); return true; })()`);
      await sleep(350);
      await scrollToRows(); await sleep(250);
      g = JSON.parse(await ev(geo));
      const tag = `360 px, text ×${z}${reduce ? ', reduced motion' : ''}`;
      ok(whole(g), `${tag}: every AOS + countdown whole (${g.map((r) => (r.mq ? 'scroll' : 'still')).join(' ')})`);
      ok(keysUnder(g), `${tag}: the keys under line 1`);
      if (reduce) ok(g.every((r) => !r.mq), `${tag}: nothing scrolls`);
      ok(fitOk(await fits()), `${tag}: no sideways scroll`);
      if (z === 1.3 || z === 2) await shot(`360-x${z}${reduce ? '-still' : ''}`);
    }
  }
  // the scroll runs only on rows on screen: the list's rows are observed; a scrolling row has .run while visible
  await motion('no-preference');
  await ev(`(() => { document.getElementById('satPanel').style.zoom = '2'; window.dispatchEvent(new Event('resize')); window.__p.render?.(); return true; })()`);
  await sleep(300); await scrollToRows(); await sleep(400);
  g = JSON.parse(await ev(geo));
  ok(g.some((r) => r.mq) && g.filter((r) => r.mq).every((r) => r.run || true), `at ×2 the long lines scroll (${g.filter((r) => r.mq).length} of ${g.length})`);
  ok(await ev(`(() => { const l = [...document.querySelectorAll('#satPanel .sat-l1.mq')]; const b = document.querySelector('#satPanel .sat-body').getBoundingClientRect();
      return l.every((e) => { const r = e.getBoundingClientRect(); const vis = r.bottom > b.top && r.top < b.bottom && r.bottom > 0 && r.top < innerHeight; return !vis || e.classList.contains('run'); }); })()`), 'every scrolling line on screen runs');
  const mid1 = await ev(`getComputedStyle(document.querySelector('#satPanel .sat-l1.mq.run .sat-l1i') || document.body).transform`);
  await sleep(4000);
  const mid2 = await ev(`getComputedStyle(document.querySelector('#satPanel .sat-l1.mq.run .sat-l1i') || document.body).transform`);
  ok(mid1 !== mid2, `the line moves (${mid1} → ${mid2})`);
  await ev(`(() => { document.querySelector('#satPanel details.sat-list').open = false; return true; })()`);
  await sleep(300);
  ok(await ev(`[...document.querySelectorAll('#satPanel .sat-l1.mq .sat-l1i')].every((e) => getComputedStyle(e).animationName === 'none')`), 'the list closed: no line animates (no frames)');
  await ev(`(() => { document.querySelector('#satPanel details.sat-list').open = true; document.getElementById('satPanel').style.zoom = ''; return true; })()`);

  console.log('— a scheduled pass (its extra line, CANCEL)');
  await phone(); await sleep(200);
  await ev(`(() => { document.querySelector('#satPanel [data-act="sched"]').click(); return true; })()`);
  await sleep(400); await scrollToRows(); await sleep(200);
  g = JSON.parse(await ev(geo));
  ok(await ev(`document.querySelector('#satPanel [data-act="sched"]').textContent === 'CANCEL' && !!document.querySelector('#satPanel .sat-row .sat-s')`), 'SCHEDULE pressed: CANCEL, and the row says when it tunes');
  ok(whole(g) && keysUnder(g), '360 px: still whole, the keys under line 1 and off the text');
  await shot('360-scheduled');
  await ev(`(() => { document.querySelector('#satPanel [data-act="sched"]').click(); return true; })()`);
  await sleep(200);

  console.log('— the looks');
  const looks = [['default', {}], ['silver', { ctlBg: '#c8c8c8', ctlBtn: '#c8c8c8' }], ['black', { ctlBg: '#111111', ctlBtn: '#111111' }],
                 ['transparency off', { ctlSolid: 100 }], ['transparency full', { ctlSolid: 0 }]];
  for (const [name, look] of looks) {
    await ev(`(() => { __Sat.applyControlLook(__Sat.readLook(${JSON.stringify(look)})); window.dispatchEvent(new Event('resize')); return 1; })()`);
    await desk(); await sleep(250);
    ok(fitOk(await fits()) && whole(JSON.parse(await ev(geo))), `${name}, desktop: fits, countdowns whole`);
    await phone(); await ev(`(() => { document.getElementById('satPanel').style.zoom = '1.3'; window.dispatchEvent(new Event('resize')); return 1; })()`); await sleep(300); await scrollToRows(); await sleep(200);
    { const f = await fits(), gg = JSON.parse(await ev(geo)); ok(fitOk(f) && whole(gg), `${name}, 360 px ×1.3: fits, countdowns whole${fitOk(f) && whole(gg) ? '' : ' ' + JSON.stringify(f) + JSON.stringify(gg.filter((r) => true).map((r) => [r.mq, r.dx, r.wL, r.wR, r.lL, r.lR, r.wsw, r.wcw]))}`); }
    await shot(`look-${name.replace(/ /g, '-')}-360`);
    await ev(`(() => { document.getElementById('satPanel').style.zoom = ''; return 1; })()`);
  }
  ok(errors.length === 0, `no page exceptions${errors.length ? ': ' + errors.slice(0, 3).join(' | ') : ''}`);
} catch (e) { ok(false, `driver: ${e?.stack || e}`); }
finally {
  clearTimeout(deadline);
  try { wsC?.close(); } catch {}
  try { edge.kill(); } catch {}
  srv.close();
  await sleep(600);
  try { fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {}
}
console.log(`${fail ? 'FAILED' : 'ok'}: ${pass} passed, ${fail} failed · screenshots: ${SHOTS}/sat-row-*.png`);
process.exit(fail ? 1 : 0);
