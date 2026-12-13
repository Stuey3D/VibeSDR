// test-web-ism.mjs — the web client's ISM mode against the REAL server (fake rtl_tcp replaying `test-ism --write-clip`),
// in headless Edge with --mute-audio (tests are silent): START, the demodulator menu's ISM entry, the device box with the
// readable lines, the readout naming the band, the arrows stepping BANDS (▶ → 868, clamped at the top), the zoom held,
// a typed frequency, EXIT ISM giving the dial back. Screenshots to $TMPDIR/vibesdr-ism-*.png.
//   VIBESERVER_BIN=…/vibeserver VIBE_ISM_CLIP=…/clip.u8 node scripts/test-web-ism.mjs
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '', CLIP = process.env.VIBE_ISM_CLIP || '';
const CLIP868 = process.env.VIBE_WMBUS_CLIP || '';   // ★ V12 wM-Bus meters on the 868 band (test-wmbus --write-clip)
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
if (!BIN || !fs.existsSync(BIN) || !CLIP || !fs.existsSync(CLIP) || !fs.existsSync(EDGE)) { console.log('   not run — VIBESERVER_BIN, VIBE_ISM_CLIP and Edge needed'); process.exit(3); }
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-webism-'));
// ★ The browser profile (~0.5 GB) never outlives the run — a failed or timed-out run keeps its logs, not Edge's cache
//   (53 kept waterfall-history runs held 25 GB of /var/folders, 2026-10-31).
process.on('exit', () => { try { fs.rmSync(path.join(dir, 'edge'), { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {} });
for (const d of ['data', 'run', 'edge']) fs.mkdirSync(path.join(dir, d));
fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({ configured: true, name: 'ISM web test', locator: 'IO92nh', adminPass: 'ism-web-admin',
  radios: [{ serial: 'ism-web', label: 'Test radio', enabled: true, configured: true, users: 1 }] }));
const rtlPort = await freePort(), port = await freePort(), dbg = await freePort();
const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', '2400000', '--ism', CLIP,
                                     ...(CLIP868 && fs.existsSync(CLIP868) ? ['--ism868', CLIP868] : [])], { stdio: 'ignore' });
await sleep(400);
const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'), VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', '2400000', '--freq', '96100000', '--mode', 'wfm', '--users', '1'],
                  { env, stdio: ['ignore', fs.openSync(path.join(dir, 'server.log'), 'w'), 'ignore'] });
