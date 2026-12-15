// test-web-spots.mjs — V12 DIGITAL SPOTS IN THE WEB CLIENT, through a real vibeserver and the REAL built web page
// (2026-10-26). A fake rtl_tcp replays the UTC-anchored 20 m clip (`test-digi-spots clip`: FT8, FT4, FT2 and JS8 stations
// on their own dials, and since 2026-10-27 a JTTY CQ and a PSK31 CQ); the server's dial is 20 m's Band centre. Headless Edge then:
//   • both buttons are offered — DIGITAL SPOTS: SINGLE MODE and BAND SKIMMER (beta92; once DIGITAL SPOTS: BAND) (vibeserver.json lists 20 m);
//   • BAND: the readout names the band ("20 m BAND"), the box title says so, and spots arrive in the list with a MODE
//     column in each mode's colour and letter — FT8, FT4, FT2 and JS8 from their own dials;
//   • the tuning arrow steps BANDS (20 m → 17 m: the dial moves to 17 m's centre, the readout follows) and back;
//   • the MAP is coloured by MODE: every marker's fill and letter is its mode's (src/utils/digiModes.ts), and the legend
//     lists the modes this server decodes; each circle's letter is DRAWN (queryRenderedFeatures), on a second opening
//     of the map too, and the renderer's scripts carry their content revision (2026-10-27);
//   • the box header carries a chip per mode (V12 Band governor: active / light / idle / shed / off);
//   • the box header SCROLLS at 1440 px and 375 px (wheel, trackpad, finger, the › arrow; ✕ reachable), its title is one
//     line, and its MAP key opens the spots map (2026-10-27);
//   • at PHONE WIDTH (390 px) nothing scrolls sideways; no exception on the page.
//   Screenshots go to VIBE_SHOT_DIR (default: the OS temp folder).
// ★ SILENT: headless Edge with --mute-audio and --disable-audio-output.
//   VIBESERVER_BIN=…/vibeserver VIBE_DIGI_BIN=…/test-digi-spots node scripts/test-web-spots.mjs
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const BIN = process.env.VIBESERVER_BIN || '', DIGI = process.env.VIBE_DIGI_BIN || '';
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
const SHOTS = process.env.VIBE_SHOT_DIR || os.tmpdir();
if (!BIN || !fs.existsSync(BIN) || !DIGI || !fs.existsSync(DIGI)) { console.log('   (not run — set VIBESERVER_BIN and VIBE_DIGI_BIN)'); process.exit(3); }
if (!fs.existsSync(EDGE)) { console.log('   (not run — no Edge for the headless page)'); process.exit(3); }
const RATE = 960000, CENTRE = 14083700;   // ★ 20 m's Band centre with FT8 FT4 FT2 JS8 WSPR JTTY PSK registered
// ★ The modes' styles, from the one table both clients draw with.
const STYLE = { FT8: { colour: '#E69F00', letter: '8' }, FT4: { colour: '#56B4E9', letter: '4' },
                FT2: { colour: '#F0E442', letter: '2' }, JS8: { colour: '#009E73', letter: 'J' }, WSPR: { colour: '#CC79A7', letter: 'W' },
                JTTY: { colour: '#FFFFFF', letter: 'T' }, PSK: { colour: '#AA3377', letter: 'P' },   // ★ V12 2026-10-27
                // ★ 2026-10-31: FST4/FST4W (9daa458f9), Q65 (133c9f34a), MSK144 (f8e691200) — src/utils/digiModes.ts
                FST4W: { colour: '#D55E00', letter: 'w' }, FST4: { colour: '#D55E00', letter: 'F' },
                Q65: { colour: '#0072B2', letter: 'Q' }, MSK144: { colour: '#BBBBBB', letter: 'M' },
                // ★ V12 beta91: the band decode's CW, RTTY and wide-PSK chips (PSKW is a chip only — not in the legend)
                CW: { colour: '#44AA99', letter: 'C' }, RTTY: { colour: '#999933', letter: 'R' }, PSKW: { colour: '#AA3377', letter: 'p' } };
// ★ The chips are 20 m's modes (FST4W beside WSPR); the legend is every mode the server lists, in its order.
const CHIPS_20M = 11;   // ★ beta91: + CW, RTTY, PSKW (20 m's CW/RTTY extra slice)
const LEGEND = 'FT8 FT4 FT2 JS8 WSPR JTTY PSK FST4W FST4 Q65 MSK144 CW RTTY';
const styleOf = (m) => STYLE[m] || STYLE[String(m).replace(/[0-9]+$/, '')];   // ★ PSK31 / PSK63 → PSK
const styleSrc = fs.readFileSync(path.join(root, 'src/utils/digiModes.ts'), 'utf8');
for (const [m, s] of Object.entries(STYLE)) if (!styleSrc.includes(`${m}: `) || !styleSrc.includes(`colour: '${s.colour}'`)) { console.log(`   FAIL the test's ${m} style is not digiModes.ts's`); process.exit(1); }

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webspots-'));
for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
const CLIP = path.join(dir, '20m.cu8');
execFileSync(DIGI, ['clip', CLIP, String(RATE), String(CENTRE)], { stdio: 'ignore' });
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'Spots web test', locator: 'IO92nh', adminPass: 'wsp-admin',
  radios: [{ serial: 'wsp', label: 'Test radio', enabled: true, configured: true }] }));
const rtlPort = await freePort(), port = await freePort(), cdp = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE),
                                     '--hf', CLIP, '--hf-centre', String(CENTRE), '--hf-utc'], { stdio: 'ignore' });
