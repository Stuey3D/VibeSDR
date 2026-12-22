// test-server-cw.mjs — V12 CW through the REAL server: a fake rtl_tcp replaying a synthetic HF clip (`cw_bench clip`: five
// CW stations at known offsets from 7.030 MHz, each calling "CQ CQ DE <call> <call> K"), and the contract of
// vibe_cw_run.h on the decoder socket:
//   • vibeserver.json says "cw": true;
//   • the SKIMMER ('cwskim', width 48 kHz) on a ONE-PIPELINE radio (vibe_wide_tap.h) lists the stations and spots
//     their calls, each at its RF frequency;
//   • the same on a RANGE-LOCKED radio (per-listener channels: one more slice of the shared FFT);
//   • ONE SIGNAL ('cw') on a listener tuned in CW to one station: its text in the 0x01 frames, its spot at the right RF.
// Silent: no audio is played (an audio socket is opened only so the listener has audio, and its frames are dropped).
//   VIBESERVER_BIN=…/vibeserver VIBE_CW_CLIP=…/clip.cu8 node scripts/test-server-cw.mjs
//   (make the clip: cw_bench clip clip.cu8 960000 40 — see scripts/test-cw.sh)
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
const CLIP = process.env.VIBE_CW_CLIP || '';
if (!BIN || !fs.existsSync(BIN) || !CLIP || !fs.existsSync(CLIP)) {
  console.log('   not run — set VIBESERVER_BIN and VIBE_CW_CLIP (make one: cw_bench clip clip.cu8 960000 40)');
  process.exit(3);
}
const RATE = 960000, CENTRE = 7030000;
// ★ The clip's stations (tools/cw-bench/cw_bench.cpp, clip()): offset from CENTRE, call.
const STATIONS = [[600, 'G4ABC'], [-7200, 'DL1XYZ'], [9800, 'EA3QP'], [16300, 'OK1RR'], [-15600, 'K1ABC']];
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const until = async (f, ms) => { for (let i = 0; i < ms / 200; i++) { if (await f()) return true; await sleep(200); } return !!(await f()); };