const edge = spawn(EDGE, ['--headless=new', '--mute-audio', '--disable-audio-output', `--remote-debugging-port=${dbg}`, '--no-first-run', '--no-default-browser-check',
  `--user-data-dir=${path.join(dir, 'edge')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' });
let wsC;
try {
  await sleep(3000);
  const list = await (await fetch(`http://127.0.0.1:${dbg}/json/list`)).json();
  wsC = new WebSocket(list.find((t) => t.type === 'page').webSocketDebuggerUrl);
  let id = 0; const pend = new Map();
  wsC.onmessage = (e) => { const m = JSON.parse(e.data); if (m.id && pend.has(m.id)) { pend.get(m.id)(m); pend.delete(m.id); } };
  await new Promise((r) => { wsC.onopen = r; });
  const send = (method, params = {}) => new Promise((res) => { const i = ++id; pend.set(i, res); wsC.send(JSON.stringify({ id: i, method, params })); });
  const ev = async (x) => { const r = await send('Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
  const shot = async (name) => { const s = await send('Page.captureScreenshot', { format: 'png' }); const f = path.join(os.tmpdir(), `vibesdr-ism-${name}.png`); fs.writeFileSync(f, Buffer.from(s.result.data, 'base64')); return f; };
  const until = async (x, ms) => { for (let i = 0; i < ms / 250; i++) { if (await ev(x)) return true; await sleep(250); } return false; };
  await send('Page.enable'); await send('Runtime.enable');
  await send('Page.navigate', { url: `http://127.0.0.1:${port}/` });
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  // the landing page's START (the radio list), then the receiver's START RADIO gate
  await until(`!![...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim()))`, 15000);
  await ev(`(() => { const b = [...document.querySelectorAll('button')].find(x => /^START$/i.test(x.textContent.trim())); b && b.click(); return !!b; })()`);
  await until(`!!document.querySelector('#audioGate button')`, 15000);
  {   // ★ a TRUSTED click (the gate starts audio, which a script's .click() may not)
    const r = JSON.parse(await ev(`JSON.stringify(document.querySelector('#audioGate button').getBoundingClientRect())`));
    const x = r.x + r.width / 2, y = r.y + r.height / 2;
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', clickCount: 1 });
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', clickCount: 1 });
  }
  ok(await until(`!document.getElementById('audioGate') || document.getElementById('audioGate').style.display === 'none' || !document.getElementById('audioGate').isConnected`, 8000), 'START RADIO pressed');
  await sleep(2500);
  await ev(`document.getElementById('mMode')?.click()`);
  await sleep(700);
  const opts = await ev(`[...document.querySelectorAll('.mModeOpt')].map(b => b.textContent.trim()).join(',')`);
  ok(/\bISM\b/.test(opts || ''), `the demodulator menu offers ISM: ${opts}`);
  await ev(`(() => { const b = [...document.querySelectorAll('.mModeOpt')].find(x => x.textContent.trim() === 'ISM'); b && b.click(); return !!b; })()`);
  ok(await until(`!!document.getElementById('ismBox') && !document.getElementById('ismBox').hidden`, 6000), 'the ISM box opens');
  ok(await until(`document.querySelectorAll('#ismList .ismRow').length >= 4`, 20000), `four devices listed: ${await ev(`[...document.querySelectorAll('#ismList .ismTxt')].map(x => x.textContent).join(' | ')`)}`);
  // ★ beta92 (Stuart 11-23): each row's SNR in dB, coloured red / amber / green by strength
  //   ★ beta96 the colour is the shared chip inside .ismSnr (src/utils/snrColour.ts snrChipHtml: .snrChip red|amber|green)
  { const sn = JSON.parse(await ev(`JSON.stringify([...document.querySelectorAll('#ismList .ismRow .ismSnr .snrChip')].map(e => [e.textContent, e.className]))`) || '[]');
    ok(sn.length > 0 && sn.some(([t, c]) => /^−?\d+ dB$/.test(t) && /\b(red|amber|green)\b/.test(c)), `rows carry a coloured SNR (${JSON.stringify(sn.slice(0, 3))})`); }
  const band = await ev(`document.getElementById('ismBandName')?.textContent`);
  ok(band === '433.92 MHz ISM', `the box names the band: ${band}`);
  const card = await ev(`(document.getElementById('mFreq')?.textContent || '') + ' / ' + (document.getElementById('mChan')?.textContent || '')`);
  ok(/433\.920/.test(card || '') && /ISM 433/.test(card || ''), `the readout shows the band: ${card}`);
  ok(await ev(`document.getElementById('mZoomIn')?.disabled === true`), 'zoom is held');
  // ★★ beta94 THE ISM AUTO CHIP (Stuart 11-24: the AGC chip went blank in ISM): ISM's own gain, where the AGC chip sits
  ok(await until(`/^ISM AUTO \\d+\\.\\d dB/.test(document.getElementById('ovlChip')?.textContent || '') && document.getElementById('ovlChip').classList.contains('set')`, 6000),
     `the chip says ISM's gain: "${await ev(`document.getElementById('ovlChip')?.textContent`)}"`);
  // ★★ beta94 UNIDENTIFIED: the chip, its list (described bursts / steady carriers, or the empty words), no IQ link for a listener
  await ev(`document.querySelector('#ismChips [data-k="unk"]')?.click()`);
  await sleep(400);
  { const u = JSON.parse(await ev(`JSON.stringify({ chip: document.querySelector('#ismChips [data-k="unk"]')?.textContent, rows: document.querySelectorAll('#ismList .ismRow.k-unk, #ismList .ismRow.k-steady').length,
        empty: document.querySelector('#ismList .ismEmpty')?.textContent || '', iq: document.querySelectorAll('#ismList .ismIq').length, first: document.querySelector('#ismList .ismTxt')?.textContent || '' })`) || '{}');
    ok(u.chip === 'UNIDENTIFIED' && (u.rows > 0 ? /^(OOK|FSK|\d)/.test(u.first) : /Nothing unidentified/.test(u.empty)), `UNIDENTIFIED lists what was not named: ${u.rows} rows, "${u.first || u.empty}"`);
    ok(u.iq === 0, 'a listener gets no IQ link'); }
  await ev(`document.querySelector('#ismChips [data-k="all"]').click()`);
  console.log('   screenshot', await shot('433'));
  // ★ phone width too (no visible polish gaps): the box must fit with a 16 px gutter
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await sleep(1200);
  const fit = JSON.parse(await ev(`JSON.stringify(document.getElementById('ismBox').getBoundingClientRect())`));
  ok(fit.left >= 15 && fit.right <= 390 - 15, `the box fits a phone: ${Math.round(fit.left)}–${Math.round(fit.right)} of 390`);
  const deckTop = await ev(`Math.min(...['mFreqBox','mVfoDown','mVfoUp','mZoomIn'].map(i => document.getElementById(i)?.getBoundingClientRect().top ?? 1e9))`);
  ok(fit.bottom <= deckTop, `…and clears the control deck: box bottom ${Math.round(fit.bottom)}, deck top ${Math.round(deckTop)}`);
  console.log('   screenshot', await shot('phone'));
  await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  await sleep(800);
  await ev(`(() => { document.getElementById('ismBands')?.click(); const r = document.querySelector('#ismBandList .ismBandRow[data-id="868"]'); r?.click(); return !!r; })()`);   // ★ beta72: BANDS → 868 by its row (the box's ◀ ▶ are gone; 479–867 now sit between 433 and 868)
  ok(await until(`document.getElementById('ismBandName')?.textContent === '868 MHz SRD'`, 6000), `BANDS → 868, a jump of four: ${await ev(`document.getElementById('ismBandName')?.textContent`)}`);
  ok(await ev(`document.querySelectorAll('#ismList .ismRow').length >= 4`), 'the list is kept across the step');
  if (CLIP868 && fs.existsSync(CLIP868)) {
    // ★★ V12 wM-Bus: the METER chip, the meter rows (serial shown), a tap opens the detail; desktop and 390 px
    ok(await until(`[...document.querySelectorAll('#ismList .ismRow.k-meter')].length >= 2`, 15000),
       `meters listed: ${await ev(`[...document.querySelectorAll('#ismList .ismRow.k-meter .ismTxt')].map(x => x.textContent).join(' | ')`)}`);
    ok(await ev(`!!document.querySelector('#ismChips [data-k="meter"]') && document.querySelector('#ismChips [data-k="meter"]').textContent === 'METER'`), 'the METER chip');
    await ev(`document.querySelector('#ismChips [data-k="meter"]').click()`);
    await sleep(300);
    const rowsM = await ev(`[...document.querySelectorAll('#ismList .ismRow')].map(r => r.className.includes('k-meter') ? 'm' : 'x').join('')`);
    ok(/^m+$/.test(rowsM || ''), `the METER filter shows meters only: ${rowsM}`);
    const sen = await ev(`[...document.querySelectorAll('#ismList .ismTxt')].map(x => x.textContent).find(t => t.includes('12345678')) || ''`);
    ok(sen.startsWith('Water meter · Sensus · 12345678 · v0x68 · encrypted (AES)'), `the Sensus row: ${sen}`);
    ok(/868\.95 not covered/.test(await ev(`document.getElementById('ismStat').textContent`)) === false && /\d+ meters?/.test(await ev(`document.getElementById('ismStat').textContent`)),
       `the status counts meters: ${await ev(`document.getElementById('ismStat').textContent`)}`);
    await ev(`[...document.querySelectorAll('#ismList .ismRow.k-meter')].find(r => r.textContent.includes('87654321'))?.click()`);
    ok(await until(`!!document.querySelector('#ismList .ismDetail') && /C1-A · 868\\.9\\d\\d MHz/.test(document.querySelector('#ismList .ismDetail').textContent)
                    && /volume: 123\\.456 m³/.test(document.querySelector('#ismList .ismDetail').textContent)`, 4000),
       `a tap opens the meter's detail: ${await ev(`document.querySelector('#ismList .ismDetail')?.innerText`)}`);
    console.log('   screenshot', await shot('meters'));
    await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
    await sleep(1200);
    const fitM = JSON.parse(await ev(`JSON.stringify(document.getElementById('ismBox').getBoundingClientRect())`));
    const wide = await ev(`Math.max(...[...document.querySelectorAll('#ismList .ismRow')].map(r => r.scrollWidth - r.clientWidth))`);
    ok(fitM.left >= 15 && fitM.right <= 390 - 15 && wide <= 1, `meters at 390 px: box ${Math.round(fitM.left)}–${Math.round(fitM.right)}, rows wrap (overflow ${wide})`);
    console.log('   screenshot', await shot('meters-phone'));
    await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
    await sleep(600);
    await ev(`document.querySelector('#ismChips [data-k="all"]').click()`);
  } else console.log('   (meters not run — set VIBE_WMBUS_CLIP)');
  // the arrows on the card step bands too (nudge)
  await ev(`(() => { const b = document.getElementById('mVfoUp'); if (!b) return 0; b.dispatchEvent(new PointerEvent('pointerdown', { button: 0, bubbles: true, pointerId: 1 })); window.dispatchEvent(new PointerEvent('pointerup', { bubbles: true, pointerId: 1 })); b.click(); return 1; })()`);
  // ★ beta72: above 868 comes the 904.6 world block (US915 FSB2), then the mesh bands
  ok(await until(`document.getElementById('ismBandName')?.textContent === '904.6 MHz LoRa (US FSB2, BR)'`, 6000), `the card's ▶ steps a band: ${await ev(`document.getElementById('ismBandName')?.textContent`)}`);
  ok(await until(`document.getElementById('ismBands')?.hidden === false && !document.getElementById('ismDown') && !document.getElementById('ismUp')`, 3000),
     'the box has BANDS, not ◀ ▶ (beta72)');
  {   // ★★ beta72 BANDS (Stuart 11-13): every band with its region, the current one marked, scrolls on a phone, Escape closes
    await ev(`document.getElementById('ismBands').click()`);
    const L = JSON.parse(await ev(`JSON.stringify((() => { const bl = document.getElementById('ismBandList'); const rows = [...bl.querySelectorAll('.ismBandRow')];
      return { open: !bl.hidden, n: rows.length, cur: rows.filter((r) => r.classList.contains('cur')).map((r) => r.dataset.id),
               reg433: rows.find((r) => r.dataset.id === '433')?.querySelector('.ismBandRegion')?.textContent || '',
               reg904: rows.find((r) => r.dataset.id === '904')?.querySelector('.ismBandRegion')?.textContent || '' }; })())`));
    ok(L.open && L.n >= 17 && L.cur.length === 1 && L.cur[0] === '904', `the list: ${L.n} bands, on ${L.cur}`);
    ok(/Europe/.test(L.reg433) && /USA/.test(L.reg904), `regions shown: 433 "${L.reg433}", 904 "${L.reg904}"`);
    // ★★ 11-21 (Stuart: "ism box starts really tiny which makes choosing a band hard"): open, the box is at its full height
    const H = JSON.parse(await ev(`JSON.stringify({ box: document.getElementById('ismBox').getBoundingClientRect().height, vh: innerHeight, list: document.getElementById('ismBandList').getBoundingClientRect().height })`));
    ok(Math.abs(H.box - 0.44 * H.vh) < 4 && H.list > 0.3 * H.vh, `BANDS open: the box is 44vh (${Math.round(H.box)} of ${H.vh}px), the list ${Math.round(H.list)}px`);
    await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
    await sleep(900);
    await ev(`document.getElementById('ismBands').click()`); await ev(`document.getElementById('ismBands').click()`);   // reopen at the phone's size
    const P = JSON.parse(await ev(`JSON.stringify((() => { const bl = document.getElementById('ismBandList'), box = document.getElementById('ismBox').getBoundingClientRect(), r = bl.getBoundingClientRect();
      return { scrolls: bl.scrollHeight > bl.clientHeight + 4, inBox: r.left >= box.left - 1 && r.right <= box.right + 1 && r.bottom <= box.bottom + 1,
               curSeen: (() => { const c = bl.querySelector('.cur').getBoundingClientRect(); return c.top >= r.top - 1 && c.bottom <= r.bottom + 1; })() }; })())`));
    ok(P.scrolls && P.inBox && P.curSeen, `at 390 px the list scrolls inside the box with the current band in view: ${JSON.stringify(P)}`);
    console.log('   screenshot', await shot('bands-phone'));
    await ev(`document.querySelector('#ismBandList .ismBandRow.cur').dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }))`);
    ok(await ev(`document.getElementById('ismBandList').hidden`), 'Escape closes the list without a change');
    await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
    await sleep(600);
  }
  {   // ★★ V12 hop keys (2026-11-03): the current band bold over the glyph, the neighbours on the arrows, the spoken line
    const lab = JSON.parse(await ev(`JSON.stringify({ cur: document.getElementById('mTuneCur')?.textContent, hid: document.getElementById('mTuneCur')?.hidden,
      d: document.getElementById('mStepCapD')?.textContent, u: document.getElementById('mStepCapU')?.textContent,
      say: document.getElementById('mTuneGlyph')?.getAttribute('aria-label'),
      bold: getComputedStyle(document.getElementById('mTuneCur')).fontWeight,
      cardH: document.getElementById('mVfoDial')?.getBoundingClientRect().height })`));
    ok(lab.cur === '904' && lab.hid === false, `the current band over the glyph: ${lab.cur}`);
    ok(lab.d === '868' && lab.u === '907', `the arrows name the neighbours: ${lab.d} ‹ › ${lab.u || '(none)'}`);
    ok(lab.say === 'Band 904. Previous 868, next 907', `spoken: ${lab.say}`);
    ok(Number(lab.bold) >= 700, `the current band is bold (${lab.bold})`);
    // a press moves the label AT ONCE — before the server's report
    await ev(`(() => { const b = document.getElementById('mVfoDown'); b.dispatchEvent(new PointerEvent('pointerdown', { button: 0, bubbles: true, pointerId: 1 })); window.dispatchEvent(new PointerEvent('pointerup', { bubbles: true, pointerId: 1 })); b.click(); })()`);
    ok(await ev(`document.getElementById('mTuneCur')?.textContent`) === '868', 'the press moves the current band at once');
    ok(await until(`document.getElementById('ismBandName')?.textContent === '868 MHz SRD'`, 6000), `and the server follows to 868 (one send, by band id): ${await ev(`document.getElementById('ismBandName')?.textContent`)}`);
    await ev(`(() => { const b = document.getElementById('mVfoUp'); b.dispatchEvent(new PointerEvent('pointerdown', { button: 0, bubbles: true, pointerId: 1 })); window.dispatchEvent(new PointerEvent('pointerup', { bubbles: true, pointerId: 1 })); b.click(); })()`);
    ok(await until(`document.getElementById('ismBandName')?.textContent === '904.6 MHz LoRa (US FSB2, BR)'`, 6000), 'back to 904 for the rest');
  }
  // filter chips
  await ev(`document.querySelector('#ismChips [data-k="tpms"]').click()`);
  await sleep(300);
  const tp = await ev(`[...document.querySelectorAll('#ismList .ismTxt')].map(x => x.textContent).join(' | ')`);
  ok(/^TPMS #1/.test(tp || '') && !/Oregon/.test(tp || ''), `the TPMS filter: ${tp}`);
  await ev(`document.querySelector('#ismChips [data-u="pressure"]').click()`);
  await sleep(300);
  ok(/kPa/.test(await ev(`document.querySelector('#ismList .ismTxt')?.textContent`) || ''), 'pressure units flip to kPa');
  await ev(`document.querySelector('#ismChips [data-k="all"]').click(); document.querySelector('#ismChips [data-u="pressure"]').click(); document.querySelector('#ismChips [data-u="pressure"]').click();`);
  console.log('   screenshot', await shot('915'));
  await ev(`document.getElementById('ismExit').click()`);
  ok(await until(`document.getElementById('ismBox')?.hidden === true`, 6000), 'EXIT ISM closes the box');
  await sleep(1500);
  const after = await ev(`document.getElementById('mFreq')?.textContent`);
  ok(/96\.100/.test(after || ''), `the dial is back: ${after}`);
  ok(await ev(`document.getElementById('mZoomIn')?.disabled === false`), 'zoom is given back');
  ok(!/^ISM/.test(await ev(`document.getElementById('ovlChip')?.textContent || ''`) || ''), 'the ISM chip goes with the mode');
} catch (e) { ok(false, `driver: ${e}`); }
finally {
  try { wsC?.close(); } catch {}
  edge.kill(); srv.kill('SIGTERM'); rtl.kill('SIGTERM');
  await sleep(600);
  if (!fail) fs.rmSync(dir, { recursive: true, force: true }); else console.log(`   (kept ${dir})`);
}
console.log(`${fail ? 'FAILED' : 'ok'}: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
