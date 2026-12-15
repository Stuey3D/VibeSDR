// test-web-avmsgs.mjs — ★★★ b101 THE AIR & SEA MAP's MESSAGES over a FULL 24 h (Stuart 11-30: "latest 500 500", "the
// history appears to reset", "cant see how to remove the filter"; his decision: "RAM + disk, full 24 h").
// The REAL server (fake rtl_tcp replaying `test-vdl2 --write-clip`, the DATALINK on VDL2) with a seeded day of messages in
// its log folder (<data>/gallery/.avmsgs, vibe_avi_msglog.h's hourly files — 6 000 over the last 23 h), the server's RAM held
// to its floor (VIBE_MAP_RAM_MB=64 → 1 500 rows, so paging reaches the DISK), the page in headless Edge with --mute-audio
// (tests are silent) as the smallest device (?mem=tiny → a 4 096 ceiling). Checked:
//   · the tab: "MESSAGES · last 24 h" with the server's total (≥ 6 000), never "latest N";
//   · more than 1 500 held: the LIST in pages of 100 (★★★ 11-30); ▶ on the last page fetches OLDER pages (before=), contiguous, never twice;
//   · the device's ceiling reached → "· 4,096 of 6,0xx" and the end line saying why;
//   · a tapped aircraft → its OWN list from the server over the whole day (a seeded message 22 h old) + the filter line
//     "Messages from …" with × ALL, visible and pressable at 1280×900, 1180×760, 390×844, 844×390 and 375×667 — also
//     after AIRCRAFT and back (the blank-line bug);
//   · never faster than the 5 s floor, this server's own HTTP;
//   · a server RESTART: the same total, the numbers carry on.
//   VIBESERVER_BIN=…/vibeserver VIBE_VDL2_CLIP=…/v.cu8 node scripts/test-web-avmsgs.mjs
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { distEdgeFlags, distOverride } from './lib/web-dist-override.mjs';
import { galleryDirOf } from './lib/gallery-dir.mjs';   // ★ gallery.noindex on a Mac (739dd2082)

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '', CLIP = process.env.VIBE_VDL2_CLIP || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!BIN || !fs.existsSync(BIN) || !CLIP || !fs.existsSync(CLIP) || !fs.existsSync(EDGE)) { console.log('   not run — VIBESERVER_BIN, VIBE_VDL2_CLIP and Edge needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

// ── a day of messages in the log's own files (vibe_avi_msglog.h: seq t icao reg flight src via label snr snrMode text) ──
const SEEDED = 6000, KEY_AC = '4CA97B';
function seed(dir) {
  const d = path.join(galleryDirOf(path.join(dir, 'data')), '.avmsgs');
  fs.mkdirSync(d, { recursive: true });
  const now = Date.now() / 1000, from = now - 23 * 3600;
  const files = new Map();
  for (let i = 0; i < SEEDED; i++) {
    const t = from + (i / SEEDED) * (23 * 3600 - 120);
    const ac = i % 100 === 0 ? { icao: KEY_AC, reg: '.EI-EST', flight: 'FR1234' } : { icao: (0x400000 + (i % 57)).toString(16).toUpperCase(), reg: `.G-S${String(i % 57).padStart(3, '0')}`, flight: `SED${i % 57}` };
    const h = new Date(t * 1000); const name = `${h.getUTCFullYear()}${String(h.getUTCMonth() + 1).padStart(2, '0')}${String(h.getUTCDate()).padStart(2, '0')}-${String(h.getUTCHours()).padStart(2, '0')}.tsv`;
    const line = [i + 1, t.toFixed(1), ac.icao, ac.reg, ac.flight, 'VDL2', 'VDL2 136.975', 'H1', '20.0', 'vdl2', ''].join('\t') + '\n';
    files.set(name, (files.get(name) || '') + line);
  }
  for (const [n, body] of files) fs.writeFileSync(path.join(d, n), body);
  return { oldestKeyT: from };
}

async function server(dir, rtlPort, port) {
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run'), VIBE_MAP_RAM_MB: '64' };
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '1'],
                    { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'a'), 'ignore'] });
  for (let i = 0; i < 80; i++) { try { const r = await fetch(`http://127.0.0.1:${port}/vibeserver.json`); if (r.ok) break; } catch {} await sleep(250); }
  return srv;
}
const getJ = async (port, q) => { try { const r = await fetch(`http://127.0.0.1:${port}/vibeserver/avmsgs.json?${q}`); return r.ok ? await r.json() : null; } catch { return null; } };

