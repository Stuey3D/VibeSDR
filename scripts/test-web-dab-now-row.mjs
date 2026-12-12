#!/usr/bin/env node
// test-web-dab-now-row.mjs — the DAB station list's TUNED row in a real browser (Stuart 12-12; lazy/dabNowRowLazy.ts on the
// rules of src/services/dabNowRow.ts). The chunk is bundled as the page bundles it and drawn into the same row markup
// main.ts builds, with the page's own DAB CSS, so what is measured here is what a listener sees:
//   · the tuned row is LARGER (logo, name) whether or not there is programme info; the others are unchanged;
//   · programme info does NOT open it at once; after ~3 s steady it slides open, the picture and the text under the row;
//   · a new picture: the old leaves moving right → left (`out`), the new comes in from the left; the text replaces in place;
//   · a short gap in the info does not close it;
//   · a retune: the part leaves the old row at once, the new row starts closed;
//   · broadcast text with markup in it is drawn as TEXT (no element made from it);
//   · prefers-reduced-motion: no slide on the picture (a crossfade).
// ★ Playwright's Chromium shell, never headless Edge (it blocks Stuart's own Edge).
//   usage: node scripts/test-web-dab-now-row.mjs        (exit 3 = no browser here)
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import * as esbuild from 'esbuild';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const PW_SHELL = path.join(os.homedir(), 'Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const BROWSER = process.env.CHROME || PW_SHELL;
if (!fs.existsSync(BROWSER)) { console.log('   not run — no Chromium shell at ' + BROWSER); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const SHOT = process.env.SHOT_DIR || '';

// ── a tiny PNG of one colour, so two pictures can be told apart ──
function png(w, h, rgb) {
  const crcT = []; for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; crcT[n] = c >>> 0; }
  const crc = (b) => { let c = 0xffffffff; for (const x of b) c = crcT[(c ^ x) & 0xff] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; };
  const chunk = (t, d) => { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); };
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = 2;
  const raw = Buffer.alloc((w * 3 + 1) * h); for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) raw.set(rgb, y * (w * 3 + 1) + 1 + x * 3);
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

// ── the page: the DAB CSS of index.html, the row markup of main.ts, the chunk ──
const idx = fs.readFileSync(path.join(root, 'web/client/index.html'), 'utf8');
const css = idx.slice(idx.indexOf('#dabStations {'), idx.indexOf('#dabSignal { padding'));
const bundle = await esbuild.build({
  stdin: { contents: `import * as m from './web/client/src/lazy/dabNowRowLazy.ts'; window.__row = m;`, resolveDir: root, loader: 'ts' },
  bundle: true, write: false, format: 'iife', target: 'es2020',
});
const js = bundle.outputFiles[0].text;
const row = (sid, name, dls) => `<div class="dabSvc" role="button" tabindex="0" data-sid="${sid}"><span class="lg"><img class="dabLogo" src="/img/logo.png" alt=""></span><span class="nm"><span class="nmT">${name}</span><span class="dls"><span class="dlsIn">${dls}</span></span></span><span class="pl"></span><span class="cod">DAB+ 128k</span></div>`;
const page = `<!doctype html><html><head><meta charset="utf-8"><style>
:root { --btn-active-bg:#333; --btn-text:#ddd; --btn-border:#555; --unit:#999; } body { background:#111; color:#ddd; font:13px sans-serif; width:380px; }
${css}</style></head><body><div id="dabStations">${row(0xC221, 'BBC Radio 1', 'Now Playing: Dom Dolla - Saving Up')}${row(0xC222, 'BBC Radio 2', 'Vernon Kay')}${row(0xC238, 'BBC World Service', 'Business Daily')}</div>
<script>${js}</script></body></html>`;
const IMG = { '/img/logo.png': png(64, 64, [200, 200, 200]), '/img/a.png': png(320, 240, [220, 40, 40]), '/img/b.png': png(320, 240, [40, 80, 220]) };
const srv = http.createServer((q, r) => {
  if (q.url === '/') { r.writeHead(200, { 'content-type': 'text/html' }); return r.end(page); }
  if (IMG[q.url]) { r.writeHead(200, { 'content-type': 'image/png', 'cache-control': 'no-store' }); return r.end(IMG[q.url]); }
  r.writeHead(404); r.end();
});
await new Promise((res) => srv.listen(0, '127.0.0.1', res));
const base = `http://127.0.0.1:${srv.address().port}`;