await sleep(400);
// ★ The GPU map's files from the repo, laid out AS THE .deb INSTALLS THEM (vibeserver/CMakeLists.txt): directory/public/mapgl
//   plus the style from web/mapkit. ★★ Without the style the server answered 404 for /mapgl/vibemap-style.json, the page
//   fell back to Leaflet, and the GPU map — the renderer every real browser gets — was never tested here (2026-10-27).
const MAPGL = path.join(dir, 'mapgl'); fs.mkdirSync(MAPGL);
for (const n of fs.readdirSync(path.join(root, 'directory/public/mapgl'))) fs.symlinkSync(path.join(root, 'directory/public/mapgl', n), path.join(MAPGL, n));
fs.copyFileSync(path.join(root, 'web/mapkit/vibemap-style.json'), path.join(MAPGL, 'vibemap-style.json'));
const env = { ...process.env, VIBESERVER_MAPGL_DIR: MAPGL, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const logPath = path.join(dir, 'server.log');
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE), '--freq', String(CENTRE), '--mode', 'usb', '--users', '1'],
                  { env, stdio: ['ignore', fs.openSync(logPath, 'w'), fs.openSync(logPath, 'a')] });
const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webspots-edge-'));
let edge = null;
// ★ A watchdog: a CDP call that never answers must FAIL the run, never leave Edge, the server and the fake radio running.
const watchdog = setTimeout(() => { console.log('   FAIL driver: no answer within 300 s');
  for (const c of [edge, srv, rtl]) { try { c?.kill('SIGKILL'); } catch { /* gone */ } }
  try { fs.rmSync(dir, { recursive: true, force: true }); fs.rmSync(prof, { recursive: true, force: true }); } catch { /* best effort */ }
  process.exit(1); }, 300000);
// ★ And a memory ceiling for the driver itself.
const rssGuard = setInterval(() => { if (process.memoryUsage().rss > 1024 * 1024 * 1024) { console.log('   FAIL driver RSS over 1 GB'); clearTimeout(watchdog);
  for (const c of [edge, srv, rtl]) { try { c?.kill('SIGKILL'); } catch { /* gone */ } } process.exit(1); } }, 2000);