console.log('── b101 the MESSAGES list over 24 h (RAM + disk), the filter line, the restart ──');
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webavmsgs-'));
process.on('exit', () => { try { fs.rmSync(path.join(dir, 'edge'), { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} });
for (const d of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, d), { recursive: true });
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Datalink 24 h test', locator: 'IO90bs', adminPass: 'avmsgs-web-admin', galleryMb: 50,
  radios: [{ serial: 'avmsgs-web', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));
const sd = seed(dir);
const rtlPort = await freePort(), port = await freePort(), dbg = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000', '--hf', CLIP, '--hf-centre', '136850000'], { stdio: 'ignore' });
await sleep(400);
let srv = await server(dir, rtlPort, port);
const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
  `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', ...distEdgeFlags(), 'about:blank'], { stdio: 'ignore' });
let wsC; const deadline = setTimeout(() => { console.log('   FAIL the whole run took over 6 minutes'); process.exit(1); }, 6 * 60 * 1000);
try {
  // the server alone first: the seeded day is read back
  const j0 = await getJ(port, 'window=86400&max=5');
  ok(j0 && j0.v === 2 && j0.total >= SEEDED && j0.disk === true && j0.seq >= SEEDED, `the server reads the day back: v ${j0?.v}, total ${j0?.total}, seq ${j0?.seq}, disk ${j0?.disk}`);
  const jk = await getJ(port, `window=86400&max=1500&key=${KEY_AC}`);
  ok(jk && jk.total >= SEEDED / 100 && jk.msgs.at(-1)?.t < Date.now() / 1000 - 20 * 3600, `key=${KEY_AC}: ${jk?.total} over the day, the oldest ${jk ? ((Date.now() / 1000 - jk.msgs.at(-1).t) / 3600).toFixed(1) : '?'} h ago`);

  await sleep(2500);
  const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
  wsC = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(os.tmpdir(), `vibesdr-avmsgs-${name}.png`); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if (await ev(x)) return true; await sleep(250); } return false; };
  await send('Page.enable'); await send('Runtime.enable');
  await distOverride(send, wsC, port);
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  await send('Page.navigate', { url: `http://127.0.0.1:${port}/?mem=tiny` });
  await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
  await until(`!!document.querySelector('#audioGate button')`, 15000);
  { const r = JSON.parse(await ev(`JSON.stringify(document.querySelector('#audioGate button').getBoundingClientRect())`));
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x + r.width / 2, y: r.y + r.height / 2, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r.x + r.width / 2, y: r.y + r.height / 2, button: 'left', clickCount: 1 }); }
  await sleep(2500);
  const V = `document.querySelector('.trkView:not([hidden])')`;
  const LOG = `(window.__vibeAvLog && window.__vibeAvLog())`;
  await ev(`document.getElementById('mMode')?.click()`); await sleep(700);
  await ev(`localStorage.setItem('vibesdr.airSeaLast', 'av'); document.getElementById('mModeAirSea')?.click(); /* ★★★ 12-09 AIR & SEA LIVE asks first: pick the mode on TUNE */ (async () => { for (let i = 0; i < 200; i++) { const b = document.querySelector('.tunePop [data-tune^="av:"]:not([aria-disabled])'); if (b) { b.click(); return true; } await new Promise((r) => setTimeout(r, 50)); } return false; })()`);
  ok(await until(`!!${V}?.querySelector('.tunePop [data-tune="av:vdl2"]')`, 10000), 'the AIR & SEA map, DATALINK');
  await ev(`(() => { const r = ${V}.querySelector('.tunePop [data-tune="av:vdl2"]'); if (r && r.getAttribute('aria-checked') !== 'true') r.click(); return !!r; })()`);
  ok(await until(`${LOG}?.ok === true && ${LOG}?.n >= 1500`, 30000), `the newest page on open: ${await ev(`JSON.stringify(${LOG})`)} ${await ev(`JSON.stringify(performance.getEntriesByType('resource').filter((e) => /avmsgs/.test(e.name)).map(e => e.name.replace(/^.*avmsgs.json/, '')))`)}`);
  ok(await ev(`${LOG}.ceil`) === 4096, `the smallest device's ceiling: 4 096 (${await ev(`${LOG}.ceil`)}) — never 500`);
  await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="messages"]')?.click()`);
  await sleep(600);
  const tabTxt = async () => (await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="messages"]')?.textContent`)) || '';
  { const t = await tabTxt(); const n = Number((t.match(/(\d+)\s*$/) || [])[1]);
    ok(/MESSAGES\s*·\s*last 24 h/.test(t) && !/latest/.test(t) && n >= SEEDED, `the tab: the window and the server's total — "${t.trim()}"`); }
  // ── the floor: never faster than every 5 s, this server's own HTTP ──
  { const n0 = await ev(`performance.getEntriesByType('resource').filter((e) => /avmsgs\\.json/.test(e.name)).length`);
    await sleep(15000);
    const n1 = await ev(`performance.getEntriesByType('resource').filter((e) => /avmsgs\\.json/.test(e.name)).length`);
    const direct = await ev(`performance.getEntriesByType('resource').filter((e) => /avmsgs\\.json/.test(e.name)).every((e) => new URL(e.name).host === location.host)`);
    ok(n1 - n0 <= 4 && n1 - n0 >= 2 && direct, `polled at the 5 s floor: ${n1 - n0} calls in 15 s, all to this server`); }
  // ── ★★★ 11-30 THE PAGES (Stuart: "100 the last line is the pages"): ▶ to the last page; there the OLDER pages are fetched
  //    (the hotfix's before= calls, now asked by the page bar), page after page, contiguous, until the device's ceiling ──
  const PG = `JSON.stringify((() => { const r = ${V}.querySelector('.trkList .rows'); const b = r.querySelector('.trkPager'); return { rows: [...r.querySelectorAll('.trkRow.trkMsg')].map((x) => Number((x.dataset.key || '').replace(/^m:log#/, ''))),
    cur: b ? Number((b.querySelector('[aria-current="page"]') || {}).dataset?.pg || 0) : 0, next: b ? !b.querySelector('[data-pgk="next"]').disabled : false, last: !!b && r.lastElementChild === b }; })())`;
  const t0 = Date.now(); const reqBefore = await ev(`performance.getEntriesByType('resource').filter((e) => /before=/.test(e.name)).length`);
  const byPage = new Map(); let maxRows = 0, lastOk = true, pg = JSON.parse(await ev(PG));
  byPage.set(pg.cur, pg.rows); maxRows = pg.rows.length;
  while (Date.now() - t0 < 90000) {
    // ★ the last page held is part-filled until the older page lands at its foot: read it again once it is full
    if (pg.rows.length < 100) { await until(`JSON.parse(${PG}).rows.length >= 100 || ${LOG}.n >= 4096 || !${LOG}.more`, 15000); pg = JSON.parse(await ev(PG)); byPage.set(pg.cur, pg.rows); }
    if (!pg.next) { if (await ev(`${LOG}.n >= 4096 || !${LOG}.more`)) break; await sleep(500); pg = JSON.parse(await ev(PG)); continue; }
    const was = pg.cur;
    await ev(`${V}.querySelector('.trkList .rows .trkPager [data-pgk="next"]').click()`);
    // the page past the end waits for the older page from the server (at the 5 s floor)
    await until(`(() => { const p = ${PG}; const o = JSON.parse(p); return o.cur > ${was} && o.rows.length > 0; })()`, 15000);
    pg = JSON.parse(await ev(PG)); if (pg.cur <= was) break;
    byPage.set(pg.cur, pg.rows); maxRows = Math.max(maxRows, pg.rows.length); lastOk = lastOk && pg.last;
    if (process.env.AVMSGS_DEBUG) console.log('     page', pg.cur, pg.rows.length, pg.rows[0], pg.rows.at(-1));
  }
  const ids = [...byPage.keys()].sort((a, b) => a - b).flatMap((k) => byPage.get(k));
  const st = JSON.parse(await ev(`JSON.stringify(${LOG})`));
  const olderCalls = (await ev(`performance.getEntriesByType('resource').filter((e) => /before=/.test(e.name)).length`)) - reqBefore;
  ok(st.n === 4096 && olderCalls >= 2, `▶ to the last page: older pages fetched (${olderCalls} before= calls) until the device's ceiling — ${st.n} held of ${st.total}`);
  { let contiguous = true; for (let i = 1; i < ids.length; i++) if (ids[i] !== ids[i - 1] - 1) { contiguous = false; console.log('     gap at', i, ids[i - 1], ids[i]); break; }
    ok(ids.length >= 4096 && contiguous && new Set(ids).size === ids.length && maxRows <= 100 && lastOk,
       `the rows over ${pg.cur} pages: ${ids.length} reached, ≤ ${maxRows} a page, newest first, contiguous, never twice (#${ids[0]} … #${ids.at(-1)}), the bar each page's last line`); }
  { const t = await tabTxt();
    ok(/last 24 h · 4,096 of\s*\d{4,}\s*$/.test(t), `the device full: "${t.trim()}" (4,096 of the total)`);
    const end = await ev(`${V}.querySelector('.rows .trkMore')?.textContent || ''`);
    ok(/holds the newest 4,096 of [\d,]+ — tap an aircraft/.test(end), `the end line (on the last page) says why: "${end}"`); }
  console.log('   screenshot', await shot('full'));
  await ev(`${V}.querySelector('.trkList .rows .trkPager [data-pg="1"]')?.click()`);
  await sleep(600);
  // ── a tapped aircraft: its own list over the whole day + the filter line at five sizes ──
  const VIS = `(() => { const f = ${V}.querySelector('.trkList .filt'); if (!f || f.hidden) return 'hidden'; const b = f.querySelector('button'); if (!b) return 'no × ALL';
    const r = b.getBoundingClientRect(); if (r.width < 10 || r.height < 10) return 'tiny ' + r.width + 'x' + r.height;
    if (r.top < 0 || r.left < 0 || r.bottom > innerHeight || r.right > innerWidth) return 'off screen ' + JSON.stringify(r);
    const hit = document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2); return (hit === b || b.contains(hit)) && /Messages from \\S/.test(f.textContent) ? 'ok' : 'covered by ' + (hit?.className || hit?.tagName); })()`;
  const SIZES = [[1280, 900, false], [1180, 760, false], [390, 844, true], [844, 390, true], [375, 667, true]];
  let first = true;
  for (const [w, h, mob] of SIZES) {
    await send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: mob });
    await sleep(1200);
    await ev(`(() => { const d = ${V}.querySelector('.mDock[data-dock="list"]'); if (d && !d.classList.contains('open')) d.querySelector('[data-cbtn]')?.click(); })()`);
    await sleep(600);
    await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="aircraft"]').click()`);
    await until(`[...${V}.querySelectorAll('.trkRow')].some(r => r.dataset.key === 'a:${KEY_AC}')`, 15000);
    // ★ a fresh choice each time (pressing the chosen aircraft again only un-chooses it)
    await ev(`(() => { const o = [...${V}.querySelectorAll('.trkRow')].find(r => /^a:/.test(r.dataset.key || '') && r.dataset.key !== 'a:${KEY_AC}'); o?.click(); })()`);
    await sleep(300);
    await ev(`[...${V}.querySelectorAll('.trkRow')].find(r => r.dataset.key === 'a:${KEY_AC}')?.click()`);
    await sleep(300);
    await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="messages"]').click()`);
    if (first) {
      first = false;
      ok(await until(`${LOG}.key?.ok === true && ${LOG}.key.key === '${KEY_AC}'`, 12000), `the tapped aircraft's own list from the server (key=): ${await ev(`JSON.stringify(${LOG}.key)`)}`);
      await sleep(800);
      const rows = JSON.parse(await ev(`JSON.stringify([...${V}.querySelectorAll('.trkRow.trkMsg')].map(r => r.dataset.focus))`));
      const k = JSON.parse(await ev(`JSON.stringify(${LOG}.key)`));
      ok(rows.length >= SEEDED / 100 && rows.every((x) => x === `a:${KEY_AC}`) && k.total >= SEEDED / 100 && k.n >= SEEDED / 100,
         `…all ${rows.length} of its messages over the day (the device held only the newest 4 096 of everything) — total ${k.total}`);
      const tt = await tabTxt();
      ok(/MESSAGES\s*·\s*last 24 h/.test(tt) && !/latest/.test(tt) && Number((tt.match(/(\d+)\s*$/) || [])[1]) === k.total, `the filtered tab: "${tt.trim()}" (its own total, never "latest N")`);
      const oldestAgo = await ev(`(() => { const r = [...${V}.querySelectorAll('.trkRow.trkMsg')].at(-1); return r ? r.querySelector('.ag')?.textContent : ''; })()`);
      console.log(`     its oldest row: ${oldestAgo} UTC`);
    }
    await sleep(900);
    const v1 = await ev(VIS); ok(v1 === 'ok', `${w}×${h}: "Messages from …" + × ALL visible and pressable (${v1})`);
    await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="aircraft"]').click()`); await sleep(700);
    await ev(`${V}.querySelector('.trkList .hd .tab[data-tab="messages"]').click()`); await sleep(1000);
    const v2 = await ev(VIS); ok(v2 === 'ok', `${w}×${h}: …again after AIRCRAFT and back (${v2})`);
    console.log('   screenshot', await shot(`filter-${w}x${h}`));
    if (v2 !== 'ok') continue;
    const r = JSON.parse(await ev(`JSON.stringify(${V}.querySelector('.trkList .filt button').getBoundingClientRect())`));
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x + r.width / 2, y: r.y + r.height / 2, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r.x + r.width / 2, y: r.y + r.height / 2, button: 'left', clickCount: 1 });
    ok(await until(`${V}.querySelector('.trkList .filt').hidden && [...${V}.querySelectorAll('.trkRow.trkMsg')].some(r => r.dataset.focus !== 'a:${KEY_AC}')`, 3000), `${w}×${h}: × ALL clears it — every message again`);
  }
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  // ── a restart: the same day, the numbers carry on ──
  const before = await getJ(port, 'window=86400&max=1');
  await new Promise((r) => { srv.once('exit', r); srv.kill('SIGTERM'); setTimeout(r, 15000); });   // ★ the radio is free only once it has gone
  await sleep(500);
  srv = await server(dir, rtlPort, port);
  const after = await getJ(port, 'window=86400&max=1');
  ok(after && before && after.total >= before.total && after.seq >= before.seq, `a server restart: total ${before?.total} → ${after?.total}, seq ${before?.seq} → ${after?.seq} (never back)`);
  const files = fs.readdirSync(path.join(galleryDirOf(path.join(dir, 'data')), '.avmsgs')).filter((f) => /\.tsv$/.test(f));
  const bytes = files.reduce((t, f) => t + fs.statSync(path.join(galleryDirOf(path.join(dir, 'data')), '.avmsgs', f)).size, 0);
  console.log(`     the log folder: ${files.length} hourly files, ${(bytes / 1024).toFixed(0)} KB`);
} catch (e) { ok(false, `driver: ${e?.stack || e}`); }
finally {
  clearTimeout(deadline);
  try { wsC?.close(); } catch {}
  edge.kill(); srv.kill('SIGTERM'); rtl.kill('SIGTERM');
  await sleep(600);
  if (!fail) fs.rmSync(dir, { recursive: true, force: true }); else console.log(`   (kept ${dir})`);
}
console.log(`test-web-avmsgs: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