/** A minimal WebSocket client (the probes' own), recording text and binary frames. */
function ws(port, pathq) {
  const key = crypto.randomBytes(16).toString('base64');
  const s = net.connect(port, '127.0.0.1');
  const st = { bin: [], txt: [], open: false };
  let hs = false, buf = Buffer.alloc(0);
  s.on('connect', () => s.write(`GET ${pathq} HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
  s.on('error', () => {});
  s.on('data', (d) => {
    buf = Buffer.concat([buf, d]);
    if (!hs) { const j = buf.indexOf('\r\n\r\n'); if (j < 0) return; hs = true; st.open = true; buf = buf.subarray(j + 4); }
    for (;;) {
      if (buf.length < 2) break;
      const op = buf[0] & 0x0f; let len = buf[1] & 0x7f, off = 2;
      if (len === 126) { if (buf.length < 4) break; len = buf.readUInt16BE(2); off = 4; }
      else if (len === 127) { if (buf.length < 10) break; len = Number(buf.readBigUInt64BE(2)); off = 10; }
      if (buf.length < off + len) break;
      const p = buf.subarray(off, off + len); buf = buf.subarray(off + len);
      if (op === 0x9) { const q = Buffer.alloc(6 + p.length); q[0] = 0x8a; q[1] = 0x80 | p.length; q.writeUInt32BE(0, 2); p.copy(q, 6); s.write(q); continue; }
      if (op === 0x2 && (!st.dropBin || st.keepBin)) st.bin.push(Buffer.from(p));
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
const jsons = (st, type) => st.txt.filter((t) => t.includes(`"type":"${type}"`)).map((t) => JSON.parse(t));
const cwText = (st) => st.bin.filter((b) => b[0] === 0x01 && b.length >= 13).map((b) => b.subarray(13, 13 + b.readUInt32BE(9)).toString()).join('');

async function server(args, tag) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `vs-cw-${tag}-`));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({
    configured: true, name: 'CW test', locator: 'IO92nh', adminPass: 'cw-test-admin',
    radios: [{ serial: 'cw-test', label: 'Test radio', enabled: true, configured: true }],
  }));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE),
                                       '--hf', CLIP, '--hf-centre', String(CENTRE)], { stdio: 'ignore' });
  await sleep(400);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
                VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const log = fs.openSync(path.join(dir, 'server.log'), 'w');
  const srv = spawn(BIN, ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE), ...args], { env, stdio: ['ignore', log, log] });
  const status = async () => { try { const r = await fetch(`http://127.0.0.1:${port}/vibeserver.json`, { signal: AbortSignal.timeout(3000) }); return await r.json(); } catch { return null; } };
  await until(async () => !!(await status()), 15000);
  return { port, dir, status, stop: () => { srv.kill('SIGTERM'); rtl.kill('SIGTERM'); } };
}
async function listener(port, sid, f, mode) {
  const L = {};
  L.spec = ws(port, `/ws/user-spectrum?user_session_id=${sid}&bins=256`);
  await sleep(400);
  L.aud = ws(port, `/ws/audio?user_session_id=${sid}`); L.aud.dropBin = true;   // ★ silent: frames dropped unread
  L.dx = ws(port, `/ws/dxcluster?user_session_id=${sid}`);
  await sleep(400);
  L.spec.send({ type: 'tune', frequency: f, mode });
  await sleep(600);
  return L;
}
/** Every station spotted, each within 60 Hz of where it is? */
function checkSpots(spots, label) {
  for (const [off, call] of STATIONS) {
    const s = spots.find((x) => x.data.callsign === call);
    ok(!!s, `${label}: ${call} spotted${s ? ` at ${(s.data.frequency / 1e3).toFixed(2)} kHz, ${s.data.wpm} WPM, ${s.data.how}` : ''}`);
    if (s) ok(Math.abs(s.data.frequency - (CENTRE + off)) <= 60, `${label}: ${call} at its RF frequency (${s.data.frequency} vs ${CENTRE + off})`);
  }
  const bad = spots.filter((x) => !STATIONS.some(([, c]) => c === x.data.callsign));
  ok(bad.length === 0, `${label}: no false spots ${bad.map((x) => x.data.callsign).join(' ')}`);
}

// ── 1. A one-pipeline radio: the skimmer's own slice (vibe_wide_tap.h), then ONE SIGNAL ──────────────────────────────
{
  console.log('── one-pipeline radio (1 listener): the skimmer, then one signal ──');
  const S = await server(['--freq', String(CENTRE), '--mode', 'cwu', '--users', '1'], 'one');
  try {
    const st = await S.status();
    ok(st && st.cw === true, `vibeserver.json: cw ${JSON.stringify(st && st.cw)}`);
    const L = await listener(S.port, 'cwone001', CENTRE, 'cwu');
    L.dx.send({ type: 'audio_extension_attach', extension_name: 'cwskim', width: 48000 });
    const all = () => STATIONS.every(([, c]) => jsons(L.dx, 'cw_spot').some((x) => x.data.callsign === c));
    ok(await until(all, 45000), `every station spotted within 45 s (${jsons(L.dx, 'cw_spot').map((x) => x.data.callsign).join(' ')})`);
    checkSpots(jsons(L.dx, 'cw_spot'), 'skimmer');
    const lists = jsons(L.dx, 'cw_signals');
    const last = lists[lists.length - 1];
    ok(lists.length > 0 && last.data.skimmer === true, `cw_signals lists arrive (${lists.length}), marked skimmer`);
    ok(last && Math.abs(last.data.width - 48000) < 4000, `the segment searched is ≈ 48 kHz (${last && last.data.width})`);
    ok(last && last.data.signals.filter((x) => x.active).length >= 5, `≥ 5 active signals in the list (${last && last.data.signals.filter((x) => x.active).length})`);
    // ★ The list goes at most once a second, so the spot can arrive before the list that names the row: wait for it.
    const gRow = () => jsons(L.dx, 'cw_signals').reverse().map((l) => l.data.signals.find((x) => x.call === 'G4ABC')).find(Boolean);
    await until(() => !!gRow(), 4000);
    const g = gRow();
    ok(g && /G4ABC G4ABC/.test(g.text), `a row carries its text: "${g ? g.text.slice(-40) : `no G4ABC row in ${JSON.stringify(last && last.data.signals.map((x) => [x.hz, x.call, x.text.slice(-30)]))}`}"`);
    ok(lists.every((l) => l.data.signals.length <= 60), 'never more than 60 rows');
    // ★★ THE SEGMENT MOVES (Stuart, 2026-11-11: after 80 m → 40 m "some of the text from the 80m band CW contacts were
    //    then assigned to 40m frequencies"). A small move (a row tapped) keeps each known signal at the RF it was heard
    //    at; a jump of half the segment or more starts the skimmer afresh — the first list at the new centre is empty.
    {
      const before = jsons(L.dx, 'cw_signals').at(-1).data.signals;
      const n0 = jsons(L.dx, 'cw_signals').length;
      L.spec.send({ type: 'tune', frequency: CENTRE + 3000, mode: 'cwu' });
      // ★ the segment's centre snaps to the tap's FFT bins (vibe_wide_tap.h centreBin), so "near", not equal
      const c0 = jsons(L.dx, 'cw_signals').at(-1).data.centre;
      const atSmall = () => jsons(L.dx, 'cw_signals').slice(n0).find((l) => Math.abs(l.data.centre - c0) > 0.5 && Math.abs(l.data.centre - (CENTRE + 3000)) < 500);
      ok(await until(() => !!atSmall(), 6000), `small move (+3 kHz): a list at the new centre (${atSmall() ? atSmall().data.centre : 'none'})`);
      const after = atSmall() ? atSmall().data.signals : [];
      const moved = before.filter((b) => { const a = after.find((x) => x.id === b.id); return a && Math.abs(a.hz - b.hz) > 1; });
      const kept = before.filter((b) => after.some((x) => x.id === b.id)).length;
      ok(kept > 0 && moved.length === 0, `small move: the ${kept} signals already known keep the RF they were heard at`
        + (moved.length ? ` — MOVED: ${moved.map((b) => `${b.id} ${b.hz}→${after.find((x) => x.id === b.id).hz}`).join(', ')}` : ''));
      const n1 = jsons(L.dx, 'cw_signals').length;
      const FAR = CENTRE + 200000;   // ★ inside the capture, far outside the 48 kHz segment: "a different band"
      L.spec.send({ type: 'tune', frequency: FAR, mode: 'cwu' });
      const atFar = () => jsons(L.dx, 'cw_signals').slice(n1).filter((l) => Math.abs(l.data.centre - FAR) < 500);
      ok(await until(() => atFar().length > 0, 6000), 'big move (+200 kHz): a list at the new centre');
      const first = atFar()[0];
      ok(first && first.data.signals.length === 0, `big move: the first list there is EMPTY (${first ? first.data.signals.map((x) => `${(x.hz / 1e3).toFixed(1)} "${x.text.slice(-20)}"`).join(' | ') : '—'})`);
      await sleep(3000);
      const stale = atFar().flatMap((l) => l.data.signals).filter((x) => /G4ABC|CQ CQ DE/.test(x.text));
      ok(stale.length === 0, `big move: no old text re-labelled at the new place in 3 s (${stale.length})`);
      L.spec.send({ type: 'tune', frequency: CENTRE, mode: 'cwu' });
      await sleep(800);
    }

    // ★ ONE SIGNAL: tuned to G4ABC in CW (a carrier on the dial is the 600 Hz tone)
    L.dx.bin.length = 0; L.dx.txt.length = 0;
    L.spec.send({ type: 'tune', frequency: CENTRE + 600, mode: 'cwu' });
    await sleep(500);
    L.dx.send({ type: 'audio_extension_attach', extension_name: 'cw' });
    ok(await until(() => /G4ABC G4ABC/.test(cwText(L.dx)), 40000), `one signal: the text arrives as 0x01 frames ("${cwText(L.dx).slice(-48)}")`);
    ok(await until(() => jsons(L.dx, 'cw_spot').some((x) => x.data.callsign === 'G4ABC'), 30000), 'one signal: G4ABC spotted');
    const sp = jsons(L.dx, 'cw_spot').find((x) => x.data.callsign === 'G4ABC');
    ok(sp && Math.abs(sp.data.frequency - (CENTRE + 600)) <= 60, `one signal: the spot's RF from the audio tone (${sp && sp.data.frequency}, tone ${sp && sp.data.audio} Hz)`);
    ok(sp && Math.abs(sp.data.audio - 600) <= 60, 'one signal: its tone is this server\'s CW pitch, 600 Hz');
    const ol = jsons(L.dx, 'cw_signals');
    ok(ol.length > 0 && ol[ol.length - 1].data.skimmer === false && ol[ol.length - 1].data.primary > 0, 'one signal: a list, not a skimmer, with a primary');
    const states = L.dx.bin.filter((b) => b[0] === 0x03).map((b) => b[1]);
    ok(states.includes(3), `state 3 (decoding) was sent (${[...new Set(states)].join(',')})`);
    L.dx.send({ type: 'audio_extension_detach' });
    await sleep(300);
    for (const k of ['spec', 'aud', 'dx']) L[k].close();
  } finally { S.stop(); }
}

/** ★★★ 12-22 the listener's own AUDIO: frames → mono Float32 ([1] codec: 0 PCM, 3 Opus), then the loudest tone 100–1500 Hz
 *  (keyed CW comes and goes, so the power is summed over every quarter second). test-server-band-dc.mjs's decoding. */
let opusDec = null;
async function pcmOf(bins) {
  const out = [];
  for (const b of bins) {
    if (b.length < 7) continue;
    if (b[1] === 0) { const ch = b[0] || 1, n = (b.length - 6) / 2; for (let i = 0; i < n; i += ch) out.push(b.readInt16LE(6 + 2 * i) / 32768); continue; }
    if (b[1] !== 3) continue;
    if (!opusDec) { const { OpusDecoder } = await import('opus-decoder'); opusDec = new OpusDecoder({ channels: 2 }); await opusDec.ready; }
    let r; try { r = opusDec.decodeFrame(new Uint8Array(b.subarray(6))); } catch { continue; }
    if (r && r.samplesDecoded) for (let i = 0; i < r.samplesDecoded; i++) out.push(r.channelData[0][i]);
  }
  return Float32Array.from(out);
}
function loudestHz(x, fs = 48000) {
  const N = fs / 4; let best = NaN, bestP = 0;
  for (let f = 100; f <= 1500; f += 20) {
    let p = 0;
    for (let k = 0; k + N <= x.length; k += N) {
      let re = 0, im = 0;
      for (let i = 0; i < N; i += 2) { const a = 2 * Math.PI * f * (k + i) / fs; re += x[k + i] * Math.cos(a); im -= x[k + i] * Math.sin(a); }
      p += re * re + im * im;
    }
    if (p > bestP) { bestP = p; best = f; }
  }
  return best;
}

// ── 2. A range-locked radio: the skimmer is one more slice of the shared FFT ─────────────────────────────────────────
{
  console.log('── range-locked radio (per-listener channels): the skimmer ──');
  const S = await server(['--freq', String(CENTRE), '--lock-freq', String(CENTRE), '--users', '4', '--mode', 'cwu', '--idle-grace', '0'], 'lock');
  try {
    const A = await listener(S.port, 'cwlock01', CENTRE, 'cwu');
    A.dx.send({ type: 'audio_extension_attach', extension_name: 'cwskim', width: 48000 });
    const all = () => STATIONS.every(([, c]) => jsons(A.dx, 'cw_spot').some((x) => x.data.callsign === c));
    ok(await until(all, 45000), `every station spotted within 45 s (${jsons(A.dx, 'cw_spot').map((x) => x.data.callsign).join(' ')})`);
    checkSpots(jsons(A.dx, 'cw_spot'), 'per-listener skimmer');
    // ★ A second listener tuned 10 kHz up skims ITS segment: the station at −15.6 kHz from the centre is outside it.
    const B = await listener(S.port, 'cwlock02', CENTRE + 10000, 'cwu');
    B.dx.send({ type: 'audio_extension_attach', extension_name: 'cwskim', width: 24000 });
    ok(await until(() => jsons(B.dx, 'cw_spot').some((x) => x.data.callsign === 'EA3QP'), 45000), 'listener B (dial +10 kHz, 24 kHz) spots EA3QP, inside its segment');
    ok(!jsons(B.dx, 'cw_spot').some((x) => x.data.callsign === 'K1ABC' || x.data.callsign === 'DL1XYZ'), 'listener B never spots a station outside its segment');
    for (const L of [A, B]) for (const k of ['spec', 'aud', 'dx']) L[k].close();
    /* ★★★ 12-22 A LISTENER'S OWN CHANNEL IN CW (Stuart, the Air's RX888: "if I put the VFO directly on the CW line there is
     *  no audio or very low pitched audio"): tuned ON G4ABC, the tone is the 600 Hz beat note — and ONE SIGNAL, cut from
     *  that same channel, still spots G4ABC at its RF. */
    const C = await listener(S.port, 'cwlock03', CENTRE + 600, 'cwu');
    await sleep(1500);
    C.aud.bin.length = 0; C.aud.keepBin = true; await sleep(6000); C.aud.keepBin = false;
    const pcm = await pcmOf(C.aud.bin); const hz = loudestHz(pcm.subarray(Math.min(pcm.length, 24000)));
    ok(Math.abs(hz - 600) <= 60, `own channel, VFO on the carrier: the tone is ${hz} Hz (the 600 Hz beat note, not 0)`);
    C.dx.send({ type: 'audio_extension_attach', extension_name: 'cw' });
    ok(await until(() => jsons(C.dx, 'cw_spot').some((x) => x.data.callsign === 'G4ABC'), 40000), 'own channel, one signal: G4ABC spotted');
    const cs = jsons(C.dx, 'cw_spot').find((x) => x.data.callsign === 'G4ABC');
    ok(cs && Math.abs(cs.data.frequency - (CENTRE + 600)) <= 60, `own channel, one signal: the spot at its RF (${cs && cs.data.frequency}, tone ${cs && cs.data.audio} Hz)`);
    for (const k of ['spec', 'aud', 'dx']) C[k].close();
  } finally { S.stop(); }
}

console.log(`\n${fail ? '✗' : '✓'} test-server-cw: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