try {
  for (let i = 0; i < 150; i++) {
    if (await new Promise((r) => { const c = net.connect(port, '127.0.0.1'); c.on('connect', () => { c.end(); r(true); }); c.on('error', () => r(false)); })) break;
    await sleep(100);
  }
  const H = `http://127.0.0.1:${port}`;
  const st = await fetch(`${H}/vibeserver.json`).then((r) => r.json());
  ok(st.spotsBand === true && (st.spotBands || []).some((b) => b.id === '20m'), `vibeserver.json: spotsBand ${st.spotsBand}, ${(st.spotBands || []).length} bands`);

  edge = spawn(EDGE, ['--headless=new', `--remote-debugging-port=${cdp}`, '--no-first-run', '--no-default-browser-check', '--mute-audio',
    '--disable-audio-output', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', `--user-data-dir=${prof}`, '--window-size=1280,800', 'about:blank'], { stdio: 'ignore' });
  let page = null;
  for (let i = 0; i < 50 && !page; i++) { await sleep(200); page = await fetch(`http://127.0.0.1:${cdp}/json/list`).then((r) => r.json()).then((l) => l.find((t) => t.type === 'page')).catch(() => null); }
  const ws = new WebSocket(page.webSocketDebuggerUrl);
  let id = 0; const pend = new Map(); const errs = [];
  ws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); }
                          if (m.method === 'Runtime.exceptionThrown') errs.push(m.params.exceptionDetails?.exception?.description || 'exception'); };
  await new Promise((r) => { ws.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); ws.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => (await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const until = async (x, ms) => { for (let t = 0; t < ms; t += 250) { if (await ev(x)) return true; await sleep(250); } return !!(await ev(x)); };
  const shot = async (name) => {
    const r = await send('Page.captureScreenshot', { format: 'png' });
    const p = path.join(SHOTS, name);
    fs.writeFileSync(p, Buffer.from(r.result.data, 'base64'));
    return p;
  };
  const trustedClick = async (sel) => {
    const r = JSON.parse(await ev(`JSON.stringify(document.querySelector(${JSON.stringify(sel)})?.getBoundingClientRect() || {x:0,y:0,width:0,height:0})`));
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 800, deviceScaleFactor: 1, mobile: false });
  await send('Page.navigate', { url: `${H}/index.html?join` });
  await sleep(4000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()) && x.offsetParent); if (b) b.click(); return !!b; })()`);
  await until(`!!document.querySelector('#audioGate button')`, 15000);
  await trustedClick('#audioGate button');   // ★ a trusted click starts audio (silent: --mute-audio)
  ok(await until(`!document.getElementById('audioGate') || document.getElementById('audioGate').style.display === 'none' || !document.getElementById('audioGate').isConnected`, 8000),
     'START RADIO pressed (the splash is gone)');
  await sleep(2500);

  const freqHz = async () => {
    const main = await ev(`document.getElementById('mFreq').textContent + '|' + document.getElementById('mFreqFine').textContent`);
    const [a, b] = String(main).split('|'); return Math.round((parseFloat(a) * 1e6) + (parseInt(b || '0', 10) * 10));
  };
  const chan = () => ev(`(() => { const c = document.getElementById('mChan'); return c && !c.hidden ? c.textContent : ''; })()`);

  /* ★★ THE MODE MENU DRAWS NO DEAD WHOLE-RADIO MODES (Stuart, 2026-10-27, his RSP1B: "those dead buttons can be hidden").
   *  ADS-B / ISM / NDB / AIS are drawn exactly where vibeserver.json says the mode can run (true); a refusal (false, with
   *  its reason) and an older server's silence both draw nothing. This server runs at 0.96 MS/s, below ADS-B's 2.4. */
  console.log('── the mode menu: no dead modes ──');
  await ev(`document.getElementById('mMode').click()`);
  ok(await until(`!!document.querySelector('#mModeMenu .mModeOpt')`, 4000), 'the mode menu opened');
  const opts = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#mModeMenu .mModeOpt')].map(b => b.textContent.trim()))`));
  for (const [k, label] of [['ism', 'ISM']]) {
    ok(opts.includes(label) === (st[k] === true), `${label}: ${st[k] === true ? 'can run here — drawn' : `refused or absent (${st[k]}${st[k + 'Why'] ? ': ' + st[k + 'Why'] : ''}) — not drawn`}`);
  }
  // ★★★ beta96 (b96-mapchat menu consolidation) ADS-B, NDB and AIS are rows of ONE AIR & SEA LIVE key: drawn when any can run
  { const any = ['adsb', 'ndb', 'ais'].some((k) => st[k] === true);
    ok(opts.includes('AIR & SEA LIVE') === any && !opts.includes('ADS-B') && !opts.includes('NDB') && !opts.includes('AIS'),
       `AIR & SEA LIVE: ${any ? 'one of ADS-B / NDB / AIS can run here — drawn' : 'none can run — not drawn'} (adsb ${st.adsb}, ndb ${st.ndb}, ais ${st.ais}); no separate keys`); }
  ok(await ev(`!document.querySelector('#mModeMenu .mModeOpt.dis')`), `nothing in the menu is drawn greyed (${opts.join(' ')})`);
  await ev(`(() => { const m = document.getElementById('mModeMenu'); const x = m && [...m.querySelectorAll('button')].find(b => /CLOSE|DONE|✕/.test(b.textContent)); if (x) x.click(); else m?.remove(); })()`);
  await sleep(300);

  console.log('── the two buttons ──');
  ok(await until(`!document.getElementById('spotsBandBtn').hidden`, 8000), 'the BAND SKIMMER is offered (this radio reaches 20 m)');
  // ★★ beta92 (Stuart: "digi band should be called Band Skimmer as it covers cw which is analogue")
  ok(/BAND SKIM/.test(await ev(`document.getElementById('spotsBandBtn').textContent`)) && !/DIGI|DIGITAL/.test(await ev(`document.getElementById('spotsBandBtn').textContent`)),
     `its key says BAND SKIM(MER), never DIGI(TAL): "${await ev(`document.getElementById('spotsBandBtn').textContent.trim()`)}"`);
  ok(await ev(`document.getElementById('spotsBtn').textContent.trim()`) === 'DIGITAL SPOTS: SINGLE MODE', 'the old button is DIGITAL SPOTS: SINGLE MODE');
  ok(!(await ev(`document.getElementById('spotsBandBtn').classList.contains('dis')`)), 'Band is not greyed (the owner has it on)');

  console.log('── BAND ──');
  await ev(`document.getElementById('spotsBandBtn').click()`);
  ok(await until(`document.getElementById('spotsBandBtn').classList.contains('on') && !document.getElementById('spotsBtn').classList.contains('on')`, 3000), 'BAND lit, SINGLE MODE not');
  ok(await until(`/^BAND SKIMMER \u00b7 20 M$/.test(document.getElementById('decTitle').textContent)`, 3000), `the box title: "${await ev(`document.getElementById('decTitle').textContent`)}"`);
  ok(await until(`/20 m BAND/.test((document.getElementById('mChan')||{}).textContent||'')`, 5000), `the readout names the band: "${await chan()}"`);
  ok(await until(`['FT8', 'FT4', 'FT2', 'JS8', 'JTTY', 'PSK31'].every(md => [...document.querySelectorAll('#spotList .sres.spot .mode')].some(m => m.textContent.includes(md)))`, 60000),
     `spots of all SIX modes on the air listed (JTTY and PSK31 among them) (${await ev(`[...document.querySelectorAll('#spotList .sres.spot')].map(r => r.querySelector('.mode').textContent + ' ' + r.querySelector('.call').textContent).join(', ')`)})`);
  const rows = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#spotList .sres.spot')].map(r => ({ mode: r.querySelector('.mode').textContent.replace(/^./, ''), letter: r.querySelector('.mode i').textContent,
      bg: getComputedStyle(r.querySelector('.mode i')).backgroundColor, call: r.querySelector('.call').textContent, band: r.querySelector('.band').textContent })))`));
  const hex = (c) => '#' + (c.match(/\d+/g) || []).slice(0, 3).map((x) => Number(x).toString(16).padStart(2, '0')).join('').toUpperCase();
  ok(rows.length >= 8 && rows.every((r) => styleOf(r.mode) && r.letter === styleOf(r.mode).letter && hex(r.bg) === styleOf(r.mode).colour && r.band === '20m'),
     `every row's MODE column in its mode's colour and letter: ${rows.map((r) => `${r.mode}/${r.letter}/${hex(r.bg)} ${r.call}`).join(', ')}`);
  ok(!rows.some((r) => r.call === 'ZL3LSB'), 'the lower-sideband station is never listed');
  // ★★ beta94 THE MESSAGE (Stuart 11-25, UberSDR's "Message" column): a slotted mode's row shows its decoded text when
  //    EXPANDED, on its own dim line — and never when collapsed; JTTY / PSK (a skimmer's spot) carry none.
  {
    const msgRows = () => ev(`JSON.stringify([...document.querySelectorAll('#spotList .sres.spot')].map(r => ({ mode: r.querySelector('.mode').textContent.replace(/^./, ''),
        call: r.querySelector('.call').textContent, msg: (r.querySelector('.smsg') || {}).textContent ?? null })))`).then(JSON.parse);
    const collapsed = await msgRows();
    ok(!(await ev(`document.getElementById('spotList').classList.contains('expanded')`)) && collapsed.every((r) => r.msg === null),
       `beta94: collapsed, no row has a message line (${collapsed.length} rows)`);
    await ev(`document.getElementById('sfExpand').click()`);
    ok(await until(`[...document.querySelectorAll('#spotList .sres.spot .smsg')].some(m => m.textContent === 'CQ G4ABC IO92')`, 5000), 'beta94: EXPANDED, FT8 G4ABC reads "CQ G4ABC IO92"');
    const ex = await msgRows();
    const want = { G4ABC: 'CQ G4ABC IO92', DL1XYZ: 'CQ DL1XYZ JO31', K1ABC: 'CQ K1ABC FN42', JA1QRS: 'CQ JA1QRS PM95', IU8AAA: 'CQ IU8AAA JN70' };
    const bad = Object.entries(want).filter(([c, m]) => { const r = ex.find((x) => x.call === c); return r && r.msg !== m; });
    ok(bad.length === 0 && ex.filter((r) => want[r.call]).length >= 4, `beta94: FT8 / FT4 / FT2 rows read their own message (${ex.filter((r) => r.msg).map((r) => `${r.mode} ${r.call}: ${r.msg}`).join(' | ')})`);
    ok(ex.filter((r) => r.mode === 'JTTY' || /^PSK/.test(r.mode)).every((r) => r.msg === null), 'beta94: JTTY / PSK rows (a skimmer\'s spot) have no message line — no empty gap');
    const js8 = ex.find((r) => r.mode === 'JS8');
    ok(!js8 || (js8.msg && js8.msg.includes('G4JSN')), `beta94: the JS8 row reads its frame: ${js8 ? js8.msg : '(no JS8 row)'}`);
    const st = JSON.parse(await ev(`JSON.stringify((() => { const m = document.querySelector('#spotList .smsg'), d = m && m.parentElement.querySelector('.sdetail');
        return { c: m && getComputedStyle(m).color, dc: d && getComputedStyle(d).color, after: !!(m && d && (d.compareDocumentPosition(m) & 4)) }; })())`));
    ok(st.c && st.c === st.dc && st.after, `beta94: the message line sits under the detail line, in its dim colour (${st.c})`);
    await ev(`document.getElementById('sfExpand').click()`);
    ok(await until(`!document.querySelector('#spotList .smsg')`, 3000), 'beta94: collapsed again, the message lines go');
  }
  // ★ M7EIW: the time is HH:MM:SS UTC — the slot's start (FT8/JS8 :00/:15/:30/:45; FT4 7.5 s → :00/:07/:15/:22 …;
  //   FT2 3.75 s → :00/:03/:07/:11 within each 15 s)
  const times = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#spotList .sres.spot')].map(r => [r.querySelector('.mode').textContent.replace(/^./, ''), r.querySelector('.t').textContent]))`));
  const onGrid = (m, t) => { const sec = Number(t.slice(6)) % 15; return m === 'FT8' || m === 'JS8' ? sec === 0 : m === 'FT4' ? sec === 0 || sec === 7 : m === 'FT2' ? [0, 3, 7, 11].includes(sec) : true; };
  ok(times.length >= 6 && times.every(([m, t]) => /^\d\d:\d\d:\d\d$/.test(t) && onGrid(m, t)),
     `every row's time is HH:MM:SS on its mode's slot grid: ${times.map(([m, t]) => m + ' ' + t).join(', ')}`);
  // ★★ V12 BAND GOVERNOR: a chip per mode in the box header — its letter in its colour, and what it is doing
  ok(await until(`document.querySelectorAll('#spotModeChips .smc').length === ${CHIPS_20M} && !document.getElementById('spotModeChips').hidden`, 20000),
     `the mode chips: ${await ev(`[...document.querySelectorAll('#spotModeChips .smc')].map(c => c.textContent).join(' · ')`)}`);
  const chips = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#spotModeChips .smc')].map(c => ({ m: c.dataset.mode, st: c.className.replace('smc ', ''),
      l: c.querySelector('i').textContent, bg: getComputedStyle(c.querySelector('i')).backgroundColor, t: c.title })))`));
  ok(chips.every((c) => styleOf(c.m) && c.l === styleOf(c.m).letter && hex(c.bg) === styleOf(c.m).colour && ['active', 'light', 'idle', 'shed', 'off'].includes(c.st) && c.t.length > 8),
     `every chip in its mode's colour and letter, with a state and its words (${chips.map((c) => c.m + ':' + c.st).join(' ')})`);
  ok(chips.some((c) => c.m === 'FT8' && (c.st === 'active' || c.st === 'light')) && chips.some((c) => c.m === 'WSPR' && c.st === 'idle'),
     'FT8 (stations on air) decoding, WSPR (nothing in its window) idle');
  const shotBand = await shot('spots-band-desktop.png');

  /* ★★ THE BOX HEADER (Stuart, 2026-10-27: "i also cannot scroll the header" — Band's mode chips ran off the end of a
   *  560 px box, which only became a scroller below 420 px, so they, MINIMISE and ✕ were cut off; and "the header needs
   *  a map button too"). At a wide window AND a phone: the row is a scroller, the title is one line, a WHEEL, the ›
   *  arrow and (phone) a finger all move it, the last control (✕) can be scrolled into the box, and MAP is there and
   *  opens the spots map. Screenshots go to SHOTS. */
  console.log('── the box header scrolls; MAP in it ──');
  /** A CDP call with a deadline: null if the browser has not answered by then (never hang the run). */
  const sendT = (method, params, ms) => Promise.race([send(method, params), sleep(ms).then(() => null)]);
  // ★ A HIDDEN headless page runs no smooth scroll and no scroll gesture (visibilityState was 'hidden' here): bring it
  //   to the front, or the › arrow and a finger drag "fail" for a reason that is the browser's, not the page's.
  await sendT('Page.bringToFront', {}, 5000);
  await sendT('Emulation.setFocusEmulationEnabled', { enabled: true }, 5000);
  await sleep(300);
  const head = async () => JSON.parse(await ev(`JSON.stringify((() => { const h = document.getElementById('decBoxHead'), b = document.getElementById('decBox').getBoundingClientRect(),
      t = document.getElementById('decTitle').getBoundingClientRect(), x = document.getElementById('decHide').getBoundingClientRect(), m = document.getElementById('sfMap');
      return { ox: getComputedStyle(h).overflowX, sw: h.scrollWidth, cw: h.clientWidth, sl: h.scrollLeft, titleH: t.height, lineH: parseFloat(getComputedStyle(document.getElementById('decTitle')).lineHeight) || 16,
               xIn: x.left >= b.left - 1 && x.right <= b.right + 1, map: !!m && !m.hidden && !!m.offsetParent, boxW: b.width,
               mid: { x: (h.getBoundingClientRect().left + h.getBoundingClientRect().right) / 2, y: (h.getBoundingClientRect().top + h.getBoundingClientRect().bottom) / 2 } }; })())`));
  const headerAt = async (w, h, mobile, tag) => {
    await send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: mobile ? 2 : 1, mobile });
    await send('Emulation.setTouchEmulationEnabled', { enabled: mobile, maxTouchPoints: mobile ? 5 : 1 });
    await sleep(1200);
    await ev(`document.getElementById('decBoxHead').scrollLeft = 0`);
    await sleep(200);
    let s = await head();
    ok(s.ox === 'auto' && s.sw > s.cw + 20, `${tag}: the header is a scroller and has more than fits (box ${Math.round(s.boxW)} px, row ${s.sw} > ${s.cw})`);
    ok(s.titleH <= s.lineH * 1.5, `${tag}: the title is one line (${Math.round(s.titleH)} px; it stood one word per line)`);
    ok(s.map, `${tag}: MAP is in the header (spots with grids are listed)`);
    await shot(`spots-header-${w}.png`);
    if (!mobile) {
      // ★ The wheel as a page event: headless Edge's Input.dispatchMouseEvent 'mouseWheel' never answered here (it waits
      //   for a compositor ack), and a hung driver is worse than a narrower test. The handler is what is under test.
      await ev(`document.getElementById('decBoxHead').dispatchEvent(new WheelEvent('wheel', { deltaY: 240, bubbles: true, cancelable: true }))`);
      await sleep(300);
      const s2 = await head();
      ok(s2.sl > 50, `${tag}: a mouse wheel scrolls it sideways (scrollLeft 0 → ${Math.round(s2.sl)})`);
      await ev(`document.getElementById('decBoxHead').scrollLeft = 0`);
      // ★ A trackpad's sideways swipe: the browser's own scrolling, which only works on a real scroll container.
      const g = await sendT('Input.synthesizeScrollGesture', { x: Math.round(s.mid.x), y: Math.round(s.mid.y), xDistance: -240, yDistance: 0, gestureSourceType: 'mouse', speed: 1600 }, 15000);
      await sleep(400);
      if (g === null) console.log(`   (not run — ${tag}: the browser did not answer a sideways scroll gesture)`);
      else ok((await head()).sl > 50, `${tag}: a sideways (trackpad) scroll moves it (scrollLeft ${Math.round((await head()).sl)})`);
    } else {
      // ★ A real finger through the input pipeline: down, eight moves leftward, up.
      const fy = Math.round(s.mid.y), fx0 = Math.round(s.mid.x + 120);
      await sendT('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x: fx0, y: fy }] }, 5000);
      for (let i = 1; i <= 8; i++) { await sendT('Input.dispatchTouchEvent', { type: 'touchMove', touchPoints: [{ x: fx0 - i * 30, y: fy }] }, 5000); await sleep(16); }
      await sendT('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] }, 5000);
      await sleep(400);
      ok((await head()).sl > 50, `${tag}: a finger drag scrolls it (scrollLeft ${Math.round((await head()).sl)})`);
    }
    await ev(`document.getElementById('decBoxHead').scrollLeft = 0`);
    await sleep(300);
    const arrDiag = await ev(`(() => { const a = document.querySelector('.decHeadArr.right'), r = a.getBoundingClientRect(), e = document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2);
        return document.getElementById('decHeadWrap').className + ' disp=' + getComputedStyle(a).display + ' at=' + (e ? e.tagName + '.' + e.className + '#' + e.id : 'none'); })()`);
    await trustedClick('.decHeadArr.right');
    await sleep(1500);
    ok((await head()).sl > 50, `${tag}: the › arrow scrolls it (scrollLeft ${Math.round((await head()).sl)}; ${arrDiag})`);
    await ev(`(() => { const h = document.getElementById('decBoxHead'); h.scrollLeft = h.scrollWidth; })()`);
    await sleep(300);
    ok((await head()).xIn, `${tag}: scrolled to the end, ✕ (the last control) is inside the box`);
    await shot(`spots-header-${w}-end.png`);
    await ev(`document.getElementById('decBoxHead').scrollLeft = 0`);
  };
  await headerAt(1440, 900, false, '1440 px');
  await headerAt(375, 812, true, '375 px');
  // ★ The listener's control colours (MENU › CONTROLS): a green key, white text, fully solid — MAP must match its neighbours.
  await ev(`(() => { const c = (id, i) => document.querySelectorAll('#' + id + ' button')[i]?.click(); c('ctlBtnSw', 1); c('ctlFontSw', 1);
      const s = document.getElementById('ctlSolid'); s.value = '100'; s.dispatchEvent(new Event('input', { bubbles: true })); })()`);
  await sleep(500);
  ok(await ev(`(() => { const a = getComputedStyle(document.getElementById('sfMap')), b = getComputedStyle(document.getElementById('sfAge'));
      return a.backgroundColor === b.backgroundColor && a.color === b.color && a.borderColor === b.borderColor && a.fontFamily === b.fontFamily; })()`),
     'with the listener\'s own control colours, MAP looks exactly like its neighbours (same background, text, border, font)');
  await shot('spots-header-375-colours.png');
  await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });
  await send('Emulation.setTouchEmulationEnabled', { enabled: false });
  await sleep(800);
  await shot('spots-header-1440-colours.png');
  await ev(`document.getElementById('ctlReset').click()`);
  // ★ MAP in the header opens the spots map (a real click: the browser lets only a gesture open a window).
  {
    const before2 = new Set((await fetch(`http://127.0.0.1:${cdp}/json/list`).then((r) => r.json())).map((t) => t.id));
    await trustedClick('#sfMap');
    let t2 = null;
    for (let i = 0; i < 40 && !t2; i++) { await sleep(250); t2 = (await fetch(`http://127.0.0.1:${cdp}/json/list`).then((r) => r.json())).find((t) => t.type === 'page' && !before2.has(t.id)); }
    ok(!!t2, `the header's MAP opened the spots map${t2 ? ` ("${t2.title || t2.url}")` : ''}`);
    if (t2) await fetch(`http://127.0.0.1:${cdp}/json/close/${t2.id}`).catch(() => {});
  }
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 800, deviceScaleFactor: 1, mobile: false });
  await sleep(800);

  console.log('── the arrows step bands ──');
  await trustedClick('#mVfoUp');
  ok(await until(`/17 m BAND/.test((document.getElementById('mChan')||{}).textContent||'')`, 5000), `▲: 17 m ("${await chan()}")`);
  const f17 = await freqHz();
  const b17 = st.spotBands.find((b) => b.id === '17m');
  ok(b17 && Math.abs(f17 - b17.hz) <= 20, `the dial is 17 m's centre (${f17} vs ${b17 && b17.hz})`);
  await trustedClick('#mVfoDown');
  ok(await until(`/20 m BAND/.test((document.getElementById('mChan')||{}).textContent||'')`, 5000), `▼: back to 20 m ("${await chan()}")`);
  ok(Math.abs((await freqHz()) - CENTRE) <= 20, `the dial is 20 m's centre again (${await freqHz()})`);
  {   // ★★ V12 hop keys (2026-11-03): the current band bold over the glyph, the band either side on its arrow — names only
    const ids = st.spotBands.map((b) => b.id), i20 = ids.indexOf('20m');
    const nm = (b) => b ? b.name.replace(/\s+/g, '') : '';
    const want = { cur: '20m', d: nm(st.spotBands[i20 - 1]), u: nm(st.spotBands[i20 + 1]) };
    const lab = JSON.parse(await ev(`JSON.stringify({ cur: document.getElementById('mTuneCur')?.textContent, hid: document.getElementById('mTuneCur')?.hidden,
      d: document.getElementById('mStepCapD')?.textContent, u: document.getElementById('mStepCapU')?.textContent,
      say: document.getElementById('mTuneGlyph')?.getAttribute('aria-label') })`));
    ok(lab.cur === want.cur && lab.hid === false, `the current band over the glyph: ${lab.cur}`);
    ok(lab.d === want.d && lab.u === want.u, `the arrows name the bands either side: ${lab.d} ‹ › ${lab.u} (want ${want.d} ‹ › ${want.u})`);
    ok(lab.say === `Band 20m. Previous ${want.d || 'none'}, next ${want.u || 'none'}`, `spoken: ${lab.say}`);
  }

  console.log('── the map, coloured by mode — opened, closed and opened AGAIN ──');
  // ★★ 2026-10-27 (Stuart, the app's DIGITAL SPOTS MAP: "dots are missing their numbers, i saw them once but then never
  //    again"): the letters are asserted as RENDERED (queryRenderedFeatures on the letter layer — glyphs loaded and
  //    drawn), not only as a layer that exists, and on a SECOND opening of the map too. The renderer's scripts must
  //    carry their content revision (?r=), so a browser cannot run a cached day-old vibemapgl-compat.js.
  for (let round = 1; round <= 2; round++) {
  const before = new Set((await fetch(`http://127.0.0.1:${cdp}/json/list`).then((r) => r.json())).map((t) => t.id));
  // ★ As a user gesture (CDP userGesture): window.open needs the user's activation, and a plain scripted click only
  //   had it the first time (the START press's activation, consumed by the first popup).
  await send('Runtime.evaluate', { expression: `document.getElementById('mapBtn').click()`, userGesture: true });
  let mapT = null;
  for (let i = 0; i < 40 && !mapT; i++) { await sleep(250); mapT = (await fetch(`http://127.0.0.1:${cdp}/json/list`).then((r) => r.json())).find((t) => t.type === 'page' && !before.has(t.id)); }
  ok(!!mapT, `map #${round}: the map window opened`);
  if (mapT) {
    const mws = new WebSocket(mapT.webSocketDebuggerUrl);
    let mid = 0; const mp = new Map();
    mws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && mp.has(m.id)) { mp.get(m.id)(m); mp.delete(m.id); } };
    await Promise.race([new Promise((r) => { mws.onopen = r; }), sleep(5000)]);
    const msend = (method, params = {}) => Promise.race([new Promise((res) => { const i = ++mid; mp.set(i, res); mws.send(JSON.stringify({ id: i, method, params })); }),
                                                         sleep(10000).then(() => ({}))]);
    const mev = async (x) => (await msend('Runtime.evaluate', { expression: x, returnByValue: true })).result?.result?.value;
    for (let i = 0; i < 40; i++) { if (await mev(`typeof spots !== 'undefined' && document.querySelectorAll('.trkKey .lrow[data-mode]').length >= 11`)) break; await sleep(250); }
    const pts = JSON.parse(await mev(`JSON.stringify(spots.map(s => ({ m: s.mode, c: s.colour, l: s.letter })))`) || '[]');
    ok(pts.length >= 3 && pts.every((p) => styleOf(p.m) && p.c.toUpperCase() === styleOf(p.m).colour && p.l === styleOf(p.m).letter),
       `map #${round}: every marker is its MODE's colour and letter (${pts.map((p) => `${p.m}:${p.c}:${p.l}`).join(' ')})`);
    if (round === 1) {
      const legend = JSON.parse(await mev(`JSON.stringify([...document.querySelectorAll('.trkKey .lrow[data-mode]')].map(r => ({ m: r.dataset.mode, l: r.querySelector('.mk').textContent, bg: getComputedStyle(r.querySelector('.mk')).backgroundColor })))`) || '[]');
      ok(legend.map((x) => x.m).join(' ') === LEGEND && legend.every((x) => x.l === STYLE[x.m].letter && hex(x.bg) === STYLE[x.m].colour),
         `the KEY (MAP CONTROLS) lists the server's modes with their colours and letters (${legend.map((x) => `${x.m}/${x.l}/${hex(x.bg)}`).join(' ')})`);
      ok(await mev(`[...document.querySelectorAll('.trkCard2[data-card="stats"] .stTab')].map(b => b.textContent).includes('FT8')`), 'STATS: a tab per MODE (b97 the card system)');
      // ★★ beta90 THE DIGI MODES MAP: the server's station store answered (the window keys), one layer = no layer keys,
      //    the scale bar, and the store itself holds the stations this listener's Band run heard (origin live)
      ok(await mev(`[...document.querySelectorAll('.trkCard2[data-card="map"] [data-rng]')].map(b => b.textContent).join(' ') === '1H 24H 7D 30D ALL THIS SESSION'`),
         'beta90: the time window keys (1H 24H 7D 30D ALL) — the server keeps stations — and beta96 THIS SESSION (a map on a radio)');
      ok(await mev(`document.querySelector('.mDock[data-dock="layers"]').hidden === true`), 'beta90: one layer (no APRS here) draws no LAYERS chip');
      ok(/VibeSDR — Amateur Map/.test(await mev(`document.title`) || ''), 'beta90: titled Amateur Map (the DIGI MODES MAP grown, beta96 adcc50806)');
      // ★ b97-integrate: the scale is the MAP CARDS' chip (.mScaleBody) now — no MapLibre / Leaflet scale control (as test-web-ais-aprs, 9f8ae2c9b)
      const sc = await mev(`[...document.querySelectorAll('.mScaleBody, .maplibregl-ctrl-scale, .leaflet-control-scale-line')].map(e => e.textContent).join(' | ')`);
      ok(/km/.test(sc || ''), `beta90: a scale bar (${sc})`);
      const st = await fetch(`http://127.0.0.1:${port}/vibeserver/stations.json?window=1h`).then((r) => r.json()).catch(() => null);
      ok(st && st.total >= 3 && st.stations.every((x) => /^[A-Z0-9/]+$/.test(x.call) && (x.src & 2)), `beta90: /vibeserver/stations.json holds the stations heard, from a listener (${st && st.total} stations, src ${st && [...new Set(st.stations.map((x) => x.src))].join(',')})`);
      const inc = await fetch(`http://127.0.0.1:${port}/vibeserver/stations.json?window=1h&since=${(st && st.now || 0) + 3600}`).then((r) => r.json()).catch(() => null);
      ok(inc && inc.count === 0 && inc.total === st.total, `beta90: a live poll (since=) sends only what changed (${inc && inc.count} of ${inc && inc.total})`);
    }
    // ★ On the GPU map the letter rides the circle layer (vibemapgl-compat 'lc-circle-labels'); on the Leaflet fallback (no
    //   WebGL 2 in this headless browser) small DOM letters ride above the circles.
    const glKit = await mev(`typeof GL !== 'undefined' && !!GL`);
    for (let i = 0; glKit && i < 40; i++) { if (await mev(`typeof vm !== 'undefined' && !!vm && !!vm.map && !!vm.map.getLayer('lc-circle-labels')`)) break; await sleep(250); }
    const gl = glKit && await mev(`typeof vm !== 'undefined' && !!vm && !!vm.map && !!vm.map.getLayer('lc-circle-labels')`);
    if (glKit) {
      ok(gl, `map #${round}: GPU map: the letter layer (lc-circle-labels) is on the map`);
      const srcs = JSON.parse(await mev(`JSON.stringify([...document.querySelectorAll('script[src*="/mapgl/vendor/"]')].map(s => s.getAttribute('src')))`) || '[]');
      ok(srcs.length >= 4 && srcs.every((u) => /\?r=[0-9a-f]{10}$/.test(u)), `map #${round}: the renderer's scripts carry their content revision (${srcs.map((u) => u.replace(/^.*\/vendor\//, '')).join(' ')})`);
      // ★★ RENDERED: the symbol layer placed a glyph for every circle that is on screen (fonts fetched and drawn).
      let drawn = [], onScreen = 0;
      for (let i = 0; i < 40; i++) {
        drawn = JSON.parse(await mev(`JSON.stringify(vm.map.queryRenderedFeatures({ layers: ['lc-circle-labels'] }).map(f => f.properties.label))`) || '[]');
        onScreen = await mev(`vm.map.queryRenderedFeatures({ layers: ['lc-circles'] }).length`) || 0;
        if (onScreen > 0 && drawn.length >= onScreen) break;
        await sleep(250);
      }
      ok(onScreen >= 3 && drawn.length >= onScreen && drawn.every((l) => Object.values(STYLE).some((st) => st.letter === l) || /^\d+k?$/.test(String(l))),   // ★ or a cluster's count (d53dd6d66)
         `map #${round}: GPU map: a letter is DRAWN on every circle in view (${drawn.length} letters on ${onScreen} circles: ${[...new Set(drawn)].join(' ')})`);
      // ★ The circles as DRAWN (the source's private _data is not a stable shape across MapLibre versions; this check had
      //   never run until the GPU map came up in this test, and failed on it).
      const feats = JSON.parse(await mev(`JSON.stringify(vm.map.queryRenderedFeatures({ layers: ['lc-circles'] }).map(f => [f.properties.fillColor, f.properties.label, f.properties.labelColor]))`) || '[]');
      // ★★ 12-12 (d53dd6d66, Stuart): spots close together gather into a numbered CLUSTER badge below zoom 7 (digiMapShared
      //    digiClusterStyle: fill #ece6d2, the count as its label) — a badge is not a mode's circle; every other circle is.
      const isCluster = ([c, l]) => String(c).toUpperCase() === '#ECE6D2' && /^\d+k?$/.test(String(l));
      const modeFeats = feats.filter((f) => !isCluster(f));
      ok(modeFeats.length >= 3 && modeFeats.every(([c, l]) => Object.values(STYLE).some((st) => st.colour === String(c).toUpperCase() && st.letter === l)),
         `map #${round}: GPU map: every circle carries its mode's fill and letter, cluster badges aside (${feats.map((f) => f.join('/')).join(' ')})`);
    } else {
      const ls = JSON.parse(await mev(`JSON.stringify([...document.querySelectorAll('.mkl b')].map(b => [b.textContent, getComputedStyle(b).color]))`) || '[]');
      ok(ls.length >= 3 && ls.every(([l]) => Object.values(STYLE).some((st) => st.letter === l)), `map #${round}: Leaflet fallback: each marker carries its mode's letter (${ls.map((x) => x[0]).join(' ')})`);
    }
    const r = await msend('Page.captureScreenshot', { format: 'png' });
    if (r.result) fs.writeFileSync(path.join(SHOTS, `spots-map-by-mode${round === 1 ? '' : '-2'}.png`), Buffer.from(r.result.data, 'base64'));
    mws.close();
    await fetch(`http://127.0.0.1:${cdp}/json/close/${mapT.id}`).catch(() => {});
    await sleep(800);
  }
  }

  console.log('── phone width, 390 px ──');
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await sleep(1500);
  const fit = JSON.parse(await ev(`JSON.stringify({ doc: document.documentElement.scrollWidth,
    rowMax: Math.max(0, ...[...document.querySelectorAll('#spotList .sres.spot')].map(r => r.getBoundingClientRect().right)),
    rows: document.querySelectorAll('#spotList .sres.spot').length })`));
  ok(fit.doc <= 391 && fit.rowMax <= 391 && fit.rows >= 1, `nothing scrolls sideways (page ${fit.doc}, rows end ${Math.round(fit.rowMax)} px, ${fit.rows} rows)`);
  const shotPhone = await shot('spots-band-phone.png');
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 800, deviceScaleFactor: 1, mobile: false });

  console.log('── back to SINGLE MODE ──');
  await ev(`document.getElementById('spotsBtn').click()`);
  ok(await until(`document.getElementById('spotsBtn').classList.contains('on') && !document.getElementById('spotsBandBtn').classList.contains('on')`, 3000), 'SINGLE MODE lit, BAND not');
  ok(await ev(`document.getElementById('spotModeChips').hidden`), 'Single: the mode chips are gone (they are Band\'s)');
  ok(await until(`!/BAND/.test((document.getElementById('mChan')||{}).textContent||'') && document.getElementById('decTitle').textContent.includes('DIGITAL SPOTS') && !/BAND/.test(document.getElementById('decTitle').textContent)`, 8000),
     `the readout no longer names a band ("${await chan()}"); the box is "${await ev(`document.getElementById('decTitle').textContent`)}"`);
  await trustedClick('#mVfoUp');
  await sleep(600);
  ok(Math.abs((await freqHz()) - CENTRE) < 20000, `▲ in Single tunes by the step again, not a band (${await freqHz()})`);
  ok(/digital spots: Band started/.test(fs.readFileSync(logPath, 'utf8')) && /digital spots: Single mode started/.test(fs.readFileSync(logPath, 'utf8')),
     'the server ran Band, then Single');
  ok(errs.length === 0, `no exception on the page${errs.length ? ': ' + errs.slice(0, 2).join(' | ') : ''}`);
  console.log(`   screenshots: ${[shotBand, path.join(SHOTS, 'spots-map-by-mode.png'), shotPhone].join('  ')}`);
} finally {
  clearTimeout(watchdog); clearInterval(rssGuard);
  try { edge?.kill('SIGTERM'); } catch {}
  srv.kill('SIGTERM'); rtl.kill('SIGTERM');
  await sleep(300);
  fs.rmSync(dir, { recursive: true, force: true });
  fs.rmSync(prof, { recursive: true, force: true });
}
console.log(`\n${fail ? '✗' : '✓'} test-web-spots: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