const cdpPort = await new Promise((res) => { const s = http.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'dabrow-'));
const br = spawn(BROWSER, ['--headless=new', '--mute-audio', '--no-first-run', '--disable-extensions', `--remote-debugging-port=${cdpPort}`,
  `--user-data-dir=${dir}`, '--window-size=420,900', 'about:blank'], { stdio: 'ignore' });
try {
  let target;
  for (let i = 0; i < 40 && !target; i++) { try { target = (await (await fetch(`http://127.0.0.1:${cdpPort}/json`)).json()).find((t) => t.type === 'page'); } catch { await sleep(250); } }
  const cws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((r) => (cws.onopen = r));
  let id = 0; const pending = new Map();
  cws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); } };
  const call = (method, params = {}) => new Promise((r) => { const n = ++id; pending.set(n, r); cws.send(JSON.stringify({ id: n, method, params })); });
  const ev = async (expr) => { const r = await call('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true }); if (r.result?.exceptionDetails) console.log('   js error: ' + JSON.stringify(r.result.exceptionDetails).slice(0, 400)); return r.result?.result?.value; };
  const shot = async (name) => { if (!SHOT) return; const r = await call('Page.captureScreenshot', { format: 'png' }); fs.writeFileSync(path.join(SHOT, name), Buffer.from(r.result.data, 'base64')); };
  await call('Runtime.enable'); await call('Page.enable');
  await call('Page.navigate', { url: base + '/' });
  for (let i = 0; i < 40 && !(await ev('!!window.__row')); i++) await sleep(100);

  // a report: the tuned service, its RadioText, optional RadioVIS (d.prog) — paintNowRow every 250 ms as the page does
  await ev(`(() => {
    window.__d = { sid: 0xC221, eid: 0xCE15, locked: true, dls: 'Now Playing: Dom Dolla - Saving Up',
      services: [{ sid: 0xC221, label: 'BBC Radio 1' }, { sid: 0xC222, label: 'BBC Radio 2' }, { sid: 0xC238, label: 'BBC World Service' }] };
    const st = document.getElementById('dabStations');
    const paint = () => { for (const el of st.querySelectorAll('.dabSvc')) el.classList.toggle('on', Number(el.dataset.sid) === window.__d.sid);
                          window.__row.paintNowRow(st, window.__d, '', ''); };
    paint(); window.__tick = setInterval(paint, 250); return 1; })()`);
  await sleep(400);
  const sz = await ev(`(() => { const on = document.querySelector('.dabSvc.on'), off = document.querySelector('.dabSvc:not(.on)');
    const r = (e, s) => e.querySelector(s).getBoundingClientRect(); const f = (e, s) => parseFloat(getComputedStyle(e.querySelector(s)).fontSize);
    return { onLogo: r(on, '.dabLogo').width, offLogo: r(off, '.dabLogo').width, onName: f(on, '.nmT'), offName: f(off, '.nmT'),
             onH: on.getBoundingClientRect().height, offH: off.getBoundingClientRect().height, part: !!document.querySelector('.dabProg') }; })()`);
  ok(sz.onLogo > sz.offLogo + 10 && sz.onName >= sz.offName * 1.15 && sz.onH > sz.offH, `★ the tuned row is larger with no programme info (logo ${sz.onLogo} vs ${sz.offLogo}, name ${sz.onName} vs ${sz.offName} px)`);
  ok(!sz.part, 'no programme info → no part under it');
  await shot('1-tuned-large.png');

  await ev(`window.__d = { ...window.__d, prog: { img: '${base}/img/a.png', text: 'Radio 1 Dance Anthems <img src=x onerror="window.__xss=1"> with Charlie Hedges' } }; 1`);
  await sleep(1500);
  const early = await ev(`(() => { const p = document.querySelector('.dabSvc.on .dabProg'); return !p ? 0 : p.getBoundingClientRect().height; })()`);
  ok(early < 2, `★★ info for 1.5 s → still closed (${early.toFixed(1)} px)`);
  await sleep(3000);
  const open = await ev(`(() => { const p = document.querySelector('.dabSvc.on .dabProg'); const img = p && p.querySelector('img');
    return { h: p ? p.getBoundingClientRect().height : 0, open: !!p && p.classList.contains('open'), src: img ? img.getAttribute('src') : '',
             text: p ? p.querySelector('.dlsIn').textContent : '', src2: p ? p.querySelector('.src').textContent : '',
             imgs: p ? p.querySelectorAll('img').length : 0, xss: !!window.__xss,
             below: p ? p.getBoundingClientRect().top >= document.querySelector('.dabSvc.on .dabLogo').getBoundingClientRect().bottom - 1 : false }; })()`);
  ok(open.open && open.h > 100, `★★ steady for 3 s → slid open (${open.h.toFixed(0)} px)`);
  ok(open.src.endsWith('/img/a.png') && open.below, 'the programme picture, under the logo and RadioText');
  ok(/Dance Anthems <img src=x/.test(open.text) && open.src2 === 'RADIODNS', 'the programme text, labelled RADIODNS');
  ok(open.imgs === 1 && !open.xss, '★★★ markup in broadcast text is drawn as text — no element made from it, nothing run');
  await shot('2-open.png');

  // a gap of 2 s: stays open
  await ev(`window.__keep = window.__d.prog; window.__d = { ...window.__d, prog: undefined }; 1`);
  await sleep(2000);
  ok(await ev(`document.querySelector('.dabSvc.on .dabProg.open') !== null`), '★★ a 2 s gap in the info → still open');
  // a new picture: the old leaves (out), the new arrives
  await ev(`window.__d = { ...window.__d, prog: { img: '${base}/img/b.png', text: 'Greg James' } }; window.__seenOut = false;
    window.__obs = new MutationObserver(() => { const i = document.querySelector('.dabProg img'); if (i && i.classList.contains('out') && i.getAttribute('src').endsWith('a.png')) window.__seenOut = true; });
    window.__obs.observe(document.getElementById('dabStations'), { subtree: true, attributes: true, attributeFilter: ['class', 'src'] }); 1`);
  await sleep(300);
  const mid = await ev(`(() => { const i = document.querySelector('.dabProg img'); return { t: getComputedStyle(i).transform, out: i.classList.contains('out') }; })()`);
  await sleep(1800);
  const swapped = await ev(`(() => { const p = document.querySelector('.dabSvc.on .dabProg'); const i = p.querySelector('img');
    return { open: p.classList.contains('open'), src: i.getAttribute('src'), out: i.classList.contains('out'), t: getComputedStyle(i).transform, text: p.querySelector('.dlsIn').textContent, seen: window.__seenOut }; })()`);
  ok(swapped.seen && mid.out, `★ the old picture left (class out, mid-swap transform ${mid.t})`);
  ok(swapped.open && swapped.src.endsWith('/img/b.png') && !swapped.out && (swapped.t === 'none' || /matrix\(1, 0, 0, 1, 0, 0\)/.test(swapped.t)),
     '★ the new picture is in place, the part never closed');
  ok(swapped.text === 'Greg James', 'the text replaced in place');
  const outCss = await ev(`(() => { const i = document.createElement('img'); i.className = 'out'; document.querySelector('.dabProgPic').append(i);
    const t = getComputedStyle(i).transform; i.remove(); return t; })()`);
  ok(/matrix\(1, 0, 0, 1, -\d/.test(outCss), `★ "out" is off to the LEFT — it leaves right → left and the next comes in from the left (${outCss})`);
  await shot('3-swapped.png');

  // retune
  await ev(`window.__d = { ...window.__d, sid: 0xC222, dls: 'Vernon Kay', prog: { img: '${base}/img/a.png', text: 'Vernon Kay' } }; 1`);
  await sleep(500);
  const re = await ev(`(() => ({ old: !!document.querySelector('.dabSvc[data-sid="${0xC221}"] .dabProg'),
    neu: document.querySelector('.dabSvc[data-sid="${0xC222}"] .dabProg.open') !== null })) ()`);
  ok(!re.old && !re.neu, '★★ a retune: the part left the old row at once, the new row starts closed');
  await sleep(3500);
  ok(await ev(`document.querySelector('.dabSvc[data-sid="${0xC222}"] .dabProg.open') !== null`), '…and opens on its own steady info');

  // reduced motion
  await call('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] });
  const rm = await ev(`(() => { const i = document.querySelector('.dabProg img'); i.classList.add('out'); const s = getComputedStyle(i);
    const r = { t: s.transform, tr: s.transitionProperty, part: getComputedStyle(document.querySelector('.dabProg')).transitionDuration }; i.classList.remove('out'); return r; })()`);
  ok((rm.t === 'none') && !/transform/.test(rm.tr) && rm.part === '0s', `★ reduced motion: no slide, a crossfade (${rm.t}, ${rm.tr}, part ${rm.part})`);
  cws.close();
} catch (e) {
  console.log('   FAIL threw: ' + (e && e.stack || e)); fail++;
} finally {
  try { br.kill(); } catch {}
  srv.close();
  try { fs.rmSync(dir, { recursive: true, force: true }); } catch {}
}
console.log(`\ntest-web-dab-now-row: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
